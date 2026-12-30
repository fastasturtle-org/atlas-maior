"""Windows metadata for a disposable tree. No volume handle or personal file is opened."""

import _winapi
from contextlib import contextmanager, ExitStack
import ctypes as ct
from ctypes import wintypes as wt
from dataclasses import dataclass
import msvcrt
import os
from pathlib import Path
import tempfile


api = ct.WinDLL("kernel32", use_last_error=True)
api.CreateFileW.argtypes = [wt.LPCWSTR, wt.DWORD, wt.DWORD, wt.LPVOID, wt.DWORD, wt.DWORD, wt.HANDLE]
api.CreateFileW.restype = wt.HANDLE
api.GetCompressedFileSizeW.argtypes = [wt.LPCWSTR, ct.POINTER(wt.DWORD)]
api.GetCompressedFileSizeW.restype = wt.DWORD
READ_ATTRIBUTES = 0x80
LIST_DIRECTORY = 1
OPEN_REPARSE_POINT = 0x00200000
BACKUP_SEMANTICS = 0x02000000
SPARSE = 0x200
COMPRESSED = 0x800
SET_SPARSE = 0x900C4
SET_COMPRESSION = 0x9C040


class HandleInfo(ct.Structure):
    _fields_ = [
        ("attributes", wt.DWORD), ("created", wt.FILETIME), ("accessed", wt.FILETIME),
        ("written", wt.FILETIME), ("volume", wt.DWORD), ("size_high", wt.DWORD),
        ("size_low", wt.DWORD), ("links", wt.DWORD), ("id_high", wt.DWORD), ("id_low", wt.DWORD),
    ]


class FileStandardInfo(ct.Structure):
    _fields_ = [
        ("allocation", ct.c_longlong), ("length", ct.c_longlong), ("links", wt.DWORD),
        ("deleting", ct.c_ubyte), ("directory", ct.c_ubyte),
    ]


@dataclass(frozen=True)
class Entry:
    case: str
    kind: str
    volume: int
    file_id: int
    allocated: int
    logical: int
    stored: int
    links: int


def extended(path):
    return "\\\\?\\" + str(path)


def checked(ok):
    if not ok:
        raise ct.WinError(ct.get_last_error())


@contextmanager
def handle(path, access=READ_ATTRIBUTES, sharing=7):
    raw = api.CreateFileW(extended(path), access, sharing, None, 3,
                          OPEN_REPARSE_POINT | BACKUP_SEMANTICS, None)
    checked(raw != wt.HANDLE(-1).value)
    value = wt.HANDLE(raw)
    try:
        yield value
    finally:
        api.CloseHandle(value)


def file_system(path):
    name = ct.create_unicode_buffer(32)
    with handle(path) as value:
        checked(api.GetVolumeInformationByHandleW(value, None, 0, None, None, None, name, len(name)))
    return name.value


def metadata(path, case):
    info = HandleInfo()
    sizes = FileStandardInfo()
    with handle(path) as value:
        checked(api.GetFileInformationByHandle(value, ct.byref(info)))
        checked(api.GetFileInformationByHandleEx(value, 1, ct.byref(sizes), ct.sizeof(sizes)))
    kind = "J" if case == "junction" else "D" if sizes.directory else "F"
    stored = sizes.allocation
    if kind == "F" and info.attributes & (SPARSE | COMPRESSED):
        high = wt.DWORD()
        ct.set_last_error(0)
        low = api.GetCompressedFileSizeW(extended(path), ct.byref(high))
        checked(low != 0xFFFFFFFF or not ct.get_last_error())
        stored = high.value << 32 | low
    return Entry(case, kind, info.volume, info.id_high << 32 | info.id_low,
                 sizes.allocation, sizes.length, stored, sizes.links)


