// Feed the production decoder in memory. This executable has no broker or disk reader.
#include <cstring>
#include <iostream>
#include <map>
#include <print>
#include <set>
#include <stop_token>
#include <string>
#include <vector>

#include "mft/protocol.h"

namespace {

using namespace maior;
using mft::Frame;
using mft::Type;

struct Row {
  char kind;
  std::uint64_t id;
  std::uint64_t allocated;
  std::uint64_t logical;
  std::uint64_t charged_allocated;
  std::uint64_t charged_logical;
};

using Rows = std::map<std::string, Row>;
constexpr std::string_view kRoot = "C:/synthetic";

std::string encode(const Rows& rows) {
  std::string bytes;
  auto append = [&](const Frame& frame) {
    bytes.append(reinterpret_cast<const char*>(&frame), sizeof(frame));
  };
  std::vector<std::string> dirs{"."};
  for (std::uint32_t i = 0; i < dirs.size(); ++i) {
    const auto& folder = rows.at(dirs[i]);
    const auto prefix = i == 0 ? "" : dirs[i] + "/";
    for (const auto& [path, row] : rows) {
      if (path == "." || !path.starts_with(prefix)) continue;
      const auto name = std::string_view(path).substr(prefix.size());
      if (name.contains('/')) continue;
      const bool dir = row.kind == 'D' || row.kind == 'X';
      if (dir) dirs.push_back(path);
      append({.id = row.id,
              .allocated = row.allocated,
              .logical = row.logical,
              .parent = i,
              .size = static_cast<std::uint16_t>(name.size()),
              .type = dir ? Type::folder : Type::file});
      bytes.append(name);
    }
    append(
        {.id = folder.id, .parent = i, .type = folder.kind == 'X' ? Type::denied : Type::listed});
  }
  append({.id = rows.at(".").id,
          .allocated = mft::kProtocol,
          .logical = rows.size() - 1,
          .type = Type::complete});
  return bytes;
}

bool matches(const Rows& rows, const ScanResult& result, bool files) {
  if (result.files.has_value() != files || result.reader != ScanReader::mft ||
      !result.fallback.empty())
    return false;
  std::map<std::string, Totals> own;
  for (const auto& [name, row] : rows) {
    const bool dir = row.kind == 'D' || row.kind == 'X';
    if (dir) own[name].allocated += row.allocated;
    if (name == ".") continue;
    const auto slash = name.rfind('/');
    auto& parent = own[slash == name.npos ? "." : name.substr(0, slash)];
    if (dir) {
      ++parent.dirs;
    } else {
      ++parent.files;
      parent.allocated += row.charged_allocated;
      parent.logical += row.charged_logical;
    }
  }
  std::set<std::string> found;
  std::vector<std::string> paths;
  auto path = [&](std::uint32_t parent, std::string_view name) {
    return parent == 0 ? std::string(name) : paths.at(parent) + "/" + std::string(name);
  };
  for (const auto& dir : result.dirs) {
    const auto key = dir.parent == kNoParent ? "." : path(dir.parent, dir.name.view());
    const auto at = rows.find(key);
    if (at == rows.end() || !found.insert(key).second || dir.identity.dev != 1 ||
        !own.contains(key) || dir.own != own.at(key) || at->second.id != dir.identity.file_id ||
        (at->second.kind != 'D' && at->second.kind != 'X'))
      return false;
    paths.push_back(key);
  }
  if (found.size() != own.size() || result.errors.size() != 1 ||
      result.errors[0].error != std::errc::permission_denied ||
      result.errors[0].path.filename() != "locked")
    return false;
  if (!files) return true;
  for (const auto& chunk : *result.files) {
    for (const auto& file : chunk.records) {
      const auto key = path(file.parent, chunk.name(file));
      const auto at = rows.find(key);
      if (at == rows.end() || !found.insert(key).second ||
          file.allocated != at->second.charged_allocated ||
          file.logical != at->second.charged_logical ||
          (at->second.kind != 'F' && at->second.kind != 'J'))
        return false;
    }
  }
  return found.size() == rows.size();
}

}  // namespace

int main() {
  Rows rows;
  Row row{};
  while (std::cin >> row.kind >> row.id >> row.allocated >> row.logical >> row.charged_allocated >>
         row.charged_logical) {
    std::string name;
    std::getline(std::cin >> std::ws, name);
    if (name.empty() || rows.size() >= 4096 || !rows.emplace(name, row).second) return 2;
  }
  if (!std::cin.eof() || !rows.contains(".")) return 2;
  const auto& root = rows.at(".");
  const mft::Request request{
      .root_id = root.id, .volume = 1, .path_size = static_cast<std::uint32_t>(kRoot.size())};
  const os::DirInfo info{.dev = 1, .file_id = root.id, .allocated = root.allocated};
  const auto data = encode(rows);
  std::string_view bytes = data;
  auto read = [&](void* dest, std::size_t n) {
    if (n > bytes.size()) return false;
    std::memcpy(dest, bytes.data(), n);
    bytes.remove_prefix(n);
    return true;
  };
  std::stop_source stopped;
  stopped.request_stop();
  if (mft::receive(request, kRoot, info, {.stop = stopped.get_token()}, read) ||
      bytes.size() != data.size())
    return 3;
  const auto summary = mft::receive(request, kRoot, info, {}, read);
  if (!summary || !bytes.empty() || !matches(rows, *summary, false)) return 4;
  bytes = data;
  const auto result = mft::receive(request, kRoot, info, {.file_mode = true}, read);
  if (!result || !bytes.empty() || !matches(rows, *result, true) ||
      result->root().total != summary->root().total)
    return 4;
  const auto& total = result->root().total;
  std::print(R"({{"files":{},"dirs":{},"allocated":{},"logical":{}}})", total.files, total.dirs,
             total.allocated, total.logical);
}
