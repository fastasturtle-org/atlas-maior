#!/usr/bin/python3 -I
"""Create private Atlas Maior desktop and CLI artifacts on Ubuntu 26.04 amd64."""

import argparse
import gzip
import hashlib
import io
import os
from pathlib import Path
import platform
import re
import subprocess
import tarfile
import tempfile


ROOT = Path(__file__).resolve().parents[1]
MAINTAINER = "Atlas Maior contributors <6112930+fastasturtle@users.noreply.github.com>"
LIBRARIES = {"libc.so.6", "libm.so.6", "libstdc++.so.6", "libgcc_s.so.1"}
ICONS = (16, 24, 32, 48, 64, 96, 128, 256, 512)
GUIDE = ROOT / "docs/linux-install.md"


def require(ok, text):
    if not ok:
        raise SystemExit(text)


def run(*args, cwd=None):
    return subprocess.check_output(args, cwd=cwd, text=True, timeout=60).strip()


def version_of(cli, launcher):
    system = platform.freedesktop_os_release()
    require(system.get("ID") == "ubuntu" and system.get("VERSION_ID") == "26.04"
            and run("dpkg", "--print-architecture") == "amd64", "Build on Ubuntu 26.04 amd64.")
    for path in (cli, launcher):
        require(path.is_file() and not path.is_symlink() and os.access(path, os.X_OK),
                f"Expected an executable regular file at {path}.")
    require(launcher.read_bytes() == (ROOT / "desktop/linux/atlas-maior").read_bytes(),
            "Use the Linux launcher from this source tree.")
    data = cli.read_bytes()
    require(data[:6] == b"\x7fELF\x02\x01" and data[18:20] == b"\x3e\x00", "Expected an amd64 ELF.")
    require(b"<title>Atlas Maior</title>" in data and b"/app.js" in data and b"/app.css" in data,
            "The embedded map is missing.")
    dynamic = run("readelf", "--dynamic", "--wide", cli)
    needed = set(re.findall(r"\(NEEDED\).*?\[(.*?)\]", dynamic))
    require(needed == LIBRARIES and "(RPATH)" not in dynamic and "(RUNPATH)" not in dynamic,
            "Expected the standard dynamically linked Ubuntu build.")
    version = re.fullmatch(r"maior ([0-9]+\.[0-9]+\.[0-9]+(?:-(?:alpha|beta|rc)\.[0-9]+)?)",
                           run(cli, "--version"))
    require(version, "Set MAIOR_VERSION to a release version such as 0.1.0-alpha.1.")
    return version[1]


def put(path, data, mode=0o644):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)
    path.chmod(mode)


def notices():
    result = {"LICENSE": (ROOT / "LICENSE").read_bytes()}
    for name in ("cpp-httplib", "tomlplusplus"):
        result[f"licenses/{name}.txt"] = (ROOT / "third_party" / name / "LICENSE").read_bytes()
    return result


