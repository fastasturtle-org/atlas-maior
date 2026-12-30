#!/usr/bin/env python3
"""Check private desktop packages offline. Never launch, install or publish them."""

import argparse
import gzip
import hashlib
import io
import json
import lzma
from pathlib import Path
import plistlib
import re
import stat
import struct
import sys
import tarfile
import tempfile
import zipfile


ROOT = Path(__file__).resolve().parents[1]
LIMIT = 128 * 1024 * 1024
TEXT = 1024 * 1024
PLATFORMS = ("windows", "linux", "macos")
LIBS = ("cpp-httplib", "tomlplusplus")
# Unmodified notice texts from the pinned Microsoft.Web.WebView2 1.0.4443.33 SDK.
WEBVIEW_NOTICES = {
    "licenses/WebView2-LICENSE.txt": "0af8f1b807512aae39c2ac1aa4d0cae65cabecb6fd554b8439a5162a0d6eca55",
    "licenses/WebView2-NOTICE.txt": "106423785c5b7eba0a8e61d1837f2132e9c828e20ad530f565d981c1df60dd90",
}
PRIVATE = re.compile(
    rb"(?i)github\.com/[^/\s]+/dirtree\b|(?:#|\?)token=[a-z0-9_-]{32,}|"
    rb"-----BEGIN [A-Z ]*PRIVATE KEY-----|gh[pousr]_[a-z0-9]{30,}"
)
HOME_PATH = re.compile(rb"(?i)(?:[a-z]:[\\/]+users[\\/]|/(?:home|users)/)[^/\\\0\r\n\t]+[/\\]")


class Invalid(ValueError):
    """Fixed diagnostic only. Never echo a source path or an untrusted package value."""


def require(condition, reason):
    if not condition:
        raise Invalid(reason)


def digest(data):
    return hashlib.sha256(data).hexdigest()


def clean(data):
    # Adjacent C strings are separate paths. Removing every NUL joined the
    # Linux rule parser's "/home" with the unrelated Windows "/hiberfil.sys".
    # Check ASCII path prefixes in both UTF-16 byte lanes, also at odd offsets.
    require(not PRIVATE.search(data) and not PRIVATE.search(data.replace(b"\0", b""))
            and not HOME_PATH.search(data) and not HOME_PATH.search(data[::2])
            and not HOME_PATH.search(data[1::2]),
            "private reference, path or credential detected")


def checked_path(directory, name):
    current = directory.absolute()
    for part in ("", *Path(name).parts):
        current /= part
        info = current.lstat()
        require(not stat.S_ISLNK(info.st_mode) and not getattr(info, "st_reparse_tag", 0),
                "linked input")
    require(stat.S_ISREG(info.st_mode), "non-file input")
    return current


def load(directory, name, limit=LIMIT):
    with checked_path(directory, name).open("rb") as source:
        data = source.read(limit + 1)
    require(0 < len(data) <= limit, "empty or oversized input")
    return data


def metadata(directory, name):
    def unique(items):
        result = dict(items)
        require(len(result) == len(items), "duplicate manifest field")
        return result

    data = load(directory, name, TEXT)
    clean(data)
    result = json.loads(data.decode("utf-8"), object_pairs_hook=unique)
    require(isinstance(result, dict), "invalid manifest")
    return result


def verified(directory, names, sums="SHA256SUMS"):
    files = {name: load(directory, name) for name in names}
    expected = sorted(f"{digest(data)}  {name}" for name, data in files.items())
    actual = load(directory, sums, TEXT).decode("ascii").splitlines()
    require(sorted(actual) == expected, "wrong SHA-256, version or checksum inventory")
    for data in files.values():
        clean(data)
    return files


def same_text(data, source):
    require(data.replace(b"\r\n", b"\n") == load(ROOT, source, TEXT).replace(b"\r\n", b"\n"),
            "guide, licence or launcher differs from this checkout")


def cli(data, version):
    clean(data)
    require(b"maior " + version.encode() + b"\n" in data, "CLI version mismatch")
    require(all(marker in data for marker in (b"<title>Atlas Maior", b"/app.js", b"/app.css")),
            "CLI lacks the embedded UI")


