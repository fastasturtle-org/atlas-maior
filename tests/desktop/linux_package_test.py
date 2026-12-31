"""Check private Linux candidates in a temporary directory, without installing."""

import argparse
import configparser
import hashlib
from http.client import HTTPConnection
import io
import json
import os
from pathlib import Path
import re
import secrets
import select
import shutil
import struct
import subprocess
import sys
import tarfile
import tempfile
import time
from urllib.parse import urlsplit


ROOT = Path(__file__).resolve().parents[2]
PACKAGER = ROOT / "scripts/package-linux.py"
WINDOW = ROOT / "tests/desktop/linux_test.py"


def check(ok, text):
    if not ok:
        raise RuntimeError(text)


def run(*args, **kwargs):
    return subprocess.check_output(args, timeout=100, **kwargs)


def inspect_deb(deb, dest):
    def field(name):
        return run("dpkg-deb", "--field", deb, name).decode().strip()

    version = field("Version")
    check(field("Package") == "atlas-maior" and field("Architecture") == "amd64", "Wrong package")
    check(deb.name == f"atlas-maior_{version}_amd64.deb", "Wrong filename")
    if "~" in version:
        run("dpkg", "--compare-versions", version, "lt", version.split("~")[0])
    dependencies = {item.strip().split()[0] for item in field("Depends").split(",")}
    check(dependencies == {"libc6", "libstdc++6", "libgcc-s1", "python3", "python3-gi",
                           "gir1.2-gtk-3.0", "gir1.2-webkit2-4.1", "xdg-utils"}, "Wrong dependencies")

    with tarfile.open(fileobj=io.BytesIO(run("dpkg-deb", "--ctrl-tarfile", deb))) as control:
        files = [p.name.removeprefix("./") for p in control if not p.isdir()]
        check(files == ["control"], "Unexpected maintainer scripts")
    with tarfile.open(fileobj=io.BytesIO(run("dpkg-deb", "--fsys-tarfile", deb))) as content:
        for member in content:
            name = Path(member.name)
            check(member.uid == member.gid == 0 and not name.is_absolute() and ".." not in name.parts
                  and (name == Path(".") or name.is_relative_to("usr"))
                  and (member.isdir() or member.isfile()), "Unsafe package member")
    run("dpkg-deb", "--extract", deb, dest)
    share = dest / "usr/share"
    entry = share / "applications/atlas-maior.desktop"
    run("desktop-file-validate", entry)
    config = configparser.ConfigParser(interpolation=None)
    config.read(entry)
    menu = config["Desktop Entry"]
    check(menu["Exec"] == menu["TryExec"] == "/usr/bin/atlas-maior" and menu["Terminal"] == "false"
          and menu["Icon"] == "atlas-maior", "Wrong menu target")
    launcher = dest / menu["Exec"].lstrip("/")
    check(os.access(launcher, os.X_OK), "Launcher is not executable")
    for size in (16, 24, 32, 48, 64, 96, 128, 256, 512):
        data = (share / f"icons/hicolor/{size}x{size}/apps/atlas-maior.png").read_bytes()
        check(data.startswith(b"\x89PNG\r\n\x1a\n") and struct.unpack(">II", data[16:24]) == (size, size),
              "Invalid icon dimensions")
    return launcher, version.replace("~", "-"), field("Maintainer")


def unpack(tar, dest, version):
    top = f"maior-{version}-ubuntu26.04-amd64"
    check(tar.name == top + ".tar.gz", "Archive name and version disagree")
    names = ("maior", "README.md", "LICENSE", "licenses/cpp-httplib.txt", "licenses/tomlplusplus.txt")
    with tarfile.open(tar, "r:gz") as content:
        check(sorted(content.getnames()) == sorted(f"{top}/{name}" for name in names), "Wrong CLI files")
        check(all(m.isfile() and m.uid == m.gid == 0 for m in content), "Unsafe archive member")
        epoch = content.getmember(f"{top}/maior").mtime
        content.extractall(dest, filter="data")
    return dest / top / "maior", epoch


def check_licenses(deb, archive):
    doc = deb / "usr/share/doc/atlas-maior"
    notices = (doc / "copyright").read_bytes()
    check((doc / "README.md").read_bytes() == (archive / "README.md").read_bytes()
          == (ROOT / "docs/linux-install.md").read_bytes(), "Missing user guide")
    for src, dst in (("LICENSE", "LICENSE"), ("third_party/cpp-httplib/LICENSE", "licenses/cpp-httplib.txt"),
                     ("third_party/tomlplusplus/LICENSE", "licenses/tomlplusplus.txt")):
        required = (ROOT / src).read_bytes()
        check(required in notices and required == (archive / dst).read_bytes(), "Missing attribution")


