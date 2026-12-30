#include "runner_env.h"

#include "runner/probe.h"
#include "support/files.h"

namespace maior::runner::test {

RunnerEnv::RunnerEnv() {
  std::filesystem::create_directories(protected_dir(home.path()));
  maior::test::write_file(tree.path() / "a" / "f1", 5000);
  maior::test::write_file(tree.path() / "a" / "b" / "f2", 300);
  maior::test::write_text(tree.path() / "top", "hello");
  const auto bin = home.path() / "fake-maior";
  maior::test::write_script(bin, R"(echo '{"root":{"files":3,"dirs":2},"error_count":0}')");
  context =
      Context{.state_dir = state.path(), .home = home.path(), .maior_bin = bin, .commit = "test"};
}

void fake_install(const Paths& paths) {
  maior::test::write_text(paths.executable(), "");
  maior::test::write_text(paths.plist(), "");
}

std::set<std::filesystem::path> files_below(const std::filesystem::path& dir) {
  std::set<std::filesystem::path> files;
  for (const auto& entry : std::filesystem::recursive_directory_iterator(dir)) {
    files.insert(entry.path());
  }
  return files;
}

}  // namespace maior::runner::test
