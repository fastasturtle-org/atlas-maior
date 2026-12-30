#include <cstdint>
#include <filesystem>
#include <iostream>
#include <map>
#include <mutex>
#include <stop_token>
#include <string>
#include <vector>

#include "scan/os.h"
#include "scan/scan.h"
#include "scan/track.h"
#include "scan/windows_util.h"
#include "util/json.h"

namespace {

namespace fs = std::filesystem;
using namespace maior;

struct Expected {
  char kind;
  os::FileIdentity identity;
  std::uint64_t allocated;
  std::uint64_t logical;
  bool seen = false;
  bool listed = false;
};

struct Listed {
  std::uint32_t parent;
  std::string name;
  os::FileIdentity identity;
  bool link;
};

// FileRecord has no ID. Observe the actual walk in this untimed pass only.
class Observer final : public Tracker {
 public:
  explicit Observer(std::stop_source* cancel = nullptr) : Tracker(1), cancel_(cancel) {}

  TrackAnswer ask(std::size_t, std::uint32_t parent, const os::Entry& entry,
                  std::uint32_t dir) override {
    if (cancel_) {
      cancel_->request_stop();
      return {};
    }
    if (dir == kNoTrack) {
      const std::lock_guard lock(mutex_);
      listed_files.push_back({parent,
                              std::string(entry.name),
                              {entry.dev, entry.file_id},
                              entry.kind == os::Kind::symlink});
    }
    return {.key = dir};
  }

  std::vector<Listed> listed_files;

 private:
  std::stop_source* cancel_;
  std::mutex mutex_;
};

bool cancelled(const fs::path& root, ScanOptions options, bool before) {
  std::stop_source source;
  Observer observer(&source);
  if (before) source.request_stop();
  options.stop = source.get_token();
  if (!before) options.tracker = &observer;
  const auto result = scan(root, options);
  return source.stop_requested() && !result && result.error() == std::errc::operation_canceled;
}

std::string below(const std::string& parent, std::string_view name) {
  return parent == "." ? std::string(name) : parent + "/" + std::string(name);
}

int run(const fs::path& root, bool fast) {
  std::map<std::string, Expected> expected;
  std::uint32_t volume = 0;
  std::uint64_t id = 0;
  std::uint64_t allocated = 0;
  std::uint64_t logical = 0;
  char kind = 0;
  while (std::cin >> kind >> volume >> id >> allocated >> logical) {
    std::string name;
    std::getline(std::cin >> std::ws, name);
    if (name.empty() || !id || expected.size() >= 4096) return 2;
    const Expected entry{kind, {static_cast<std::int32_t>(volume), id}, allocated, logical};
    if (!expected.emplace(name, entry).second) return 2;
  }
  if (!std::cin.eof() || !expected.contains(".")) return 2;

  ScanOptions options{.threads = 4, .file_mode = true};
#ifdef MAIOR_READER_API
  options.reader = fast ? ScanReader::mft : ScanReader::walk;
#else
  if (fast) return 2;
#endif
  const bool before = cancelled(root, options, true);
  const bool during = !fast && cancelled(root, options, false);
  Observer observer;
  if (!fast) options.tracker = &observer;
  const auto result = scan(root, options);
  if (!result || !result->files) return 3;

  std::map<std::string, std::uint64_t> counts;
  std::vector<std::string> paths;
  for (const auto& dir : result->dirs) {
    const auto path = dir.parent == kNoParent ? "." : below(paths.at(dir.parent), dir.name.view());
    paths.push_back(path);
    const auto at = expected.find(path);
    if (at == expected.end() || at->second.kind != 'D' || at->second.seen) {
      ++counts["unexpected_dirs"];
      continue;
    }
    at->second.seen = true;
    ++counts["directory_ids"];
    if (at->second.identity != dir.identity) ++counts["wrong_directory_ids"];
  }
  for (const auto& chunk : *result->files) {
    for (const auto& file : chunk.records) {
      const auto at = expected.find(below(paths.at(file.parent), chunk.name(file)));
      if (at == expected.end() || at->second.kind == 'D' || at->second.seen) {
        ++counts["unexpected_files"];
      } else {
        at->second.seen = true;
        if (file.allocated != at->second.allocated || file.logical != at->second.logical)
          ++counts["wrong_file_sizes"];
      }
    }
  }
  for (const auto& file : observer.listed_files) {
    const auto at = expected.find(below(paths.at(file.parent), file.name));
    if (at == expected.end() || at->second.listed) {
      ++counts["unexpected_listings"];
      continue;
    }
    at->second.listed = true;
    ++counts["file_ids"];
    if (at->second.identity != file.identity) ++counts["wrong_file_ids"];
    if ((at->second.kind == 'J') != file.link) ++counts["wrong_link_kind"];
  }
  for (const auto& [name, entry] : expected) {
    if (!entry.seen) ++counts["missing_entries"];
    if (!fast && entry.kind != 'D' && !entry.listed) ++counts["missing_file_ids"];
  }

  JsonWriter json(JsonWriter::Style::compact);
  json.begin_object();
  for (const auto& [key, count] : counts) {
    json.key(key);
    json.integer(count);
  }
  json.key("reader");
#ifdef MAIOR_READER_API
  json.string(result->reader == ScanReader::mft ? "mft" : "walk");
#else
  json.string("walk");
#endif
  json.key("cancel_before");
  json.boolean(before);
  if (!fast) {
    json.key("cancel_during");
    json.boolean(during);
  }
  // Synthetic tags only. No Cloud Files provider or placeholder is opened.
  constexpr auto attributes = FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_OFFLINE;
  json.key("cloud_tags");
  json.boolean(!os::win::is_link(attributes, IO_REPARSE_TAG_CLOUD) &&
               !os::win::is_link(attributes, IO_REPARSE_TAG_CLOUD_1) &&
               os::win::is_link(attributes, IO_REPARSE_TAG_MOUNT_POINT));
  json.end_object();
  std::cout << json.text() << '\n';
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 2) return 2;
  const std::string reader(argv[1]);
  if (reader != "walk" && reader != "mft") return 2;
  const auto root = fs::current_path();
  const auto fixture = root.filename() == "scope" ? root.parent_path() : root;
  if (fixture.filename() != "fixture" ||
      !fixture.parent_path().filename().string().starts_with("maior-ntfs-"))
    return 2;
  return run(root, reader == "mft");
}
