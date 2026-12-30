#pragma once

#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

#include "layout/codec.h"
#include "layout/layout.h"

namespace maior::layout {

// The largest power of two up to 4096 that divides all allocated sizes but one in a thousand:
// APFS and ext4 allocate 4 KiB blocks, st_blocks counts 512 bytes, other file systems
// (compression, a small block size) give any multiple of 512. The rest is escaped.
[[nodiscard]] std::uint64_t allocation_unit(const tree::Tree& tree);

class PlainSizes {
 public:
  explicit PlainSizes(const tree::Tree& tree);
  [[nodiscard]] std::uint64_t allocated(NodeRef node) const { return allocated_[node.value()]; }
  [[nodiscard]] std::uint64_t logical(NodeRef node) const { return logical_[node.value()]; }
  void add_bytes(FieldBytes& bytes) const;

 private:
  std::vector<std::uint64_t> allocated_;
  std::vector<std::uint64_t> logical_;
};

// Allocated as 32 bits of allocation units; logical as 32 bits too when `narrow_logical`.
class UnitSizes {
 public:
  UnitSizes(const tree::Tree& tree, bool narrow_logical);
  [[nodiscard]] std::uint64_t allocated(NodeRef node) const { return allocated_[node.value()]; }
  [[nodiscard]] std::uint64_t logical(NodeRef node) const {
    return wide_logical_.empty() ? logical_[node.value()] : wide_logical_[node.value()];
  }
  void add_bytes(FieldBytes& bytes) const;

 private:
  Escaped32 allocated_;
  Escaped32 logical_;
  std::vector<std::uint64_t> wide_logical_;
};

// Logical in 32 bits; allocated is the logical size rounded up to the unit, as for most files,
// or else in a side array of units that a bit per node and its rank point to.
class DerivedSizes {
 public:
  explicit DerivedSizes(const tree::Tree& tree);
  [[nodiscard]] std::uint64_t allocated(NodeRef node) const {
    const std::uint32_t i = node.value();
    if (!other_.test(i)) return (logical_[i] + unit_ - 1) & ~(unit_ - 1);
    return other_allocated_[other_.rank(i)];
  }
  [[nodiscard]] std::uint64_t logical(NodeRef node) const { return logical_[node.value()]; }
  void add_bytes(FieldBytes& bytes) const;

 private:
  std::uint64_t unit_ = 1;
  Escaped32 logical_;
  BitRank other_;
  Escaped32 other_allocated_;
};

class PlainTimes {
 public:
  explicit PlainTimes(const tree::Tree& tree);
  [[nodiscard]] std::optional<UnixTime> created(NodeRef node) const {
    return known_time(created_[node.value()]);
  }
  [[nodiscard]] std::optional<UnixTime> modified(NodeRef node) const {
    return known_time(modified_[node.value()]);
  }
  void add_bytes(FieldBytes& bytes) const;

 private:
  std::vector<UnixTime> created_;
  std::vector<UnixTime> modified_;
};

// Created as a bit "differs from modified" and, where it does, a side array.
class CreatedColumn {
 public:
  CreatedColumn(const tree::Tree& tree);
  [[nodiscard]] UnixTime get(NodeRef node, UnixTime modified) const {
    const std::uint32_t i = node.value();
    return differs_.test(i) ? other_[differs_.rank(i)] : modified;
  }
  [[nodiscard]] std::size_t bytes() const { return differs_.bytes() + capacity_bytes(other_); }

 private:
  BitRank differs_;
  std::vector<UnixTime> other_;
};

// Modified as a plain array; created as CreatedColumn.
class SameTimes {
 public:
  explicit SameTimes(const tree::Tree& tree);
  [[nodiscard]] std::optional<UnixTime> created(NodeRef node) const {
    return known_time(created_.get(node, modified_[node.value()]));
  }
  [[nodiscard]] std::optional<UnixTime> modified(NodeRef node) const {
    return known_time(modified_[node.value()]);
  }
  void add_bytes(FieldBytes& bytes) const;

 private:
  std::vector<UnixTime> modified_;
  CreatedColumn created_;
};

// Modified as runs: a bit where the time differs from the node before, and the time of each run.
// Siblings in a checkout or an unpacked package share one time.
class RunTimes {
 public:
  explicit RunTimes(const tree::Tree& tree);
  [[nodiscard]] std::optional<UnixTime> created(NodeRef node) const {
    return known_time(created_.get(node, raw_modified(node)));
  }
  [[nodiscard]] std::optional<UnixTime> modified(NodeRef node) const {
    return known_time(raw_modified(node));
  }
  void add_bytes(FieldBytes& bytes) const;