def zip_files(data):
    files = {}
    with zipfile.ZipFile(io.BytesIO(data)) as archive:
        members = archive.infolist()
        require(not archive.comment and len(members) <= 16 and sum(m.file_size for m in members) <= LIMIT,
                "ZIP size limit")
        for item in members:
            name = item.filename
            require(name == item.orig_filename and name not in files and
                    re.fullmatch(r"(?:licenses/)?[\w.-]+", name) and not item.is_dir() and
                    stat.S_IFMT(item.external_attr >> 16) in (0, stat.S_IFREG) and
                    not item.flag_bits & 1 and not item.comment and not item.extra and item.file_size,
                    "invalid ZIP member")
            files[name] = archive.read(item)
            clean(files[name])
    return files


def windows(directory, version):
    msi = f"AtlasMaior-{version}-windows-x64.msi"
    archive = f"maior-{version}-windows-x64.zip"
    artifacts = verified(directory, (msi, archive))
    info = metadata(directory, "windows-x64.json")
    portable = zip_files(artifacts[archive])
    require(sys.platform == "win32" and sys.maxsize > 2**32 and (3, 9) <= sys.version_info[:2] < (3, 13),
            "MSI checks require Windows x64 CPython 3.9 through 3.12 with msilib")
    sys.path.insert(0, str(ROOT / "packaging/windows"))
    from database import inspect_payload
    from installer import product_version

    expected = {
        "version": version, "msi_product_version": product_version(version),
        "architecture": "x64", "signing": "unsigned", "runtime": "static MSVC",
        "window_runtime": "Microsoft Edge WebView2 Evergreen (external)",
        "installer": msi, "portable_cli": archive,
        "sha256": {name: digest(data) for name, data in artifacts.items()},
    }
    require(info == expected, "Windows version, signing or manifest mismatch")
    desktop = inspect_payload(artifacts[msi], version, require)
    check_windows_payload(desktop, portable, version)
    return artifacts, {"architecture": "x64", "signing": "unsigned",
                       "ntfs_helper": "maior-ntfs.exe" in desktop}


def check_windows_payload(desktop, portable, version):
    common = {"maior.exe", "Readme.txt", "licenses/LICENSE",
              "licenses/cpp-httplib.txt", "licenses/tomlplusplus.txt"}
    if "maior-ntfs.exe" in desktop:
        require("maior-ntfs.exe" in portable, "ZIP lacks required NTFS helper")
        common.add("maior-ntfs.exe")
    require(set(portable) == common and set(desktop) == common | set(WEBVIEW_NOTICES) | {"AtlasMaior.exe"},
            "unexpected Windows inventory")
    require(all(portable[name] == desktop[name] for name in common), "MSI and ZIP differ")
    for data in desktop.values():
        clean(data)
    for name, sha in WEBVIEW_NOTICES.items():
        require(digest(desktop[name].replace(b"\r\n", b"\n")) == sha, "WebView2 notice mismatch")
    same_text(desktop["licenses/LICENSE"], "LICENSE")
    for lib in LIBS:
        same_text(desktop[f"licenses/{lib}.txt"], f"third_party/{lib}/LICENSE")
    same_text(desktop["Readme.txt"], "packaging/windows/Readme.txt")
    cli(desktop["maior.exe"], version)
    if "maior-ntfs.exe" in desktop:
        require(digest(desktop["maior-ntfs.exe"]).encode() in desktop["maior.exe"],
                "CLI expects another NTFS helper")
    require((version + "\0").encode("utf-16le") in desktop["AtlasMaior.exe"],
            "window version mismatch")


