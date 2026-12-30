#pragma once

#include <cstdint>
#include <memory_resource>
#include <stop_token>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "scan/scan.h"

namespace maior::os::win {

// Each worker records identities in listing order, in parallel with its file
// chunks. No shared table or separate open per ordinary directory entry.
class LinkIndex {
 public:
  explicit LinkIndex(std::pmr::memory_resource* memory = nullptr);
  void new_chunk(std::size_t capacity) { chunks_.emplace_back(memory_).ids.reserve(capacity); }
  // A 128-bit identifier that doesn't fit the listing can be reported as -1.
  void add(std::uint64_t id) { chunks_.back().ids.push_back(id == UINT64_MAX ? 0 : id); }
  // Keep the carry until removing duplicate charges. Saturating the initial
  // sum would discard bytes that can matter after subtraction.
  void count(Totals& own, std::uint32_t parent, std::uint64_t allocated, std::uint64_t logical) {
    own.allocated += allocated;
    own.logical += logical;
    if (own.allocated < allocated) ++carry_[parent].allocated;
    if (own.logical < logical) ++carry_[parent].logical;
  }

  // A summary keeps no file names after finishing a directory.
  void folder(std::uint32_t child, std::string_view name);
  void summary(std::uint64_t id, std::uint32_t parent, std::string_view name,
               std::uint64_t allocated, std::uint64_t logical);
  void end_folder();

  void append(LinkIndex&& other);
  // Release singleton IDs before the walk allocates the result's directory array.
  bool collect(std::stop_token stop);
  bool resolve(ScanResult& result, std::stop_token stop);

 private:
  struct Sizes {
    std::uint64_t allocated;
    std::uint64_t logical;
  };
  struct Summary {
    Sizes sizes;
    std::uint32_t parent;
    std::uint32_t next;
  };
  // Large lengths are the exception. UINT32_MAX in logical makes allocated
  // an index into the block's full-width sizes.
  struct SmallSummary {
    std::uint32_t allocated;
    std::uint32_t logical;
    std::uint32_t parent;
    std::uint32_t next;
  };
  struct Block {
    explicit Block(std::pmr::memory_resource* memory) : ids(memory), summaries(memory) {}
    std::pmr::vector<std::uint64_t> ids;
    std::pmr::vector<SmallSummary> summaries;
    std::vector<Sizes> large;
  };
  struct Candidate {
    std::uint64_t id;
    std::uint32_t block;
    std::uint32_t index;
    std::uint32_t group;
  };
  struct Child {
    std::uint32_t id;
    std::size_t offset;
  };

  std::pmr::memory_resource* memory_;
  std::vector<Block> chunks_;
  std::vector<Candidate> hits_;
  std::uint32_t group_count_ = 0;
  std::vector<Summary> summaries_;
  std::unordered_map<std::uint32_t, Sizes> carry_;
  // Scratch for the relative order of files and subfolders in one listing.
  std::string names_;
  std::vector<Child> children_;
  std::vector<std::size_t> offsets_;
};

}  // namespace maior::os::win
