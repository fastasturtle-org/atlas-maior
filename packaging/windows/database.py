"""Read the Windows package inventory without invoking Windows Installer actions."""

import ctypes
from pathlib import Path
import struct
import subprocess
import tempfile

from installer import msi


def stream(path, name):
    # msilib exposes table records but lacks MsiRecordReadStream. Open the
    # database read-only through the native API and copy just the named stream.
    api = ctypes.WinDLL("msi")
    handles = []

    def checked(status):
        if status:
            raise ctypes.WinError(status)

    def handle(function, *args):
        value = ctypes.c_uint()
        checked(function(*args, ctypes.byref(value)))
        handles.append(value)
        return value

    try:
        db = handle(api.MsiOpenDatabaseW, str(path), None)
        query = "SELECT `Data` FROM `_Streams` WHERE `Name` = ?"
        view = handle(api.MsiDatabaseOpenViewW, db, query)
        parameter = api.MsiCreateRecord(1)
        handles.append(parameter)
        checked(api.MsiRecordSetStringW(parameter, 1, name))
        checked(api.MsiViewExecute(view, parameter))
        record = handle(api.MsiViewFetch, view)
        count = ctypes.c_uint(api.MsiRecordDataSize(record, 1))
        if not 0 < count.value <= 128 * 1024 * 1024:
            raise ValueError("Invalid MSI stream size")
        buf = ctypes.create_string_buffer(count.value)
        checked(api.MsiRecordReadStream(record, 1, buf, ctypes.byref(count)))
        return buf.raw[:count.value]
    finally:
        for value in reversed(handles):
            api.MsiCloseHandle(value)


def records(db, table):
    view = db.OpenView(f"SELECT * FROM `{table}`")
    try:
        view.Execute(None)
        columns = view.GetColumnInfo(msi.MSICOLINFO_NAMES)
        keys = [columns.GetString(i + 1) for i in range(columns.GetFieldCount())]
        rows = []
        while True:
            row = view.Fetch()
            if not row:
                return rows
            view.Modify(msi.MSIMODIFY_VALIDATE, row)
            if len(rows) >= 512:
                raise ValueError("Unexpected MSI table size")
            rows.append({key: row.GetString(i + 1) for i, key in enumerate(keys)})
    finally:
        view.Close()


def by_key(rows, key, value):
    return {row[key]: row[value] for row in rows}


class Package:
    def __init__(self, path):
        self.path = path
        db = msi.OpenDatabase(str(path), msi.MSIDBOPEN_READONLY)
        summary = db.GetSummaryInformation(0)
        self.platform = summary.GetProperty(msi.PID_TEMPLATE)
        if isinstance(self.platform, bytes):
            self.platform = self.platform.decode("ascii")
        self.flags = summary.GetProperty(msi.PID_WORDCOUNT)
        self.package_code = summary.GetProperty(msi.PID_REVNUMBER)
        view = db.OpenView("SELECT `Name` FROM `_Streams`")
        view.Execute(None)
        self.streams = set()
        while item := view.Fetch():
            self.streams.add(item.GetString(1))
            if len(self.streams) > 16:
                raise ValueError("Unexpected MSI stream count")
        view.Close()
        self.properties = by_key(records(db, "Property"), "Property", "Value")
        self.version = tuple(map(int, self.properties["ProductVersion"].split(".")))
        for table in ("Component", "Directory", "File", "Feature", "FeatureComponents", "Media",
                      "InstallExecuteSequence", "InstallUISequence", "CustomAction", "Registry",
                      "AppSearch", "RegLocator", "Shortcut", "CheckBox", "Dialog", "Control",
                      "ControlEvent", "Upgrade", "Environment", "LaunchCondition", "RemoveFile"):
            setattr(self, table, records(db, table))

    def directory(self, key):
        rows = {r["Directory"]: r for r in self.Directory}
        parts = []
        while key not in {"DesktopFolder", "ProgramMenuFolder", "LocalAppDataFolder"}:
            if len(parts) >= len(rows):
                raise ValueError("Cyclic MSI directory reference")
            row = rows[key]
            parts.insert(0, row["DefaultDir"].split("|")[-1])
            key = row["Directory_Parent"]
        return "/".join([key, *parts])

    def upgrades(self, installed):
        result = []
        for row in self.Upgrade:
            if row["UpgradeCode"] != installed.properties["UpgradeCode"]:
                continue
            lower = tuple(map(int, row["VersionMin"].split("."))) if row["VersionMin"] else None
            upper = tuple(map(int, row["VersionMax"].split("."))) if row["VersionMax"] else None
            options = int(row["Attributes"])
            if lower and (installed.version < lower or (installed.version == lower and not options & 256)):
                continue
            if upper and (installed.version > upper or (installed.version == upper and not options & 512)):
                continue
            result.append((row["ActionProperty"], bool(options & 2)))
        return result