def ssh_stream(cli, env, folder):
    with subprocess.Popen([cli, "serve", "--ssh-stdio", "--no-open", "--exit-on-eof", "--", folder],
                          env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          stderr=subprocess.DEVNULL) as host:
        def exchange(line):
            host.stdin.write((line + "\n").encode())
            host.stdin.flush()
            check(select.select([host.stdout], [], [], 10)[0], "SSH pipe timeout")
            return host.stdout.readline(65536).decode().strip()

        try:
            challenge = secrets.token_hex(32)
            check(exchange("maior-ssh/1 " + challenge) == f"maior-ready/1 {challenge} read",
                  "Unexpected SSH stream greeting")
            request = dict(id=1, method="GET", route="status", params=[])
            response = exchange("maior-call " + json.dumps(request))
            prefix = "maior-reply 1 200 - "
            check(response.startswith(prefix) and "#token=" not in response, "Unexpected SSH pipe response")
            status = json.loads(response[len(prefix):])
            check("token" not in status and status["root_path"] == str(folder) and not status["delete_enabled"]
                  and not status["review_enabled"], "Wrong SSH pipe permissions")
            sessions = subprocess.run([cli, "status", "--json"], env=env, capture_output=True, timeout=10)
            check(sessions.returncode == 3 and not json.loads(sessions.stdout)["sessions"],
                  "SSH pipe entered local discovery")
            host.stdin.close()
            check(host.wait(timeout=10) == 0, "SSH pipe did not stop on EOF")
        finally:
            if host.poll() is None:
                host.kill()
    print("ok: archived SSH stream challenge, status, permissions, isolation and EOF", flush=True)


def headless(cli, temp):
    home = temp / "home"
    home.mkdir()
    folder = temp / "fixture"
    folder.mkdir()
    (folder / "test").write_bytes(b"fixture")
    env = dict(PATH="", HOME=str(home), TMPDIR=str(temp), LANG="C.UTF-8")
    scan = json.loads(run(cli, "scan", "--json", "--", folder, env=env))
    check(scan["root"]["files"] == 1, "Headless scan failed")
    ssh_stream(cli, env, folder)
    with subprocess.Popen([cli, "serve", "--no-open", "--exit-on-eof", "--", folder], env=env,
                          stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL) as host:
        try:
            check(select.select([host.stdout], [], [], 10)[0], "Host did not start")
            url = urlsplit(host.stdout.readline(1024).decode().strip())
            check(url.hostname == "127.0.0.1" and url.port and url.fragment.startswith("token="),
                  "Invalid host address")
            conn = HTTPConnection("127.0.0.1", url.port, timeout=5)
            conn.request("GET", "/api/v1/status", headers={"X-Maior-Token": url.fragment[6:]})
            reply = conn.getresponse()
            check(reply.status == 200, "Host API failed")
            status = json.loads(reply.read())
            conn.close()
            check(status["root_path"] == str(folder) and not status["delete_enabled"]
                  and not status["review_enabled"], "Wrong SSH session permissions")
            host.stdin.close()
            check(host.wait(timeout=10) == 0, "Host did not exit on EOF")
        finally:
            if host.poll() is None:
                host.kill()
    # Observe the ordinary browser handoff without opening a browser or recording the URL.
    stub = temp / "xdg-open"
    stub.write_text('#!/bin/sh\ncase "$1" in http://127.0.0.1:*/#token=*) : > "$HOME/opened" ;; *) exit 1 ;; esac\n')
    stub.chmod(0o700)
    # EOF requests immediate shutdown, including cancellation of a pending launcher.
    # Keep the server alive until the stand-in has received the browser URL.
    with subprocess.Popen([cli, "serve", "--standalone", "--exit-on-eof", "--", folder],
                          env=env | dict(PATH=str(temp), DISPLAY=":unused"), stdin=subprocess.PIPE,
                          stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL) as host:
        try:
            deadline = time.monotonic() + 10
            while not (home / "opened").exists() and host.poll() is None and time.monotonic() < deadline:
                time.sleep(0.02)
            check((home / "opened").exists(), "Browser handoff failed")
            host.stdin.close()
            check(host.wait(timeout=10) == 0, "Server did not stop after the browser handoff")
        finally:
            if host.poll() is None:
                host.kill()


def replaced_folder(cli, temp):
    root = temp / "project"
    env = dict(PATH="", HOME=str(temp / "home"), TMPDIR=str(temp), LANG="C.UTF-8")
    for folder in ("build", "out"):
        (root / folder).mkdir(parents=True)
        (root / folder / "test").write_bytes(b"fixture")

    def command(*args, expected=0):
        answer = subprocess.run([cli, *args], env=env, cwd=root, capture_output=True, timeout=15)
        check(answer.returncode == expected, "Unexpected review command status")
        return json.loads(answer.stdout)

    with subprocess.Popen([cli, "serve", "--desktop", "--", root], env=env, stdin=subprocess.PIPE,
                          stdout=subprocess.PIPE, stderr=subprocess.DEVNULL) as owner:
        try:
            check(select.select([owner.stdout], [], [], 10)[0], "Private helper did not start")
            check(json.loads(owner.stdout.readline())["event"] == "ready", "Missing startup event")
            first = command("open", ".", "--wait", "--no-open", "--json")
            check(first["review_enabled"] and not first["delete_enabled"], "Wrong review permissions")
            session = ["--tree", first["tree"], "--json"]
            original = command("set", "list", *session)
            before, after = temp / "original", root / "out"
            after.rename(before)
            after.mkdir()
            shutil.copy2(before / "test", after)
            shutil.copystat(before, after)
            for path in ("./out", "./out/test"):
                result = command("set", "add", *session, "--", "./build", path, expected=6)
                check(result["error"] == "changed", "Accepted a replacement folder")
            check(command("set", "list", *session) == original, "A rejected batch changed the review")
            check((before / "test").read_bytes() == (after / "test").read_bytes() == b"fixture",
                  "A review request changed a file")
            owner.stdin.close()
            check(owner.wait(timeout=10) == 0, "Session did not stop")
        finally:
            if owner.poll() is None:
                owner.kill()


