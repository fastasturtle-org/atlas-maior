"""Offline candidate tests. All package payloads are disposable, inert fixtures."""

import io
import json
import plistlib
from pathlib import Path
import runpy
import struct
import sys
import tarfile
import tempfile
import unittest
from unittest.mock import patch
import zipfile


ROOT = Path(__file__).resolve().parents[2]
CHECK = runpy.run_path(str(ROOT / "scripts/private-candidate.py"))
LINUX = runpy.run_path(str(ROOT / "scripts/package-linux.py"))
VERSION = "0.1.0-alpha.3"
HAS_MSI = sys.platform == "win32" and (3, 9) <= sys.version_info[:2] < (3, 13)
UI = b"<title>Atlas Maior</title> /app.js /app.css maior " + VERSION.encode() + b"\n"
Invalid = CHECK["Invalid"]
collect = CHECK["collect"]
digest = CHECK["digest"]


def put(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)


def windows_files(folder):
    # The headers are sufficient for inspection. No program is linked or run.
    def pe(gui):
        data = bytearray(512)
        data[:2] = b"MZ"
        data[60:64] = struct.pack("<I", 128)
        data[128:134] = b"PE\0\0\x64\x86"
        data[152:154] = b"\x0b\x02"
        data[220] = 2 if gui else 3
        return bytes(data) + b'Microsoft.Windows.Common-Controls" version="6.0.0.0" activeCodePage longPathAware'

    sys.path.insert(0, str(ROOT / "packaging/windows"))
    from installer import author, product_version
    from build import payload, portable

    work = folder / "test-input"
    helper = pe(True)
    put(work / "maior-ntfs.exe", helper)
    put(work / "maior.exe", pe(False) + UI + digest(helper).encode())
    put(work / "AtlasMaior.exe", pe(True) + (VERSION + "\0").encode("utf-16le"))
    files = [
        ("Window", "AtlasFolder", "ATLASM~1.EXE|AtlasMaior.exe", work / "AtlasMaior.exe"),
        ("Command", "AtlasFolder", "maior.exe", work / "maior.exe"),
        ("Ntfs", "AtlasFolder", "MAIORN~1.EXE|maior-ntfs.exe", work / "maior-ntfs.exe"),
        ("Readme", "AtlasFolder", "Readme.txt", ROOT / "packaging/windows/Readme.txt"),
        ("ProjectLicense", "Licenses", "LICENSE", ROOT / "LICENSE"),
        ("HttpLicense", "Licenses", "HTTP.TXT|cpp-httplib.txt", ROOT / "third_party/cpp-httplib/LICENSE"),
        ("TomlLicense", "Licenses", "TOML.TXT|tomlplusplus.txt", ROOT / "third_party/tomlplusplus/LICENSE"),
    ]
    if not any(key == "Ntfs" for key, *_ in payload(work)):
        files = [row for row in files if row[0] != "Ntfs"]
    notices = {}
    for key, name in (("WebNotice", "WebView2-NOTICE.txt"), ("WebLicense", "WebView2-LICENSE.txt")):
        data = b"synthetic " + key.encode()
        notices["licenses/" + name] = digest(data)
        put(work / name, data)
        files.append((key, "Licenses", key.upper()[:8] + ".TXT|" + name, work / name))
    msi = folder / f"AtlasMaior-{VERSION}-windows-x64.msi"
    archive = folder / f"maior-{VERSION}-windows-x64.zip"
    author(msi, VERSION, files, ROOT / "assets/icon/AtlasMaior.ico")
    portable(archive, files)
    data = {p.name: p.read_bytes() for p in (msi, archive)}
    put(folder / "SHA256SUMS", CHECK["checksums"](data))
    status = {
        "version": VERSION, "msi_product_version": product_version(VERSION),
        "architecture": "x64", "signing": "unsigned", "runtime": "static MSVC",
        "window_runtime": "Microsoft Edge WebView2 Evergreen (external)",
        "installer": msi.name, "portable_cli": archive.name,
        "sha256": {name: digest(content) for name, content in data.items()},
    }
    put(folder / "windows-x64.json", json.dumps(status).encode())
    return notices


def xz_tar(files):
    destination = io.BytesIO()
    with tarfile.open(fileobj=destination, mode="w:xz") as tar:
        for name, data in files.items():
            entry = tarfile.TarInfo("./" + name)
            entry.size = len(data)
            entry.mode = 0o755 if name.startswith("usr/bin/") else 0o644
            tar.addfile(entry, io.BytesIO(data))
    return destination.getvalue()


