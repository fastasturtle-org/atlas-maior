#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace maior::test {

// Real files on disk for tests and for checks by hand, with a manifest of what was made. Paths are
// relative to the root, '/' between parts, bytes as on disk. All calls are relative to an open
// folder (mkdirat, openat, ...), so paths longer than PATH_MAX work.

enum class Shape : std::uint8_t { file, dir, symlink };

struct DiskEntry {
  std::string path;
  Shape shape = Shape::file;
  std::uint64_t logical = 0;    // a link: the length of its target
  std::uint64_t allocated = 0;  // by lstat when the tree is done
  std::uint64_t inode = 0;
  std::optional<std::int64_t> modified;  // set by the maker; else the time of making
  std::string tag;                       // "sparse", "hard-link", "dangling", ... or empty
  std::string clone_of;                  // the source of a full clone created by the fixture
  bool visible = true;                   // false inside a locked folder
};

// What a scan of the root sees: files count every link of a file, sizes count a file once.
// dirs does not count the root; allocated counts the folders too, the root included.
struct DiskTotals {
  std::uint64_t files = 0;
  std::uint64_t dirs = 0;
  std::uint64_t logical = 0;
  std::uint64_t allocated = 0;
};

class DiskManifest {
 public:
  std::filesystem::path root;
  std::uint64_t root_allocated = 0;
  std::vector<DiskEntry> entries;  // in the order of making
  // What the file system refused, with the reason ("case twins: names differ only in case").
  std::vector<std::string> skipped;

  // Throws std::out_of_range for a path that was not made.
  [[nodiscard]] const DiskEntry& at(std::string_view path) const;
  [[nodiscard]] bool has(std::string_view path) const;
  [[nodiscard]] std::vector<const DiskEntry*> tagged(std::string_view tag) const;
  // The visible entries below the folder (all for ""). A file with many links counts its sizes
  // at the link with the smallest path in byte order.
  [[nodiscard]] DiskTotals totals(std::string_view below = {}) const;
  [[nodiscard]] std::string json() const;
};

class DiskTreeMaker {
 public:
  // The root must exist.
  explicit DiskTreeMaker(std::filesystem::path root);
  DiskTreeMaker(const DiskTreeMaker&) = delete;
  DiskTreeMaker& operator=(const DiskTreeMaker&) = delete;
  ~DiskTreeMaker();

  // Missing parent folders are made (and recorded) on the way, for every call.
  void dir(std::string_view path, std::string_view tag = {});
  // Pattern bytes without zeros, so the file system stores every block.
  void file(std::string_view path, std::uint64_t size, std::string_view tag = {});
  // `size` bytes with no data block but the last byte: allocated is far below logical.
  void sparse(std::string_view path, std::uint64_t size, std::string_view tag = "sparse");
  // Data at the start and at the end, a hole between.
  void holes(std::string_view path, std::uint64_t size, std::string_view tag = "holes");
  void symlink(std::string_view path, std::string_view target, std::string_view tag = {});
  void hard_link(std::string_view path, std::string_view existing);
  // A copy-on-write copy (clonefile); false and a note in skipped when the file system can't.
  bool clone(std::string_view path, std::string_view existing);
  // As file(), but a name the file system refuses (bad bytes, too long, already there as another
  // spelling) is noted in skipped instead of thrown. Returns whether the file was made.
  bool try_file(std::string_view path, std::uint64_t size, std::string_view why,
                std::string_view tag = {});
  // Set when finish() runs, after the folders are complete.
  void modified(std::string_view path, std::int64_t seconds);
  // Mode 000 when finish() runs: a scan cannot read inside.
  void lock(std::string_view path);
  void skip(std::string reason);

  [[nodiscard]] std::size_t size() const { return entries_.size(); }

  DiskManifest finish() &&;

 private:
  int parent_fd(std::string_view path, std::string_view* name);
  void record(std::string_view path, Shape shape, std::uint64_t logical, std::string_view tag);
  void make_parents(std::string_view path);
  void write_data(int fd, std::uint64_t offset, std::uint64_t size);

  std::filesystem::path root_;
  int root_fd_ = -1;
  std::vector<DiskEntry> entries_;
  std::unordered_set<std::string> dirs_;
  std::vector<std::string> skipped_;
  std::vector<std::pair<std::string, std::int64_t>> times_;
  std::vector<std::string> locked_;
  // The last folder that parent_fd() opened, to make many files in one folder cheap.
  std::string cached_dir_;
  int cached_fd_ = -1;
};

struct PresetOptions {
  std::uint32_t seed = 1;
  std::uint32_t files = 0;  // wide, random: 0 for the default of the preset
  std::uint32_t depth = 0;  // deep: 0 for the default
};

// tiny, shapes, hostile-names, links, times, wide, deep, projects, random.
[[nodiscard]] std::span<const std::string_view> preset_names();
// One line per preset, for --help.
[[nodiscard]] std::string_view preset_description(std::string_view name);

// The root must exist and be empty. Throws std::invalid_argument for an unknown name.
DiskManifest make_preset(std::string_view name, const std::filesystem::path& root,
                         const PresetOptions& options = {});

// Gives the owner access to each folder again and removes the tree, also below PATH_MAX depth.
void remove_tree(const std::filesystem::path& root);

// A preset in a new temp folder, removed with its locked folders at the end.
class DiskTree {
 public:
  explicit DiskTree(std::string_view preset, const PresetOptions& options = {});
  DiskTree(const DiskTree&) = delete;
  DiskTree& operator=(const DiskTree&) = delete;
  ~DiskTree();

  // Canonical (/private/var/..., not /var/...), as the scan reports paths.
  [[nodiscard]] const std::filesystem::path& root() const { return manifest_.root; }
  [[nodiscard]] const DiskManifest& manifest() const { return manifest_; }
  [[nodiscard]] std::filesystem::path path(std::string_view relative) const;

 private:
  std::filesystem::path dir_;
  DiskManifest manifest_;
};

}  // namespace maior::test
