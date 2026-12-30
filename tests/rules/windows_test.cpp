#include <catch2/catch_test_macros.hpp>
#include <set>

#include "rules/builtin.h"
#include "rules/entities.h"
#include "rules/matcher.h"
#include "rules/rule_trees.h"

namespace maior::rules {
namespace {

using test::rule_of;
using test::rule_tree;

const os::WindowsRulePaths kPaths{.profile = "C:/Accounts/Example",
                                  .local = "D:/Données locales",
                                  .roaming = "E:/Профиль/Настройки",
                                  .temp = "F:/Work Area/Temp/",
                                  .windows = "W:/Operating System/",
                                  .system = "W:/Operating System/System32",
                                  .system_x86 = "W:/Operating System/SysWOW64",
                                  .program_files = "P:/Applications",
                                  .program_files_x86 = "Q:/Outils (x86)",
                                  .program_data = "R:/Shared Data",
                                  .user_programs = "P:/Personal Apps"};

std::shared_ptr<const RuleSet> windows_rules(const os::WindowsRulePaths& paths = kPaths,
                                             std::string_view user = {}) {
  std::vector<SourceFile> files;
  if (!user.empty()) files.push_back({.name = "mine.toml", .text = std::string(user)});
  auto catalog = std::make_shared<Catalog>(load_catalog(builtin_sources(), files));
  REQUIRE(catalog->errors.empty());
  std::vector<LoadError> errors;
  auto set = RuleSet::compile(catalog, {}, "Z:/Shell Home", errors, paths);
  REQUIRE(errors.empty());
  return set;
}

TEST_CASE("Windows descriptions follow the known folders and only match the specified kind",
          "[rules][windows]") {
  const auto set = windows_rules();
  const auto& groups = set->catalog().groups;
  REQUIRE(groups.size() == 5);
  REQUIRE(groups.front().id == "windows");
  std::set<std::string> missing;
  for (const Rule& rule : groups.front().rules) {
    missing.insert(rule.id);
    CHECK(rule.label == Label::automatic);
    if (rule.entity) CHECK(rule.entity->probe == Probe::none);
  }
  const auto check = [&](std::string_view root, std::string path, std::string id) {
    CAPTURE(root, path, id);
    const bool folder = path.ends_with('/');
    const auto tree = rule_tree(root, {path});
    const auto index = match(tree, set);
    CHECK(rule_of(*index, tree, path) == "windows/" + id);
    missing.erase(id);
    if (folder) {
      path.pop_back();
    } else {
      path += '/';
    }
    const auto wrong_kind = rule_tree(root, {path});
    CHECK(rule_of(*match(wrong_kind, set), wrong_kind, path).empty());
  };
  constexpr auto local = "d:/DONNÉES LOCALES";
  check("w:/", "HiberFil.SYS", "hibernation-file");
  check("W:/", "pagefile.sys", "paging-file");
  check("W:/", "swapfile.sys", "swap-file");
  check("P:/", "applications/", "program-files");
  check("q:/", "OUTILS (X86)/", "program-files-x86");
  check("R:/", "Shared Data/", "program-data");
  check("R:/Shared Data", "_Bazel/", "bazel-output");
  check("W:/", "Operating System/", "windows");
  check("W:/Operating System", "SYSTEM32/", "system");
  check("W:/Operating System", "SysWOW64/", "system-x86");
  check("W:/Operating System", "Installer/", "installer");
  check("W:/Operating System", "WinSxS/", "component-store");
  check("W:/Operating System", "Temp/", "system-temp");
  check("W:/Operating System", "SoftwareDistribution/Download/", "update-downloads");
  check("F:/Work Area", "temp/", "user-temp");
  check(local, "TEMP/", "user-temp");
  check(local, "Packages/", "app-packages");
  check("P:/", "Personal Apps/", "user-programs");
  check("C:/Accounts/Example", ".nuget/packages/", "nuget-packages");
  check("f:/work area/temp", "NuGetScratch/", "nuget-scratch");
  check("F:/Work Area/Temp", "msi42.LOG", "installer-log");
  check(local, "CrashDumps/", "crash-dumps");
  check(local, "NuGet/v3-cache/", "nuget-cache");
  check(local, "NPM-Cache/", "npm-cache");
  check(local, "npm-cache/_logs/", "npm-logs");
  check(local, "pnpm/store/", "pnpm-store");
  check(local, "pip/Cache/", "pip-cache");
  check(local, "uv/cache/", "uv-cache");
  check(local, "go-build/", "go-build");
  check(local, "NVIDIA/dxCACHE/", "nvidia-shaders");
  check(local, "nvidia/GLCache/", "nvidia-shaders");
  check(local, "GOOGLE/Chrome/User Data/", "chrome-data");
  check(local, "Microsoft/EDGE/User data/", "edge-data");
  check(local, "JetBrains/", "jetbrains-local");
  check(local, "JetBrains/IntelliJIdea2027.1/", "ide-system");
  check(local, "JETBRAINS/PyCharm2025.3/log/", "ide-logs");
  check("e:/профиль/настройки", "JetBrains/Rider2026.1/", "ide-settings");
  check(local, "JetBrains/Toolbox/", "toolbox");
  check(local, "JetBrains/Toolbox/logs/", "toolbox-logs");
  check(local, "JetBrains/IntelliJServer/", "intellij-server");
  check(local, "JetBrains/IntelliJServer/workspaces/0123456789abcdef/", "intellij-workspace");
  check(local, "JetBrains/IntelliJServer/instances/0123456789abcdef/", "intellij-instance");
  check(local, "Docker/WSL/", "docker-wsl");
  check(local, "Docker/wsl/disk/docker_data.vhdx", "docker-disk");
  check(local, "Docker/vm-data/DockerDesktop.vhdx", "docker-disk");
  check(local, "Docker/log/vm/init.log", "docker-log");
  check(local, "Packages/Example.Distro_0123456789abc/LocalState/ext4.vhdx", "wsl-disk");
  check(local, "wsl/{00112233-4455-6677-8899-aabbccddeeff}/EXT4.VHDX", "wsl-disk");
  CHECK(missing.empty());

  const auto deep = rule_tree("D:/Données locales/JetBrains/IntelliJIdea2027.1", {"log/idea.log"});
  const auto index = match(deep, set);
  CHECK(rule_of(*index, deep, "") == "windows/ide-system");
  CHECK(rule_of(*index, deep, "log") == "windows/ide-logs");
}

TEST_CASE("Windows descriptions leave the profile and look-alikes alone", "[rules][windows]") {
  const auto set = windows_rules();
  for (const auto* root : {"Z:/Shell Home", "C:/Accounts/Example", "C:/Accounts/Other"}) {
    CAPTURE(root);
    const auto copy =
        rule_tree(root, {"AppData/Local/npm-cache/", "AppData/Local/Temp/NuGetScratch/",
                         "AppData/Roaming/JetBrains/Rider2026.1/", "ext4.vhdx"});
    CHECK(match(copy, set)->matches().empty());
  }
  const auto local =
      rule_tree(kPaths.local,
                {"Temp/MSI42.log", "Temp/NuGetScratch/", "Other/npm-cache/", "pip/Caches/",
                 "JetBrains/Unknown2026.1/log/", "JetBrains/IntelliJServerCopy/instances/12345678/",
                 "Docker/docker_data.vhdx", "Docker/wsl/disk/other.vhdx", "Docker.raw",
                 "Packages/App/LocalState/ext4.vhdx", "Packages/App_123/LocalState/ext4.vhdx",
                 "Packages/App_0123456789abc/LocalState/other.vhdx", "wsl/example/ext4.vhdx",
                 "other/LocalState/ext4.vhdx"});
  const auto local_matches = match(local, set);
  CHECK(local_matches->matches().size() == 4);
  CHECK(rule_of(*local_matches, local, "Temp") == "windows/user-temp");
  CHECK(rule_of(*local_matches, local, "Packages") == "windows/app-packages");
  CHECK(rule_of(*local_matches, local, "JetBrains") == "windows/jetbrains-local");
  CHECK(rule_of(*local_matches, local, "Docker/wsl") == "windows/docker-wsl");
  const auto temp = rule_tree("F:/Work Area/Temp", {"msi.log", "setup.log", "nested/MSI42.log",
                                                    "NuGetScratchCopy/", "sample.tmp"});
  const auto temp_matches = match(temp, set);
  CHECK(temp_matches->matches().size() == 1);
  CHECK(rule_of(*temp_matches, temp, "") == "windows/user-temp");
  const auto shell = rule_tree("Z:/Shell Home", {".nuget/packages/", ".m2/repository/"});
  const auto index = match(shell, set);
  CHECK(rule_of(*index, shell, ".nuget/packages").empty());
  CHECK(rule_of(*index, shell, ".m2/repository") == "developer-tools/m2-repository");
}

TEST_CASE("Local AppData descriptions preserve the specific child and its name",
          "[rules][windows]") {
  const auto set = windows_rules();
  const auto copy =
      rule_tree(kPaths.local, {"Other/NVIDIA/DXCache/", "NVIDIA/GLCache-old/", "NVIDIA/Other/",
                               "Google/Chrome Beta/User Data/", "Microsoft/Edge Dev/User Data/",
                               "Projects/Google/Chrome/User Data/", "Edge/User Data/",
                               "Microsoft/Edge/User Data.old/", "JetBrainsCopy/Toolbox/",
                               "Backup/JetBrains/IntelliJIdea2027.1/", "Docker/wsl-old/"});
  CHECK(match(copy, set)->matches().empty());
  const auto tree = rule_tree(
      kPaths.local, {"JetBrains/IntelliJIdea2027.1/log/idea.log",
                     "JetBrains/IntelliJServer/workspaces/0123456789abcdef/data",
                     "Docker/wsl/disk/docker_data.vhdx", "NVIDIA/DXCache/example.bin",
                     "Google/Chrome/User Data/Default/", "Microsoft/Edge/User Data/Profile 1/"});
  const auto index = match(tree, set);
  CHECK(rule_of(*index, tree, "JetBrains") == "windows/jetbrains-local");
  CHECK(rule_of(*index, tree, "JetBrains/IntelliJIdea2027.1") == "windows/ide-system");
  CHECK(rule_of(*index, tree, "JetBrains/IntelliJIdea2027.1/log") == "windows/ide-logs");
  CHECK(rule_of(*index, tree, "Docker/wsl") == "windows/docker-wsl");
  CHECK(rule_of(*index, tree, "Docker/wsl/disk/docker_data.vhdx") == "windows/docker-disk");
  CHECK(rule_of(*index, tree, "NVIDIA").empty());
  CHECK(rule_of(*index, tree, "NVIDIA/DXCache/example.bin").empty());
  const auto entities = name_places(*index, tree);
  CHECK(entities->probed == 0);
  for (const auto* path :
       {"JetBrains", "JetBrains/IntelliJIdea2027.1", "Docker/wsl", "NVIDIA/DXCache",
        "Google/Chrome/User Data", "Microsoft/Edge/User Data"}) {
    CAPTURE(path);
    CHECK_FALSE(entities->find(test::at(tree, path)));
  }
  const auto workspace = test::at(tree, "JetBrains/IntelliJServer/workspaces/0123456789abcdef");
  REQUIRE(entities->find(workspace));
  CHECK(entities->find(workspace)->name == "IntelliJ Server workspace");
}

TEST_CASE("system descriptions use the installed Windows copy and actual known folders",
          "[rules][windows]") {
  const auto set = windows_rules();
  for (const auto* drive : {"W:/", "C:/", "P:/", "Q:/", "R:/"}) {
    CAPTURE(drive);
    const auto copy =
        rule_tree(drive, {"old_pc/Operating System/Installer/", "old_pc/Windows/System32/",
                          "old_pc/hiberfil.sys", "hiberfil.sys.backup", "Tools/swapfile.sys",
                          "Program Files (x86)/", "Program Files/", "Tools/Outils (x86)/",
                          "Outils (x86) old/", "ProgramData/_bazel/", "Temp/", "Project/Temp/"});
    CHECK(match(copy, set)->matches().empty());
  }
  const auto other =
      rule_tree("Q:/", {"hiberfil.sys", "pagefile.sys", "swapfile.sys",
                        "Operating System/System32/", "applications/", "Shared Data/"});
  CHECK(match(other, set)->matches().empty());
  const auto tree = rule_tree("R:/Shared Data", {"_bazel/123/", "copy/_bazel/", "_bazel_old/"});
  const auto index = match(tree, set);
  CHECK(index->matches().size() == 2);
  CHECK(rule_of(*index, tree, "") == "windows/program-data");
  CHECK(rule_of(*index, tree, "_bazel") == "windows/bazel-output");
  CHECK(tree.name(test::at(tree, "_bazel")) == "_bazel");
  CHECK(name_places(*index, tree)->probed == 0);
}

TEST_CASE("one unavailable Windows root does not invalidate unrelated descriptions",
          "[rules][windows]") {
  auto paths = kPaths;
  paths.program_files_x86.clear();
  paths.system.clear();
  paths.windows = "Relative";
  const auto set = windows_rules(paths);
  CHECK_FALSE(set->find("windows/hibernation-file"));
  CHECK_FALSE(set->find("windows/installer"));
  CHECK_FALSE(set->find("windows/program-files-x86"));
  CHECK_FALSE(set->find("windows/system"));
  CHECK(set->find("windows/program-files"));
  CHECK(set->find("windows/system-x86"));
  CHECK(set->find("windows/user-temp"));
}

TEST_CASE("temporary files use validated account paths without labelling the profile",
          "[rules][windows]") {
  for (auto temp : {"", "/", "D:/", "D:relative", "relative", "D:/Any/*", "D:/Folder/../Other",
                    "//server/share", "D:/bad:stream", "D:/bad\\component", "C:/Accounts",
                    "C:/Accounts/Example", "D:/Données locales", "W:/OPERATING SYSTEM/"}) {
    CAPTURE(temp);
    auto paths = kPaths;
    paths.temp = temp;
    const auto set = windows_rules(paths);
    CHECK_FALSE(set->find("windows/nuget-scratch"));
    const auto tree = rule_tree(paths.local, {"Temp/", "Project/Temp/", "Projects/"});
    const auto index = match(tree, set);
    CHECK(index->matches().size() == 1);
    CHECK(rule_of(*index, tree, "Temp") == "windows/user-temp");
    const auto user = rule_tree("C:/", {"Accounts/Example/Document.txt"});
    CHECK(match(user, set)->matches().empty());
  }
  auto paths = kPaths;
  paths.local.clear();
  const auto temp_only = windows_rules(paths);
  const auto temp = rule_tree("F:/Work Area/Temp", {"NuGetScratch/", "MSI01.log", "ordinary.log"});
  const auto matches = match(temp, temp_only);
  CHECK(rule_of(*matches, temp, "") == "windows/user-temp");
  CHECK(rule_of(*matches, temp, "NuGetScratch") == "windows/nuget-scratch");
  CHECK(rule_of(*matches, temp, "MSI01.log") == "windows/installer-log");
  CHECK(rule_of(*matches, temp, "ordinary.log").empty());
}

TEST_CASE("the Windows known folder APIs bind descriptions to the active installation",
          "[rules][windows]") {
  // Query only the OS location strings. Every tree entry here is synthetic.
  const auto locations = os::windows_rule_paths();
  REQUIRE(locations.windows.size() > 3);
  REQUIRE_FALSE(locations.program_files.empty());
  REQUIRE_FALSE(locations.program_files_x86.empty());
  const auto set = windows_rules(locations);
  const auto drive = rule_tree(locations.windows.substr(0, 3), {"hiberfil.sys"});
  CHECK(rule_of(*match(drive, set), drive, "hiberfil.sys") == "windows/hibernation-file");
  const auto programs = rule_tree(locations.program_files_x86, {"Example/"});
  CHECK(rule_of(*match(programs, set), programs, "") == "windows/program-files-x86");
  if (!locations.local.empty()) {
    const auto local = rule_tree(locations.local, {"Temp/"});
    CHECK(rule_of(*match(local, set), local, "Temp") == "windows/user-temp");
  }
}

TEST_CASE("an ordinary Windows installation recognizes its drive and descendants from any root",
          "[rules][windows]") {
  const os::WindowsRulePaths locations{.local = "S:/Users/Example/AppData/Local",
                                       .temp = "s:/users/example/AppData/Local/TEMP/",
                                       .windows = "S:/Windows",
                                       .program_files = "S:/Program Files",
                                       .program_files_x86 = "S:/Program Files (x86)"};
  const auto set = windows_rules(locations);
  const auto tree = rule_tree("s:/", {"HIBERFIL.sys", "Program Files/", "Program Files (x86)/",
                                      "Users/Example/AppData/Local/Temp/NuGetScratch/"});
  const auto index = match(tree, set);
  CHECK(index->matches().size() == 5);
  CHECK(rule_of(*index, tree, "HIBERFIL.sys") == "windows/hibernation-file");
  CHECK(rule_of(*index, tree, "Program Files (x86)") == "windows/program-files-x86");
  CHECK(rule_of(*index, tree, "Users/Example/AppData/Local/Temp") == "windows/user-temp");
  const auto single = rule_tree("s:/PROGRAM FILES (X86)", {"Example/Temp/"});
  const auto focused = match(single, set);
  CHECK(focused->matches().size() == 1);
  CHECK(rule_of(*focused, single, "") == "windows/program-files-x86");
}

TEST_CASE("IntelliJ Server identifiers have captions without reading the workspace",
          "[rules][windows]") {
  const auto tree = rule_tree(kPaths.local + "/JetBrains",
                              {"IntelliJServer/workspaces/0123456789abcdef/file",
                               "IntelliJServer/instances/0123456789abcdef/file",
                               "IntelliJIdea2027.1/log/idea.log", "Toolbox/logs/toolbox.log"});
  const auto index = match(tree, windows_rules());
  const auto entities = name_places(*index, tree);
  CHECK(entities->probed == 0);
  const auto workspace = test::at(tree, "IntelliJServer/workspaces/0123456789abcdef");
  const auto instance = test::at(tree, "IntelliJServer/instances/0123456789abcdef");
  REQUIRE(entities->find(workspace));
  REQUIRE(entities->find(instance));
  CHECK(entities->find(workspace)->name == "IntelliJ Server workspace");
  CHECK(entities->find(instance)->name == "IntelliJ Server instance");
  CHECK(tree.name(workspace) == "0123456789abcdef");
  CHECK_FALSE(entities->find(test::at(tree, "IntelliJIdea2027.1")));
  CHECK_FALSE(entities->find(test::at(tree, "Toolbox")));
}

TEST_CASE("missing Windows folders never expand into a guess or a wildcard", "[rules][windows]") {
  for (const auto* root : {"", "/", "D:/", "relative", "D:/Accounts/*", "D:/Profiles/../Other"}) {
    CAPTURE(root);
    const auto set = windows_rules({.local = root, .roaming = kPaths.roaming});
    CHECK_FALSE(set->find("windows/npm-cache"));
    CHECK_FALSE(set->find("windows/installer-log"));
    CHECK_FALSE(set->find("windows/nuget-packages"));
    CHECK(set->find("windows/ide-settings"));
  }
}

TEST_CASE("a user path stays literal beside the same built-in Windows template",
          "[rules][windows]") {
  const auto set = windows_rules(kPaths, R"([group]
id = "custom"
title = "Custom"
[[rule]]
id = "npm"
title = "Other location"
path = "~/AppData/Local/npm-cache"
explain = "A user-defined path."
)");
  const auto home =
      rule_tree("Z:/Shell Home", {"AppData/Local/npm-cache/", "AppData/Local/NPM-CACHE/"});
  const auto index = match(home, set);
  CHECK(rule_of(*index, home, "AppData/Local/npm-cache") == "custom/npm");
  CHECK(rule_of(*index, home, "AppData/Local/NPM-CACHE").empty());
  const auto local = rule_tree(kPaths.local, {"npm-cache/"});
  CHECK(rule_of(*match(local, set), local, "npm-cache") == "windows/npm-cache");
}

TEST_CASE("a user replacement of the Windows group keeps the user's HOME", "[rules][windows]") {
  const auto set = windows_rules(kPaths, R"([group]
id = "windows"
title = "Personal group"
[[rule]]
id = "mine"
title = "Local folder"
path = "~/AppData/Local/npm-cache"
explain = "A user-defined path."
)");
  const auto home = rule_tree("Z:/Shell Home", {"AppData/Local/npm-cache/"});
  CHECK(rule_of(*match(home, set), home, "AppData/Local/npm-cache") == "windows/mine");
  const auto local = rule_tree(kPaths.local, {"npm-cache/"});
  CHECK(match(local, set)->matches().empty());
}

}  // namespace
}  // namespace maior::rules
