#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "tree/tree.h"
#include "util/siphash.h"

namespace maior::store {

inline constexpr std::size_t kShapeMaxBytes = 1 << 20;
inline constexpr std::size_t kShapeHeaderBytes = 80;
inline constexpr std::size_t kShapeBlockBytes = 24;
inline constexpr std::size_t kShapeMaxBlocks =
    (kShapeMaxBytes - kShapeHeaderBytes) / kShapeBlockBytes;
inline constexpr std::uint32_t kNoParent = 0xffffffff;

struct ShapeBlock {
  std::uint64_t hash = 0;  // 0: no hash
  std::uint64_t size = 0;
  std::uint32_t parent = kNoParent;
  bool dir = false;

  bool operator==(const ShapeBlock&) const = default;
};

// The largest blocks of the last scan, a folder before its children, without names.
struct Shape {
  std::uint64_t key = 0;
  SipKey salt{};
  std::uint64_t files = 0;
  std::uint64_t dirs = 0;
  std::uint64_t allocated = 0;
  std::uint64_t finished_unix_ms = 0;
  std::vector<ShapeBlock> blocks;

  bool operator==(const Shape&) const = default;
};

// The path below the root: "" for the root, "a/b" below it. Never 0.
[[nodiscard]] std::uint64_t path_hash(const SipKey& salt, std::string_view relative);
[[nodiscard]] SipKey new_salt();

// `protected_folders`: from store::protected_folders; nothing inside them gets a hash.
[[nodiscard]] Shape make_shape(const tree::Tree& tree, std::uint64_t key, const SipKey& salt,
                               std::uint64_t finished_unix_ms,
                               std::span<const std::string> protected_folders,
                               std::size_t max_blocks = kShapeMaxBlocks);

// Writes any shape, checked or not, so a test can make a broken file with a valid checksum.
[[nodiscard]] std::string encode(const Shape& shape);
// Checks every rule of the format; nullopt on any fault.
[[nodiscard]] std::optional<Shape> decode(std::span<const std::byte> bytes, std::uint64_t key);

[[nodiscard]] std::optional<Shape> load(const std::filesystem::path& file,
                                        std::uint64_t key) noexcept;
[[nodiscard]] bool save(const std::filesystem::path& file, const Shape& shape) noexcept;

}  // namespace maior::store
