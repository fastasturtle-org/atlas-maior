"""Build static Linux SSH companions locally, or embed verified outputs from a trusted build."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import shutil
import struct
import subprocess
import sys
import tempfile


ROOT = Path(__file__).resolve().parents[1]
MACHINES = {"x86_64": 62, "aarch64": 183}
MAX_IMAGE = 64 * 1024 * 1024


def write_if_changed(path, data):
    if path.is_file() and path.read_bytes() == data:
        return
    with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as out:
        out.write(data)
    Path(out.name).replace(path)


def inspect_image(data, arch, version):
    """Check a foreign executable without running it on the build machine."""
    if (arch not in MACHINES or not 64 <= len(data) <= MAX_IMAGE or
            data[:7] != b"\x7fELF\x02\x01\x01" or
            struct.unpack_from("<HH", data, 16) != (2, MACHINES[arch])):
        raise ValueError(f"expected a Linux {arch} ELF64 executable")
    offset, = struct.unpack_from("<Q", data, 32)
    size, count = struct.unpack_from("<HH", data, 54)
    if size != 56 or not 0 < count <= 256 or offset < 64 or offset + size * count > len(data):
        raise ValueError("invalid ELF program headers")
    kinds = {struct.unpack_from("<I", data, offset + i * size)[0] for i in range(count)}
    if 1 not in kinds or kinds & {2, 3}:  # PT_LOAD, PT_DYNAMIC, PT_INTERP
        raise ValueError("a static Linux helper is required")
    if (b"maior " + version.encode() + b"\0" not in data or
            b"<title>Atlas Maior</title>" not in data or b"/app.js" not in data):
        raise ValueError("wrong helper version or missing embedded map")
    return hashlib.sha256(data).hexdigest()


def filename(arch):
    return f"maior-linux-{arch}"


def prebuilt(folder, version):
    manifest = json.loads((folder / "manifest.json").read_text(encoding="utf-8"))
    if not isinstance(manifest, dict) or manifest.get("version") != version:
        raise ValueError("the Linux helpers must match MAIOR_VERSION")
    entries = manifest.get("sha256")
    if not isinstance(entries, dict) or not entries or not entries.keys() <= MACHINES.keys():
        raise ValueError("expected a SHA-256 for each supported Linux architecture")
    images = {}
    for arch, expected in entries.items():
        path = folder / filename(arch)
        if path.is_symlink() or not path.is_file() or path.stat().st_size > MAX_IMAGE:
            raise ValueError(f"invalid {arch} helper")
        data = path.read_bytes()
        if inspect_image(data, arch, version) != expected:
            raise ValueError(f"Linux {arch} helper checksum mismatch")
        images[arch] = data
    return images


def embed(out, images):
    # Eight bytes per integer keeps MSVC's parser and object sizes manageable.
    # No allocation or decoding on startup. The final padding is never sent.
    if not images:
        write_if_changed(out / "linux_images.inc", b"return {};\n")
        return
    chunks = [b"static_assert(std::endian::native == std::endian::little);\n"]
    records = []
    for arch, data in sorted(images.items()):
        sha = hashlib.sha256(data).hexdigest()
        chunks.append(f"alignas(8) static constexpr std::uint64_t {arch}_image[] = {{\n".encode())
        padded = data + bytes(-len(data) % 8)
        for offset in range(0, len(padded), 64):
            words = struct.iter_unpack("<Q", padded[offset:offset + 64])
            chunks.append(b"".join(b"0x%xULL," % word for word, in words) + b"\n")
        chunks.append(b"};\n")
        records.append((f'  {{"{arch}", "{sha}", '
                        f'{{reinterpret_cast<const char*>({arch}_image), {len(data)}}}}},\n').encode())
    chunks.extend([b"static const LinuxImage images[] = {\n", *records, b"};\nreturn images;\n"])
    write_if_changed(out / "linux_images.inc", b"".join(chunks))


def compiler_for(arch):
    prefixes = [arch + "-linux-gnu-"]
    if sys.platform == "linux" and platform.machine() == arch:
        prefixes.append("")
    for prefix in prefixes:
        for suffix in ("", "-16", "-15", "-14"):
            cxx = shutil.which(prefix + "g++" + suffix)
            if not cxx:
                continue
            try:
                def query(flag):
                    return subprocess.check_output([cxx, flag], text=True, timeout=10).strip()
                if query("-dumpmachine").startswith(arch + "-linux-gnu") and int(query("-dumpversion").split(".")[0]) >= 14:
                    return cxx
            except (OSError, ValueError, subprocess.SubprocessError):
                continue
    return None


def build(arch, cxx, args):
    folder = args.out / ("build-" + arch)
    # This child must never try to build the desktop or include SSH binaries recursively.
    # It reuses the outer web build and needs no Node.js, downloads or tests.
    subprocess.run(["cmake", "-S", str(ROOT), "-B", str(folder), "-G", "Ninja",
                    "-DCMAKE_BUILD_TYPE=Release", "-DCMAKE_SYSTEM_NAME=Linux",
                    "-DCMAKE_SYSTEM_PROCESSOR=" + arch, "-DCMAKE_CXX_COMPILER=" + cxx,
                    "-DCMAKE_CXX_SCAN_FOR_MODULES=OFF", "-DCMAKE_EXE_LINKER_FLAGS=-s",
                    "-DMAIOR_BUILD_TESTS=OFF", "-DMAIOR_STATIC=ON", "-DMAIOR_SSH_BUNDLE=OFF",
                    "-DMAIOR_WINDOWS_DESKTOP=OFF", "-DMAIOR_LINUX_DESKTOP=OFF",
                    "-DMAIOR_VERSION=" + args.version, "-DMAIOR_WEB_DIST=" + str(args.web)], check=True)
    jobs = os.environ.get("CMAKE_BUILD_PARALLEL_LEVEL") or str(min(8, os.cpu_count() or 2))
    subprocess.run(["cmake", "--build", str(folder), "--target", "maior", "--parallel", jobs], check=True)
    data = (folder / "src/maior").read_bytes()
    inspect_image(data, arch, args.version)
    return data


def wsl_build(args):
    """Use only a locally installed Ubuntu distribution, never install or update WSL."""
    if not shutil.which("wsl.exe") or args.wsl == "OFF":
        return {}
    raw = subprocess.check_output(["wsl.exe", "--list", "--quiet"], timeout=15)
    names = raw.decode("utf-16le" if b"\x00" in raw else "utf-8", errors="replace").splitlines()
    choices = distributions(names, args.wsl)
    for distro in choices:
        try:
            return build_in_wsl(args, distro)
        except (OSError, ValueError, subprocess.SubprocessError) as error:
            print(f"Warning: Could not use {distro} for Linux helpers. {error}", file=sys.stderr)
    return {}


def distributions(names, selected):
    names = [name.strip() for name in names]
    if selected != "AUTO":
        return [selected] if selected != "OFF" and selected in names else []
    return sorted((name for name in names if re.fullmatch(r"Ubuntu(?:-\d+\.\d+)?", name)),
                  key=lambda name: (name == "Ubuntu", name), reverse=True)


def build_in_wsl(args, distro):
    wsl = ["wsl.exe", "-d", distro, "--exec"]

    def linux_path(path):
        return subprocess.check_output([*wsl, "wslpath", "-a", "-u", str(Path(path).resolve())],
                                       timeout=30, encoding="utf-8").strip()

    work = args.out / "wsl"
    cmd = [*wsl, "python3", "-IB", linux_path(__file__), "--out", linux_path(work),
           "--web", linux_path(args.web), "--version", args.version, "--build-only"]
    if args.toolchain:
        cmd.extend(["--toolchain", linux_path(args.toolchain)])
    subprocess.run(cmd, check=True)
    return prebuilt(work, args.version)


def collect(args):
    if args.prebuilt:
        return prebuilt(Path(args.prebuilt), args.version)
    if args.toolchain:
        os.environ["PATH"] = str(Path(args.toolchain).resolve()) + os.pathsep + os.environ["PATH"]
    images = {}
    if shutil.which("cmake") and shutil.which("ninja"):
        for arch in MACHINES:
            compiler = compiler_for(arch)
            if not compiler:
                continue
            try:
                images[arch] = build(arch, compiler, args)
            except (OSError, ValueError, subprocess.SubprocessError) as error:
                print(f"Warning: Linux {arch} helper build failed. {error}", file=sys.stderr)
    if not images and sys.platform == "win32":
        return wsl_build(args)
    return images


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--version", required=True)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--web", type=Path, required=True)
    parser.add_argument("--mode", choices=("AUTO", "REQUIRED"), default="AUTO")
    parser.add_argument("--prebuilt")
    parser.add_argument("--toolchain")
    parser.add_argument("--wsl", default="AUTO")
    parser.add_argument("--build-only", action="store_true")
    args = parser.parse_args()
    args.out = args.out.resolve()
    args.out.mkdir(parents=True, exist_ok=True)
    args.web = args.web.resolve()
    try:
        images = collect(args)
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        print(f"Warning: Cannot prepare Linux SSH helpers. {error}", file=sys.stderr)
        images = {}
    if args.build_only and not images:
        sys.exit("No usable Linux C++23 toolchain found.")
    if not args.build_only:
        embed(args.out, images)
    if not args.prebuilt:
        checksums = {}
        for arch, data in images.items():
            write_if_changed(args.out / filename(arch), data)
            checksums[arch] = hashlib.sha256(data).hexdigest()
        info = {"version": args.version, "sha256": checksums}
        write_if_changed(args.out / "manifest.json", (json.dumps(info, indent=2) + "\n").encode())
    if not images:
        print("Warning: SSH is disabled in this build. Supply MAIOR_SSH_LINUX_DIR or a Linux "
              "GCC 14+ toolchain with static libraries, CMake and Ninja.", file=sys.stderr)
    else:
        if not args.build_only:
            print(f"Bundled Linux SSH helpers for {args.version}: {', '.join(sorted(images))}")
    missing = MACHINES.keys() - images.keys()
    if args.mode == "REQUIRED" and missing:
        sys.exit(f"Release requires Linux SSH helpers for {', '.join(sorted(missing))}.")
    if images and missing and not args.build_only:
        print(f"Warning: No bundled SSH helper for {', '.join(sorted(missing))}.", file=sys.stderr)


if __name__ == "__main__":
    main()
