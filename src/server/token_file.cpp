#include "server/token_file.h"

#include <format>
#include <fstream>
#include <iterator>
#include <system_error>

#include "api/access.h"
#include "scan/os.h"
#include "util/utf8.h"

namespace maior::server {
namespace {

namespace fs = std::filesystem;

std::unexpected<std::string> fail(const fs::path& path, std::string_view problem) {
  return std::unexpected(
      std::format("token file {}: {}", to_utf8_lossy(path.generic_string()), problem));
}

std::expected<std::string, std::string> read_token(const fs::path& path) {
  std::error_code error;
  const fs::file_status status = fs::status(path, error);
  if (error) return fail(path, error.message());
  if (!fs::is_regular_file(status)) return fail(path, "not a regular file");
  if (os::kFeatures.file_modes &&
      (status.permissions() & (fs::perms::group_all | fs::perms::others_all)) != fs::perms::none) {
    return fail(path, "other users have access to it; run chmod 600 on it");
  }
  std::ifstream in(path, std::ios::binary);
  if (!in) return fail(path, "cannot read it");
  std::string token(std::istreambuf_iterator<char>(in), {});
  while (!token.empty() && (token.back() == '\n' || token.back() == '\r' || token.back() == ' ')) {
    token.pop_back();
  }
  if (const auto problem = api::token_problem(token)) return fail(path, *problem);
  return token;
}

}  // namespace

std::expected<std::string, std::string> load_or_create_token(const fs::path& path) {
  std::string token = api::make_token();
  const auto created = os::write_new_file(path, token + "\n", 0600);
  if (created) return token;
  if (created.error() != std::errc::file_exists) {
    return fail(path, std::format("cannot create it: {}", created.error().message()));
  }
  return read_token(path);
}

}  // namespace maior::server
