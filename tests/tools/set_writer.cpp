#include <cstdlib>
#include <filesystem>
#include <format>
#include <iostream>
#include <string>

#include "scan/os.h"
#include "server/set_file.h"

int main(int argc, char** argv) {
  if (argc != 3) return 1;
  const std::filesystem::path dir(argv[1]);
  const auto file = dir / "delete-set.json";
  const std::string root(argv[2]);
  if (root == "hold-estimates") {
    const auto held = maior::os::lock_private_file(dir / "scans.json.lock");
    if (!held) return 2;
    std::cout << '!' << std::flush;
    return std::cin.get() == 'g' ? 0 : 4;
  }
  if (root == "interrupt") {
    const auto held = maior::os::lock_private_file(dir / "delete-set.json.lock");
    const auto temp = dir / std::format("delete-set.json.{}.tmp", maior::os::process_id());
    if (!held || !maior::os::write_new_file(temp, "{", 0600)) return 2;
    std::_Exit(0);
  }
  auto before = maior::server::load_delete_set(file, root);
  if (!before) return 3;
  std::cout << '!' << std::flush;
  if (std::cin.get() != 'g') return 4;
  const auto result = maior::server::save_delete_set(
      file, root, {{.path = root + "/a", .kept = {root + "/a/k"}}}, *before);
  if (result) return 0;
  return result.error().error == maior::api::DeleteError::stale_revision ? 5 : 6;
}
