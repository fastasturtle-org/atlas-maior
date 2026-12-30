"""Check the first-run documents and optionally exercise a local CLI on generated files."""

import argparse
import json
import os
from pathlib import Path
import re
import runpy
import tarfile
import subprocess
import sys
import tempfile
from urllib.parse import unquote, urlsplit

ROOT = Path(__file__).resolve().parents[2]
BUNDLED = ("docs/portable-cli.md", "docs/linux-install.md", "packaging/windows/Readme.txt")
GUIDES = (
    "README.md", "docs/downloads.md", "docs/permissions.md", "SECURITY.md",
    "THIRD_PARTY_NOTICES.md", ".github/ISSUE_TEMPLATE/bug.md", *BUNDLED,
)


def require(condition, message):
    if not condition:
        raise ValueError(message)


def text(name):
    return (ROOT / name).read_text(encoding="utf-8")


def links(name):
    document = re.sub(r"^```.*?^```", "", text(name), flags=re.S | re.M)
    refs = re.findall(r"\[[^\]]*\]\(([^)]+)\)", document)
    refs += re.findall(r'(?:srcset|src)="([^"]+)"', document)
    count = 0
    for reference in refs:
        link = urlsplit(reference)
        if link.scheme == "https":
            continue
        require(not link.scheme and not link.netloc, f"{name}: unexpected URL scheme")
        path = (ROOT / name).parent / unquote(link.path) if link.path else ROOT / name
        path = path.resolve()
        require(path.is_relative_to(ROOT) and path.exists(), f"{name}: broken link {reference}")
        if link.fragment:
            headings = re.findall(r"^#+ (.+)$", path.read_text(encoding="utf-8"), flags=re.M)
            anchors = {re.sub(r"[^\w -]", "", h.lower()).replace(" ", "-") for h in headings}
            require(link.fragment in anchors, f"{name}: missing heading {link.fragment}")
        count += 1
    return count


def check_docs():
    count = sum(links(name) for name in (*GUIDES, "DEVELOPMENT.md", "docs/linux-desktop.md", "docs/private-packages.md"))
    readme = text("README.md")
    opening = readme.split("\n## ", 1)[0]
    require(opening.count("![") == 1, "The first screen needs a single example map")
    for fragment in ("#windows", "#ubuntu", "#macos"):
        require("docs/downloads.md" + fragment in opening, f"Missing package link {fragment}")
    image = (ROOT / "docs/first-run/map.png").read_bytes()
    require(image.startswith(b"\x89PNG\r\n\x1a\n"), "Missing map image")
    for name in GUIDES:
        content = text(name)
        require(not re.search(r"(?i)(?:[#?]token=|github\.com/[^/]+/[^/]+/issues|/Users/|/home/|(?<![a-z])[A-Z]:[\\/]|#\d{2,})",
                              content), f"Private or internal detail in {name}")
    require("Report a vulnerability" in text("SECURITY.md"), "Missing private reporting route")
    require("SECURITY.md" in text(".github/ISSUE_TEMPLATE/bug.md"), "Bug template must direct security reports elsewhere")
    for name in BUNDLED:
        require("](" not in text(name) and "Report a vulnerability" in text(name),
                f"{name}: the packaged guide needs to work without repository links")
    for path in ("LICENSE", "third_party/cpp-httplib/LICENSE", "third_party/tomlplusplus/LICENSE",
                 "third_party/unicode/LICENSE"):
        require(f"({path})" in text("THIRD_PARTY_NOTICES.md"), f"Missing notice {path}")
    print(f"ok: {count} local links, first screen, private reporting and source notices")


