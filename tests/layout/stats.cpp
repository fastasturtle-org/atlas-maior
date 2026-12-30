#include "layout/stats.h"

#include <array>
#include <bit>
#include <cstdint>
#include <format>
#include <string_view>
#include <unordered_set>

namespace maior::layout {
namespace {

using tree::NodeRef;

// Bits of an unsigned value: 0 for 0.
int bits(std::uint64_t value) { return std::bit_width(value); }

std::uint64_t zigzag(std::int64_t value) {
  return (static_cast<std::uint64_t>(value) << 1) ^ static_cast<std::uint64_t>(value >> 63);
}

class Histogram {
 public:
  void add(int bucket) { ++counts_[static_cast<std::size_t>(std::min(bucket, 64))]; }
  [[nodiscard]] std::string render(std::string_view title, std::uint64_t total) const {
    std::string out = std::format("{} (bits: share)\n ", title);
    for (std::size_t b = 0; b < counts_.size(); ++b) {
      if (counts_[b] == 0) continue;
      out += std::format(" {}:{:.1f}%", b,
                         100.0 * static_cast<double>(counts_[b]) / static_cast<double>(total));
    }
    return out + "\n";
  }

 private:
  std::array<std::uint64_t, 65> counts_{};
};

std::string percent(std::uint64_t part, std::uint64_t total) {
  return std::format(
      "{} ({:.2f}%)", part,
      total == 0 ? 0.0 : 100.0 * static_cast<double>(part) / static_cast<double>(total));
}

}  // namespace

std::string tree_stats(const tree::Tree& tree) {
  const std::size_t n = tree.size();
  std::uint64_t dirs = 0;
  std::uint64_t name_bytes = 0;
  std::uint64_t not_4k = 0;
  std::uint64_t not_512 = 0;
  std::uint64_t blocks_over_32 = 0;
  std::uint64_t logical_over_32 = 0;
  std::uint64_t dir_logical_over_32 = 0;
  std::uint64_t slack_negative = 0;
  Histogram slack;      // files: allocated - logical
  Histogram dir_slack;  // directories
  std::uint64_t no_created = 0;
  std::uint64_t no_modified = 0;
  std::uint64_t same = 0;
  Histogram created_minus_modified;  // zigzag
  Histogram from_parent;             // modified: zigzag of parent - node
  Histogram from_previous;           // modified: zigzag delta from the node before
  Histogram block_width;             // modified: (max - min) of 64 nodes in a row
  Histogram block_width_created;     // created - modified, zigzag, max of 64 nodes
  std::unordered_set<std::string_view> distinct;
  std::uint64_t distinct_bytes = 0;
  std::uint64_t shared_prefix = 0;  // with the sibling before, in tree order

  UnixTime block_min = kNoTime;
  UnixTime block_max = 0;
  std::uint64_t block_created = 0;
  for (std::uint32_t i = 0; i < n; ++i) {
    const NodeRef node(i);
    const std::string_view name = tree.name(node);
    name_bytes += name.size() + 1;
    if (distinct.insert(name).second) distinct_bytes += name.size() + 1;
    const std::uint64_t allocated = tree.allocated(node);
    const std::uint64_t logical = tree.logical(node);
    if (allocated % 4096 != 0) ++not_4k;
    if (allocated % 512 != 0) ++not_512;
    if (allocated / 4096 >= 0xffffffffULL) ++blocks_over_32;
    if (tree.is_dir(node)) {
      ++dirs;
      if (logical >= 0xffffffffULL) ++dir_logical_over_32;
      dir_slack.add(allocated >= logical ? bits(allocated - logical) : 64);
    } else {
      if (logical >= 0xffffffffULL) ++logical_over_32;
      if (allocated < logical) {
        ++slack_negative;
      } else {
        slack.add(bits(allocated - logical));
      }
    }

    const auto created = tree.created(node);
    const auto modified = tree.modified(node);
    if (!created) ++no_created;
    if (!modified) ++no_modified;
    if (created && modified) {
      if (*created == *modified) ++same;
      created_minus_modified.add(bits(zigzag(std::int64_t{*created} - *modified)));
    }
    const NodeRef parent = tree.parent(node);
    if (modified && parent != tree::kNoNode && tree.modified(parent)) {
      from_parent.add(bits(zigzag(std::int64_t{*tree.modified(parent)} - *modified)));
    }
    if (modified && i > 0 && tree.modified(NodeRef(i - 1))) {
      from_previous.add(bits(zigzag(std::int64_t{*modified} - *tree.modified(NodeRef(i - 1)))));
    }
    if (i > 0 && parent == tree.parent(NodeRef(i - 1))) {
      const std::string_view before = tree.name(NodeRef(i - 1));
      std::size_t common = 0;
      while (common < name.size() && common < before.size() && name[common] == before[common]) {
        ++common;
      }
      shared_prefix += common;
    }

    const UnixTime m = modified.value_or(kNoTime);
    block_min = std::min(block_min, m);
    block_max = std::max(block_max, m);
    if (created && modified) {
      block_created = std::max(block_created, zigzag(std::int64_t{*created} - *modified));
    }
    if (i % 64 == 63 || i + 1 == n) {
      block_width.add(bits(block_max - block_min));
      block_width_created.add(bits(block_created));
      block_min = kNoTime;
      block_max = 0;
      block_created = 0;
    }
  }

  const std::uint64_t files = n - dirs;
  std::string out;
  out += std::format("nodes {}, directories {}, files {}\n", n, dirs, files);
  out += std::format("name bytes with NUL {} ({:.2f} B/node); distinct names {} with {} bytes\n",
                     name_bytes, static_cast<double>(name_bytes) / static_cast<double>(n),
                     percent(distinct.size(), n), distinct_bytes);
  out += std::format("prefix shared with the sibling before: {} bytes\n", shared_prefix);
  out += std::format("allocated not a multiple of 4096: {}; of 512: {}\n", percent(not_4k, n),
                     percent(not_512, n));
  out += std::format("allocated 4 KiB blocks over 32 bits: {}\n", blocks_over_32);
  out += std::format("logical over 32 bits: files {}, directories {}\n", logical_over_32,
                     percent(dir_logical_over_32, dirs));
  out += std::format("files with allocated < logical: {}\n", percent(slack_negative, files));
  out += slack.render("files: allocated - logical", files);
  out += dir_slack.render("directories: allocated - logical (64: negative)", dirs);
  out += std::format("unknown created {}, unknown modified {}, created == modified {}\n",
                     percent(no_created, n), percent(no_modified, n), percent(same, n));
  out += created_minus_modified.render("created - modified, zigzag", n);
  out += from_parent.render("modified: parent - node, zigzag", n);
  out += from_previous.render("modified: node - node before, zigzag", n);
  out += block_width.render("modified: max - min of 64 nodes in a row", (n + 63) / 64);
  out +=
      block_width_created.render("created - modified, zigzag, largest of 64 nodes", (n + 63) / 64);
  return out;
}

}  // namespace maior::layout
