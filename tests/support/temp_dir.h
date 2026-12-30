#pragma once

#include <filesystem>
#include <optional>
#include <string>

namespace maior::test {

class TempDir {
 public:
  TempDir();
  TempDir(const TempDir&) = delete;
  TempDir& operator=(const TempDir&) = delete;
  ~TempDir();

  [[nodiscard]] const std::filesystem::path& path() const { return path_; }

 private:
  std::filesystem::path path_;
};

// $HOME is the path while it lives. A server started by a test saves its scans under $HOME, so
// a test that starts one keeps them out of the real home.
class TempHome {
 public:
  explicit TempHome(const std::filesystem::path& home);
  TempHome(const TempHome&) = delete;
  TempHome& operator=(const TempHome&) = delete;
  ~TempHome();

 private:
  std::optional<std::string> old_;
};

// The home folder of the account from the user database (USERPROFILE on Windows), not $HOME;
// empty when unknown.
[[nodiscard]] std::filesystem::path account_home();

// Throws unless `home` is an absolute folder other than "/" and other than the home of the
// account: a test that starts the maior binary or a server with its cache must never reach the
// real home. nullopt stands for an unset $HOME.
void require_test_home(const std::optional<std::filesystem::path>& home);
// The same for $HOME.
void require_test_home();

}  // namespace maior::test
