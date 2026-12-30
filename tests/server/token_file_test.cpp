#include "server/token_file.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <filesystem>
#include <string>

#include "support/files.h"
#include "support/temp_dir.h"

namespace maior::server {
namespace {

namespace fs = std::filesystem;
using Catch::Matchers::ContainsSubstring;

std::string error_of(const fs::path& path) {
  const auto token = load_or_create_token(path);
  REQUIRE_FALSE(token);
  return token.error();
}

TEST_CASE("a missing token file is made private with a new token, then reused") {
  const test::TempDir t;
  const fs::path path = t.path() / "token";
  const auto made = load_or_create_token(path);
  REQUIRE(made);
  CHECK(made->size() == 64);
  CHECK(test::has_mode(path, fs::perms::owner_read | fs::perms::owner_write));
  CHECK(test::read_text(path) == *made + "\n");

  const auto again = load_or_create_token(path);
  REQUIRE(again);
  CHECK(*again == *made);
}

TEST_CASE("a token written by hand is used without its line end") {
  const test::TempDir t;
  const fs::path path = t.path() / "token";
  const std::string token = "my-own_token-0123456789-abcdefghij";
  test::write_text(path, token + "\r\n");
  fs::permissions(path, fs::perms::owner_read | fs::perms::owner_write);
  CHECK(load_or_create_token(path) == token);
}

TEST_CASE("a bad token file is refused and left as it is") {
  const test::TempDir t;
  const fs::path path = t.path() / "token";
  const auto with = [&](const std::string& text) {
    test::write_text(path, text);
    fs::permissions(path, fs::perms::owner_read | fs::perms::owner_write);
  };
  with("");
  CHECK_THAT(error_of(path), ContainsSubstring("fewer than 32 characters"));
  with("\n");
  CHECK_THAT(error_of(path), ContainsSubstring("fewer than 32 characters"));
  with(std::string(31, 'a'));
  CHECK_THAT(error_of(path), ContainsSubstring("fewer than 32 characters"));
  with(std::string(16, 'a') + " " + std::string(16, 'a'));
  CHECK_THAT(error_of(path), ContainsSubstring("only have letters, digits"));
  CHECK(test::read_text(path) == std::string(16, 'a') + " " + std::string(16, 'a'));
}

TEST_CASE("a token file that other users can read is refused", "[posix]") {
  const test::TempDir t;
  const fs::path path = t.path() / "token";
  test::write_text(path, std::string(40, 'a'));
  fs::permissions(path, fs::perms::owner_read | fs::perms::owner_write | fs::perms::group_read);
  CHECK_THAT(error_of(path), ContainsSubstring("other users have access to it"));
  fs::permissions(path, fs::perms::owner_read | fs::perms::others_read);
  CHECK_THAT(error_of(path), ContainsSubstring("chmod 600"));
}

TEST_CASE("a token file that is a directory or in a missing directory is an error") {
  const test::TempDir t;
  CHECK_THAT(error_of(t.path()), ContainsSubstring("not a regular file"));
  CHECK_THAT(error_of(t.path() / "no/such/dir/token"), ContainsSubstring("cannot create it"));
}

}  // namespace
}  // namespace maior::server
