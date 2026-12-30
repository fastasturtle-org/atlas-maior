#include "store/shape.h"

#include <algorithm>
#include <array>
#include <queue>
#include <random>

#include "scan/os.h"
#include "store/protected_paths.h"
#include "util/path_root.h"
#include "util/saturate.h"

namespace maior::store {
namespace {

constexpr std::string_view kMagic = "DIRSHAPE";
constexpr std::uint32_t kVersion = 1;
constexpr std::size_t kChecksumAt = 72;

void put(std::string& out, std::uint64_t value, int bytes) {
  for (int i = 0; i < bytes; ++i) out.push_back(static_cast<char>((value >> (8 * i)) & 0xff));
}

std::uint64_t get(std::span<const std::byte> bytes, std::size_t at, int count) {
  std::uint64_t value = 0;
  for (int i = 0; i < count; ++i) {
    value |= std::uint64_t(std::to_integer<unsigned>(bytes[at + i])) << (8 * i);
  }
  return value;
}

std::uint64_t checksum(std::span<const std::byte> bytes) {
  std::uint64_t value = 0xcbf29ce484222325ULL;
  for (std::size_t i = 0; i < bytes.size(); ++i) {
    const auto byte =
        (i >= kChecksumAt && i < kChecksumAt + 8) ? 0u : std::to_integer<unsigned>(bytes[i]);
    value = (value ^ byte) * 0x100000001b3ULL;
  }
  return value;
}

std::span<const std::byte> as_bytes(const std::string& text) {
  return std::as_bytes(std::span(text.data(), text.size()));
}

// A range of children that waits in the queue, keyed by the size of its first child.
struct Pending {
  std::uint64_t size;
  tree::ChildRange rest;
  std::uint32_t parent;

