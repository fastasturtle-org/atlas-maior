#!/usr/bin/env python3
"""Build an arm64 Atlas Maior app and private disk image. Never install or publish."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import plistlib
import re
import shutil
import subprocess
import sys
import tempfile


ROOT = Path(__file__).resolve().parents[2]
SOURCES = ROOT / "desktop/macos"
TESTS = ROOT / "tests/desktop/macos"
APP = "Atlas Maior.app"
IDENTIFIER = "io.github.fastasturtle.atlasmaior"
MINIMUM = "15.0"
ARCH = "arm64"


def require(ok, message):
    if not ok:
        raise RuntimeError(message)


def run(*args, **kwargs):
    subprocess.run(args, check=True, **kwargs)


def output(*args):
    return subprocess.check_output(args, text=True).strip()


def options(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--version", default="0.1.0-alpha.4")
    parser.add_argument("--build-number", type=int, default=4)
    parser.add_argument("--out", type=Path, default=ROOT / "build/macos")
    parser.add_argument("--linux-hosts", type=Path, help="Reuse a matching CMake linux-hosts directory")
    parser.add_argument("--require-linux-ssh", action="store_true", help="Require both Linux SSH architectures")
    parser.add_argument("--identity", help="Existing Developer ID Application signing identity")
    parser.add_argument("--notary-profile", help="Submit the signed image using this existing Keychain profile")
    parser.add_argument("--check", action="store_true", help="Run the web, native, window and packaged-session checks")
    args = parser.parse_args(argv)
    if not re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+(?:[-+][0-9A-Za-z][0-9A-Za-z.+_-]*)?", args.version):
        parser.error("Expected a numeric three-part version with an optional prerelease suffix")
    if args.check and not re.fullmatch(r"(?:0|[1-9][0-9]{0,2})(?:\.(?:0|[1-9][0-9]{0,2})){2}"
                                      r"(?:-(?:alpha|beta|rc)\.[1-9][0-9]?)?", args.version):
        parser.error("Use a release or numbered alpha, beta or rc version for --check")
    if not 1 <= args.build_number <= 9999:
        parser.error("Use a bundle build number from 1 through 9999")
    if args.identity is not None and not args.identity.startswith("Developer ID Application: "):
        parser.error("Signing requires a Developer ID Application identity")
    if args.notary_profile is not None and (not args.identity or not args.notary_profile.strip()):
        parser.error("Notarization requires both an identity and an existing Keychain profile")
    return args


def metadata(args):
    return {
        "CFBundleIdentifier": IDENTIFIER,
        "CFBundleDisplayName": "Atlas Maior",
        "CFBundleName": "Atlas Maior",
        "CFBundleExecutable": "AtlasMaior",
        "CFBundleIconFile": "AtlasMaior.icns",
        "CFBundleInfoDictionaryVersion": "6.0",
        "CFBundlePackageType": "APPL",
        "CFBundleShortVersionString": re.split(r"[-+]", args.version)[0],
        "CFBundleVersion": str(args.build_number),
        "AtlasMaiorVersion": args.version,
        "LSMinimumSystemVersion": MINIMUM,
        "LSApplicationCategoryType": "public.app-category.utilities",
        "NSHighResolutionCapable": True,
        "NSPrincipalClass": "NSApplication",
        "NSAppTransportSecurity": {"NSExceptionDomains": {
            "127.0.0.1": {"NSExceptionAllowsInsecureHTTPLoads": True},
        }},
        "NSAppleMusicUsageDescription": "Include music library file sizes in the disk map of the folder you chose.",
        "NSDesktopFolderUsageDescription": "Scan file sizes in the selected folder.",
        "NSDocumentsFolderUsageDescription": "Scan file sizes in the selected folder.",
        "NSDownloadsFolderUsageDescription": "Scan file sizes in the selected folder.",
        "NSNetworkVolumesUsageDescription": "Scan file sizes on the selected network volume.",
        "NSRemovableVolumesUsageDescription": "Scan file sizes on the selected removable volume.",
    }


def resources(app, args):
    contents = app / "Contents"
    (contents / "MacOS").mkdir(parents=True)
    assets = contents / "Resources"
    licenses = assets / "licenses"
    licenses.mkdir(parents=True)
    (contents / "Info.plist").write_bytes(plistlib.dumps(metadata(args)))
    shutil.copyfile(ROOT / "assets/icon/AtlasMaior.icns", assets / "AtlasMaior.icns")
    for mark in ("atlas-maior-mark.svg", "atlas-maior-mark-night.svg"):
        shutil.copyfile(ROOT / "docs/brand/mark" / mark, assets / mark)
    shutil.copyfile(ROOT / "LICENSE", assets / "LICENSE")
    for lib in ("cpp-httplib", "tomlplusplus"):
        shutil.copyfile(ROOT / "third_party" / lib / "LICENSE", licenses / (lib + ".txt"))


def build_cli(args):
    web = ROOT / "web"
    run("pnpm", "install", "--frozen-lockfile", cwd=web)
    if args.check:
        run("pnpm", "test", "--maxWorkers=4", cwd=web)
    run("pnpm", "build", cwd=web)
    build = ROOT / "build/macos-cli"
    ssh_mode = "REQUIRED" if args.require_linux_ssh or args.notary_profile else "AUTO"
    helpers = args.linux_hosts.resolve() if args.linux_hosts else ""
    run("cmake", "-S", ROOT, "-B", build, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release",
        f"-DMAIOR_SSH_BUNDLE={ssh_mode}", f"-DMAIOR_SSH_LINUX_DIR={helpers}",
        "-DMAIOR_BUILD_TESTS=" + ("ON" if args.check else "OFF"), "-DMAIOR_WEB=ON", f"-DMAIOR_WEB_DIST={web / 'dist'}",
        f"-DCMAKE_OSX_ARCHITECTURES={ARCH}", f"-DCMAKE_OSX_DEPLOYMENT_TARGET={MINIMUM}",
        f"-DMAIOR_VERSION={args.version}")
    targets = [] if args.check else ["--target", "maior"]
    run("cmake", "--build", build, *targets, "--parallel", str(min(8, os.cpu_count() or 2)))
    if args.check:
        run("ctest", "--test-dir", build, "--parallel", "4", "--timeout", "180",
            "--output-on-failure", "--no-tests=error")
    return build / "src/maior"


def swift(dest, entry, gui=True, info=None):
    files = [SOURCES / "Protocol.swift", entry]
    if gui:
        files.extend([SOURCES / "Helper.swift", SOURCES / "MapWindow.swift", SOURCES / "Welcome.swift"])
    # A standalone test process has no app bundle. Give its WebKit the same local-only ATS policy.
    linker = []
    if info is not None:
        for option in ("-sectcreate", "__TEXT", "__info_plist", info):
            linker.extend(["-Xlinker", option])
    run("xcrun", "--sdk", "macosx", "swiftc", "-swift-version", "5", "-parse-as-library", "-O",
        "-target", f"{ARCH}-apple-macosx{MINIMUM}", *files, *linker, "-o", dest)


def sign(path, args, identifier=None):
    identity = args.identity or "-"
    stamp = "--timestamp" if args.identity else "--timestamp=none"
    extra = ["--identifier", identifier] if identifier else []
    run("codesign", "--force", "--options", "runtime", "--sign", identity, stamp, *extra, path)


def verify_app(app, args):
    contents = app / "Contents"
    run("plutil", "-lint", contents / "Info.plist")
    require(plistlib.loads((contents / "Info.plist").read_bytes()) == metadata(args), "Unexpected bundle metadata")
    run("codesign", "--verify", "--deep", "--strict", app)
    for name in ("AtlasMaior", "maior"):
        binary = contents / "MacOS" / name
        require(binary.is_file() and not binary.is_symlink(), "Missing installed executable")
        require(output("lipo", "-archs", binary) == ARCH, "Unexpected architecture")
        run("codesign", "--verify", "--strict", binary)
        for line in output("otool", "-L", binary).splitlines()[1:]:
            require(line.strip().startswith(("/System/Library/", "/usr/lib/", "@rpath/libswift")),
                    "Non-system library in the app")
    cli = contents / "MacOS/maior"
    require(output(cli, "--version") == f"maior {args.version}", "CLI and package versions differ")
    require("serve" in output(cli, "--help"), "The installed CLI has no serve command")


def build_checks(work, args):
    policy = work / "policy-tests"
    swift(policy, TESTS / "PolicyTests.swift", gui=False)
    info = work / "driver.plist"
    info.write_bytes(plistlib.dumps({
        "CFBundleIdentifier": IDENTIFIER + ".fixture",
        "CFBundleExecutable": "window-driver",
        "NSAppTransportSecurity": metadata(args)["NSAppTransportSecurity"],
    }))
    swift(work / "window-driver", TESTS / "WindowDriver.swift", info=info)
    run(policy)


def check_windows(cli, work):
    driver = work / "window-driver"
    fixture = [sys.executable, TESTS.parent / "session_fixture.py", "--cli", cli, "--review"]
    run(*fixture, timeout=90)
    run(*fixture, "--driver", driver, env=dict(os.environ, MAIOR_FIXTURE_CLI=str(cli)), timeout=180)


def inspect_image(image, work, args):
    run("hdiutil", "verify", image)
    mount = work / "mounted"
    mount.mkdir()
    run("hdiutil", "attach", "-readonly", "-nobrowse", "-mountpoint", mount, image)
    try:
        source = mount / APP
        verify_app(source, args)
        assess = subprocess.run(["spctl", "--assess", "--type", "execute", source],
                                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        if args.notary_profile:
            require(assess.returncode == 0, "Gatekeeper did not accept the mounted app")
            run("spctl", "--assess", "--type", "open", "--context", "context:primary-signature", image)
        if args.check:
            # Only exercise install, replacement and removal in disposable directories.
            target = work / "Applications" / APP
            target.parent.mkdir()
            run("ditto", source, target)
            verify_app(target, args)
            target.rename(work / "previous.app")
            run("ditto", source, target)
            verify_app(target, args)
            check_windows(target / "Contents/MacOS/maior", work)
            target.rename(work / "removed.app")
            require(not target.exists(), "Application still present in the test installation")
        return "accepted" if assess.returncode == 0 else "not accepted"
    finally:
        run("hdiutil", "detach", mount)


def disk_image(image, stage, args):
    run("hdiutil", "create", "-volname", "Atlas Maior", "-srcfolder", stage, "-format", "UDZO", image)
    if args.identity:
        run("codesign", "--force", "--sign", args.identity, "--timestamp",
            "--identifier", IDENTIFIER + ".image", image)
        run("codesign", "--verify", "--strict", image)
    if args.notary_profile:
        result = json.loads(output("xcrun", "notarytool", "submit", image, "--keychain-profile",
                                   args.notary_profile, "--wait", "--output-format", "json"))
        require(result.get("status") == "Accepted", "Notarization was not accepted")
        run("xcrun", "stapler", "staple", image)
        run("xcrun", "stapler", "validate", image)


def manifest(image, args, assessment):
    digest = hashlib.sha256(image.read_bytes()).hexdigest()
    image.with_suffix(".dmg.sha256").write_text(f"{digest}  {image.name}\n", encoding="utf-8")
    status = {
        "version": args.version, "build": args.build_number, "arch": ARCH, "minimum_macos": MINIMUM,
        "bundle_id": IDENTIFIER, "image": image.name, "sha256": digest,
        "app_signing": "Developer ID Application" if args.identity else "ad hoc",
        "image_signed": bool(args.identity), "notarized_and_stapled": bool(args.notary_profile),
        "gatekeeper_on_build_host": assessment, "window_fixture": "passed" if args.check else "not run",
    }
    image.with_suffix(".json").write_text(json.dumps(status, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(status, indent=2))


def main():
    args = options()
    require(platform.system() == "Darwin" and platform.machine() == ARCH, "Run this build on Apple Silicon")
    if args.check:
        run(sys.executable, "-B", TESTS / "package_test.py")
    name = f"AtlasMaior-{args.version}-macos-{ARCH}"
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=True)
    destination = out / name
    require(not destination.exists(), "Use a fresh output directory or a new version")
    with tempfile.TemporaryDirectory(prefix="maior-macos-", dir=out) as folder:
        work = Path(folder)
        stage = work / "stage"
        app = stage / APP
        artifact = work / name
        artifact.mkdir()
        resources(app, args)
        bin_dir = app / "Contents/MacOS"
        swift(bin_dir / "AtlasMaior", SOURCES / "Application.swift")
        if args.check:
            build_checks(work, args)
        shutil.copy(build_cli(args), bin_dir / "maior")
        sign(bin_dir / "maior", args, IDENTIFIER + ".cli")
        sign(app, args)
        verify_app(app, args)
        (stage / "Applications").symlink_to("/Applications", target_is_directory=True)
        shutil.copyfile(ROOT / "packaging/macos/Install.txt", stage / "Install.txt")
        image = artifact / (name + ".dmg")
        disk_image(image, stage, args)
        assessment = inspect_image(image, work, args)
        manifest(image, args, assessment)
        run("shasum", "-a", "256", "-c", image.name + ".sha256", cwd=artifact)
        app.rename(artifact / APP)
        if args.check:
            run(sys.executable, "-IB", ROOT / "scripts/private-candidate.py", "check",
                "--version", args.version, "--macos", artifact)
        artifact.rename(destination)
    print(destination)


if __name__ == "__main__":
    main()