def inspect_payload(data, version, require):
    """Check MSI identity and embedded cabinet names before using the system expander."""
    from build import check_pe, payload
    from installer import product_version

    # Whether a helper is required comes from this checkout, never from package input.
    names = {
        key: ("licenses/" if folder == "Licenses" else "") + name.split("|")[-1]
        for key, folder, name, _ in payload(Path())
    }
    with tempfile.TemporaryDirectory(prefix="maior-msi-") as directory:
        root = Path(directory)
        path = root / "input.msi"
        path.write_bytes(data)
        package = Package(path)
        fields = package.properties
        require(package.platform == "x64;1033" and package.flags == 10 and
                fields["ProductName"] == "Atlas Maior" and fields["AtlasVersion"] == version and
                fields["ProductVersion"] == product_version(version) and "ALLUSERS" not in fields and
                not package.CustomAction, "unexpected MSI metadata")
        require(package.directory("AtlasFolder") == "LocalAppDataFolder/Programs/Atlas Maior" and
                package.directory("Licenses") == "LocalAppDataFolder/Programs/Atlas Maior/licenses",
                "unexpected MSI destination")
        require(package.streams == {"AtlasMaior.cab", "Icon.AtlasMaior.ico", "\x05SummaryInformation"}
                and len(package.Media) == 1 and package.Media[0]["Cabinet"] == "#AtlasMaior.cab",
                "unexpected MSI signing or stream inventory")
        if "Ntfs" in names:
            require("Ntfs" in {r["File"] for r in package.File}, "MSI lacks required NTFS helper")
        require(len(package.File) == len(names) and {r["File"] for r in package.File} == set(names),
                "unexpected MSI file list")
        directories = by_key(package.Component, "Component", "Directory_")
        files = sorted(package.File, key=lambda row: int(row["Sequence"]))
        cab = stream(path, "AtlasMaior.cab")
        # No chained cabinets, reserved data, extra members or untrusted extraction paths.
        start, = struct.unpack_from("<I", cab, 16)
        members, flags = struct.unpack_from("<HH", cab, 28)
        require(cab[:4] == b"MSCF" and members == len(files) and not flags and
                sum(int(r["FileSize"]) for r in files) <= 128 * 1024 * 1024,
                "unexpected cabinet header")
        for index, row in enumerate(files, 1):
            key = row["File"]
            folder = "Licenses" if names[key].startswith("licenses/") else "AtlasFolder"
            end = cab.index(0, start + 16)
            size, = struct.unpack_from("<I", cab, start)
            require(row["FileName"].split("|")[-1] == names[key].split("/")[-1] and
                    directories[row["Component_"]] == folder and int(row["Sequence"]) == index and
                    cab[start+16:end] == key.encode() and size == int(row["FileSize"]),
                    "unexpected MSI file or cabinet entry")
            start = end + 1
        cabinet = root / "input.cab"
        cabinet.write_bytes(cab)
        destination = root / "contents"
        destination.mkdir()
        system = ctypes.create_unicode_buffer(32768)
        require(0 < ctypes.WinDLL("kernel32").GetSystemDirectoryW(system, len(system)) < len(system),
                "Windows system folder unavailable")
        subprocess.run([Path(system.value) / "expand.exe", cabinet, "-F:*", destination],
                       check=True, timeout=30, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                       creationflags=subprocess.CREATE_NO_WINDOW)
        require({f.name for f in destination.iterdir()} == set(names), "missing cabinet files")
        result = {}
        for row in files:
            path = destination / row["File"]
            name = names[row["File"]]
            require(path.is_file() and path.stat().st_size == int(row["FileSize"]),
                    "changed cabinet file")
            result[name] = check_pe(path, name != "maior.exe") if name.endswith(".exe") else path.read_bytes()
        return result