  bool operator<(const Pending& other) const { return size < other.size; }
};

enum class Protection : std::uint8_t { outside, ancestor, inside };

bool contains(std::string_view folder, std::string_view path) {
  return path.starts_with(folder) &&
         (path.size() == folder.size() || is_root(folder) || path[folder.size()] == '/');
}

Protection protection(std::span<const std::string> folders, std::string_view path) {
  if (folders.empty()) return Protection::outside;
  const auto key = path_key(path);
  auto result = Protection::outside;
  for (const auto& folder : folders) {
    if (contains(folder, key)) return Protection::inside;
    if (contains(key, folder)) result = Protection::ancestor;
  }
  return result;
}

}  // namespace

std::uint64_t path_hash(const SipKey& salt, std::string_view relative) {
  const auto hash = siphash24(salt, relative);
  return hash == 0 ? 1 : hash;
}

SipKey new_salt() {
  std::random_device device;
  const auto word = [&] { return (std::uint64_t(device()) << 32) | device(); };
  return {word(), word()};
}

Shape make_shape(const tree::Tree& tree, std::uint64_t key, const SipKey& salt,
                 std::uint64_t finished_unix_ms, std::span<const std::string> protected_folders,
                 std::size_t max_blocks) {
  Shape shape{.key = key,
              .salt = salt,
              .files = tree.files(tree::kRoot),
              .dirs = tree.dirs(tree::kRoot),
              .allocated = tree.allocated(tree::kRoot),
              .finished_unix_ms = finished_unix_ms};
  if (tree.empty() || !tree.is_dir(tree::kRoot) || max_blocks == 0) return shape;
  const std::string root(tree.name(tree::kRoot));
  // Only ancestors of protected folders need another case comparison for their children.
  std::vector<std::string> paths{""};
  std::vector<Protection> privacy{protection(protected_folders, root)};
  shape.blocks.push_back({.size = tree.allocated(tree::kRoot), .dir = true});
  std::priority_queue<Pending> queue;
  const auto enqueue = [&](tree::ChildRange range, std::uint32_t parent) {
    if (!range.empty() && tree.allocated(*range.begin()) > 0) {
      queue.push({tree.allocated(*range.begin()), range, parent});
    }
  };
  enqueue(tree.children(tree::kRoot), 0);
  while (!queue.empty() && shape.blocks.size() < max_blocks) {
    const Pending next = queue.top();
    queue.pop();
    const tree::NodeRef node = *next.rest.begin();
    enqueue(next.rest.slice(1, next.rest.size() - 1), next.parent);
    const auto index = static_cast<std::uint32_t>(shape.blocks.size());
    const std::string& above = paths[next.parent];
    std::string path =
        above.empty() ? std::string(tree.name(node)) : above + "/" + std::string(tree.name(node));
    auto scope = privacy[next.parent];
    shape.blocks.push_back({.hash = scope == Protection::inside ? 0 : path_hash(salt, path),
                            .size = tree.allocated(node),
                            .parent = next.parent,
                            .dir = tree.is_dir(node)});
    if (tree.is_dir(node)) {
      if (scope == Protection::ancestor) {
        scope = protection(protected_folders, is_root(root) ? root + path : root + "/" + path);
      }
      enqueue(tree.children(node), index);
    }
    privacy.push_back(scope);
    paths.push_back(std::move(path));
  }
  return shape;
}

std::string encode(const Shape& shape) {
  std::string out;
  out.reserve(kShapeHeaderBytes + kShapeBlockBytes * shape.blocks.size());
  out += kMagic;
  put(out, kVersion, 4);
  put(out, shape.blocks.size(), 4);
  put(out, shape.key, 8);
  put(out, shape.salt[0], 8);
  put(out, shape.salt[1], 8);
  put(out, shape.files, 8);
  put(out, shape.dirs, 8);
  put(out, shape.allocated, 8);
  put(out, shape.finished_unix_ms, 8);
  put(out, 0, 8);
  for (const ShapeBlock& block : shape.blocks) {
    put(out, block.hash, 8);
    put(out, block.size, 8);
    put(out, block.parent, 4);
    put(out, block.dir ? 1 : 0, 1);
    put(out, 0, 3);
  }
  const auto sum = checksum(as_bytes(out));
  for (int i = 0; i < 8; ++i) out[kChecksumAt + i] = static_cast<char>((sum >> (8 * i)) & 0xff);
  return out;
}

std::optional<Shape> decode(std::span<const std::byte> bytes, std::uint64_t key) {
  if (bytes.size() > kShapeMaxBytes || bytes.size() < kShapeHeaderBytes) return std::nullopt;
  if (!std::ranges::equal(bytes.first(8), std::as_bytes(std::span(kMagic.data(), 8)))) {
    return std::nullopt;
  }
  const std::uint64_t count = get(bytes, 12, 4);
  if (get(bytes, 8, 4) != kVersion || count == 0 ||
      bytes.size() != kShapeHeaderBytes + kShapeBlockBytes * count || get(bytes, 16, 8) != key ||
      get(bytes, kChecksumAt, 8) != checksum(bytes)) {
    return std::nullopt;
  }
  Shape shape{.key = key,
              .salt = {get(bytes, 24, 8), get(bytes, 32, 8)},
              .files = get(bytes, 40, 8),
              .dirs = get(bytes, 48, 8),
              .allocated = get(bytes, 56, 8),
              .finished_unix_ms = get(bytes, 64, 8)};
  shape.blocks.resize(count);
  std::vector<std::uint64_t> children(count, 0);
  for (std::size_t i = 0; i < count; ++i) {
    const std::size_t at = kShapeHeaderBytes + kShapeBlockBytes * i;
    const auto kind = get(bytes, at + 20, 1);
    ShapeBlock& block = shape.blocks[i];
    block = {.hash = get(bytes, at, 8),
             .size = get(bytes, at + 8, 8),
             .parent = static_cast<std::uint32_t>(get(bytes, at + 16, 4)),
             .dir = kind == 1};
    if (kind > 1 || get(bytes, at + 21, 3) != 0) return std::nullopt;
    if (i == 0) {
      if (block.parent != kNoParent || !block.dir || block.size != shape.allocated) {
        return std::nullopt;
      }
      continue;
    }
    if (block.parent >= i || !shape.blocks[block.parent].dir) return std::nullopt;
    children[block.parent] = saturating_add(children[block.parent], block.size);
    if (children[block.parent] > shape.blocks[block.parent].size) return std::nullopt;
  }
  return shape;
}

std::optional<Shape> load(const std::filesystem::path& file, std::uint64_t key) noexcept try {
  const auto in = os::open_private_input(file);
  if (!in || in->size > kShapeMaxBytes) return std::nullopt;
  std::vector<std::byte> bytes(in->size);
  if (!os::read_exact(in->fd, bytes)) return std::nullopt;
  return decode(bytes, key);
} catch (...) {
  return std::nullopt;
}

bool save(const std::filesystem::path& file, const Shape& shape) noexcept try {
  if (shape.blocks.empty() || shape.blocks.size() > kShapeMaxBlocks) return false;
  const std::string bytes = encode(shape);
  const std::string_view part = bytes;
  return os::replace_private_file(file, {&part, 1});
} catch (...) {
  return false;
}

}  // namespace maior::store
