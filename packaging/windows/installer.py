"""Author a per-user Windows Installer database using the Windows CPython binding."""

import re
import uuid

try:
    import msilib as msi
    from msilib import add_data, schema, sequence
except ImportError:
    raise SystemExit("Use 64-bit Windows CPython 3.9–3.12 with msilib, for example py -3.12.")


PRODUCT = "Atlas Maior"
UPGRADE = uuid.UUID("04b8bfe8-c977-47d7-82a1-464f606d4876")
SETUP_KEY = r"Software\Atlas Maior\Installer"
CABINET = "AtlasMaior.cab"
ICON = "AtlasMaior.ico"
X64_USER_KEY = 256 | 4  # 64-bit component with an HKCU registry key path
NO_ELEVATION_COMPRESSED = 8 | 2


def product_version(version):
    """MSI compares only major.minor.build. Give each patch 100 ordered values."""
    number = r"(0|[1-9][0-9]*)"
    match = re.fullmatch(r"\.".join([number] * 3) + r"(?:-(alpha|beta|rc)\.([1-9][0-9]*))?", version)
    if not match:
        raise ValueError("Expected major.minor.patch with optional -alpha.N, -beta.N or -rc.N")
    major, minor, patch = (int(value) for value in match.groups()[:3])
    if major > 255 or minor > 255 or patch > 654:
        raise ValueError("The package version exceeds the MSI version range")
    stage, serial = match.groups()[3:]
    rank = 99
    if stage:
        offset, limit = {"alpha": (0, 49), "beta": (49, 25), "rc": (74, 24)}[stage]
        if int(serial) > limit:
            raise ValueError(f"{stage} sequence must be between 1 and {limit}")
        rank = offset + int(serial)
    return f"{major}.{minor}.{patch * 100 + rank}"


def guid(name=None):
    value = uuid.uuid5(UPGRADE, name) if name else UPGRADE
    return "{" + str(value).upper() + "}"


def setup_dialog(db):
    add_data(db, "TextStyle", [
        ("Body", "Segoe UI", 9, None, 0),
        ("Heading", "Segoe UI", 13, None, 1),
    ])
    add_data(db, "CheckBox", [("DESKTOPSHORTCUT", "1")])
    dialog = msi.Dialog(db, "Setup", 50, 50, 350, 190, 3, "[ProductName] Setup", "Desktop", "Install", "Cancel")
    dialog.text("Title", 14, 12, 322, 20, 3, r"{\Heading}Install Atlas Maior [AtlasVersion]")
    dialog.text("Account", 14, 40, 322, 28, 3,
                "Install for this account in your local Programs folder. Open Atlas Maior from Start "
                "or run maior in a new terminal.")
    dialog.text("Runtime", 14, 75, 322, 32, 3,
                "The map window requires Microsoft Edge WebView2 Evergreen. Offline, use the x64 standalone "
                "runtime installer. The command line works without WebView2.")
    dialog.checkbox("Desktop", 14, 117, 322, 18, 3, "DESKTOPSHORTCUT",
                    "Create a &desktop shortcut", "Install")
    dialog.line("Separator", 0, 146, 350, 1)
    dialog.pushbutton("Install", 192, 157, 68, 20, 3, "&Install", "Cancel").event("EndDialog", "Return")
    dialog.pushbutton("Cancel", 268, 157, 68, 20, 3, "Cancel", "Desktop").event("EndDialog", "Exit")


def actions(db):
    # Check related products before launch conditions. Ask for the desktop
    # choice before CostFinalize evaluates the shortcut component condition.
    common = [
        ("FindRelatedProducts", "NOT Installed", 200),
        ("LaunchConditions", None, 300),
        ("AppSearch", None, 400),
        ("CostInitialize", None, 800),
        ("FileCost", None, 900),
        ("CostFinalize", None, 1000),
    ]
    add_data(db, "InstallUISequence", common + [
        ("Setup", "NOT Installed", 700),
        ("ExecuteAction", None, 1300),
    ])
    standard = {
        "InstallValidate", "InstallInitialize", "ProcessComponents", "UnpublishFeatures",
        "RemoveRegistryValues", "RemoveShortcuts", "RemoveEnvironmentStrings", "RemoveFiles",
        "RemoveFolders", "CreateFolders", "InstallFiles", "CreateShortcuts", "WriteRegistryValues",
        "WriteEnvironmentStrings", "RegisterUser", "RegisterProduct", "PublishFeatures",
        "PublishProduct", "InstallFinalize",
    }
    # Early removal includes the old product in rollback and replaces even
    # executables whose Windows file version is the same across alphas.
    add_data(db, "InstallExecuteSequence", common + [
        ("RemoveExistingProducts", "PREVIOUSVERSIONS", 1525),
        *(row for row in sequence.InstallExecuteSequence if row[0] in standard),
    ])