 private:
  [[nodiscard]] UnixTime raw_modified(NodeRef node) const {
    return runs_[starts_.rank(node.value() + 1) - 1];
  }

  BitRank starts_;
  std::vector<UnixTime> runs_;
  CreatedColumn created_;
};

// Modified as a varint of the zigzag difference to the node before, with the plain time and
// the byte offset every kBlock nodes.
class VarintTimes {
 public:
  static constexpr std::size_t kBlock = 32;

  explicit VarintTimes(const tree::Tree& tree);
  [[nodiscard]] std::optional<UnixTime> created(NodeRef node) const {
    return known_time(created_.get(node, raw_modified(node)));
  }
  [[nodiscard]] std::optional<UnixTime> modified(NodeRef node) const {
    return known_time(raw_modified(node));
  }
  void add_bytes(FieldBytes& bytes) const;

 private:
  [[nodiscard]] UnixTime raw_modified(NodeRef node) const;

  struct Checkpoint {
    UnixTime time = kNoTime;
    std::uint32_t offset = 0;
  };
  std::vector<Checkpoint> checkpoints_;
  std::vector<std::uint8_t> deltas_;
  CreatedColumn created_;
};

// As the product: a 32-bit offset per node into NUL-terminated names.
class PlainNames {
 public:
  explicit PlainNames(const tree::Tree& tree);
  [[nodiscard]] std::string_view name(NodeRef node, NameScratch& /*scratch*/) const {
    return text_.data() + offsets_[node.value()];
  }
  void add_bytes(FieldBytes& bytes) const;

 private:
  std::vector<std::uint32_t> offsets_;
  std::vector<char> text_;
};

// Front-coded against the node before, in node order.
class FrontNames {
 public:
  explicit FrontNames(const tree::Tree& tree);
  [[nodiscard]] std::string_view name(NodeRef node, NameScratch& scratch) const {
    return names_.get(node.value(), scratch);
  }
  void add_bytes(FieldBytes& bytes) const { bytes.names += names_.bytes(); }

 private:
  FrontCoded names_;
};

// As PlainNames, but each distinct name is in the text once.
class DedupNames {
 public:
  explicit DedupNames(const tree::Tree& tree);
  [[nodiscard]] std::string_view name(NodeRef node, NameScratch& /*scratch*/) const {
    return text_.data() + offsets_[node.value()];
  }
  void add_bytes(FieldBytes& bytes) const;

 private:
  std::vector<std::uint32_t> offsets_;
  std::vector<char> text_;
};

// Each distinct name once, in byte order, NUL-terminated; a node keeps the id of its name in
// as few bytes as the largest id needs.
class DictNames {
 public:
  explicit DictNames(const tree::Tree& tree);
  [[nodiscard]] std::string_view name(NodeRef node, NameScratch& /*scratch*/) const {
    return text_.data() + offsets_[ids_[node.value()]];
  }
  [[nodiscard]] std::uint32_t name_id(NodeRef node) const { return ids_[node.value()]; }
  [[nodiscard]] std::size_t name_count() const { return offsets_.size(); }
  template <class F>
  void for_each_name(F&& fn) const {
    for (std::uint32_t id = 0; id < offsets_.size(); ++id) {
      fn(id, std::string_view(text_.data() + offsets_[id]));
    }
  }
  void add_bytes(FieldBytes& bytes) const;

 private:
  PackedIds ids_;
  std::vector<std::uint32_t> offsets_;
  std::vector<char> text_;
};

// DictNames with the dictionary front-coded: names in byte order share long prefixes.
class DictFrontNames {
 public:
  explicit DictFrontNames(const tree::Tree& tree);
  [[nodiscard]] std::string_view name(NodeRef node, NameScratch& scratch) const {
    return names_.get(ids_[node.value()], scratch);
  }
  [[nodiscard]] std::uint32_t name_id(NodeRef node) const { return ids_[node.value()]; }
  [[nodiscard]] std::size_t name_count() const { return names_.size(); }
  template <class F>
  void for_each_name(F&& fn) const {
    names_.for_each(fn);
  }
  void add_bytes(FieldBytes& bytes) const { bytes.names += ids_.bytes() + names_.bytes(); }

 private:
  PackedIds ids_;
  FrontCoded names_;
};

}  // namespace maior::layout
