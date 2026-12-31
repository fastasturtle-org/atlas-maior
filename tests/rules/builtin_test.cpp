#include "rules/builtin.h"

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <set>

#include "rules/catalog.h"
#include "rules/matcher.h"
#include "rules/rule_trees.h"
#include "support/system.h"

namespace maior::rules {
namespace {

using test::rule_of;
using test::rule_tree;

constexpr std::string_view kHome = "/Users/me";

const tree::Tree& home_tree() {
  static const tree::Tree tree = rule_tree(
      kHome,
      {"Library/Caches/com.app.x/f", "Library/Caches/Homebrew/b", "Library/Caches/pip/p",
       "Library/Caches/Yarn/y", "Library/Caches/pypoetry/p", "Library/Caches/uv/u",
       "Library/Caches/JetBrains/IntelliJIdea2025.3/index/i",
       "Library/Caches/JetBrains/IntelliJIdea2025.3/index/node_modules/x",
       "Library/Caches/JetBrains/IdeaIC2024.1/x", "Library/Caches/JetBrains/IntelliJ-Bazel/x",
       "Library/Caches/JetBrains/IntelliJ-Bazel2025.1/x", "Library/Caches/JetBrains/Toolbox/x",
       "Library/Logs/Some App/l", "Library/Logs/JetBrains/l", "Library/Logs/x.log",
       ".Trash/old.pdf", ".local/share/Trash/old.txt", "Library/Application Support/Some App/db",
       "Library/Application Support/MobileSync/Backup/b",
       "Library/Application Support/JetBrains/IntelliJIdea2025.3/options/o",
       "Library/Application Support/JetBrains/Toolbox/apps/a", "Library/Containers/com.x/d",
       "Library/Group Containers/g.x/d",
       "Library/Containers/com.docker.docker/Data/vms/0/data/Docker.raw=1000",
       "Library/Developer/Xcode/DerivedData/App-x/d", "Library/Developer/Xcode/Archives/a",
       "Library/Developer/Xcode/iOS DeviceSupport/17.0/s",
       "Library/Developer/Xcode/watchOS DeviceSupport/10.0/s",
       "Library/Developer/CoreSimulator/Devices/d", "Library/pnpm/store/v3/x", "Desktop/.DS_Store",
       ".m2/repository/org/x.jar", ".m2/settings.xml", ".npm/_cacache/x", ".cache/uv/x",
       ".cache/other/x", ".gradle/caches/x", ".gradle/wrapper/dists/g/x", "go/pkg/mod/x",
       ".cargo/registry/x",
       // Projects.
       "dev/web/package.json", "dev/web/node_modules/a/index.js", "dev/web/dist/app.js",
       "dev/web/.next/x", "dev/loose/node_modules/x", "dev/loose/dist/x", "dev/tool/Cargo.toml",
       "dev/tool/target/debug/x", "dev/mvn/pom.xml", "dev/mvn/target/classes/x",
       "dev/lone/target/x", "dev/cpp/build/release/CMakeCache.txt", "dev/cpp/build/release/x.o",
       "dev/cpp/build/notes.txt", "dev/insource/CMakeLists.txt", "dev/insource/CMakeCache.txt",
       "dev/insource/main.c", "dev/repo/testData/mvn/pom.xml", "dev/repo/testData/mvn/target/x",
       "dev/gr/build.gradle.kts", "dev/gr/settings.gradle.kts", "dev/gr/build/x",
       "dev/gr/.gradle/x", "dev/plain/build/x", "dev/plain/out/x", "dev/py/.venv/pyvenv.cfg",
       "dev/py/venv/x", "dev/py/__pycache__/m.pyc", "dev/py/.git/HEAD",
       "dev/repo/testData/py/__pycache__/m.pyc", "settings.gradle",
       "Library/Logs/DiagnosticReports/app.ips",
       // The monorepo.
       "work/ij/.idea/x", "work/ij/intellij.idea.community.main.iml", "work/ij/out/production/x",
       "work/ij/platform/out/x", "work/other/out/x", "work/ult/.ultimate.root.marker",
       "work/ult/out/classes/x", "work/ult/community/.idea/x",
       "work/ult/community/intellij.idea.community.main.iml", "work/ult/community/out/x",
       "work/ult/plugins/p/testData/out/x", "work/ij/java/testData/out/x",
       "work/both/.ultimate.root.marker", "work/both/intellij.idea.community.main.iml",
       "work/both/out/x"});
  return tree;
}

const Index& home_index() {
  static const std::shared_ptr<const Index> index = match(home_tree(), test::builtin_rules(kHome));
  return *index;
}

std::string at(std::string_view below) { return rule_of(home_index(), home_tree(), below); }

TEST_CASE("the built-in files load without errors", "[rules][macos]") {
  MAIOR_ONLY_MACOS();
  const auto set = test::builtin_rules(kHome);
  std::set<std::string> groups;
  for (const Group& group : set->catalog().groups) groups.insert(group.id);
  CHECK(groups == std::set<std::string>{"macos", "developer-tools", "claude", "jetbrains",
                                        "jetbrains-internal"});
  const auto jetbrains = std::ranges::find(set->catalog().groups, "jetbrains", &Group::id);
  CHECK(jetbrains->draft);
  const auto internal = std::ranges::find(set->catalog().groups, "jetbrains-internal", &Group::id);
  CHECK(internal->draft);
}

TEST_CASE("the built-in files of Linux load without errors", "[rules][linux]") {
  MAIOR_ONLY_LINUX();
  const auto set = test::builtin_rules(kHome);
  std::set<std::string> groups;
  for (const Group& group : set->catalog().groups) groups.insert(group.id);
  CHECK(groups == std::set<std::string>{"linux", "developer-tools", "claude", "jetbrains",
                                        "jetbrains-internal"});
  CHECK(at(".local/share/Trash") == "linux/trash");
  CHECK(at(".cache/other") == "developer-tools/tool-cache");
}

TEST_CASE("Linux system locations use absolute paths even in a narrower scan", "[rules][linux]") {
  MAIOR_ONLY_LINUX();
  const auto rules = test::builtin_rules();
  const auto system = rule_tree(
      "/", {"swapfile", "swap.img", "usr/lib/firmware/device.bin", "usr/lib/modules/kernel/",
            "usr/share/doc/", "opt/app/", "var/tmp/", "var/log/journal/", "var/lib/kdump/",
            "var/lib/snapd/seed/seed.yaml", "var/lib/snapd/snaps/app.snap", "var/lib/dpkg/status",
            "var/lib/apt/lists/", "var/cache/apt/archives/package.deb",
            "home/me/.cache/go-build/"});
  const auto index = match(system, rules);
  const auto rule = [&](std::string_view path) { return rule_of(*index, system, path); };
  CHECK(rule("swapfile") == "linux/swap-file");
  CHECK(rule("swap.img") == "linux/swap-file");
  CHECK(rule("usr") == "linux/usr");
  CHECK(rule("usr/lib") == "linux/libraries");
  CHECK(rule("usr/lib/firmware") == "linux/firmware");
  CHECK(rule("usr/lib/modules") == "linux/kernel-modules");
  CHECK(rule("usr/share") == "linux/shared-data");
  CHECK(rule("opt") == "linux/opt");
  CHECK(rule("var") == "linux/var");
  CHECK(rule("var/tmp") == "linux/var-tmp");
  CHECK(rule("var/log/journal") == "linux/journal");
  CHECK(rule("var/lib/kdump") == "linux/kdump");
  CHECK(rule("var/lib/snapd/seed") == "linux/snap-seed");
  CHECK(rule("var/lib/snapd/snaps") == "linux/snaps");
  CHECK(rule("var/lib/dpkg") == "linux/dpkg");
  CHECK(rule("var/lib/apt") == "linux/apt");
  CHECK(rule("var/lib/apt/lists") == "linux/apt-lists");
  CHECK(rule("var/cache/apt/archives") == "linux/apt-archives");
  CHECK(rule("home/me/.cache/go-build") == "linux/go-build");

  const auto apt = rule_tree("/var/lib/apt", {"lists/packages", "lists.old/backup"});
  const auto narrow = match(apt, rules);
  CHECK(rule_of(*narrow, apt, "") == "linux/apt");
  CHECK(rule_of(*narrow, apt, "lists") == "linux/apt-lists");
  CHECK(rule_of(*narrow, apt, "lists.old").empty());
}

TEST_CASE("Linux application folders retain more specific tool descriptions", "[rules][linux]") {
  MAIOR_ONLY_LINUX();
  const auto home = rule_tree(
      "/home/me", {".local/share/containers/storage/", ".local/share/pnpm/store/",
                   ".local/share/uv/python/", ".rustup/toolchains/", ".cargo/registry/",
                   ".cache/go-build/", ".cache/tracker3/", ".cache/google-chrome/",
                   ".config/google-chrome/", ".vscode-server/extensions/",
                   ".vscode-server/cli/servers/", ".config/JetBrains/IntelliJIdea2025.3/",
                   ".local/share/JetBrains/IntelliJIdea2025.3/", ".local/share/JetBrains/Toolbox/",
                   ".cache/JetBrains/", ".cache/uv/", ".cache/other/"});
  const auto index = match(home, test::builtin_rules());
  const auto rule = [&](std::string_view path) { return rule_of(*index, home, path); };
  CHECK(rule(".local/share/containers/storage") == "linux/container-storage");
  CHECK(rule(".local/share/pnpm/store") == "linux/pnpm-store");
  CHECK(rule(".local/share/uv/python") == "linux/uv-python");
  CHECK(rule(".rustup/toolchains") == "linux/rust-toolchains");
  CHECK(rule(".cargo/registry") == "developer-tools/cargo-registry");
  CHECK(rule(".cache/go-build") == "linux/go-build");
  CHECK(rule(".cache/tracker3") == "linux/tracker");
  CHECK(rule(".cache/google-chrome") == "linux/chrome-cache");
  CHECK(rule(".config/google-chrome") == "linux/chrome-data");
  CHECK(rule(".vscode-server") == "linux/vscode-server");
  CHECK(rule(".vscode-server/extensions") == "linux/vscode-extensions");
  CHECK(rule(".vscode-server/cli/servers") == "linux/vscode-servers");
  CHECK(rule(".config/JetBrains") == "linux/jetbrains-settings");
  CHECK(rule(".local/share/JetBrains") == "linux/jetbrains-data");
  CHECK(rule(".config/JetBrains/IntelliJIdea2025.3") == "jetbrains/ide-config");
  CHECK(rule(".local/share/JetBrains/IntelliJIdea2025.3") == "jetbrains/ide-plugins");
  CHECK(rule(".local/share/JetBrains/Toolbox") == "jetbrains/toolbox");
  CHECK(rule(".cache/JetBrains") == "jetbrains/caches-root");
  CHECK(rule(".cache/uv") == "developer-tools/uv-cache");
  CHECK(rule(".cache/other") == "developer-tools/tool-cache");
}

TEST_CASE("Linux rules reject lookalikes, wrong kinds and copies in projects", "[rules][linux]") {
  MAIOR_ONLY_LINUX();
  const auto rules = test::builtin_rules();
  const auto system = rule_tree("/", {"swapfile/", "swap.img/", "swapfile.bak", "SWAPFILE",
                                      "usr/lib/firmware", "var/log/Journal/", "var/lib/apt",
                                      "home/other/.cache/go-build/", "home/me/.vscode-server"});
  const auto index = match(system, rules);
  for (const auto path : {"swapfile", "swap.img", "swapfile.bak", "SWAPFILE", "usr/lib/firmware",
                          "var/log/Journal", "var/lib/apt", "home/other/.cache/go-build",
                          "home/me/.vscode-server"}) {
    CAPTURE(path);
    CHECK(rule_of(*index, system, path).empty());
  }
  const auto copy = rule_tree(
      "/home/me/work/project",
      {".git/HEAD", "swapfile", "swap.img", "usr/lib/modules/", "var/lib/apt/lists/",
       "var/cache/apt/archives/", "opt/", ".cache/tracker3/", ".local/share/containers/storage/",
       ".config/JetBrains/", ".vscode-server/extensions/", ".rustup/toolchains/"});
  const auto project = match(copy, rules);
  CHECK(rule_of(*project, copy, "") == "developer-tools/git-checkout");
  CHECK(rule_of(*project, copy, ".git") == "developer-tools/git");
  CHECK(project->matches().size() == 2);
}

TEST_CASE("the built-in groups come in the order of precedence ties", "[rules]") {
  // Kept in a variable: MSVC does not extend the life of a temporary in a range-for (P2718).
  const auto set = test::builtin_rules(kHome);
  std::vector<std::string> groups;
  for (const Group& group : set->catalog().groups) {
    groups.push_back(group.id);
  }
  REQUIRE_FALSE(groups.empty());
  CHECK((groups.front() == "macos" || groups.front() == "linux" || groups.front() == "windows"));
  groups.erase(groups.begin());
  CHECK(groups ==
        std::vector<std::string>{"developer-tools", "claude", "jetbrains", "jetbrains-internal"});
}

TEST_CASE("rules of one item per folder have no title of their own", "[rules][macos]") {
  MAIOR_ONLY_MACOS();
  const auto set = test::builtin_rules(kHome);
  const auto untitled = [&](std::string_view id) {
    return set->rule(*set->find(id)).source->untitled;
  };
  CHECK(untitled("macos/app-cache"));
  CHECK(untitled("macos/app-logs"));
  CHECK(untitled("developer-tools/tool-cache"));
  CHECK_FALSE(untitled("macos/library-caches"));
  // Lists of rules name them by the rule of the folder above.
  CHECK(set->rule(*set->find("macos/app-cache")).source->title == "App caches (per user)");
  CHECK(set->rule(*set->find("macos/app-logs")).source->title == "App logs");
  CHECK(set->rule(*set->find("developer-tools/tool-cache")).source->title ==
        "Command-line tool caches");
}

TEST_CASE("macOS rules", "[rules][macos]") {
  MAIOR_ONLY_MACOS();
  CHECK(at("Library/Caches") == "macos/library-caches");
  CHECK(at("Library/Caches/com.app.x") == "macos/app-cache");
  CHECK(at("Library/Logs") == "macos/library-logs");
  CHECK(at("Library/Logs/Some App") == "macos/app-logs");
  CHECK(at("Library/Logs/x.log") == "macos/app-logs");
  // Crash reports are distinct from general application logs.
  CHECK(at("Library/Logs/DiagnosticReports") == "macos/diagnostic-reports");
  CHECK(at(".Trash") == "macos/trash");
  CHECK(at("Library/Application Support") == "macos/application-support");
  CHECK(at("Library/Application Support/MobileSync/Backup") == "macos/ios-backups");
  CHECK(at("Library/Containers") == "macos/containers");
  CHECK(at("Library/Group Containers") == "macos/containers");
  CHECK(at("Library/Developer/Xcode/DerivedData") == "macos/derived-data");
  CHECK(home_index().rules().rule(*home_index().rules().find("macos/derived-data")).source->label ==
        Label::both);
  CHECK(at("Library/Developer/Xcode/Archives") == "macos/xcode-archives");
  CHECK(at("Library/Developer/Xcode/iOS DeviceSupport") == "macos/device-support");
  CHECK(at("Library/Developer/Xcode/watchOS DeviceSupport") == "macos/device-support");
  CHECK(at("Library/Developer/CoreSimulator") == "macos/core-simulator");
  CHECK(at("Desktop/.DS_Store") == "macos/ds-store");

  const tree::Tree system =
      rule_tree("/private/var", {"folders/ab/cd123/T/x", "folders/ab/cd123/C/x", "tmp/y"});
  const auto index = match(system, test::builtin_rules(kHome));
  CHECK(rule_of(*index, system, "folders") == "macos/var-folders");
  CHECK(rule_of(*index, system, "folders/ab/cd123/T") == "macos/var-folders-temp");
  CHECK(rule_of(*index, system, "folders/ab/cd123/C").empty());
}

TEST_CASE("developer tool rules", "[rules]") {
  CHECK(at("dev/web/node_modules") == "developer-tools/node-modules");
  CHECK(at("dev/loose/node_modules").empty());
  CHECK(at("dev/py/.git") == "developer-tools/git");
  CHECK(at("dev/tool/target") == "developer-tools/cargo-target");
  CHECK(at("dev/mvn/target") == "developer-tools/maven-target");
  CHECK(at("dev/lone/target").empty());
  // Test data of a project is in git, not build output.
  CHECK(at("dev/repo/testData/mvn/target").empty());
  CHECK(at("dev/cpp/build/release") == "developer-tools/cmake-build");
  CHECK(at("dev/cpp/build").empty());
  // A build in the source folder: the folder is the project, not a build.
  CHECK(at("dev/insource").empty());
  CHECK(at("dev/gr/build") == "developer-tools/gradle-build");
  CHECK(at("dev/gr/.gradle") == "developer-tools/gradle-project-cache");
  CHECK(at("dev/plain/build").empty());
  CHECK(at("dev/plain/out").empty());
  CHECK(at(".gradle/caches") == "developer-tools/gradle-caches");
  CHECK(at(".gradle/wrapper/dists") == "developer-tools/gradle-wrapper");
  CHECK(at(".m2") == "developer-tools/maven-home");
  CHECK(at(".m2/repository") == "developer-tools/m2-repository");
  CHECK(at("dev/web/.next") == "developer-tools/next-build");
  CHECK(at("dev/web/dist") == "developer-tools/js-dist");
  CHECK(at("dev/loose/dist").empty());
  CHECK(at(".npm") == "developer-tools/npm-cache");
  CHECK(at("Library/pnpm/store") == "developer-tools/pnpm-store");
  CHECK(at("Library/Caches/Yarn") == "developer-tools/yarn-cache");
  CHECK(at(".cache") == "developer-tools/dot-cache");
  CHECK(at(".cache/other") == "developer-tools/tool-cache");
  CHECK(at(".cache/uv") == "developer-tools/uv-cache");
  CHECK(at("Library/Caches/uv") == "developer-tools/uv-cache");
  CHECK(at("Library/Caches/pip") == "developer-tools/pip-cache");
  CHECK(at("Library/Caches/pypoetry") == "developer-tools/poetry-cache");
  CHECK(at("dev/py/__pycache__") == "developer-tools/pycache");
  CHECK(at("dev/repo/testData/py/__pycache__").empty());
  // A stray settings.gradle in the home folder does not make ~/.gradle a project cache.
  CHECK(at(".gradle").empty());
  CHECK(at("dev/py/.venv") == "developer-tools/venv");
  CHECK(at("dev/py/venv").empty());
  CHECK(at("Library/Caches/Homebrew") == "developer-tools/homebrew-cache");
  CHECK(at("go/pkg/mod") == "developer-tools/go-modules");
  CHECK(at(".cargo/registry") == "developer-tools/cargo-registry");
  CHECK(at("Library/Containers/com.docker.docker/Data/vms/0/data/Docker.raw") ==
        "developer-tools/docker-disk");

  const tree::Tree checkouts =
      rule_tree(kHome, {"w/app/.git/HEAD", "w/app/node_modules/x/a.js", "w/app/package.json",
                        "w/wt/.git", "w/plain/src/a.c", "dotfiles/.git/HEAD", "w/empty/.git/",
                        "w/junk/.git/config", "w/junk/src/a.c"});
  const auto in_checkouts = match(checkouts, test::builtin_rules(kHome));
  CHECK(rule_of(*in_checkouts, checkouts, "w/app") == "developer-tools/git-checkout");
  CHECK(rule_of(*in_checkouts, checkouts, "w/app/.git") == "developer-tools/git");
  CHECK(rule_of(*in_checkouts, checkouts, "w/app/node_modules") == "developer-tools/node-modules");
  // A worktree has a file .git.
  CHECK(rule_of(*in_checkouts, checkouts, "w/wt") == "developer-tools/git-checkout");
  CHECK(rule_of(*in_checkouts, checkouts, "w/plain").empty());
  CHECK(rule_of(*in_checkouts, checkouts, "w").empty());
  // A folder .git without HEAD (empty, or junk) makes no checkout.
  CHECK(rule_of(*in_checkouts, checkouts, "w/empty").empty());
  CHECK(rule_of(*in_checkouts, checkouts, "w/junk").empty());
  // Right in the home folder too.
  CHECK(rule_of(*in_checkouts, checkouts, "dotfiles") == "developer-tools/git-checkout");
  // A stray empty .git in the home folder does not make the home folder a checkout.
  const tree::Tree stray = rule_tree(kHome, {".git/", "w/a.c"});
  CHECK(rule_of(*match(stray, test::builtin_rules(kHome)), stray, "").empty());
  const tree::Tree home_repo = rule_tree(kHome, {".git/HEAD", "w/a.c"});
  CHECK(rule_of(*match(home_repo, test::builtin_rules(kHome)), home_repo, "") ==
        "developer-tools/git-checkout");
  // The set stays alive while its rule is read.
  const auto set = test::builtin_rules(kHome);
  const auto checkout = set->find("developer-tools/git-checkout");
  REQUIRE(checkout);
  const CompiledRule& rule = set->rule(*checkout);
  CHECK(rule.source->label == Label::name);
  CHECK(std::ranges::any_of(in_checkouts->places(), [&](const Match& place) {
    return in_checkouts->rules().rule(place.rule).id == "developer-tools/git-checkout";
  }));

  const tree::Tree bazel = rule_tree("/private/var/tmp", {"_bazel_me/abc/x", "other/x"});
  const auto index = match(bazel, test::builtin_rules(kHome));
  CHECK(rule_of(*index, bazel, "_bazel_me") == "developer-tools/bazel-output");
  CHECK(rule_of(*index, bazel, "other").empty());
}

TEST_CASE("JetBrains rules", "[rules]") {
  CHECK(at("Library/Caches/JetBrains") == "jetbrains/caches-root");
  CHECK(at("Library/Caches/JetBrains/IntelliJIdea2025.3") == "jetbrains/ide-system");
  CHECK(at("Library/Caches/JetBrains/IdeaIC2024.1") == "jetbrains/ide-system");
  CHECK(at("Library/Caches/JetBrains/IntelliJ-Bazel").empty());
  CHECK(at("Library/Caches/JetBrains/Toolbox") == "jetbrains/toolbox");
  CHECK(at("Library/Application Support/JetBrains/IntelliJIdea2025.3") == "jetbrains/ide-config");
  CHECK(at("Library/Application Support/JetBrains/Toolbox") == "jetbrains/toolbox");
  CHECK(at("Library/Logs/JetBrains") == "jetbrains/ide-logs");
  CHECK(at("work/ij/out") == "jetbrains/community-out");
  CHECK(at("work/ult/out") == "jetbrains-internal/monorepo-out");
  CHECK(at("work/ult/community/out") == "jetbrains/community-out");
  // Both markers: the monorepo rule decides, although its group comes later.
  CHECK(at("work/both/out") == "jetbrains-internal/monorepo-out");
  // Test data in the checkout is in git: only the output at the root of a checkout counts.
  CHECK(at("work/ij/platform/out").empty());
  CHECK(at("work/ult/plugins/p/testData/out").empty());
  CHECK(at("work/ij/java/testData/out").empty());
  CHECK(at("work/other/out").empty());
}

TEST_CASE("a group and its recognized subfolders all appear in the list", "[rules]") {
  const Index& index = home_index();
  const tree::Tree& tree = home_tree();
  std::set<std::string> listed;
  for (const Match& place : index.places()) listed.insert(tree.path(tree::NodeRef(place.node)));
  CHECK(listed.size() == index.matches().size());
  CHECK(listed.contains("/Users/me/.m2"));
  CHECK(listed.contains("/Users/me/.m2/repository"));
  CHECK(listed.contains("/Users/me/Library/Caches/JetBrains/IntelliJIdea2025.3"));
  CHECK(listed.contains("/Users/me/Library/Caches/JetBrains/IntelliJIdea2025.3/index"));
  CHECK(listed.contains("/Users/me/Library/Caches/JetBrains"));
  CHECK(listed.contains("/Users/me/dev/py/.git"));
}

}  // namespace
}  // namespace maior::rules
