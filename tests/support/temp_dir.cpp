#include "support/temp_dir.h"

#if !defined(_WIN32)
#include <pwd.h>
#include <unistd.h>
#endif

#include <array>
#include <cstdlib>
#include <format>
#include <random>
#include <stdexcept>

namespace maior::test {

TempDir::TempDir() {
  std::random_device random;
  const auto base = std::filesystem::temp_directory_path();
  for (int attempt = 0; attempt < 100; ++attempt) {
    auto candidate = base / std::format("maior-test-{:08x}", random());
    if (std::filesystem::create_directory(candidate)) {
      path_ = std::move(candidate);
      return;
    }
  }
  throw std::runtime_error("cannot create a temp directory");
}

TempDir::~TempDir() {
  std::error_code ignored;
  std::filesystem::remove_all(path_, ignored);
}

namespace {

#if defined(_WIN32)
// The program reads $HOME as on the other systems when it is an absolute path with '/'.
void set_home(const std::string& value) { ::_putenv_s("HOME", value.c_str()); }
void unset_home() { ::_putenv_s("HOME", ""); }
std::string home_text(const std::filesystem::path& home) { return home.generic_string(); }
#else
void set_home(const std::string& value) { ::setenv("HOME", value.c_str(), 1); }
void unset_home() { ::unsetenv("HOME"); }
std::string home_text(const std::filesystem::path& home) { return home.generic_string(); }
#endif

}  // namespace

TempHome::TempHome(const std::filesystem::path& home) {
  if (const char* old = std::getenv("HOME")) old_ = old;
  set_home(home_text(home));
}

TempHome::~TempHome() {
  if (old_) {
    set_home(*old_);
  } else {
    unset_home();
  }
}

std::filesystem::path account_home() {
#if defined(_WIN32)
  const char* profile = std::getenv("USERPROFILE");
  return profile ? std::filesystem::path(profile) : std::filesystem::path();
#else
  passwd entry{};
  passwd* found = nullptr;
  std::array<char, 4096> buffer{};
  if (::getpwuid_r(::getuid(), &entry, buffer.data(), buffer.size(), &found) != 0 ||
      found == nullptr || found->pw_dir == nullptr) {
    return {};
  }
  return found->pw_dir;
#endif
}

void require_test_home(const std::optional<std::filesystem::path>& home) {
  if (!home || home->empty()) throw std::runtime_error("HOME is not set: use a TempHome");
  if (!home->is_absolute() || home->relative_path().empty()) {
    throw std::runtime_error(
        std::format("HOME '{}' is not a test home: use a TempHome", home->generic_string()));
  }
  std::error_code ignored;
  const auto real = account_home();
  if (!real.empty() && std::filesystem::weakly_canonical(*home, ignored) ==
                           std::filesystem::weakly_canonical(real, ignored)) {
    throw std::runtime_error("HOME is the home of the account: use a TempHome");
  }
}

void require_test_home() {
  const char* home = std::getenv("HOME");
  require_test_home(home ? std::optional<std::filesystem::path>(home) : std::nullopt);
}

}  // namespace maior::test