def linux_files(folder, private=False, machine=62, embedded=UI):
    sample = folder / "test-input"
    header = b"\x7fELF\x02\x01\x01" + bytes(9) + struct.pack("<HHI", 3, machine, 1) + bytes(40)
    put(sample, header + embedded)
    cli = LINUX["archive"](folder, sample, VERSION, 1704067200)
    version = VERSION.replace("-", "~")
    control = (
        f"Package: atlas-maior\nVersion: {version}\nArchitecture: amd64\n"
        f"Maintainer: {LINUX['MAINTAINER']}\n"
        "Section: utils\nPriority: optional\nInstalled-Size: 1\nRecommends: openssh-client\n"
        "Description: Synthetic desktop fixture\n"
        "Depends: libc6, libstdc++6, libgcc-s1, python3, python3-gi, gir1.2-gtk-3.0, "
        "gir1.2-webkit2-4.1, xdg-utils\n"
    ).encode()
    if private:
        control += b"Homepage: https://github.com/example/dirtree\n"
    contents = {
        "usr/bin/atlas-maior": (ROOT / "desktop/linux/atlas-maior").read_bytes(),
        "usr/bin/maior": sample.read_bytes(),
        "usr/share/applications/atlas-maior.desktop": (ROOT / "desktop/linux/atlas-maior.desktop").read_bytes(),
        "usr/share/doc/atlas-maior/README.md": (ROOT / "docs/linux-install.md").read_bytes(),
        "usr/share/doc/atlas-maior/copyright": b"\n".join(
            name.encode() + b"\n\n" + data for name, data in LINUX["notices"]().items()),
    }
    for size in LINUX["ICONS"]:
        contents[f"usr/share/icons/hicolor/{size}x{size}/apps/atlas-maior.png"] = (
            ROOT / f"docs/brand/icon/light/atlas-light-{size}.png").read_bytes()
    deb = b"!<arch>\n"
    for name, data in (("debian-binary", b"2.0\n"), ("control.tar.xz", xz_tar({"control": control})),
                       ("data.tar.xz", xz_tar(contents))):
        deb += f"{name:<16}{0:<12}{0:<6}{0:<6}{100644:<8}{len(data):<10}`\n".encode() + data
        if len(data) % 2:
            deb += b"\n"
    filename = f"atlas-maior_{version}_amd64.deb"
    put(folder / filename, deb)
    put(folder / "SHA256SUMS", CHECK["checksums"]({filename: deb, cli.name: cli.read_bytes()}))


def mac_files(folder, **updates):
    name = f"AtlasMaior-{VERSION}-macos-arm64.dmg"
    image = b"synthetic image" + b"koly" + bytes(508)
    put(folder / name, image)
    put(folder / (name + ".sha256"), CHECK["checksums"]({name: image}))
    status = {
        "version": VERSION, "build": 1, "arch": "arm64", "minimum_macos": "15.0",
        "bundle_id": "io.github.fastasturtle.atlasmaior", "image": name, "sha256": digest(image),
        "app_signing": "ad hoc", "image_signed": False, "notarized_and_stapled": False,
        "gatekeeper_on_build_host": "not accepted", "window_fixture": "passed",
    }
    put((folder / name).with_suffix(".json"), json.dumps(status | updates).encode())
    app = folder / "Atlas Maior.app/Contents"
    put(app / "Info.plist", plistlib.dumps({
        "CFBundleIdentifier": status["bundle_id"], "CFBundleExecutable": "AtlasMaior",
        "CFBundleShortVersionString": VERSION.partition("-")[0], "CFBundleVersion": "1",
        "AtlasMaiorVersion": VERSION, "LSMinimumSystemVersion": "15.0",
    }))
    for executable in ("AtlasMaior", "maior"):
        put(app / "MacOS" / executable, struct.pack("<8I", 0xfeedfacf, 0x0100000c, 0, 2, 0, 0, 0, 0) + UI)
    put(app / "_CodeSignature/CodeResources", b"synthetic resource list")
    put(app / "Resources/AtlasMaior.icns", b"icns")
    for mark in ("atlas-maior-mark.svg", "atlas-maior-mark-night.svg"):
        put(app / "Resources" / mark, (ROOT / "docs/brand/mark" / mark).read_bytes())
    for path, data in LINUX["notices"]().items():
        put(app / "Resources" / path, data)


