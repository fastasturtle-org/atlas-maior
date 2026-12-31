#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "api/backend.h"
#include "removal/delete_set.h"
#include "util/drive_review.h"
#include "util/fd.h"

namespace maior::server {

// A member of the delete set and its kept items, by absolute path.
struct SavedMember {
  std::string path;
  std::vector<std::string> kept;
  std::optional<os::DriveReview> drive_review;
  removal::MarkKind kind = removal::MarkKind::unknown;

  bool operator==(const SavedMember&) const = default;
};

inline constexpr std::size_t kMaxSavedSets = 50;

// <home_folder()>/.local/state/maior/delete-set.json; nullopt without a home directory.
[[nodiscard]] std::optional<std::filesystem::path> default_delete_set_file();

struct SavedSet {
  std::uint64_t generation = 0;
  std::vector<SavedMember> members;

  bool operator==(const SavedSet&) const = default;
};

[[nodiscard]] std::expected<SavedSet, api::DeleteRefusal> load_delete_set(
    const std::filesystem::path& file, std::string_view root);

// Reserve this exact root for the lifetime of a delete, leaving the other roots writable.
[[nodiscard]] std::expected<Fd, api::DeleteRefusal> reserve_delete_set(
    const std::filesystem::path& file, std::string_view root, const SavedSet& before);

// Under an interprocess lock, compare the whole previous record (including legacy files with
// no generation) and replace only this root. An empty set keeps its generation.
[[nodiscard]] std::expected<SavedSet, api::DeleteRefusal> save_delete_set(
    const std::filesystem::path& file, std::string_view root, std::vector<SavedMember> members,
    const SavedSet& before = {}, const Fd& reservation = {});

}  // namespace maior::server