def repeat_build(original, temp, launcher, maintainer, epoch):
    output = temp / "again"
    command = [sys.executable, "-IB", PACKAGER, "--bin", launcher.parent, "--maintainer", maintainer]
    run(*command, "--out", output, env=os.environ | {"SOURCE_DATE_EPOCH": str(epoch)})
    for file in original.iterdir():
        check(file.read_bytes() == (output / file.name).read_bytes(), "Packaging is not reproducible")
    bad = temp / "wrong"
    bad.mkdir()
    shutil.copy(launcher, bad / "atlas-maior")
    binary = launcher.with_name("maior").read_bytes()
    for changed in (binary[:18] + b"\x00\x00" + binary[20:],
                    binary.replace(b"libstdc++.so.6", b"libxxxxxx.so.6")):
        (bad / "maior").write_bytes(changed)
        (bad / "maior").chmod(0o700)
        fail = subprocess.run([sys.executable, "-IB", PACKAGER, "--bin", bad, "--out", bad / "out"],
                              capture_output=True, timeout=10)
        check(fail.returncode != 0 and not (bad / "out").exists(), "Accepted an invalid binary")


def upgrade(previous, current, temp):
    dest = temp / "upgrade"

    def version(path):
        check(run("dpkg-deb", "--field", path, "Package").strip() == b"atlas-maior"
              and run("dpkg-deb", "--field", path, "Architecture").strip() == b"amd64",
              "Unexpected upgrade input")
        return run("dpkg-deb", "--field", path, "Version").decode().strip()

    older, newer = version(previous), version(current)
    run("dpkg", "--compare-versions", older, "lt", newer)
    for package, expected in ((previous, older), (current, newer)):
        run("dpkg-deb", "--extract", package, dest)
        actual = run(dest / "usr/bin/maior", "--version").decode().strip()
        check(actual == "maior " + expected.replace("~", "-"), "Upgrade kept the wrong CLI")
    for path in ("usr/bin/maior", "usr/bin/atlas-maior", "usr/share/applications/atlas-maior.desktop"):
        check((dest / path).read_bytes() == (temp / "install" / path).read_bytes(),
              "Upgrade differs from a fresh extraction")
    print(f"ok: Debian version ordering and extracted upgrade {older} to {newer}", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("candidate", type=Path)
    parser.add_argument("--upgrade-from", type=Path, help="trusted earlier desktop package")
    args = parser.parse_args()
    folder = args.candidate.resolve(strict=True)
    check(os.geteuid() != 0, "Run the package checks as a regular user")
    deb, = folder.glob("*.deb")
    tar, = folder.glob("*.tar.gz")
    manifest = folder / "SHA256SUMS"
    check(set(folder.iterdir()) == {deb, tar, manifest}, "Unexpected release files")
    expected = "".join(f"{hashlib.sha256(path.read_bytes()).hexdigest()}  {path.name}\n" for path in (deb, tar))
    check(expected == manifest.read_text(), "Bad checksum manifest")
    run("sha256sum", "--check", manifest, cwd=folder)
    with tempfile.TemporaryDirectory(prefix="maior-extract-") as tmp:
        temp = Path(tmp).resolve()
        launcher, version, maintainer = inspect_deb(deb, temp / "install")
        check(re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+(?:-(?:alpha|beta|rc)\.[0-9]+)?", version),
              "Bad release version")
        cli, epoch = unpack(tar, temp / "archive", version)
        check(cli.read_bytes() == launcher.with_name("maior").read_bytes() and
              run(cli, "--version").decode().strip() == f"maior {version}", "Different CLI builds")
        check_licenses(temp / "install", cli.parent)
        headless(cli, temp)
        replaced_folder(cli, temp)
        if args.upgrade_from:
            upgrade(args.upgrade_from, deb, temp)
        print("ok: archived CLI rejects a replaced folder and its descendants without changing marks", flush=True)
        repeat_build(folder, temp, launcher, maintainer, epoch)
        print("ok: package metadata, licenses, checksums, headless scan, SSH host, browser handoff, repeat build",
              flush=True)
        run(sys.executable, "-IB", WINDOW, launcher, "--headless")
        run(sys.executable, "-IB", WINDOW, launcher, "--xvfb")
        print("ok: extracted launcher, folder picker and map on Xvfb at 1x and 2x")


if __name__ == "__main__":
    main()
