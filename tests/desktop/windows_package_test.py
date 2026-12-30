"""Verify Windows packages using only temporary files and a read-only MSI database."""

import ctypes
from ctypes import wintypes
import hashlib
import http.client
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from urllib.parse import urlsplit
import zipfile

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "packaging/windows"))
import build
from database import Package, by_key, stream
from installer import author, product_version
from session_fixture import Pipe


class UserModel:
    """Apply the tested tables to dictionaries. Never create shortcuts or edit the real PATH or registry."""

    def __init__(self):
        self.files = {"LocalAppDataFolder/Programs/Atlas Maior/personal.txt"}
        self.path = ["Existing Tools"]
        self.shortcuts = {}
        self.markers = {}
        self.installed = None

    def install(self, package, desktop=None):
        locator, = package.RegLocator
        choice = self.markers.get((locator["Key"], locator["Name"]))
        if self.installed:
            if package.upgrades(self.installed) != [("PREVIOUSVERSIONS", False)]:
                raise ValueError("Not a newer package")
            self.uninstall()
        use_desktop = choice == "1" if desktop is None else desktop
        self.installed = package
        self.apply(package, use_desktop, True)

    def uninstall(self):
        self.apply(self.installed, True, False)
        self.installed = None

    def apply(self, package, desktop, adding):
        folders = {r["Component"]: package.directory(r["Directory_"]) for r in package.Component
                   if not r["Condition"] or desktop}
        names = {r["File"]: folders[r["Component_"]] + "/" + r["FileName"].split("|")[-1]
                 for r in package.File if r["Component_"] in folders}
        if adding:
            self.files.update(names.values())
        else:
            self.files.difference_update(names.values())
        for item in package.Registry:
            key = (item["Key"], item["Name"])
            if adding and item["Component_"] in folders:
                self.markers[key] = item["Value"]
            else:
                self.markers.pop(key, None)
        for item in package.Shortcut:
            key = item["Directory_"]
            if adding and item["Component_"] in folders:
                self.shortcuts[key] = names[item["Target"][2:-1]]
            else:
                self.shortcuts.pop(key, None)
        entry, = package.Environment
        directory = package.directory(entry["Value"].split(";")[1].strip("[]"))
        if adding:
            self.path.append(directory)
        else:
            self.path.remove(directory)


class PackageTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory(prefix="maior-package-")
        cls.addClassCleanup(cls.temp.cleanup)
        cls.work = Path(cls.temp.name)
        cls.build = build.BUILD
        cli = cls.build / "src/maior.exe"
        cls.version = subprocess.check_output([cli, "--version"], text=True,
                                              creationflags=subprocess.CREATE_NO_WINDOW).strip().split()[1]
        cls.out = build.produce(cls.build, cls.work, cls.version)
        cls.package = Package(next(cls.out.glob("*.msi")))

    def test_numeric_version_order(self):
        versions = ["0.1.0-alpha.1", "0.1.0-alpha.2", "0.1.0-alpha.10", "0.1.0-beta.1", "0.1.0-rc.1",
                    "0.1.0", "0.1.1-alpha.1", "0.1.1", "0.2.0", "1.0.0"]
        numbers = [tuple(map(int, product_version(v).split("."))) for v in versions]
        self.assertEqual(numbers, sorted(set(numbers)))
        for bad in ["v0.1.0", "0.1", "0.1.0-alpha.0", "0.1.0-alpha.50", "0.1.0.1", "256.0.0",
                    "1.256.0", "1.2.655", "0.1.0-alpha.01", "0.1.0+build.2", "../sample"]:
            with self.assertRaises(ValueError):
                product_version(bad)

    def test_refuses_a_mislabeled_build_and_never_replaces_existing_artifacts(self):
        wrong = "1.0.0" if self.version != "1.0.0" else "1.0.1"
        with self.assertRaisesRegex(ValueError, "CLI version"):
            build.produce(self.build, self.work, wrong)
        with self.assertRaises(FileExistsError):
            build.produce(self.build, self.work, self.version)

    def test_user_only_and_standard_actions(self):
        p = self.package
        self.assertEqual(p.platform, "x64;1033")
        self.assertEqual(p.flags, 10)
        self.assertEqual(p.properties["AtlasVersion"], self.version)
        self.assertEqual(by_key(p.File, "File", "Version")["Window"], self.version.partition("-")[0] + ".0")
        self.assertNotIn("ALLUSERS", p.properties)
        self.assertNotIn("ARPNOREMOVE", p.properties)
        self.assertNotIn("ARPSYSTEMCOMPONENT", p.properties)
        self.assertEqual(p.directory("AtlasFolder"), "LocalAppDataFolder/Programs/Atlas Maior")
        self.assertFalse(p.CustomAction)
        self.assertTrue(all(r["Root"] == "1" for r in p.Registry + p.RegLocator))
        markers = by_key(p.Registry, "Registry", "Component_")
        for row in p.Component:
            self.assertEqual(row["Attributes"], "260")
            self.assertEqual(markers[row["KeyPath"]], row["Component"])
        self.assertTrue(all(not r["FileName"] and r["InstallMode"] == "2" for r in p.RemoveFile))
        self.assertEqual({r["DirProperty"] for r in p.RemoveFile}, {"AtlasFolder", "Licenses"})
        sequence = {r["Action"]: int(r["Sequence"]) for r in p.InstallExecuteSequence}
        for action in ("InstallFiles", "RemoveFiles", "WriteRegistryValues", "RemoveRegistryValues",
                       "WriteEnvironmentStrings", "RemoveEnvironmentStrings", "RegisterProduct",
                       "PublishProduct", "CreateShortcuts", "RemoveShortcuts", "InstallFinalize"):
            self.assertIn(action, sequence)
        self.assertLess(sequence["FindRelatedProducts"], sequence["LaunchConditions"])
        self.assertLess(sequence["InstallInitialize"], sequence["RemoveExistingProducts"])
        self.assertLess(sequence["RemoveExistingProducts"], sequence["ProcessComponents"])
        self.assertIn("Installed OR NOT NEWERFOUND", {r["Condition"] for r in p.LaunchCondition})
        self.assertEqual(by_key(p.Environment, "Name", "Value"), {"=-Path": "[~];[AtlasFolder]"})
        self.assertEqual(p.Environment[0]["Component_"], "Command")

    def test_windows_installer_plans_the_files_and_only_the_requested_shortcuts(self):
        # IGNOREMACHINESTATE makes the product handle incapable of changing the machine.
        ignore_machine_state = 1
        local = 3  # INSTALLSTATE_LOCAL
        api = ctypes.WinDLL("msi")
        com = ctypes.OleDLL("ole32")
        com.CoInitialize(None)
        previous = api.MsiSetInternalUI(2, None)  # INSTALLUILEVEL_NONE
        try:
            for desktop in (False, True):
                with self.subTest(desktop=desktop):
                    handle = wintypes.UINT()
                    self.assertEqual(api.MsiOpenPackageExW(str(self.package.path), ignore_machine_state,
                                                           ctypes.byref(handle)), 0)
                    try:
                        if desktop:
                            self.assertEqual(api.MsiSetPropertyW(handle, "DESKTOPSHORTCUT", "1"), 0)
                        self.assertEqual(api.MsiEvaluateConditionW(handle, "VersionNT64 AND NOT ALLUSERS"), 1)
                        for action in ("CostInitialize", "FileCost", "CostFinalize"):
                            self.assertEqual(api.MsiDoActionW(handle, action), 0, action)
                        target = ctypes.create_unicode_buffer(32768)
                        size = wintypes.DWORD(len(target))
                        self.assertEqual(api.MsiGetTargetPathW(handle, "AtlasFolder", target,
                                                             ctypes.byref(size)), 0)
                        self.assertEqual(Path(target.value).parts[-2:], ("Programs", "Atlas Maior"))
                        for feature in ("Window", "Command", "Ntfs", "Desktop"):
                            installed, planned = ctypes.c_int(), ctypes.c_int()
                            self.assertEqual(api.MsiGetComponentStateW(handle, feature, ctypes.byref(installed),
                                                                       ctypes.byref(planned)), 0, feature)
                            self.assertEqual(planned.value == local, feature != "Desktop" or desktop, feature)
                    finally:
                        api.MsiCloseHandle(handle)
        finally:
            api.MsiSetInternalUI(previous, None)
            com.CoUninitialize()

    def test_shortcut_choice_and_icon(self):
        p = self.package
        self.assertNotIn("DESKTOPSHORTCUT", p.properties)
        self.assertEqual(p.CheckBox, [{"Property": "DESKTOPSHORTCUT", "Value": "1"}])
        self.assertIn("DESKTOPSHORTCUT", p.properties["SecureCustomProperties"].split(";"))
        self.assertEqual(by_key(p.Component, "Component", "Condition")["Desktop"], 'DESKTOPSHORTCUT = "1"')
        self.assertEqual(by_key(p.AppSearch, "Property", "Signature_")["DESKTOPSHORTCUT"], p.RegLocator[0]["Signature_"])
        ui = {r["Action"]: int(r["Sequence"]) for r in p.InstallUISequence}
        self.assertLess(ui["AppSearch"], ui["Setup"])
        self.assertLess(ui["Setup"], ui["CostFinalize"])
        self.assertTrue(any(r["Type"] == "CheckBox" and r["Property"] == "DESKTOPSHORTCUT" for r in p.Control))
        self.assertEqual(by_key(p.ControlEvent, "Control_", "Argument"), {"Install": "Return", "Cancel": "Exit"})
        self.assertEqual(len(p.Shortcut), 2)
        for row in p.Shortcut:
            self.assertEqual(row["Target"], "[#Window]")
            self.assertEqual(row["Icon_"], p.properties["ARPPRODUCTICON"])
        self.assertTrue(stream(p.path, "Icon." + p.properties["ARPPRODUCTICON"]) == build.ICON.read_bytes())

    def test_two_alphas_in_a_disposable_user_model(self):
        packages = []
        for serial in [1, 2]:
            folder = self.work / f"model-{serial}"
            folder.mkdir()
            path = folder / "test.msi"
            # Only the version records vary in this fixture. Actual binaries
            # are checked separately against the real build version.
            author(path, f"0.1.0-alpha.{serial}", build.payload(self.build), build.ICON)
            packages.append(Package(path))
        first, second = packages
        self.assertNotEqual(first.package_code, second.package_code)
        self.assertNotEqual(first.properties["ProductCode"], second.properties["ProductCode"])
        self.assertEqual(by_key(first.Component, "Component", "ComponentId"),
                         by_key(second.Component, "Component", "ComponentId"))
        self.assertEqual(second.upgrades(first), [("PREVIOUSVERSIONS", False)])
        self.assertEqual(first.upgrades(second), [("NEWERFOUND", True)])
        for desktop in (None, True):
            user = UserModel()
            original = user.files.copy()
            user.install(first, desktop)
            shortcuts = {"ProgramMenuFolder"}
            if desktop:
                shortcuts.add("DesktopFolder")
            self.assertEqual(set(user.shortcuts), shortcuts)
            user.install(second)
            self.assertEqual(set(user.shortcuts), shortcuts)
            destination = "LocalAppDataFolder/Programs/Atlas Maior"
            self.assertEqual(user.path, ["Existing Tools", destination])
            self.assertIn(destination + "/maior.exe", user.files)
            self.assertEqual(set(user.shortcuts.values()), {destination + "/AtlasMaior.exe"})
            with self.assertRaises(ValueError):
                user.install(first)
            user.uninstall()
            self.assertEqual(user.path, ["Existing Tools"])
            self.assertEqual(user.files, original)
            self.assertEqual(user.shortcuts, {})
            self.assertEqual(user.markers, {})

    def check_embedded_map(self, cli, folder):
        home, tree = folder / "test home", folder / "sample"
        home.mkdir()
        tree.mkdir()
        (tree / "data.bin").write_bytes(b"synthetic data")
        env = dict(os.environ, HOME=home.as_posix())
        helper = Pipe([cli, "serve", "--desktop", "--", tree.as_posix()], env)
        try:
            ready = helper.event()
            self.assertEqual(ready.get("event"), "ready")
            self.assertEqual(ready.get("root_path"), tree.resolve().as_posix())
            address = urlsplit(ready["url"])
            self.assertTrue(address.hostname == "127.0.0.1" and address.port and not address.query)
            # Only request public assets from the helper that owns this pipe.
            connection = http.client.HTTPConnection("127.0.0.1", address.port, timeout=5)
            try:
                for path, marker in [("/", b"<title>Atlas Maior"), ("/app.js", b"maior"), ("/app.css", b"map-surface")]:
                    connection.request("GET", path)
                    reply = connection.getresponse()
                    self.assertEqual(reply.status, 200)
                    self.assertTrue(marker in reply.read(), f"Missing content in {path}")
            finally:
                connection.close()
        finally:
            helper.close()

    def test_only_the_cli_offers_the_file_table_reader(self):
        # Inspect the binaries and help without asking Windows to start the reader.
        window = (self.build / "src/AtlasMaior.exe").read_bytes()
        self.assertFalse("Fast NTFS scan".encode("utf-16le") in window)
        self.assertFalse(b"--reader" in window)
        cli = self.build / "src/maior.exe"
        image = cli.read_bytes()
        for label in ("Allow a one-time NTFS scan?", "Use fast scan"):
            self.assertFalse(label.encode("utf-16le") in image, f"Extra NTFS prompt: {label}")
        for command in ("scan", "serve"):
            help_text = subprocess.check_output([cli, command, "--help"],
                                                creationflags=subprocess.CREATE_NO_WINDOW)
            self.assertIn(b"--reader MODE", help_text)
            self.assertIn(b"walk (default) or mft", help_text)
            self.assertIn(b"file table once", help_text)
            self.assertIn(b"admin approval", help_text)

    def test_cli_rejects_an_unrelated_reader_before_consent(self):
        # The mismatched input is inert data. No helper is ever executed.
        with tempfile.TemporaryDirectory(dir=self.work) as tmp:
            folder = Path(tmp)
            cli = folder / "maior.exe"
            cli.write_bytes((self.build / "src/maior.exe").read_bytes())
            source = (self.build / "src/maior-ntfs.exe").read_bytes()
            self.assertIn(hashlib.sha256(source).hexdigest().encode("ascii"), cli.read_bytes())
            other = folder / "maior-ntfs.exe"
            other.write_bytes(b"not an executable")
            sample = folder / "tree"
            sample.mkdir()
            (sample / "file").write_bytes(b"data")
            result = subprocess.run([cli, "scan", "--reader", "mft", "--json", sample],
                                    capture_output=True, timeout=15, check=True,
                                    creationflags=subprocess.CREATE_NO_WINDOW)
            report = json.loads(result.stdout)
            self.assertEqual(report["reader"], "walk")
            self.assertIn(report["fallback"], {"reader_mismatch", "unsupported_volume"})
            self.assertEqual(report["root"]["logical"], 4)

    def test_msi_cabinet_and_portable_zip(self):
        p = self.package
        cabinet = p.Media[0]["Cabinet"]
        self.assertTrue(cabinet.startswith("#"))
        data = stream(p.path, cabinet[1:])
        self.assertEqual(data[:4], b"MSCF")
        cab = self.work / "actual.cab"
        cab.write_bytes(data)
        unpacked = self.work / "expanded"
        unpacked.mkdir()
        subprocess.run(["expand.exe", str(cab), "-F:*", str(unpacked)], check=True,
                       stdout=subprocess.DEVNULL, creationflags=subprocess.CREATE_NO_WINDOW)
        expected = {key: source for key, _, _, source in build.payload(self.build)}
        self.assertEqual(set(expected), {r["File"] for r in p.File})
        self.assertEqual(sorted(int(r["Sequence"]) for r in p.File), list(range(1, len(expected) + 1)))
        installed = self.work / "Atlas Maior"
        installed.mkdir()
        for row in p.File:
            data = (unpacked / row["File"]).read_bytes()
            self.assertEqual(len(data), int(row["FileSize"]))
            self.assertTrue(data == expected[row["File"]].read_bytes(), f"Changed file {row['File']}")
            if row["File"] in {"Window", "Command", "Ntfs"}:
                name = row["FileName"].split("|")[-1]
                self.assertIn(name, {"AtlasMaior.exe", "maior.exe", "maior-ntfs.exe"})
                (installed / name).write_bytes(data)
        self.assertEqual({f.name for f in installed.iterdir()}, {"AtlasMaior.exe", "maior.exe", "maior-ntfs.exe"})
        build.check_icon(installed / "AtlasMaior.exe")
        self.check_embedded_map(installed / "maior.exe", installed)
        unpacked_cli = self.work / "portable"
        with zipfile.ZipFile(next(self.out.glob("*.zip"))) as archive:
            self.assertEqual(set(archive.namelist()), {"maior.exe", "maior-ntfs.exe", "Readme.txt", "licenses/LICENSE",
                             "licenses/cpp-httplib.txt", "licenses/tomlplusplus.txt"})
            self.assertIsNone(archive.testzip())
            archive.extractall(unpacked_cli)
        cli = unpacked_cli / "maior.exe"
        self.assertTrue(cli.read_bytes() == expected["Command"].read_bytes())
        self.assertTrue((unpacked_cli / "maior-ntfs.exe").read_bytes() == expected["Ntfs"].read_bytes())
        actual = subprocess.check_output([cli, "--version"], text=True, creationflags=subprocess.CREATE_NO_WINDOW)
        self.assertEqual(actual.strip(), "maior " + self.version)
        self.check_embedded_map(cli, unpacked_cli)

    def test_manifest(self):
        metadata = json.loads((self.out / "windows-x64.json").read_text(encoding="utf-8"))
        self.assertEqual(metadata["signing"], "unsigned")
        self.assertEqual(metadata["architecture"], "x64")
        self.assertEqual(metadata["msi_product_version"], self.package.properties["ProductVersion"])
        sums = {}
        for line in (self.out / "SHA256SUMS").read_text().splitlines():
            digest, name = line.split("  ")
            self.assertEqual(hashlib.sha256((self.out / name).read_bytes()).hexdigest(), digest)
            sums[name] = digest
        self.assertEqual(sums, metadata["sha256"])
        self.assertEqual(set(sums), {metadata["installer"], metadata["portable_cli"]})


if __name__ == "__main__":
    unittest.main()
