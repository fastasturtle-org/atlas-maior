#pragma once

#include <memory>
#include <string>

#include "removal/confirmation.h"

namespace maior::removal {

struct DialogText {
  std::string title;
  std::string message;
};

// Control characters, direction marks, invisible characters and slash look-alikes
// (deceptive_char in util/utf8.h) become '?' and bytes that are not UTF-8 U+FFFD, so a
// name cannot change how the rest of the text reads.
[[nodiscard]] std::string shown_path(std::string_view path);
// The same, cut in the middle with "…" to at most `limit` characters.
[[nodiscard]] std::string shown_path(std::string_view path, std::size_t limit);

// Paths in the set dialog keep their start and end; the whole text stays near 2,000 characters.
inline constexpr std::size_t kSetDialogPathLength = 120;
// Decimal units, as Finder: "1.2 GB".
[[nodiscard]] std::string shown_size(std::uint64_t bytes);
// "80,371"
[[nodiscard]] std::string grouped(std::uint64_t n);
[[nodiscard]] DialogText dialog_text(const Question& question);
[[nodiscard]] DialogText dialog_text(const SetQuestion& question);

[[nodiscard]] std::shared_ptr<Confirmation> system_dialog();

}  // namespace maior::removal