def special(path, case):
    # Create the sparse stream before extending it. A failed operation
    # never turns the hole into a large allocation on the host.
    compressed = case == "compressed"
    # FSCTL_SET_COMPRESSION requires both read and write on the newly created file.
    with path.open("x+b") as file:
        if compressed:
            file.write(b"A" * (2 * 1024 * 1024))
            file.flush()
            os.fsync(file.fileno())
        returned = wt.DWORD()
        mode = wt.WORD(1)
        ok = api.DeviceIoControl(wt.HANDLE(msvcrt.get_osfhandle(file.fileno())),
                                 SET_COMPRESSION if compressed else SET_SPARSE,
                                 ct.byref(mode) if compressed else None,
                                 ct.sizeof(mode) if compressed else 0,
                                 None, 0, ct.byref(returned), None)
        if not ok:
            return False
        if not compressed:
            file.write(b"begin")
            file.seek(8 * 1024 * 1024)
            file.write(b"end")
    attrs = api.GetFileAttributesW(extended(path))
    return attrs != -1 and bool(attrs & (COMPRESSED if compressed else SPARSE))


@contextmanager
def fixture():
    # Paths and IDs are used only inside this context and in a private pipe.
    scratch = Path(__file__).resolve().parents[2] / "build" / "ntfs-parity"
    scratch.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="maior-ntfs-", dir=scratch) as name, ExitStack() as opened:
        base = Path(name).resolve()
        if file_system(base) != "NTFS":
            raise RuntimeError("The temporary folder must be on NTFS")
        root = base / "fixture"
        branch = root / "scope"
        outside = base / "excluded"
        outside.mkdir()
        (outside / "never-visible.bin").write_bytes(b"X" * 32768)
        root.mkdir()
        branch.mkdir()
        cases = {root: "root", branch: "subtree"}
        skipped = []

        def file(directory, name, size, case):
            path = directory / name
            with open(extended(path), "xb") as target:
                target.write(b"f" * size)
            cases[path] = case
            return path

        file(root, "regular.bin", 12345, "ordinary")
        file(branch, "empty.bin", 0, "empty")
        file(branch, "short.txt", 37, "inline_candidate")
        file(branch, "MiXeD-Case-Ω-日本.bin", 5003, "mixed_case")
        source = file(branch, "data.bin", 64001, "hard_link")
        os.link(source, root / "alias.bin")
        os.link(source, outside / "external.bin")
        cases[root / "alias.bin"] = "hard_link"
        file(branch, "copy.bin", 64001, "independent_copy")

        # The root file is listed first, but "scope" sorts before "scope.zip"
        # as a path component. The first alias also sorts before lowercase names.
        output = file(root, "scope.zip", 98305, "build_links")
        for i in range(8):
            folder = branch / f"bazel-{i:02}"
            folder.mkdir()
            cases[folder] = "build_folder"
            for j in range(64):
                alias = folder / ("Z.bin" if j == 63 else f"artifact-{j:02}.bin")
                os.link(output, alias)
                cases[alias] = "build_links"

        for case in ("sparse", "compressed"):
            path = branch / (case + ".bin")
            if special(path, case):
                cases[path] = case
            else:
                cases[path] = "unsupported"
                skipped.append(case)
        _winapi.CreateJunction(str(outside), str(branch / "junction"))
        cases[branch / "junction"] = "junction"

        current = branch
        for i in range(32):
            current /= f"long-path-{i:02}-12345678"
            os.mkdir(extended(current))
            cases[current] = "deep"
        file(current, "leaf.bin", 1025, "deep")

        locked = branch / "locked"
        locked.mkdir()
        (locked / "invisible.bin").write_bytes(b"y" * 8192)
        cases[locked] = "locked"
        expected = {p: metadata(p, case) for p, case in cases.items()}
        # A sharing violation exercises inaccessible listings without editing
        # ACLs. The directory itself stays visible to its parent.
        opened.enter_context(handle(locked, LIST_DIRECTORY, 0))
        yield base, root, branch, expected, skipped


def timing_tree(base):
    root = base / "timing"
    root.mkdir()
    for i in range(128):
        parent = root / f"d{i:03}"
        parent.mkdir()
        for j in range(32):
            child = parent / str(j)
            child.mkdir()
            for k, size in enumerate((0, 37, 4097)):
                (child / str(k)).write_bytes(b"a" * size)
    return root
