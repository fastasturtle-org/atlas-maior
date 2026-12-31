#include "server/set_file.h"

#include <algorithm>
#include <format>

#include "scan/os.h"
#include "server/state_file.h"
#include "util/json.h"
#include "util/json_value.h"
#include "util/path_root.h"
#include "util/siphash.h"
#include "util/utf8.h"

namespace maior::server {
namespace {

namespace fs = std::filesystem;

constexpr std::uint64_t kFormat = 1;
constexpr std::size_t kMaxFileSize = 4 * 1024 * 1024;
constexpr std::string_view kHex = "hex:";

struct Record {
  std::string root;
  SavedSet set;
};

// A path that is not UTF-8 would not survive JSON: it is saved as hex bytes instead.
std::string encoded(std::string_view path) {
  if (invalid_utf8_offset(path) == path.size()) return std::string(path);
  constexpr std::string_view kDigits = "0123456789abcdef";
  std::string text(kHex);
  for (const char c : path) {
    const auto byte = static_cast<unsigned char>(c);
    text += kDigits[byte >> 4];
    text += kDigits[byte & 15];
  }
  return text;
}

int digit(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  return -1;
}

// Presence is significant. An invalid pin must never turn into an ordinary mark.
std::optional<os::DriveReview> read_review(const JsonValue& value) {
  JsonFields fields(&value);
  const auto volume = fields.count("volume");
  os::DriveReview review{.identity = {static_cast<std::int32_t>(volume), fields.count("file_id")},
                         .creation_ticks = fields.count("creation_ticks"),
                         .account_sid = fields.text("account_sid"),
                         .owner_sid = fields.text("owner_sid")};
  if (!fields.ok() || volume > UINT32_MAX || value.object()->size() != 5) return std::nullopt;
  return review;
}

void write_review(JsonWriter& w, const os::DriveReview& review) {
  w.key("drive_review");
  w.begin_object();
  w.key("volume");
  w.integer(static_cast<std::uint32_t>(review.identity.dev));
  w.key("file_id");
  w.integer(review.identity.file_id);
  w.key("creation_ticks");
  w.integer(review.creation_ticks);
  w.key("account_sid");
  w.string(review.account_sid);
  w.key("owner_sid");
  w.string(review.owner_sid);
  w.end_object();
}

// An absolute path, or nullopt.
std::optional<std::string> decoded(std::string_view text) {
  std::string path;
  if (text.starts_with(kHex)) {
    text.remove_prefix(kHex.size());
    if (text.size() % 2 != 0) return std::nullopt;
    for (std::size_t i = 0; i < text.size(); i += 2) {
      const int high = digit(text[i]);
      const int low = digit(text[i + 1]);
      if (high < 0 || low < 0) return std::nullopt;
      path += static_cast<char>((high << 4) | low);
    }
  } else {
    path = text;
  }
  if (!starts_at_root(path)) return std::nullopt;
  return path;
}

std::unexpected<api::DeleteRefusal> unavailable(
    std::string message = "cannot read or save the review list") {
  return std::unexpected(api::DeleteRefusal{.error = api::DeleteError::set_unavailable,
                                            .message = std::move(message)});
}

std::unexpected<api::DeleteRefusal> invalid_file(std::string_view reason) {
  return unavailable(std::format(
      "~/.local/state/maior/delete-set.json {}. Stop all sessions and restore a backup, or rename "
      "the file to keep a copy and start with empty lists.",
      reason));
}

std::expected<std::vector<Record>, api::DeleteRefusal> parse_sets(std::string_view text) {
  const auto json = parse_json(text);
  if (!json) return invalid_file("contains invalid JSON");
  JsonFields top(&*json);
  const std::uint64_t format = top.count("format");
  if (!top.ok()) return invalid_file("has no valid format number");
  if (format != kFormat) return invalid_file(std::format("uses unsupported format {}", format));
  const JsonValue* sets = top.get("sets");
  if (!top.ok() || !sets->array()) return invalid_file("has no valid list of sets");
  std::vector<Record> all;
  for (const JsonValue& item : *sets->array()) {
    JsonFields fields(&item);
    const auto root = decoded(fields.text("root"));
    const JsonValue* members = fields.get("members");
    if (!fields.ok() || !root || !members->array()) return invalid_file("has an invalid set");
    if (std::ranges::contains(all, *root, &Record::root))
      return invalid_file("has two sets for the same folder");
    Record record{.root = *root};
    record.set.generation = item.find("generation") ? fields.count("generation") : 1;
    if (!fields.ok() || record.set.generation == 0)
      return invalid_file("has an invalid set generation");
    for (const JsonValue& entry : *members->array()) {
      JsonFields member(&entry);
      const auto path = decoded(member.text("path"));
      const JsonValue* kept = member.get("kept");
      if (!member.ok() || !path || !kept->array()) return invalid_file("has an invalid mark");
      SavedMember saved{.path = *path};
      if (entry.find("kind")) {
        const auto kind = member.text("kind");
        if (kind == "folder")
          saved.kind = removal::MarkKind::folder;
        else if (kind == "file")
          saved.kind = removal::MarkKind::file;
        else
          return invalid_file("has an invalid mark kind");
      }
      if (const auto* review = entry.find("drive_review")) {
        saved.drive_review = read_review(*review);
        if (!saved.drive_review) return invalid_file("has an invalid drive folder review");
      }
      for (const JsonValue& k : *kept->array()) {
        const auto kept_path = k.string() != nullptr ? decoded(*k.string()) : std::nullopt;
        if (!kept_path) return invalid_file("has an invalid exclusion");
        saved.kept.push_back(*kept_path);
      }
      record.set.members.push_back(std::move(saved));
    }
    all.push_back(std::move(record));
  }
  return all;
}

std::expected<std::vector<Record>, api::DeleteRefusal> load_all(const fs::path& file) {
  const auto text = os::read_private_file(file, kMaxFileSize);
  if (text) return parse_sets(*text);
  // Only a missing file permits a first edit to create a new set of lists.
  if (text.error() == std::errc::no_such_file_or_directory) return std::vector<Record>{};
  if (text.error() == std::errc::too_many_symbolic_link_levels ||
      text.error() == std::errc::operation_not_permitted)
    return unavailable("delete-set.json must be a regular, private file you own");
  return unavailable(std::format("cannot read delete-set.json: {}", text.error().message()));
}

std::unexpected<api::DeleteRefusal> stale() {
  return std::unexpected(api::DeleteRefusal{.error = api::DeleteError::stale_revision,
                                            .message = "the marked items changed; reload them"});
}

std::expected<Fd, api::DeleteRefusal> lock_file(const fs::path& file) {
  // An edit pins the scan here. Allow short writes by other windows to finish, but
  // release the scan if the writer stalls. A retry must check the saved generation again.
  auto lock = lock_state_file(file);
  if (!lock) return unavailable();
  return std::move(*lock);
}

// The shared file lock serializes short writes. Contention here means a delete is still running.
std::expected<Fd, api::DeleteRefusal> lock_root(const fs::path& file, std::string_view root) {
  fs::path path = file;
  path += std::format(".{:016x}.lock", siphash24({}, root));
  auto lock = os::lock_private_file(path, false);
  if (lock) return std::move(*lock);
  if (lock.error() == std::errc::operation_would_block) {
    return std::unexpected(api::DeleteRefusal{.error = api::DeleteError::delete_running,
                                              .message = "a delete runs in another window"});
  }
  return unavailable();
}

std::string to_json(const std::vector<Record>& sets) {
  JsonWriter w;
  w.begin_object();
  w.key("format");
  w.integer(kFormat);
  w.key("sets");
  w.begin_array();
  for (const Record& record : sets) {
    w.begin_object();
    w.key("root");
    w.string(encoded(record.root));
    w.key("generation");
    w.integer(record.set.generation);
    w.key("members");
    w.begin_array();
    for (const SavedMember& member : record.set.members) {
      w.begin_object();
      w.key("path");
      w.string(encoded(member.path));
      if (member.kind != removal::MarkKind::unknown) {
        w.key("kind");
        w.string(member.kind == removal::MarkKind::folder ? "folder" : "file");
      }
      if (member.drive_review) write_review(w, *member.drive_review);
      w.key("kept");
      w.begin_array();
      for (const std::string& kept : member.kept) w.string(encoded(kept));
      w.end_array();
      w.end_object();
    }
    w.end_array();
    w.end_object();
  }
  w.end_array();
  w.end_object();
  return w.text() + "\n";
}

}  // namespace

std::optional<fs::path> default_delete_set_file() { return state_file("delete-set.json"); }

std::expected<SavedSet, api::DeleteRefusal> load_delete_set(const fs::path& file,
                                                            std::string_view root) {
  auto all = load_all(file);
  if (!all) return std::unexpected(all.error());
  for (Record& record : *all) {
    if (record.root == root) return std::move(record.set);
  }
  return SavedSet{};
}

std::expected<Fd, api::DeleteRefusal> reserve_delete_set(const fs::path& file,
                                                         std::string_view root,
                                                         const SavedSet& before) {
  const auto writer = lock_file(file);
  if (!writer) return std::unexpected(writer.error());
  auto lock = lock_root(file, root);
  if (!lock) return lock;
  const auto current = load_delete_set(file, root);
  if (!current) return std::unexpected(current.error());
  if (*current != before) return stale();
  return lock;
}

std::expected<SavedSet, api::DeleteRefusal> save_delete_set(const fs::path& file,
                                                            std::string_view root,
                                                            std::vector<SavedMember> members,
                                                            const SavedSet& before,
                                                            const Fd& reservation) {
  const auto writer = lock_file(file);
  if (!writer) return std::unexpected(writer.error());
  // The job that is dropping its removed paths already owns this lock.
  std::expected<Fd, api::DeleteRefusal> lock;
  if (reservation.get() == -1) lock = lock_root(file, root);
  if (!lock) return std::unexpected(lock.error());
  auto all = load_all(file);
  if (!all) return std::unexpected(all.error());
  const auto current = std::ranges::find(*all, root, &Record::root);
  if (current == all->end() ? before.generation != 0 : current->set != before) return stale();
  if (current != all->end()) all->erase(current);
  if (before.generation == UINT64_MAX) return unavailable();
  all->insert(all->begin(),
              Record{.root = std::string(root),
                     .set = {.generation = before.generation + 1, .members = std::move(members)}});
  const auto used =
      std::ranges::count_if(*all, [](const Record& record) { return !record.set.members.empty(); });
  const std::string text = to_json(*all);
  if (static_cast<std::size_t>(used) > kMaxSavedSets || text.size() > kMaxFileSize) {
    return std::unexpected(api::DeleteRefusal{.error = api::DeleteError::set_full,
                                              .message = "the saved review lists are full"});
  }
  if (!write_state_file(file, text)) return unavailable();
  return std::move(all->front().set);
}

}  // namespace maior::server
