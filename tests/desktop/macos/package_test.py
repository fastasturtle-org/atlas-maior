"""Portable checks for the macOS packaging plan. No signing tools or network access."""

import contextlib
import hashlib
import io
import json
from pathlib import Path
import plistlib
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "packaging/macos"))
import build


class PackageTests(unittest.TestCase):
    def test_check_runs_native_and_web_tests_including_the_cloud_policy(self):
        for check in (True, False):
            with self.subTest(check=check), patch.object(build, "run") as run:
                args = build.options(["--check"] if check else [])
                build.build_cli(args)
                calls = [call.args for call in run.call_args_list]
                configure = next(c for c in calls if c[:2] == ("cmake", "-S"))
                self.assertIn("-DMAIOR_SSH_BUNDLE=AUTO", configure)
                self.assertIn("-DMAIOR_SSH_LINUX_DIR=", configure)
                self.assertIn("-DMAIOR_BUILD_TESTS=" + ("ON" if check else "OFF"), configure)
                self.assertEqual(any(c[:2] == ("pnpm", "test") for c in calls), check)
                self.assertEqual(any(c[0] == "ctest" for c in calls), check)
                compile_cmd = next(c for c in calls if c[:2] == ("cmake", "--build"))
                self.assertEqual("--target" in compile_cmd, not check)

    def test_macos_can_require_the_same_linux_images_as_the_other_apps(self):
        for extra in (["--require-linux-ssh"],
                      ["--identity", "Developer ID Application: Example", "--notary-profile", "example"]):
            with self.subTest(extra=extra), patch.object(build, "run") as run:
                args = build.options(["--linux-hosts", "build/linux-hosts", *extra])
                build.build_cli(args)
                configure = next(c.args for c in run.call_args_list if c.args[:2] == ("cmake", "-S"))
                self.assertIn("-DMAIOR_SSH_BUNDLE=REQUIRED", configure)
                self.assertIn(f"-DMAIOR_SSH_LINUX_DIR={Path('build/linux-hosts').resolve()}", configure)

    def test_test_driver_uses_only_the_application_loopback_policy(self):
        with tempfile.TemporaryDirectory() as temp, patch.object(build, "run") as run:
            work = Path(temp)
            args = build.options(["--check"])
            build.build_checks(work, args)
            info = work / "driver.plist"
            settings = plistlib.loads(info.read_bytes())
            self.assertEqual(settings["NSAppTransportSecurity"], build.metadata(args)["NSAppTransportSecurity"])
            self.assertEqual(set(settings["NSAppTransportSecurity"]), {"NSExceptionDomains"})
            self.assertEqual(set(settings["NSAppTransportSecurity"]["NSExceptionDomains"]), {"127.0.0.1"})
            self.assertNotEqual(settings["CFBundleIdentifier"], build.IDENTIFIER)
            self.assertIn(info, run.call_args_list[1].args)
            self.assertIn("__info_plist", run.call_args_list[1].args)

    def test_driver_is_not_in_the_shipping_binary(self):
        source = build.SOURCES / "Application.swift"
        with patch.object(build, "run") as run:
            build.swift("AtlasMaior", source)
        args = run.call_args.args
        self.assertIn(source, args)
        self.assertIn(build.SOURCES / "MapWindow.swift", args)
        self.assertIn(build.SOURCES / "Welcome.swift", args)
        self.assertIn(build.SOURCES / "Helper.swift", args)
        self.assertNotIn(build.TESTS / "WindowDriver.swift", args)
        self.assertNotIn("__info_plist", args)
        self.assertIn(f"arm64-apple-macosx{build.MINIMUM}", args)

    def test_bundle_resources_and_update_identity(self):
        first = build.options(["--version", "0.4.2-alpha.1", "--build-number", "9"])
        later = build.options(["--version", "0.4.3", "--build-number", "10"])
        with tempfile.TemporaryDirectory() as temp:
            app = Path(temp) / build.APP
            build.resources(app, first)
            info = plistlib.loads((app / "Contents/Info.plist").read_bytes())
            self.assertEqual(info["CFBundleIdentifier"], build.metadata(later)["CFBundleIdentifier"])
            self.assertEqual(info["CFBundleShortVersionString"], "0.4.2")
            self.assertEqual(info["CFBundleVersion"], "9")
            self.assertEqual(info["AtlasMaiorVersion"], first.version)
            self.assertEqual(info["CFBundleExecutable"], "AtlasMaior")
            self.assertIn("file sizes", info["NSAppleMusicUsageDescription"])
            self.assertNotIn("LSUIElement", info)
            self.assertNotIn("NSAllowsArbitraryLoads", info["NSAppTransportSecurity"])
            self.assertEqual(list(info["NSAppTransportSecurity"]["NSExceptionDomains"]), ["127.0.0.1"])
            assets = app / "Contents/Resources"
            self.assertEqual((assets / info["CFBundleIconFile"]).read_bytes()[:4], b"icns")
            for name in ("atlas-maior-mark.svg", "atlas-maior-mark-night.svg", "LICENSE",
                         "licenses/cpp-httplib.txt", "licenses/tomlplusplus.txt"):
                self.assertGreater((assets / name).stat().st_size, 100)

    def test_checksummed_manifest(self):
        with tempfile.TemporaryDirectory() as temp, contextlib.redirect_stdout(io.StringIO()):
            image = Path(temp) / "image.dmg"
            image.write_bytes(b"synthetic file")
            build.manifest(image, build.options([]), "not accepted")
            proof = json.loads(image.with_suffix(".json").read_text(encoding="utf-8"))
            digest = hashlib.sha256(image.read_bytes()).hexdigest()
            self.assertEqual(proof["sha256"], digest)
            self.assertEqual(image.with_suffix(".dmg.sha256").read_text().strip(), digest + "  image.dmg")
            self.assertFalse(proof["notarized_and_stapled"])
            self.assertFalse(proof["image_signed"])
            self.assertEqual(proof["app_signing"], "ad hoc")

    def test_default_does_not_use_an_owner_identity(self):
        args = build.options([])
        with patch.object(build, "run") as run, patch.object(build, "output") as output:
            build.sign("app", args)
            build.disk_image("image", "stage", args)
            calls = [call.args for call in run.call_args_list]
            self.assertEqual([cmd[0] for cmd in calls], ["codesign", "hdiutil"])
            self.assertIn("-", calls[0])
            self.assertIn("--timestamp=none", calls[0])
            self.assertIn("UDZO", calls[1])
            output.assert_not_called()

    def test_notary_requires_explicit_signing_and_acceptance(self):
        args = build.options(["--identity", "Developer ID Application: Example",
                              "--notary-profile", "example-profile"])
        with patch.object(build, "run") as run, patch.object(build, "output", return_value='{"status":"Invalid"}'):
            with self.assertRaises(RuntimeError):
                build.disk_image("image", "stage", args)
            self.assertFalse(any("stapler" in cmd.args for cmd in run.call_args_list))
        with patch.object(build, "run") as run, patch.object(build, "output", return_value='{"status":"Accepted"}'):
            build.disk_image("image", "stage", args)
            self.assertEqual(run.call_args_list[-1].args, ("xcrun", "stapler", "validate", "image"))

    def test_bad_arguments(self):
        for args in (["--version", "../app"], ["--version", "v1"], ["--build-number", "0"],
                     ["--check", "--version", "0.1.0-ci.10"],
                     ["--identity", "Apple Development: Example"], ["--notary-profile", "example"]):
            with self.subTest(args=args), self.assertRaises(SystemExit), contextlib.redirect_stderr(io.StringIO()):
                build.options(args)


if __name__ == "__main__":
    unittest.main()
