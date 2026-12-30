#include "runner/probe.h"

#include <string>
#include <vector>

#include "scan/os.h"

namespace maior::runner {

std::filesystem::path protected_dir(const std::filesystem::path& home) {
  return home / kProtectedDir;
}

Access check_access(const std::filesystem::path& dir) {
  std::error_code error;
  const std::filesystem::directory_iterator entries(dir, error);
  const std::vector<std::string> du{"/usr/bin/du", "-sk", dir.string()};
  bool du_can_read = false;
  if (const auto child = os::spawn(du, os::Output::discard, os::Output::discard)) {
    const auto status = os::wait_child(child->pid);
    du_can_read = status && status->code == 0;
  }
  return Access{.protected_dir = dir, .runner_can_list = !error, .child_du_can_read = du_can_read};
}

}  // namespace maior::runner
