"""The desktop target must also work with no toolchain and reject stale helper sets."""
from contextlib import redirect_stderr, redirect_stdout
import hashlib
from io import StringIO
import json
from pathlib import Path
import runpy
import struct
import sys
import tempfile
import unittest
from unittest.mock import patch


ROOT = Path(__file__).resolve().parents[2]
BUILDER = runpy.run_path(str(ROOT / "scripts/linux-hosts.py"))
VERSION = "0.1.0-alpha.9"


def elf(machine, version=VERSION, segment=1):
    # A deliberately non-runnable byte fixture. Packaging must never run supplied files.
    data = bytearray(120)
    data[:7] = b"\x7fELF\x02\x01\x01"
    struct.pack_into("<HH", data, 16, 2, machine)
    struct.pack_into("<Q", data, 32, 64)
    struct.pack_into("<HH", data, 54, 56, 1)
    struct.pack_into("<I", data, 64, segment)
    return bytes(data) + b"maior " + version.encode() + b"\0<title>Atlas Maior</title>/app.js"


class LinuxHostTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.source = self.root / "source"
        self.source.mkdir()
        self.out = self.root / "out"
        self.inc = self.out / "linux_images.inc"
        self.warnings = StringIO()

    def prepare(self, images):
        sums = {}
        for arch, data in images.items():
            (self.source / ("maior-linux-" + arch)).write_bytes(data)
            sums[arch] = hashlib.sha256(data).hexdigest()
        manifest = {"version": VERSION, "sha256": sums}
        (self.source / "manifest.json").write_text(json.dumps(manifest), encoding="utf-8")

    def build(self, *args, prebuilt=True):
        argv = ["linux-hosts.py", "--out", str(self.out), "--web", str(self.root),
                "--version", VERSION, *args]
        if prebuilt:
            argv += ["--prebuilt", str(self.source)]
        with patch.object(sys, "argv", argv), patch("subprocess.run", side_effect=AssertionError), \
                redirect_stderr(self.warnings), redirect_stdout(StringIO()):
            BUILDER["main"]()

    def test_existing_pair_requires_no_compiler_and_unchanged_input_does_not_relink(self):
        self.prepare({"x86_64": elf(62), "aarch64": elf(183)})
        self.build("--mode", "REQUIRED")
        generated = self.inc.read_text(encoding="ascii")
        for machine in (62, 183):
            self.assertIn(hashlib.sha256(elf(machine)).hexdigest(), generated)
        before = self.inc.stat().st_mtime_ns
        self.build()
        self.assertEqual(self.inc.stat().st_mtime_ns, before)

    def test_one_architecture_works_locally_but_stops_release(self):
        self.prepare({"x86_64": elf(62)})
        self.build()
        self.assertIn("x86_64", self.inc.read_text())
        self.assertIn("aarch64", self.warnings.getvalue())
        with self.assertRaisesRegex(SystemExit, "aarch64"):
            self.build("--mode", "REQUIRED")

    def test_bad_image_disables_transfer_and_replaces_previous_include(self):
        self.prepare({"x86_64": elf(62)})
        self.build()
        (self.source / "maior-linux-x86_64").write_bytes(elf(62) + b"changed")
        self.build()
        self.assertEqual(self.inc.read_text(), "return {};\n")
        self.assertIn("checksum mismatch", self.warnings.getvalue())
        with self.assertRaises(SystemExit):
            self.build("--mode", "REQUIRED")

    def test_wrong_version_wrong_architecture_dynamic_or_incomplete_elf(self):
        for data in (elf(62, "0.1.0"), elf(183), elf(62, segment=2), elf(62, segment=3),
                     elf(62)[:90], elf(62)[:-18], b"not an executable"):
            self.prepare({"x86_64": data})
            with self.assertRaises(ValueError):
                BUILDER["prebuilt"](self.source, VERSION)
        self.prepare({"x86_64": elf(62)})
        with self.assertRaises(ValueError):
            BUILDER["prebuilt"](self.source, "0.1.0")

    def test_no_toolchain_warns_without_fetching_anything(self):
        with patch("shutil.which", return_value=None):
            self.build(prebuilt=False)
        self.assertIn("SSH is disabled", self.warnings.getvalue())
        self.assertEqual(self.inc.read_text(), "return {};\n")

    def test_only_installed_ubuntu_distro_is_selected_automatically(self):
        names = ["docker-desktop", "Ubuntu-24.04", "custom", "Ubuntu"]
        select = BUILDER["distributions"]
        self.assertEqual(select(names, "AUTO"), ["Ubuntu", "Ubuntu-24.04"])
        self.assertEqual(select(names, "OFF"), [])
        self.assertEqual(select(names, "missing"), [])
        self.assertEqual(select(names, "custom"), ["custom"])


if __name__ == "__main__":
    unittest.main()