def check_archives(shell):
    package = runpy.run_path(str(ROOT / "scripts/package-linux.py"))
    require(package["MAINTAINER"].endswith("@users.noreply.github.com>"),
            "The default Debian contact must use the approved noreply domain")
    require("Homepage:" not in text("scripts/package-linux.py"),
            "Verify the public homepage before adding it to Debian metadata")

    def compare(archive, guide):
        expected = package["notices"]() | {"maior": payload, "README.md": (ROOT / guide).read_bytes()}
        with tarfile.open(archive, "r:gz") as stream:
            files = [member for member in stream if member.isfile()]
            require(len(files) == len(expected), "Wrong number of packaged files")
            for member in files:
                name = member.name.split("/", 1)[-1]
                require(name in expected and stream.extractfile(member).read() == expected.pop(name),
                        f"Unexpected packaged contents: {name}")

    with tempfile.TemporaryDirectory(prefix="maior-docs-") as directory:
        folder = Path(directory).resolve()
        sample = folder / "test-input"
        payload = b"documentation fixture only"
        sample.write_bytes(payload)
        archive = package["archive"](folder, sample, "0.0.0-test", 1704067200)
        compare(archive, "docs/linux-install.md")
        print("ok: Ubuntu CLI archive guide and original notices")
        if shell:
            program = ROOT / "scripts/package-release.sh"
            env = dict(os.environ, PATH=str(shell.parent) + os.pathsep + os.environ["PATH"])
            subprocess.run([shell, program.as_posix(), sample.name, "0.0.0-test", "linux",
                            "x86_64", "out"], cwd=folder, env=env, check=True, timeout=30,
                           stdout=subprocess.DEVNULL)
            compare(folder / "out/maior-0.0.0-test-linux-x86_64.tar.gz", "docs/portable-cli.md")
            print("ok: portable CLI archive guide and original notices")


def check_cli(cli):
    # The desktop helper uses private pipes only. Never open a window or call an SSH host.
    sys.path.insert(0, str(ROOT / "tests/desktop"))
    from session_fixture import Pipe

    with tempfile.TemporaryDirectory(prefix="maior-docs-") as directory:
        base = Path(directory).resolve()
        home, sample = base / "home", base / "Sample"
        home.mkdir()
        (sample / "Drafts").mkdir(parents=True)
        keep = sample / "Drafts" / "note.txt"
        keep.write_text("unchanged", encoding="utf-8")
        env = dict(os.environ, HOME=home.as_posix())

        def run(*args):
            result = subprocess.run([cli, *args], env=env, cwd=sample, stdout=subprocess.PIPE,
                                    stderr=subprocess.DEVNULL, timeout=20,
                                    creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
            require(result.returncode == 0, f"CLI example failed: {args[0]} (exit {result.returncode})")
            require(b"token" not in result.stdout.lower(), "Credential output in CLI example")
            return json.loads(result.stdout) if "--json" in args else None

        run("scan", ".")
        helper = Pipe([cli, "serve", "--desktop", "--", str(sample)], env)
        try:
            require(helper.event().get("event") == "ready", "Test helper did not start")
            ready = run("open", ".", "--json", "--wait", "--no-open")
            require(ready["review_enabled"] and not ready["delete_enabled"], "Wrong access mode")
            status = run("status", "--tree", ".", "--json")
            require(status["sessions"][0]["tree"] == ready["tree"], "Unexpected local session")
            add = run("set", "add", "--tree", ".", "--json", "--", "./Drafts")
            require(add["results"][0]["result"] == "added", "Expected one proposal")
            review = run("set", "list", "--tree", ".", "--json")
            require(review["places"] == 1 and not review["delete_enabled"], "Unexpected review")
            require(keep.read_text(encoding="utf-8") == "unchanged", "Sample file changed")
        finally:
            helper.close()
    print("ok: local scan, open, status and agent examples on generated files")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cli", type=Path)
    parser.add_argument("--shell", type=Path, help="Local POSIX shell for the portable packager")
    options = parser.parse_args()
    check_docs()
    check_archives(options.shell.resolve(strict=True) if options.shell else None)
    if options.cli:
        check_cli(options.cli.resolve(strict=True))