def tar_files(data, compression):
    if compression == "xz":
        reader = lzma.LZMADecompressor(format=lzma.FORMAT_XZ, memlimit=LIMIT)
        raw = reader.decompress(data, max_length=LIMIT + 1)
        require(reader.eof and not reader.unused_data, "invalid or oversized DEB payload")
    else:
        with gzip.GzipFile(fileobj=io.BytesIO(data)) as source:
            raw = source.read(LIMIT + 1)
    require(len(raw) <= LIMIT, "oversized tar payload")
    files = {}
    seen = set()
    with tarfile.open(fileobj=io.BytesIO(raw), mode="r:") as archive:
        for member in archive:
            name = member.name.removeprefix("./")
            require(name not in seen and len(seen) < 128 and
                    not name.startswith("/") and "\\" not in name and ".." not in name.split("/") and
                    not member.mode & 0o7000 and not member.uid and not member.gid and
                    member.uname in ("", "root") and member.gname in ("", "root") and
                    not member.pax_headers,
                    "invalid tar member")
            seen.add(name)
            if member.isdir():
                continue
            require(member.isfile() and not member.issparse() and 0 < member.size <= LIMIT,
                    "unsafe or empty tar member")
            files[name] = archive.extractfile(member).read()
            clean(files[name])
            if name.endswith("/maior") or name == "usr/bin/atlas-maior":
                require(member.mode & 0o111, "missing executable permission")
    parents = {parent.as_posix() for name in files for parent in Path(name).parents}
    require(seen - files.keys() <= parents, "unexpected tar directory")
    return files


def deb_members(data):
    # The Ubuntu packager deliberately writes only these three ar members.
    require(data.startswith(b"!<arch>\n"), "invalid Debian package")
    offset = 8
    parts = []
    for name in (b"debian-binary", b"control.tar.xz", b"data.tar.xz"):
        header = data[offset:offset+60]
        require(header[:16].rstrip() == name and header[58:60] == b"`\n",
                "unexpected DEB member")
        size = int(header[48:58])
        offset += 60
        require(0 < size <= len(data) - offset, "bad DEB length")
        parts.append(data[offset:offset+size])
        offset += size + size % 2
    require(parts[0] == b"2.0\n" and offset == len(data), "invalid DEB layout")
    return tar_files(parts[1], "xz"), tar_files(parts[2], "xz")


def linux(directory, version):
    package_version = version.replace("-", "~")
    name = f"atlas-maior_{package_version}_amd64.deb"
    top = f"maior-{version}-ubuntu26.04-amd64"
    archive = top + ".tar.gz"
    artifacts = verified(directory, (name, archive))
    control, desktop = deb_members(artifacts[name])
    require(set(control) == {"control"}, "unexpected Debian maintainer scripts")
    lines = control["control"].decode("utf-8").splitlines()
    fields = [line.split(": ", 1) for line in lines if not line.startswith(" ")]
    meta = dict(fields)
    require(set(meta) == {"Package", "Architecture", "Version", "Maintainer", "Section", "Priority",
                          "Installed-Size", "Depends", "Recommends", "Description"} and
            len(meta) == len(fields) and meta["Architecture"] == "amd64" and
            meta["Package"] == "atlas-maior" and meta["Version"] == package_version and
            meta["Maintainer"] == "Atlas Maior contributors <6112930+fastasturtle@users.noreply.github.com>",
            "wrong Debian identity or architecture")
    require({v.strip().split()[0] for v in meta["Depends"].split(",")} ==
            {"libc6", "libstdc++6", "libgcc-s1", "python3", "python3-gi", "gir1.2-gtk-3.0",
             "gir1.2-webkit2-4.1", "xdg-utils"}, "unexpected Debian dependencies")
    doc = "usr/share/doc/atlas-maior/"
    entry = "usr/share/applications/atlas-maior.desktop"
    icons = {f"usr/share/icons/hicolor/{size}x{size}/apps/atlas-maior.png": size
             for size in (16, 24, 32, 48, 64, 96, 128, 256, 512)}
    require(set(desktop) == {"usr/bin/maior", "usr/bin/atlas-maior", entry,
                            doc + "README.md", doc + "copyright"} | set(icons),
            "unexpected Ubuntu desktop inventory")
    for path, size in icons.items():
        require(desktop[path] == load(ROOT, f"docs/brand/icon/light/atlas-light-{size}.png"),
                "Ubuntu icon differs from this checkout")
    same_text(desktop["usr/bin/atlas-maior"], "desktop/linux/atlas-maior")
    same_text(desktop[entry], "desktop/linux/atlas-maior.desktop")
    same_text(desktop[doc + "README.md"], "docs/linux-install.md")
    binary = desktop["usr/bin/maior"]
    require(len(binary) >= 64 and binary.startswith(b"\x7fELF\x02\x01\x01") and
            struct.unpack_from("<HHI", binary, 16) in ((2, 62, 1), (3, 62, 1)),
            "expected x86-64 ELF")
    cli(binary, version)
    files = tar_files(artifacts[archive], "gzip")
    notices = {"LICENSE": "LICENSE"} | {f"licenses/{lib}.txt": f"third_party/{lib}/LICENSE" for lib in LIBS}
    require(set(files) == {f"{top}/{n}" for n in ("maior", "README.md", *notices)} and
            files[top + "/maior"] == binary and files[top + "/README.md"] == desktop[doc + "README.md"],
            "Ubuntu CLI and DEB payloads differ")
    for path, source in notices.items():
        same_text(files[f"{top}/{path}"], source)
    copyright_text = b"\n".join(path.encode() + b"\n\n" + files[f"{top}/{path}"] for path in notices)
    require(desktop[doc + "copyright"] == copyright_text, "Debian notice mismatch")
    return artifacts, {"architecture": "amd64", "target": "Ubuntu 26.04", "signing": "unsigned"}


