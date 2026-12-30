"""Package a Windows desktop build without installing, registering or signing it."""

import argparse
import ctypes
import hashlib
import json
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile
import zipfile

sys.dont_write_bytecode = True
from installer import author, product_version


ROOT = Path(__file__).resolve().parents[2]
BUILD = ROOT / "build/win-desktop"
ICON = ROOT / "assets/icon/AtlasMaior.ico"


def require(ok, message):
    if not ok:
        raise ValueError(message)


def check_pe(binary, gui):
    image = binary.read_bytes()
    pe, = struct.unpack_from("<I", image, 0x3C)
    require(image[:2] == b"MZ" and image[pe:pe + 4] == b"PE\0\0", "Expected a Windows executable")
    machine, = struct.unpack_from("<H", image, pe + 4)
    optional = pe + 24
    require(machine == 0x8664 and image[optional:optional + 2] == b"\x0b\x02", f"{binary.name} must be x64")
    subsystem, = struct.unpack_from("<H", image, optional + 68)
    require(subsystem == (2 if gui else 3), f"Wrong subsystem for {binary.name}")
    cert_offset, cert_size = struct.unpack_from("<II", image, optional + 112 + 8 * 4)
    require(not cert_offset and not cert_size, "Expected unsigned input for the unsigned package")
    imported = re.search(rb"(vcruntime\d\w*|msvcp\d\w*|webview2loader|ucrtbased?)\.dll", image, re.I)
    require(imported is None, f"{binary.name} must use the static runtime and WebView2 loader")
    require(b'Microsoft.Windows.Common-Controls" version="6.0.0.0"' in image and
            b"activeCodePage" in image and b"longPathAware" in image, f"Missing manifest in {binary.name}")
    if not gui:
        require(all(marker in image for marker in (b"<title>Atlas Maior", b"/app.js", b"/app.css")),
                "The CLI must contain the production web UI")
    return image


def check_icon(binary):
    # Read the linked window icon as a resource, never as executable code.
    kernel = ctypes.WinDLL("kernel32")
    kernel.LoadLibraryExW.restype = ctypes.c_void_p
    module = ctypes.c_void_p(kernel.LoadLibraryExW(str(binary), None, 0x22))
    require(module.value, "Cannot read the window resources")
    try:
        kernel.FindResourceW.restype = ctypes.c_void_p
        require(kernel.FindResourceW(module, 101, 14), "Missing icon group 101")
    finally:
        kernel.FreeLibrary(module)


def payload(build):
    return [
        ("Window", "AtlasFolder", "ATLASM~1.EXE|AtlasMaior.exe", build / "src/AtlasMaior.exe"),
        ("Command", "AtlasFolder", "maior.exe", build / "src/maior.exe"),
        ("Ntfs", "AtlasFolder", "MAIORN~1.EXE|maior-ntfs.exe", build / "src/maior-ntfs.exe"),
        ("Readme", "AtlasFolder", "Readme.txt", ROOT / "packaging/windows/Readme.txt"),
        ("ProjectLicense", "Licenses", "LICENSE", ROOT / "LICENSE"),
        ("HttpLicense", "Licenses", "HTTP.TXT|cpp-httplib.txt", ROOT / "third_party/cpp-httplib/LICENSE"),
        ("TomlLicense", "Licenses", "TOML.TXT|tomlplusplus.txt", ROOT / "third_party/tomlplusplus/LICENSE"),
        ("WebLicense", "Licenses", "WV2LIC.TXT|WebView2-LICENSE.txt", build / "licenses/WebView2-LICENSE.txt"),
        ("WebNotice", "Licenses", "WV2NOTE.TXT|WebView2-NOTICE.txt", build / "licenses/WebView2-NOTICE.txt"),
    ]


def validate_inputs(build, version):
    window, cli = build / "src/AtlasMaior.exe", build / "src/maior.exe"
    product_version(version)
    command = check_pe(cli, False)
    reader = check_pe(build / "src/maior-ntfs.exe", True)
    require(hashlib.sha256(reader).hexdigest().encode("ascii") in command,
            "The CLI and NTFS reader must come from the same build")
    image = check_pe(window, True)
    check_icon(window)
    actual = subprocess.check_output([cli, "--version"], text=True, creationflags=subprocess.CREATE_NO_WINDOW)
    require(actual.strip() == "maior " + version, "CLI version differs from the requested package version")
    require((version + "\0").encode("utf-16le") in image, "Window version differs from the CLI")
    for _, _, _, source in payload(build):
        require(source.is_file() and source.stat().st_size, f"Missing input: {source.name}")


def portable(path, files):
    with zipfile.ZipFile(path, "x", compression=zipfile.ZIP_DEFLATED) as archive:
        for key, folder, name, source in files:
            if key in {"Window", "WebLicense", "WebNotice"}:
                continue
            name = name.split("|")[-1]
            archive.write(source, "licenses/" + name if folder == "Licenses" else name)


def produce(build, out, version):
    validate_inputs(build, version)
    files = payload(build)
    out.mkdir(parents=True, exist_ok=True)
    target = out / f"windows-x64-{version}"
    if target.exists():
        raise FileExistsError("Use a new version or a fresh --out directory")
    with tempfile.TemporaryDirectory(dir=out, prefix="maior-stage-") as temp:
        stage = Path(temp)
        msi = stage / f"AtlasMaior-{version}-windows-x64.msi"
        cli = stage / f"maior-{version}-windows-x64.zip"
        author(msi, version, files, ICON)
        portable(cli, files)
        result = stage / "output"
        result.mkdir()
        checksums = {}
        for package in (msi, cli):
            checksums[package.name] = hashlib.sha256(package.read_bytes()).hexdigest()
            package.rename(result / package.name)
        info = {
            "version": version, "msi_product_version": product_version(version),
            "architecture": "x64", "signing": "unsigned", "runtime": "static MSVC",
            "window_runtime": "Microsoft Edge WebView2 Evergreen (external)",
            "installer": msi.name, "portable_cli": cli.name, "sha256": checksums,
        }
        (result / "SHA256SUMS").write_bytes("".join(
            f"{digest}  {name}\n" for name, digest in checksums.items()).encode("ascii"))
        (result / "windows-x64.json").write_text(json.dumps(info, indent=2) + "\n", encoding="utf-8")
        result.rename(target)
    return target


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--version", required=True, help="The MAIOR_VERSION of both executables")
    parser.add_argument("--build", type=Path, default=BUILD)
    parser.add_argument("--out", type=Path, default=ROOT / "build/packages")
    args = parser.parse_args()
    location = produce(args.build.resolve(), args.out.resolve(), args.version)
    print(location)
    print((location / "SHA256SUMS").read_text(encoding="ascii"), end="")