class CheckPackages(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix="maior-candidate-")
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name).resolve()
        self.platforms = {name: self.root / name for name in CHECK["PLATFORMS"]}
        self.out = self.root / "output"

    def test_platform_only(self):
        folder = self.platforms["linux"]
        linux_files(folder)
        before = set(folder.iterdir())
        report = collect(VERSION, {"linux": folder}, None)
        self.assertEqual(report["kind"], "platform-check")
        self.assertEqual(report["clean_system_acceptance"], "pending")
        self.assertEqual(set(folder.iterdir()), before)
        with self.assertRaises(Invalid):
            collect(VERSION, {"linux": folder}, self.out)
        self.assertFalse(self.out.exists())

    def test_ubuntu_rejects_another_architecture_version_or_missing_ui(self):
        for options in ({"machine": 183}, {"embedded": UI.replace(VERSION.encode(), b"0.0.0")},
                        {"embedded": UI.replace(b"/app.css", b"") }):
            with self.subTest(options=options), tempfile.TemporaryDirectory(dir=self.root) as tmp:
                linux_files(Path(tmp), **options)
                with self.assertRaises(Invalid):
                    collect(VERSION, {"linux": Path(tmp)}, None)

    def test_duplicate_manifest_fields_and_tampered_image(self):
        folder = self.platforms["macos"]
        mac_files(folder)
        manifest = next(folder.glob("*.json"))
        manifest.write_text('{"image":"first","image":"second"}')
        with self.assertRaisesRegex(Invalid, "duplicate manifest"):
            collect(VERSION, {"macos": folder}, None)
        mac_files(folder)
        next(folder.glob("*.dmg")).write_bytes(b"changed")
        with self.assertRaisesRegex(Invalid, "SHA-256"):
            collect(VERSION, {"macos": folder}, None)

    def test_private_guide_or_control(self):
        folder = self.platforms["linux"]
        linux_files(folder, private=True)
        with self.assertRaisesRegex(Invalid, "private reference"):
            collect(VERSION, {"linux": folder}, None)
        for data in (b"example/#token=" + b"x" * 64, b"/home/example/pictures",
                     "C:/Users/example/Pictures".encode("utf-16le")):
            with self.assertRaisesRegex(Invalid, "private reference"):
                CHECK["clean"](data)

    def test_embedded_helper_keeps_separate_c_strings_and_detects_wide_paths(self):
        CHECK["clean"](b"/home\0/hiberfil.sys\0~/AppData/Local/Temp\0")
        for encoding in ("utf-8", "utf-16le", "utf-16be"):
            for name in ("/home/test account/files", "/Users/test/project", r"C:\Users\test\files"):
                with self.subTest(encoding=encoding, path=name):
                    with self.assertRaisesRegex(Invalid, "private reference"):
                        CHECK["clean"](b"\x07" + name.encode(encoding) + b"\0\0")

    def test_mixed_version_and_incomplete_checksums(self):
        folder = self.platforms["linux"]
        linux_files(folder)
        with self.assertRaises(Invalid):
            collect("0.1.0-alpha.4", {"linux": folder}, None)
        with (folder / "SHA256SUMS").open("ab") as out:
            out.write(b"extra\n")
        with self.assertRaisesRegex(Invalid, "SHA-256"):
            collect(VERSION, {"linux": folder}, None)

    def test_unsafe_members(self):
        data = io.BytesIO()
        with zipfile.ZipFile(data, "w") as archive:
            archive.writestr("../outside", b"no")
        with self.assertRaises(Invalid):
            CHECK["zip_files"](data.getvalue())
        data = io.BytesIO()
        with zipfile.ZipFile(data, "w") as archive:
            link = zipfile.ZipInfo("maior.exe")
            link.external_attr = 0o120777 << 16
            archive.writestr(link, b"../outside")
        with self.assertRaises(Invalid):
            CHECK["zip_files"](data.getvalue())
        with self.assertRaises(Invalid):
            CHECK["tar_files"](xz_tar({"../outside": b"no"}), "xz")
        self.assertFalse((self.root / "outside").exists())

    def test_apple_evidence(self):
        folder = self.platforms["macos"]
        for update in ({"arch": "x86_64"}, {"window_fixture": "not run"},
                       {"notarized_and_stapled": True}, {"extra": "arbitrary-field"}):
            with self.subTest(update=update):
                mac_files(folder, **update)
                with self.assertRaises(Invalid):
                    collect(VERSION, {"macos": folder}, None)
        mac_files(folder)
        report = collect(VERSION, {"macos": folder}, None)
        self.assertEqual(report["platforms"]["macos"]["app_signing"], "ad hoc")
        app = folder / "Atlas Maior.app/Contents/MacOS/maior"
        app.write_bytes(b"wrong architecture")
        with self.assertRaises(Invalid):
            collect(VERSION, {"macos": folder}, None)

    def test_unexpected_mac_resource(self):
        folder = self.platforms["macos"]
        mac_files(folder)
        put(folder / "Atlas Maior.app/Contents/Resources/unexpected.txt", b"extra")
        with self.assertRaisesRegex(Invalid, "Mac app inventory"):
            collect(VERSION, {"macos": folder}, None)

    def test_windows_helper(self):
        with self.assertRaisesRegex(Invalid, "NTFS helper"):
            CHECK["check_windows_payload"]({"maior-ntfs.exe": b"required"}, {}, VERSION)

    @unittest.skipUnless(HAS_MSI, "Windows CPython with msilib required")
    def test_windows_cli_binding(self):
        windows = self.platforms["windows"]
        notices = windows_files(windows)
        from database import inspect_payload
        desktop = inspect_payload(next(windows.glob("*.msi")).read_bytes(), VERSION, CHECK["require"])
        portable = CHECK["zip_files"](next(windows.glob("*.zip")).read_bytes())
        with patch.dict(CHECK["WEBVIEW_NOTICES"], notices):
            # Exercise the helper binding even on the pre-reader checkout.
            helper = (windows / "test-input/maior-ntfs.exe").read_bytes()
            desktop["maior-ntfs.exe"] = helper
            portable["maior-ntfs.exe"] = helper + b"changed"
            with self.assertRaisesRegex(Invalid, "MSI and ZIP differ"):
                CHECK["check_windows_payload"](desktop, portable, VERSION)
            desktop["maior-ntfs.exe"] = portable["maior-ntfs.exe"]
            with self.assertRaisesRegex(Invalid, "CLI expects another NTFS helper"):
                CHECK["check_windows_payload"](desktop, portable, VERSION)

    @unittest.skipUnless(HAS_MSI, "Windows CPython with msilib required")
    def test_windows_and_complete_candidate(self):
        windows = self.platforms["windows"]
        notices = windows_files(windows)
        linux_files(self.platforms["linux"])
        mac_files(self.platforms["macos"], window_fixture="not run")
        with patch.dict(CHECK["WEBVIEW_NOTICES"], notices):
            with self.assertRaisesRegex(Invalid, "native window"):
                collect(VERSION, self.platforms, self.out)
            self.assertFalse(self.out.exists())
            mac_files(self.platforms["macos"])
            put(windows / "unrelated.txt", b"outside the package")
            report = collect(VERSION, self.platforms, self.out)
            self.assertEqual(len(report["sha256"]), 5)
            self.assertEqual(report["kind"], "private-candidate")
            self.assertEqual(report["clean_system_acceptance"], "pending")
            again = self.root / "again"
            collect(VERSION, self.platforms, again)
            for artifact in self.out.iterdir():
                self.assertEqual(artifact.read_bytes(), (again / artifact.name).read_bytes())
            with self.assertRaises(Invalid):
                collect(VERSION, self.platforms, self.out)
        self.assertEqual(len(list(self.out.iterdir())), 8)
        self.assertFalse((self.out / "unrelated.txt").exists())
        self.assertNotIn(str(self.root), (self.out / "candidate.json").read_text())
        for line in (self.out / "SHA256SUMS").read_text().splitlines():
            sha, name = line.split("  ")
            self.assertEqual(digest((self.out / name).read_bytes()), sha)

    def test_workflow_does_not_publish(self):
        workflow = (ROOT / ".github/workflows/release.yml").read_text(encoding="utf-8")
        self.assertIn("workflow_dispatch:", workflow)
        self.assertIn("contents: read", workflow)
        for item in ("push:", "contents: write", "gh release", "publish:", "secrets."):
            self.assertNotIn(item, workflow)
        for line in workflow.splitlines():
            if "uses: " in line:
                self.assertRegex(line, r"@[a-f0-9]{40}\b")


if __name__ == "__main__":
    unittest.main()