def macos(directory, version):
    stem = f"AtlasMaior-{version}-macos-arm64"
    image = stem + ".dmg"
    artifacts = verified(directory, (image,), image + ".sha256")
    status = metadata(directory, stem + ".json")
    require(set(status) == {"version", "build", "arch", "minimum_macos", "bundle_id", "image",
                           "sha256", "app_signing", "image_signed", "notarized_and_stapled",
                           "gatekeeper_on_build_host", "window_fixture"},
            "unexpected Mac manifest")
    require(status["window_fixture"] == "passed", "Mac native window check has not passed")
    require(status["version"] == version and status["arch"] == "arm64" and
            status["minimum_macos"] == "15.0" and type(status["build"]) is int and
            1 <= status["build"] <= 9999 and status["image"] == image and
            status["sha256"] == digest(artifacts[image]) and artifacts[image][-512:-508] == b"koly",
            "Mac version, architecture or disk image mismatch")

    # The Mac build's --check mounts this exact image and verifies signing there.
    # Record that native evidence without claiming local Gatekeeper verification.
    signing = status["app_signing"]
    signed = status["image_signed"]
    notarized = status["notarized_and_stapled"]
    assessment = status["gatekeeper_on_build_host"]
    require(signing in ("Developer ID Application", "ad hoc") and
            signed is (signing == "Developer ID Application") and type(notarized) is bool and
            assessment in ("accepted", "not accepted") and
            (not notarized or (signed and assessment == "accepted")),
            "inconsistent Mac signing evidence")

    app = "Atlas Maior.app/Contents/"
    marks = ("atlas-maior-mark.svg", "atlas-maior-mark-night.svg")
    description = load(directory, app + "Info.plist", TEXT)
    clean(description)
    for folder, members in (
        ("Atlas Maior.app", {"Contents"}),
        (app, {"MacOS", "Resources", "Info.plist", "_CodeSignature"}),
        (app + "MacOS", {"AtlasMaior", "maior"}),
        (app + "Resources", {"AtlasMaior.icns", "LICENSE", "licenses", *marks}),
        (app + "Resources/licenses", {lib + ".txt" for lib in LIBS}),
        (app + "_CodeSignature", {"CodeResources"}),
    ):
        location = directory / folder
        info = location.lstat()
        require(stat.S_ISDIR(info.st_mode) and not getattr(info, "st_reparse_tag", 0) and
                {item.name for item in location.iterdir()} == members, "unexpected Mac app inventory")
    clean(load(directory, app + "_CodeSignature/CodeResources", TEXT))
    bundle = plistlib.loads(description)
    require(bundle["CFBundleExecutable"] == "AtlasMaior" and
            bundle["CFBundleIdentifier"] == status["bundle_id"] == "io.github.fastasturtle.atlasmaior" and
            bundle["AtlasMaiorVersion"] == version and bundle["CFBundleVersion"] == str(status["build"]) and
            bundle["CFBundleShortVersionString"] == version.partition("-")[0] and
            bundle["LSMinimumSystemVersion"] == status["minimum_macos"], "Mac bundle mismatch")
    for name in ("maior", "AtlasMaior"):
        binary = load(directory, app + "MacOS/" + name)
        clean(binary)
        require(len(binary) >= 32 and binary.startswith(b"\xcf\xfa\xed\xfe\x0c\0\0\x01") and
                struct.unpack_from("<I", binary, 12)[0] == 2, "expected arm64 Mach-O executable")
        if name == "maior":
            cli(binary, version)
    require(load(directory, app + "Resources/AtlasMaior.icns").startswith(b"icns"), "Mac icon missing")
    for mark in marks:
        same_text(load(directory, app + "Resources/" + mark, TEXT), "docs/brand/mark/" + mark)
    same_text(load(directory, app + "Resources/LICENSE", TEXT), "LICENSE")
    for lib in LIBS:
        same_text(load(directory, f"{app}Resources/licenses/{lib}.txt", TEXT),
                  f"third_party/{lib}/LICENSE")
    return artifacts, {"architecture": "arm64", "minimum_macos": "15.0", "build": status["build"],
                       "app_signing": signing, "image_signed": signed, "notarized": notarized,
                       "reported_gatekeeper": assessment, "reported_window_check": "passed"}


