#include "runner/serve.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <format>

#include "runner/paths.h"
#include "runner_env.h"
#include "scan/os.h"
#include "scan/scan.h"
#include "support/files.h"
#include "support/temp_dir.h"

namespace maior::runner {
namespace {

namespace fs = std::filesystem;
using Catch::Matchers::ContainsSubstring;
using test::RunnerEnv;

Response request(const RunnerEnv& env, std::string_view json) {
  maior::test::write_text(env.state.path() / kRequestFile, json);
  auto response = serve(env.context);
  REQUIRE(response);
  return *response;
}

TEST_CASE("a probe writes the result and removes the request") {
  const RunnerEnv env;
  const Response r = request(env, R"({"op":"probe"})");
  CHECK(r.ok);
  CHECK(r.op == "probe");
  CHECK(r.full_disk_access == true);
  CHECK(r.access->child_du_can_read);
  CHECK(r.runner_commit == "test");
  CHECK_FALSE(fs::exists(env.state.path() / kRequestFile));
  CHECK_FALSE(fs::exists(env.state.path() / kLockFile));
  const auto back = parse_response(maior::test::read_text(env.state.path() / kResultFile));
  REQUIRE(back);
  CHECK(response_json(*back) == response_json(r));
}

TEST_CASE("a scan gives the totals of a direct scan") {
  const RunnerEnv env;
  const Response r = request(
      env, std::format(R"({{"op":"scan","path":"{}","files":2}})", env.tree.path().string()));
  REQUIRE(r.ok);
  const auto direct = scan(env.tree.path(), ScanOptions{});
  REQUIRE(direct);
  CHECK(r.scan->root == direct->root().total);
  REQUIRE(r.scan->children.size() == 1);
  CHECK(r.scan->children[0].totals == direct->dirs[1].total);
  CHECK(r.scan->largest_files->size() == 2);
  CHECK(r.full_disk_access == true);
}

TEST_CASE("a scan without access completes and says so") {
  const RunnerEnv env;
  const auto protected_path = protected_dir(env.home.path());
  fs::permissions(protected_path, fs::perms::none);
  const Response r =
      request(env, std::format(R"({{"op":"scan","path":"{}"}})", env.tree.path().string()));
  fs::permissions(protected_path, fs::perms::owner_all);
  CHECK(r.ok);
  CHECK(r.full_disk_access == false);
  CHECK(r.scan->root.files == 3);
}

TEST_CASE("a failed scan is reported") {
  const RunnerEnv env;
  const Response r = request(env, R"({"op":"scan","path":"/no/such/dir/maior"})");
  CHECK_FALSE(r.ok);
  CHECK_THAT(*r.error, ContainsSubstring("cannot scan /no/such/dir/maior"));
  CHECK(r.full_disk_access.has_value());
}

TEST_CASE("a bad request is reported and nothing is done") {
  const RunnerEnv env;
  const Response r = request(env, R"({"op":"rm","path":"/"})");
  CHECK_FALSE(r.ok);
  CHECK_FALSE(r.op);
  CHECK_THAT(*r.error, ContainsSubstring("unknown operation `rm`"));
  CHECK_FALSE(r.access);
}

TEST_CASE("a missing request is reported") {
  const RunnerEnv env;
  const auto r = serve(env.context);
  REQUIRE(r);
  CHECK_FALSE(r->ok);
  CHECK_THAT(*r->error, ContainsSubstring("cannot read"));
}

TEST_CASE("a busy runner changes nothing") {
  const RunnerEnv env;
  maior::test::write_text(env.state.path() / kLockFile, std::to_string(os::process_id()));
  maior::test::write_text(env.state.path() / kRequestFile, R"({"op":"probe"})");
  const auto r = serve(env.context);
  REQUIRE_FALSE(r);
  CHECK_THAT(r.error(), ContainsSubstring("busy"));
  CHECK(fs::exists(env.state.path() / kRequestFile));
  CHECK_FALSE(fs::exists(env.state.path() / kResultFile));
}

TEST_CASE("the runner writes only into the state directory") {
  const RunnerEnv env;
  const std::string path = env.tree.path().string();
  const auto snapshot = [&] {
    return std::vector{test::files_below(env.home.path()), test::files_below(env.tree.path()),
                       test::files_below(fs::current_path())};
  };
  const auto before = snapshot();
  for (const std::string& json :
       {std::string(R"({"op":"probe"})"),
        std::format(R"({{"op":"scan","path":"{}","files":5}})", path),
        std::format(R"({{"op":"bench","path":"{}","runs":1,"tool":"du"}})", path)}) {
    INFO(json);
    const Response r = request(env, json);
    CHECK(r.ok);
  }
  CHECK(snapshot() == before);
  std::set<std::string> names;
  for (const auto& file : test::files_below(env.state.path()))
    names.insert(file.filename().string());
  CHECK(names == std::set<std::string>{"output.txt", "result.json"});
}

TEST_CASE("the state directory and its files are private") {
  const RunnerEnv env;
  fs::permissions(env.state.path(), fs::perms::owner_all | fs::perms::group_read |
                                        fs::perms::group_exec | fs::perms::others_read |
                                        fs::perms::others_exec);
  maior::test::write_text(env.state.path() / kResultFile, "old");
  maior::test::write_text(env.state.path() / kLogFile, "log");
  fs::permissions(env.state.path() / kResultFile, fs::perms::owner_read | fs::perms::owner_write |
                                                      fs::perms::group_read |
                                                      fs::perms::others_read);
  fs::permissions(env.state.path() / kLogFile,
                  fs::perms::owner_read | fs::perms::owner_write | fs::perms::others_read);
  const Response r = request(env, R"({"op":"probe"})");
  CHECK(r.ok);
  CHECK(fs::status(env.state.path()).permissions() == fs::perms::owner_all);
  for (const auto& entry : fs::directory_iterator(env.state.path())) {
    INFO(entry.path());
    CHECK(fs::status(entry.path()).permissions() ==
          (fs::perms::owner_read | fs::perms::owner_write));
  }
}

TEST_CASE("a new state directory is private") {
  const maior::test::TempDir temp;
  const fs::path dir = temp.path() / "state" / "runner";
  REQUIRE(prepare_state_dir(dir));
  CHECK(fs::status(dir).permissions() == fs::perms::owner_all);
  fs::create_directory_symlink(dir, temp.path() / "link");
  CHECK_FALSE(prepare_state_dir(temp.path() / "link"));
}

TEST_CASE("a benchmark report states the access of the runner") {
  const RunnerEnv env;
  const Response r =
      request(env, std::format(R"({{"op":"bench","path":"{}","runs":1,"tool":"du"}})",
                               env.tree.path().string()));
  REQUIRE(r.ok);
  CHECK(r.bench->report_file == env.state.path() / kOutputFile);
  CHECK(r.bench->report_stem.starts_with("20"));
  const std::string text = maior::test::read_text(r.bench->report_file);
  CHECK_THAT(text, ContainsSubstring("| Full Disk Access of the runner | present |"));
  CHECK_THAT(text, ContainsSubstring("| du | 1 |"));
  CHECK_FALSE(text.contains("| gdu |"));
  CHECK_THAT(text, ContainsSubstring("| Files counted by maior | 3 |"));
}

}  // namespace
}  // namespace maior::runner