def component(db, name, directory, condition=None):
    marker = "Marker_" + name
    add_data(db, "Component", [(name, guid("component:" + name), directory, X64_USER_KEY, condition, marker)])
    add_data(db, "Registry", [(marker, 1, SETUP_KEY, name, "1", name)])
    add_data(db, "FeatureComponents", [("Main", name)])


def author(path, version, files, icon):
    """Create one new MSI in a private staging directory."""
    if not msi.Win64:
        raise RuntimeError("The Windows installer needs a 64-bit Python interpreter")
    if path.exists():
        raise FileExistsError(path)
    numeric = product_version(version)
    db = msi.init_database(str(path), schema, PRODUCT, guid("product:" + version), numeric, PRODUCT)
    summary = db.GetSummaryInformation(4)
    summary.SetProperty(msi.PID_TEMPLATE, "x64;1033")
    summary.SetProperty(msi.PID_PAGECOUNT, 500)
    summary.SetProperty(msi.PID_WORDCOUNT, NO_ELEVATION_COMPRESSED)
    summary.SetProperty(msi.PID_SUBJECT, f"{PRODUCT} {version}")
    summary.Persist()
    add_data(db, "Property", [
        ("UpgradeCode", guid()), ("AtlasVersion", version), ("DefaultUIFont", "Body"),
        ("ARPPRODUCTICON", ICON), ("ARPNOMODIFY", "1"), ("ARPNOREPAIR", "1"),
        ("SecureCustomProperties", "PREVIOUSVERSIONS;NEWERFOUND;DESKTOPSHORTCUT"),
    ])
    add_data(db, "Upgrade", [
        (guid(), None, numeric, None, 0, None, "PREVIOUSVERSIONS"),
        (guid(), numeric, None, None, 2 | 256, None, "NEWERFOUND"),
    ])
    add_data(db, "LaunchCondition", [
        ("VersionNT64 AND NOT ALLUSERS", "Install Atlas Maior for the current user on 64-bit Windows."),
        ("Installed OR NOT NEWERFOUND", "A newer version of Atlas Maior is already installed."),
    ])
    add_data(db, "Directory", [
        ("TARGETDIR", None, "SourceDir"),
        ("LocalAppDataFolder", "TARGETDIR", "."),
        ("LocalPrograms", "LocalAppDataFolder", "Programs"),
        ("AtlasFolder", "LocalPrograms", "ATLASM~1|Atlas Maior"),
        ("Licenses", "AtlasFolder", "licenses"),
        ("ProgramMenuFolder", "TARGETDIR", "."),
        ("DesktopFolder", "TARGETDIR", "."),
    ])
    add_data(db, "Feature", [("Main", None, PRODUCT, None, 0, 1, None, 8)])
    add_data(db, "Icon", [(ICON, msi.Binary(str(icon)))])
    cabinet = []
    for index, (key, folder, name, source) in enumerate(files, 1):
        component(db, key, folder)
        cabinet.append((str(source), key))
        file_version = version.partition("-")[0] + ".0" if key == "Window" else None
        language = "1033" if file_version else None
        add_data(db, "File", [(key, key, name, source.stat().st_size, file_version, language, 512, index)])
    cab = path.parent / CABINET
    msi.FCICreate(str(cab), cabinet)
    add_data(db, "Media", [(1, len(files), None, "#" + CABINET, None, None)])
    msi.add_stream(db, CABINET, str(cab))
    add_data(db, "Environment", [("CommandPath", "=-Path", "[~];[AtlasFolder]", "Command")])
    add_data(db, "RemoveFile", [
        ("EmptyLicenses", "ProjectLicense", None, "Licenses", 2),
        ("EmptyApp", "Window", None, "AtlasFolder", 2),
    ])
    # Keep a previous opt-in without adding shortcuts to other accounts.
    add_data(db, "RegLocator", [("DesktopMarker", 1, SETUP_KEY, "Desktop", 16 | 2)])
    add_data(db, "AppSearch", [("DESKTOPSHORTCUT", "DesktopMarker")])
    component(db, "Desktop", "AtlasFolder", 'DESKTOPSHORTCUT = "1"')
    for name, folder, owner in [("Start", "ProgramMenuFolder", "Window"), ("Desktop", "DesktopFolder", "Desktop")]:
        add_data(db, "Shortcut", [
            (name, folder, "ATLASM~1|Atlas Maior", owner, "[#Window]", None,
             "Open a disk map", None, ICON, 0, 1, "AtlasFolder"),
        ])
    setup_dialog(db)
    actions(db)
    db.Commit()