def inventory(version, platforms):
    require(re.fullmatch(r"(?:0|[1-9][0-9]{0,2})(?:\.(?:0|[1-9][0-9]{0,2})){2}"
                         r"(?:-(?:alpha|beta|rc)\.[1-9][0-9]?)?", version), "invalid version")
    require((len(platforms) == 1 and set(platforms).issubset(PLATFORMS)) or set(platforms) == set(PLATFORMS),
            "supply one target for a check or all three targets for assembly")
    files, reports = {}, {}
    for platform, function in (("windows", windows), ("linux", linux), ("macos", macos)):
        if platform not in platforms:
            continue
        try:
            packages, report = function(platforms[platform], version)
        except Invalid as error:
            raise Invalid(f"{platform}: {error}") from None
        except Exception:
            raise Invalid(f"{platform}: missing, unreadable or malformed package input") from None
        files.update(packages)
        reports[platform] = report
    return files, reports


def checksums(files):
    return "".join(f"{digest(data)}  {name}\n" for name, data in sorted(files.items())).encode("ascii")


def collect(version, platforms, out):
    if out is not None:
        require(set(platforms) == set(PLATFORMS), "assembly needs all three platforms")
        require(not out.exists() and not out.is_symlink() and out.parent.is_dir(),
                "choose a new output directory under an existing folder")
    else:
        require(len(platforms) == 1, "check one platform at a time")
    files, reports = inventory(version, platforms)
    report = {
        "kind": "platform-check" if out is None else "private-candidate",
        "version": version,
        "platforms": reports,
        "sha256": {name: digest(data) for name, data in files.items()},
        "clean_system_acceptance": "pending",
    }
    if out is not None:
        # Never copy a directory, a sidecar with arbitrary fields, or an input read a second time.
        dmg = f"AtlasMaior-{version}-macos-arm64.dmg"
        files[dmg + ".sha256"] = checksums({dmg: files[dmg]})
        files["candidate.json"] = (json.dumps(report, indent=2, sort_keys=True) + "\n").encode()
        files["SHA256SUMS"] = checksums(files)
        with tempfile.TemporaryDirectory(dir=out.parent, prefix=".maior-private-") as work:
            for name, data in files.items():
                target = Path(work) / name
                target.write_bytes(data)
                target.chmod(0o600)
            Path(work).rename(out)
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    modes = parser.add_subparsers(dest="action", required=True)
    for mode in ("check", "assemble"):
        command = modes.add_parser(mode)
        command.add_argument("--version", required=True)
        for platform in PLATFORMS:
            command.add_argument("--" + platform, type=Path, required=mode == "assemble")
        if mode == "assemble":
            command.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    targets = {key: getattr(args, key) for key in PLATFORMS if getattr(args, key)}
    try:
        report = collect(args.version, targets, getattr(args, "out", None))
    except Invalid as error:
        print(f"Package check failed: {error}", file=sys.stderr)
        return 1
    except OSError:
        print("Could not write a new private candidate.", file=sys.stderr)
        return 1
    print(json.dumps(report, indent=2, sort_keys=True))
    return 0


if __name__ == "__main__":
    sys.exit(main())
