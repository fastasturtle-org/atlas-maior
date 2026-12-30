#pragma once

#include <expected>
#include <filesystem>
#include <string>

#include "tree/tree.h"
#include "util/unix_time.h"

namespace maior::layout {

// A plain copy of a tree::Tree in a file, so that the layout benchmark can load a real tree again
// and again without a scan. A benchmark input only, not the snapshot format of the product: the
// columns are those of tree::NodeColumns as they are, little-endian, with a checksum at the end.
// The file holds real names, so it is written with mode 0600 and must stay on the machine.
struct Dump {
  tree::Tree tree;
  UnixTime scan_time = kNoTime;   // the age reference of the tree
  UnixTime time_limit = kNoTime;  // what the scan gave the builder
};

inline constexpr std::string_view kDumpMagic =
    "maior tree dump v1 (benchmark input, not the snapshot format)\n";

// Fails if the file exists.
[[nodiscard]] std::expected<void, std::string> write_dump(const std::filesystem::path& file,
                                                          const Dump& dump);

[[nodiscard]] std::expected<Dump, std::string> read_dump(const std::filesystem::path& file);

// A tree equal to the given one in every field, with the names in node order.
[[nodiscard]] tree::Tree copy_tree(const tree::Tree& tree);

}  // namespace maior::layout
