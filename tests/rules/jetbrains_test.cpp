#include <catch2/catch_test_macros.hpp>
#include <map>
#include <set>
#include <string>

#include "rules/entities.h"
#include "rules/matcher.h"
#include "rules/rule_trees.h"

namespace maior::rules {
namespace {

using test::at;
using test::rule_of;
using test::rule_tree;

constexpr std::string_view kBazelHash = "e7a3bc70d1c2b3a4e7a3bc70d1c2b3a4";
constexpr std::string_view kGoneHash = "7390ca68d1c2b3a47390ca68d1c2b3a4";

// The files that the probes read, by the folder name of the place; the paths that exist.
struct FakeDisk {
  std::map<std::string, std::string, std::less<>> files;
  std::vector<std::string> existing;

  ProbeIo io(const tree::Tree& tree) {
    return ProbeIo{
        .read_head = [this, &tree](tree::NodeRef place, std::string_view)
            -> std::expected<std::string, std::error_code> {
          const auto found = files.find(tree.name(place));
          if (found == files.end()) {
            return std::unexpected(std::make_error_code(std::errc::no_such_file_or_directory));
          }
          return found->second;
        },
        .exists = [this](std::string_view path) -> std::optional<bool> {
          return std::ranges::contains(existing, path);
        },
    };
  }
};

struct Home {
  std::string root;
  tree::Tree tree;
  std::shared_ptr<const Index> index;
  std::shared_ptr<const Entities> entities;

  Home(std::string_view home, std::string_view caches, std::string_view support,
       std::string_view config, FakeDisk& disk)
      : root(home),
        tree(rule_tree(home,
                       {
                           std::string(caches) + "/MonorepoBazel/" + std::string(kBazelHash) +
                               "/DO_NOT_BUILD_HERE",
                           std::string(caches) + "/MonorepoBazel/" + std::string(kGoneHash) +
                               "/DO_NOT_BUILD_HERE",
                           std::string(caches) + "/MonorepoBazel/install/abc/x",
                           std::string(caches) + "/MonorepoBazel/cache/repos/v1/x",
                           std::string(caches) + "/monorepo-bazel-cache/ac/x",
                           std::string(caches) + "/monorepo-bazelisk/bazelisk-1.29.0-darwin-arm64",
                           std::string(caches) + "/monorepo-tools/accio/0.76.0/accio",
                           std::string(caches) + "/IntelliJIdea2027.1/index/x=4000",
                           std::string(caches) + "/IntelliJIdea2027.1/caches/x",
                           std::string(caches) + "/IntelliJIdea2027.1/acp-agents/x",
                           std::string(caches) + "/IntelliJIdea2027.1/LocalHistory/x",
                           std::string(caches) + "/IntelliJIdea2027.1/tmp/x",
                           std::string(caches) + "/JetBrainsGo/acp-agents/x",
                           std::string(caches) + "/JetBrainsClient271.4368/x",
                           std::string(caches) + "/Toolbox/backup=500",
                           std::string(support) + "/Toolbox/apps=300",
                           std::string(config) + "/IntelliJIdea2026.3/options/x",
                           std::string(config) + "/IntelliJIdea2027.1/options/x",
                           ".cache/accio/cd38fad379161183/meta.json",
                           ".cache/accio/store/v1/x",
                           ".cache/accio/barrier-of-16chr/x",
                           ".cache/accio/history/v2/x",
                           "work/ult/.ultimate.root.marker",
                           "work/ult/out/dev-run/jar-cache/v2/x",
                           "work/ult/out/classes/x",
                           "work/ult/system/idea/x",
                           "work/ult/test-system/x",
                           "work/ult/config/idea/x",
                       })),
        index(match(tree, test::builtin_rules(home))) {
    const ProbeIo io = disk.io(tree);
    entities = name_places(*index, tree, &io);
  }