def desktop(work, cli, launcher, version, maintainer, epoch):
    package = work / "debian/atlas-maior"
    binary = package / "usr/bin/maior"
    put(binary, cli.read_bytes(), 0o755)
    put(binary.with_name("atlas-maior"), launcher.read_bytes(), 0o755)
    share = package / "usr/share"
    entry = share / "applications/atlas-maior.desktop"
    put(entry, (ROOT / "desktop/linux/atlas-maior.desktop").read_bytes())
    run("desktop-file-validate", entry)
    for size in ICONS:
        icon = ROOT / f"docs/brand/icon/light/atlas-light-{size}.png"
        put(share / f"icons/hicolor/{size}x{size}/apps/atlas-maior.png", icon.read_bytes())
    doc = share / "doc/atlas-maior"
    put(doc / "README.md", GUIDE.read_bytes())
    copyright_text = b"\n".join(name.encode() + b"\n\n" + data for name, data in notices().items())
    put(doc / "copyright", copyright_text)
    deb_version = version.replace("-", "~")
    description = "Description: Atlas Maior disk usage map\n Explore local disk usage in a dedicated window or use the maior command.\n"
    installed = sum((p.stat().st_size + 1023) // 1024 if p.is_file() else 1 for p in package.rglob("*"))
    # dpkg-shlibdeps locates the staged binary's package by its DEBIAN directory.
    (package / "DEBIAN").mkdir()
    put(work / "debian/control", (
        f"Source: atlas-maior\nMaintainer: {maintainer}\n\nPackage: atlas-maior\n"
        f"Architecture: amd64\n{description}").encode())
    libs = run("dpkg-shlibdeps", "-O", "-e" + str(binary.relative_to(work)), cwd=work)
    require(libs.startswith("shlibs:Depends=") and "\n" not in libs, "Cannot identify library dependencies.")
    deps = libs.removeprefix("shlibs:Depends=")
    require({item.strip().split()[0] for item in deps.split(",")} == {"libc6", "libstdc++6", "libgcc-s1"},
            "Unexpected native runtime dependencies.")
    put(package / "DEBIAN/control", (
        f"Package: atlas-maior\nVersion: {deb_version}\nArchitecture: amd64\nMaintainer: {maintainer}\n"
        "Section: utils\nPriority: optional\n"
        f"Installed-Size: {installed}\n"
        f"Depends: {deps}, python3, python3-gi, gir1.2-gtk-3.0, gir1.2-webkit2-4.1, xdg-utils\n"
        "Recommends: openssh-client\n"
        f"{description}").encode())
    for path in [package, *package.rglob("*")]:
        if path.is_dir():
            path.chmod(0o755)
        os.utime(path, (epoch, epoch))
    result = work / f"atlas-maior_{deb_version}_amd64.deb"
    run("dpkg-deb", "--build", "--root-owner-group", "--threads-max=1", "-Zxz", "-z6", package, result)
    return result


def archive(work, cli, version, epoch):
    top = f"maior-{version}-ubuntu26.04-amd64"
    result = work / f"{top}.tar.gz"
    files = notices() | {"maior": cli.read_bytes(), "README.md": GUIDE.read_bytes()}
    with result.open("xb") as raw, gzip.GzipFile(filename="", fileobj=raw, mode="wb", mtime=epoch) as gz:
        with tarfile.open(fileobj=gz, mode="w", format=tarfile.USTAR_FORMAT) as tar:
            for name, data in sorted(files.items()):
                entry = tarfile.TarInfo(f"{top}/{name}")
                entry.mode = 0o755 if name == "maior" else 0o644
                entry.size = len(data)
                entry.mtime = epoch
                tar.addfile(entry, io.BytesIO(data))
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bin", type=Path, required=True, help="directory with the matching Linux executables")
    parser.add_argument("--out", type=Path, required=True, help="a new private output directory")
    parser.add_argument("--maintainer", default=MAINTAINER, help="Debian contact in Name <address> form")
    args = parser.parse_args()
    require(os.geteuid() != 0, "Package as a regular user.")
    require(re.fullmatch(r"[\w .'-]+ <[\w.+%-]+@[\w.-]+>", args.maintainer), "Invalid maintainer.")
    require(not args.out.exists(), "Use a fresh output directory.")
    os.umask(0o077)
    os.environ["LC_ALL"] = "C"
    stamp = os.environ.setdefault("SOURCE_DATE_EPOCH", "1704067200")
    require(re.fullmatch("[0-9]{1,10}", stamp) and int(stamp) < 2**32, "Invalid SOURCE_DATE_EPOCH.")
    cli, launcher = (args.bin.resolve() / name for name in ("maior", "atlas-maior"))
    version = version_of(cli, launcher)
    with tempfile.TemporaryDirectory(prefix="maior-package-") as tmp:
        work = Path(tmp).resolve()
        deb = desktop(work, cli, launcher, version, args.maintainer, int(stamp))
        tar = archive(work, cli, version, int(stamp))
        args.out.mkdir(mode=0o700, parents=True)
        checksums = []
        for source in (deb, tar):
            data = source.read_bytes()
            put(args.out / source.name, data, 0o600)
            checksums.append(f"{hashlib.sha256(data).hexdigest()}  {source.name}\n")
        put(args.out / "SHA256SUMS", "".join(checksums).encode(), 0o600)
        print(f"Built private Linux artifacts for {version} in {args.out}")


if __name__ == "__main__":
    main()