  std::string rule(std::string_view below) const { return rule_of(*index, tree, below); }
  std::string name(std::string_view below) const {
    const NamedPlace* place = entities->find(at(tree, below));
    return place == nullptr ? std::string() : place->name;
  }
};

FakeDisk disk_of(std::string_view home) {
  const std::string h(home);
  return FakeDisk{
      .files = {{std::string(kBazelHash), h + "/work/ult/wt1\n"},
                {std::string(kGoneHash), h + "/work/ult/old\n"},
                {"cd38fad379161183", "{\n  \"root\": \"" + h + "/work/ult/main\",\n  \"head\": "}},
      .existing = {h + "/work/ult/wt1", h + "/work/ult/main"},
  };
}

void check_home(const Home& home, std::string_view caches, std::string_view support,
                std::string_view config) {
  const std::string c(caches);
  const std::string bazel = c + "/MonorepoBazel/";
  CHECK(home.rule(c) == "jetbrains/caches-root");
  CHECK(home.name(c + "/MonorepoBazel") == "Monorepo Bazel folder");
  CHECK(home.rule(bazel + std::string(kBazelHash)) == "jetbrains-internal/monorepo-bazel-output");
  CHECK(home.name(bazel + std::string(kBazelHash)) == "Bazel output · wt1");
  CHECK(home.name(bazel + std::string(kGoneHash)) == "Bazel output · old (checkout is gone)");
  CHECK_FALSE(home.rule(bazel + std::string(kBazelHash)).empty());
  CHECK(home.rule(bazel + "install") == "jetbrains-internal/monorepo-bazel-install");
  CHECK_FALSE(home.rule(bazel + "install").empty());
  CHECK(home.rule(bazel + "cache") == "jetbrains-internal/monorepo-bazel-repo-cache");
  CHECK_FALSE(home.rule(bazel + "cache").empty());
  CHECK(home.rule(c + "/monorepo-bazel-cache") == "jetbrains-internal/monorepo-bazel-disk-cache");
  CHECK(home.name(c + "/monorepo-bazel-cache") == "Bazel disk cache · monorepo");
  CHECK_FALSE(home.rule(c + "/monorepo-bazelisk").empty());
  CHECK_FALSE(home.rule(c + "/monorepo-tools/accio/0.76.0").empty());
  CHECK_FALSE(home.rule(c + "/JetBrainsClient271.4368").empty());
  CHECK_FALSE(home.rule(".cache/accio/history").empty());
  // A 16-character folder without meta.json is no index.
  CHECK(home.rule(".cache/accio/barrier-of-16chr") != "jetbrains-internal/accio-index");
  CHECK(home.name(c + "/monorepo-tools") == "Monorepo tool downloads");
  // A version folder has no title of its own; lists name it by the folder above.
  const auto set = test::builtin_rules("/Users/me");
  const CompiledRule& version = set->rule(*set->find("jetbrains-internal/monorepo-tool-version"));
  CHECK(version.source->untitled);
  CHECK(version.source->title == "Monorepo tool downloads");
  CHECK(home.rule(c + "/monorepo-tools/accio/0.76.0") ==
        "jetbrains-internal/monorepo-tool-version");

  const std::string ide = c + "/IntelliJIdea2027.1";
  CHECK(home.name(ide) == "IntelliJ IDEA 2027.1 · system");
  CHECK_FALSE(home.rule(ide).empty());
  CHECK_FALSE(home.rule(ide + "/index").empty());
  CHECK_FALSE(home.rule(ide + "/caches").empty());
  CHECK(home.rule(ide + "/acp-agents") == "jetbrains/ide-agents");
  CHECK_FALSE(home.rule(ide + "/LocalHistory").empty());
  CHECK(home.rule(ide + "/tmp").empty());
  CHECK(home.name(c + "/JetBrainsGo") == "JetBrainsGo · system");
  CHECK(home.rule(c + "/JetBrainsGo/acp-agents") == "jetbrains/ide-agents");
  CHECK(home.rule(c + "/JetBrainsClient271.4368") == "jetbrains/thin-client");
  CHECK(home.name(c + "/JetBrainsClient271.4368") == "JetBrains Client 271.4368 · system");

  const NamedPlace* toolbox = home.entities->find(at(home.tree, c + "/Toolbox"));
  REQUIRE(toolbox != nullptr);
  CHECK(home.entities->thing(*toolbox).total == 800);
  CHECK(home.entities->thing(*toolbox).places == 2);
  CHECK(home.name(std::string(support) + "/Toolbox") == "Toolbox");

  const std::string settings = std::string(config) + "/IntelliJIdea2026.3";
  CHECK(home.rule(settings) == "jetbrains/ide-config");
  CHECK(home.name(settings) == "IntelliJ IDEA 2026.3 · settings");
  const NamedPlace* old = home.entities->find(at(home.tree, settings));
  const NamedPlace* now =
      home.entities->find(at(home.tree, std::string(config) + "/IntelliJIdea2027.1"));
  REQUIRE(old != nullptr);
  REQUIRE(now != nullptr);
  CHECK(home.entities->thing(*old).family == "IntelliJ IDEA settings");
  CHECK(home.entities->thing(*now).family == "IntelliJ IDEA settings");
  CHECK_FALSE(home.rule(settings).empty());

  CHECK(home.name(".cache/accio") == "accio data");
  CHECK(home.name(".cache/accio/cd38fad379161183") == "accio index · main");
  CHECK_FALSE(home.rule(".cache/accio/cd38fad379161183").empty());
  CHECK(home.rule(".cache/accio/store") == "jetbrains-internal/accio-store");
  CHECK(home.rule(".cache/accio/history") == "jetbrains-internal/accio-history");

  CHECK(home.name("work/ult/out") == "Build output · ult");
  CHECK(home.rule("work/ult/out/dev-run/jar-cache") == "jetbrains-internal/dev-jar-cache");
  CHECK(home.rule("work/ult/system") == "jetbrains-internal/monorepo-sandbox");
  CHECK(home.rule("work/ult/test-system") == "jetbrains-internal/monorepo-sandbox");
  CHECK_FALSE(home.rule("work/ult/config").empty());
}

TEST_CASE("JetBrains named places on macOS paths", "[rules][jetbrains]") {
  FakeDisk disk = disk_of("/Users/me");
  const Home home("/Users/me", "Library/Caches/JetBrains", "Library/Application Support/JetBrains",
                  "Library/Application Support/JetBrains", disk);
  check_home(home, "Library/Caches/JetBrains", "Library/Application Support/JetBrains",
             "Library/Application Support/JetBrains");
}

TEST_CASE("JetBrains named places on Linux paths", "[rules][jetbrains]") {
  FakeDisk disk = disk_of("/home/me");
  const Home home("/home/me", ".cache/JetBrains", ".local/share/JetBrains", ".config/JetBrains",
                  disk);
  check_home(home, ".cache/JetBrains", ".local/share/JetBrains", ".config/JetBrains");
}

TEST_CASE("IDE CLI and Code Engine", "[rules][jetbrains]") {
  const tree::Tree tree = rule_tree(
      "/Users/me",
      {
          "Library/Application Support/idecli/state.json",
          "Library/Application Support/idecli/fsp/shards/31425cfa332ba307/rocks/x=7000",
          "Library/Application Support/JetBrains/CodeEngine/services/goland-server/1.2.3/bundle/x",
          "Library/Application Support/JetBrains/CodeEngine/services/goland-server/data/x",
          "Library/Application Support/JetBrains/CodeEngine/downloads/ab12.part",
      });
  const auto index = match(tree, test::builtin_rules("/Users/me"));
  const auto entities = name_places(*index, tree);
  const auto rule = [&](std::string_view below) { return rule_of(*index, tree, below); };
  const auto name = [&](std::string_view below) {
    const NamedPlace* place = entities->find(at(tree, below));
    return place == nullptr ? std::string() : place->name;
  };
  CHECK(name("Library/Application Support/idecli") == "IDE CLI");
  CHECK(name("Library/Application Support/idecli/fsp/shards") == "IDE CLI search index");
  CHECK(rule("Library/Application Support/idecli/fsp/shards/31425cfa332ba307") ==
        "jetbrains-internal/idecli-shard");
  CHECK(name("Library/Application Support/JetBrains/CodeEngine") ==
        "Code Engine (IDE CLI backends)");
  CHECK(rule("Library/Application Support/JetBrains/CodeEngine/services/goland-server/1.2.3") ==
        "jetbrains-internal/code-engine-backend");
  CHECK(rule("Library/Application Support/JetBrains/CodeEngine/services/goland-server/data") ==
        "jetbrains-internal/code-engine-service-data");
  CHECK(rule("Library/Application Support/JetBrains/CodeEngine/downloads/ab12.part") ==
        "jetbrains-internal/code-engine-download");
}

void check_folder(const Index& index, const tree::Tree& tree, std::string_view path,
                  std::string_view id) {
  INFO(path);
  const Match* found = index.find(at(tree, path));
  REQUIRE(found != nullptr);
  const CompiledRule& rule = index.rules().rule(found->rule);
  CHECK(rule.id == id);
  CHECK_FALSE(rule.source->explain.empty());
}

TEST_CASE("JetBrains application data and Toolbox channels have their own rules",
          "[rules][jetbrains]") {
  const std::string support = "Library/Application Support/JetBrains/";
  const std::string cache = "Library/Caches/JetBrains/";
  const std::string channel = "IDEA-U-457360e6-cafe-4d01-a12b-123456789abc";
  const tree::Tree tree = rule_tree("/Users/me", {
                                                     support + "Local/NugetLocalRestore/data",
                                                     support + "BuildCache/state",
                                                     support + "macos-vm-ui-tests/machine",
                                                     support + channel + "/config/options/x",
                                                     cache + channel + "/system/jcef_cache/data",
                                                     support + "IDEA-U-1234/config/x",
                                                     support + channel + "-backup/config/x",
                                                     "work/JetBrains/BuildCache/data",
                                                     "work/Local/NugetLocalRestore/data",
                                                     "work/macos-vm-ui-tests/machine",
                                                 });
  const auto index = match(tree, test::builtin_rules("/Users/me"));
  check_folder(*index, tree, support + "Local", "jetbrains/local-data");
  check_folder(*index, tree, support + "BuildCache", "jetbrains/build-cache");
  check_folder(*index, tree, support + "macos-vm-ui-tests", "jetbrains-internal/macos-vm-ui-tests");
  for (const auto& root : {support, cache}) {
    check_folder(*index, tree, root + channel, "jetbrains/toolbox-idea-channel");
  }
  CHECK(rule_of(*index, tree, support + "IDEA-U-1234").empty());
  CHECK(rule_of(*index, tree, support + channel + "-backup").empty());
  CHECK(rule_of(*index, tree, "work/JetBrains/BuildCache").empty());
  CHECK(rule_of(*index, tree, "work/Local").empty());
  CHECK(rule_of(*index, tree, "work/macos-vm-ui-tests").empty());

  const auto files = rule_tree("/Users/me", {support + "BuildCache", cache + "java-cmd"});
  const auto plain = match(files, test::builtin_rules("/Users/me"));
  CHECK(rule_of(*plain, files, support + "BuildCache").empty());
  CHECK(rule_of(*plain, files, cache + "java-cmd").empty());
}

TEST_CASE("JetBrains downloads stay separate from service data", "[rules][jetbrains]") {
  for (const bool mac : {true, false}) {
    const std::string home = mac ? "/Users/me" : "/home/me";
    const std::string support =
        mac ? "Library/Application Support/JetBrains/" : ".local/share/JetBrains/";
    const std::string cache = mac ? "Library/Caches/JetBrains/" : ".cache/JetBrains/";
    const tree::Tree tree = rule_tree(home, {
                                                support + "Daemon/bundles/service/x",
                                                support + "Daemon/data/state",
                                                cache + "Daemon/cache",
                                                cache + "java-cmd/jdk/bin/java",
                                                cache + "RemoteDev/dist/idea/bin/idea",
                                                cache + "RemoteDev/userProvidedDist/custom/x",
                                                cache + "RemoteDev/active/x",
                                                cache + "IJ-Platform/_temp_/x",
                                                cache + "private-packages-authorizer/item",
                                                "work/JetBrains/RemoteDev/dist/idea",
                                            });
    const auto index = match(tree, test::builtin_rules(home));
    check_folder(*index, tree, support + "Daemon", "jetbrains/daemon");
    check_folder(*index, tree, cache + "Daemon", "jetbrains/daemon");
    check_folder(*index, tree, support + "Daemon/bundles", "jetbrains/daemon-bundles");
    check_folder(*index, tree, cache + "java-cmd", "jetbrains-internal/java-cmd");
    check_folder(*index, tree, cache + "RemoteDev", "jetbrains/remote-dev");
    check_folder(*index, tree, cache + "RemoteDev/dist", "jetbrains/remote-dev-dist");
    check_folder(*index, tree, cache + "IJ-Platform", "jetbrains/platform-system");
    check_folder(*index, tree, cache + "private-packages-authorizer",
                 "jetbrains-internal/private-packages-authorizer");
    CHECK(rule_of(*index, tree, "work/JetBrains/RemoteDev/dist").empty());
    std::set<std::string> listed;
    for (const Match& place : index->places()) listed.insert(tree.path(tree::NodeRef(place.node)));
    CHECK(listed.contains(home + "/" + support + "Daemon/bundles"));
    CHECK(listed.contains(home + "/" + cache + "java-cmd"));
    CHECK(listed.contains(home + "/" + cache + "RemoteDev/dist"));
    CHECK(listed.contains(home + "/" + support + "Daemon"));
    CHECK_FALSE(listed.contains(home + "/" + support + "Daemon/data"));
    CHECK(listed.contains(home + "/" + cache + "RemoteDev"));
    CHECK_FALSE(listed.contains(home + "/" + cache + "RemoteDev/userProvidedDist"));
    CHECK(listed.contains(home + "/" + cache + "private-packages-authorizer"));
  }
}

TEST_CASE("IntelliJ language server data", "[rules][jetbrains]") {
  for (const std::string caches : {"Library/Caches/JetBrains", ".cache/JetBrains"}) {
    const std::string root = caches + "/IntelliJServer";
    const std::string workspace = root + "/workspaces/9f2c41e07ab35d68";
    const std::string deep = workspace + "/index/intellij-server-experimental/000123.sst";
    const std::string instance = root + "/instances/3a7d0c19e5b28f46";
    const tree::Tree tree =
        rule_tree("/Users/me", {deep + "=9000", instance + "/config/x", instance + "/system/y",
                                instance + "/.lock", caches + "/IntelliJIdea2027.1/index/x"});
    const auto index = match(tree, test::builtin_rules("/Users/me"));
    const auto entities = name_places(*index, tree);
    const auto rule = [&](std::string_view below) { return rule_of(*index, tree, below); };
    CHECK(rule(caches) == "jetbrains/caches-root");
    CHECK(rule(root) == "jetbrains-internal/language-server");
    const NamedPlace* named = entities->find(at(tree, root));
    REQUIRE(named != nullptr);
    CHECK(named->name == "IntelliJ language server data");
    CHECK(rule(workspace) == "jetbrains-internal/language-server-workspace");
    CHECK(rule(instance) == "jetbrains-internal/language-server-instance");
    // Inside a workspace or an instance files have no rule of their own.
    CHECK(rule(deep).empty());
    CHECK(rule(workspace + "/index").empty());
    CHECK(rule(instance + "/system").empty());
    CHECK(rule(root + "/workspaces").empty());
    CHECK(rule(root + "/instances").empty());
    std::set<std::string> listed;
    for (const Match& place : index->places()) listed.insert(tree.path(tree::NodeRef(place.node)));
    CHECK(listed.contains("/Users/me/" + workspace));
    CHECK(listed.contains("/Users/me/" + instance));
    CHECK_FALSE(listed.contains("/Users/me/" + workspace + "/index"));
    CHECK(listed.contains("/Users/me/" + root));
    // The IDE system rule does not take the folder.
    CHECK(rule(caches + "/IntelliJIdea2027.1") == "jetbrains/ide-system");
  }
  const auto set = test::builtin_rules("/Users/me");
  for (const std::string_view id : {"jetbrains-internal/language-server-workspace",
                                    "jetbrains-internal/language-server-instance"}) {
    const CompiledRule& part = set->rule(*set->find(id));
    CHECK(part.source->untitled);
    CHECK(part.source->title == "IntelliJ language server data");
  }
}

TEST_CASE("Branch Deck worktree pool", "[rules][jetbrains]") {
  const std::string pool = ".branch-deck/pool/";
  const tree::Tree tree =
      rule_tree("/Users/me", {
                                 pool + "main-4c86fbc5/1/ult/.git",
                                 pool + "main-4c86fbc5/1/ult/.ultimate.root.marker",
                                 pool + "main-4c86fbc5/1/ult/out/classes/x",
                                 pool + "main-4c86fbc5/2/ult/.git",
                                 pool + "main-4c86fbc5/2/ult/.ultimate.root.marker",
                                 pool + "main-4c86fbc5/2/ult/out/classes/x",
                                 pool + "my-tool-a8a68cc8/1/my-tool/.git",
                                 pool + "my-tool-a8a68cc8/1/my-tool/package.json",
                                 pool + "my-tool-a8a68cc8/1/my-tool/node_modules/x/index.js",
                                 pool + "odd/1/r/x",
                             });
  const auto index = match(tree, test::builtin_rules("/Users/me"));
  const auto entities = name_places(*index, tree);
  const auto rule = [&](std::string_view below) { return rule_of(*index, tree, below); };
  const auto name = [&](std::string_view below) {
    const NamedPlace* place = entities->find(at(tree, below));
    return place == nullptr ? std::string() : place->name;
  };
  CHECK(rule(".branch-deck/pool") == "jetbrains-internal/branch-deck-pool");
  CHECK(name(".branch-deck/pool") == "Branch Deck worktree pool");
  CHECK(rule(pool + "main-4c86fbc5") == "jetbrains-internal/branch-deck-repo-pool");
  CHECK(name(pool + "main-4c86fbc5") == "Branch Deck pool · main");
  CHECK(name(pool + "my-tool-a8a68cc8") == "Branch Deck pool · my-tool");
  CHECK(name(pool + "odd") == "Branch Deck pool · odd");
  // A worktree has no rule of Branch Deck: it is a git checkout like any other.
  CHECK(rule(pool + "main-4c86fbc5/1/ult") == "developer-tools/git-checkout");
  CHECK(rule(pool + "my-tool-a8a68cc8/1/my-tool") == "developer-tools/git-checkout");
  CHECK(rule(pool + "main-4c86fbc5/1").empty());
  // The rules of a checkout still hold inside a worktree.
  CHECK(rule(pool + "main-4c86fbc5/1/ult/out") == "jetbrains-internal/monorepo-out");
  CHECK(rule(pool + "main-4c86fbc5/2/ult/out") == "jetbrains-internal/monorepo-out");
  CHECK(rule(pool + "my-tool-a8a68cc8/1/my-tool/node_modules") == "developer-tools/node-modules");
  const auto set = test::builtin_rules("/Users/me");
  CHECK(set->rule(*set->find("jetbrains-internal/branch-deck-repo-pool")).source->title ==
        "Branch Deck worktree pool");
}

}  // namespace
}  // namespace maior::rules
