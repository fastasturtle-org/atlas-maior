#pragma once

#include <cstdint>
#include <string_view>
#include <vector>

#include "layout/baseline.h"
#include "layout/fields.h"
#include "layout/layout.h"
#include "layout/structure.h"

namespace maior::layout {

// A layout made of one part for each field group, so that a candidate changes one part.
template <class Structure, class Sizes, class Times, class Names>
class Composite {
 public:
  explicit Composite(const tree::Tree& tree)
      : structure_(tree), sizes_(tree), times_(tree), names_(tree) {}

  [[nodiscard]] std::size_t size() const { return structure_.size(); }
  [[nodiscard]] NodeKind kind(NodeRef node) const { return structure_.kind(node); }
  [[nodiscard]] ChildRange children(NodeRef node) const { return structure_.children(node); }
  [[nodiscard]] ChildRange next_level(ChildRange range) const {
    if (range.empty()) return {};
    const NodeRef last((*range.begin()).value() + static_cast<std::uint32_t>(range.size()) - 1);
    return {(*children(*range.begin()).begin()).value(), (*children(last).end()).value()};
  }
  [[nodiscard]] NodeRef parent(NodeRef node) const { return structure_.parent(node); }
  [[nodiscard]] std::uint64_t files(NodeRef node) const { return structure_.files(node); }
  [[nodiscard]] std::uint64_t dirs(NodeRef node) const { return structure_.dirs(node); }
  [[nodiscard]] std::uint64_t allocated(NodeRef node) const { return sizes_.allocated(node); }
  [[nodiscard]] std::uint64_t logical(NodeRef node) const { return sizes_.logical(node); }
  [[nodiscard]] std::optional<UnixTime> created(NodeRef node) const { return times_.created(node); }
  [[nodiscard]] std::optional<UnixTime> modified(NodeRef node) const {
    return times_.modified(node);
  }
  [[nodiscard]] std::string_view name(NodeRef node, NameScratch& scratch) const {
    return names_.name(node, scratch);
  }

  [[nodiscard]] std::uint32_t name_id(NodeRef node) const
    requires requires(const Names& names) { names.name_id(node); }
  {
    return names_.name_id(node);
  }
  [[nodiscard]] std::size_t name_count() const
    requires requires(const Names& names) { names.name_count(); }
  {
    return names_.name_count();
  }
  template <class F>
  void for_each_name(F&& fn) const
    requires requires(const Names& names) { names.name_count(); }
  {
    names_.for_each_name(fn);
  }

  [[nodiscard]] FieldBytes bytes() const {
    FieldBytes bytes;
    structure_.add_bytes(bytes);
    sizes_.add_bytes(bytes);
    times_.add_bytes(bytes);
    names_.add_bytes(bytes);
    return bytes;
  }

 private:
  Structure structure_;
  Sizes sizes_;
  Times times_;
  Names names_;
};

// Each candidate below changes one part of the product layout (the plain parts, one array per
// field, as the baseline).
struct NarrowAllocated : UnitSizes {
  explicit NarrowAllocated(const tree::Tree& tree) : UnitSizes(tree, false) {}
};

struct NarrowSizes : UnitSizes {
  explicit NarrowSizes(const tree::Tree& tree) : UnitSizes(tree, true) {}
};

struct AllocatedUnits : Composite<PlainStructure, NarrowAllocated, PlainTimes, PlainNames> {
  static constexpr std::string_view kName = "allocated-units";
  using Composite::Composite;
};

struct Sizes32 : Composite<PlainStructure, NarrowSizes, PlainTimes, PlainNames> {
  static constexpr std::string_view kName = "sizes-32";
  using Composite::Composite;
};

struct SizesDerived : Composite<PlainStructure, DerivedSizes, PlainTimes, PlainNames> {
  static constexpr std::string_view kName = "sizes-derived";
  using Composite::Composite;
};

struct TimesSame : Composite<PlainStructure, PlainSizes, SameTimes, PlainNames> {
  static constexpr std::string_view kName = "times-same";
  using Composite::Composite;
};

struct TimesRuns : Composite<PlainStructure, PlainSizes, RunTimes, PlainNames> {
  static constexpr std::string_view kName = "times-runs";
  using Composite::Composite;
};

struct TimesVarint : Composite<PlainStructure, PlainSizes, VarintTimes, PlainNames> {
  static constexpr std::string_view kName = "times-varint";
  using Composite::Composite;
};

struct NamesFront : Composite<PlainStructure, PlainSizes, PlainTimes, FrontNames> {
  static constexpr std::string_view kName = "names-front";
  using Composite::Composite;
};

struct NamesDict : Composite<PlainStructure, PlainSizes, PlainTimes, DictNames> {
  static constexpr std::string_view kName = "names-dict";
  using Composite::Composite;
};

struct NamesDedup : Composite<PlainStructure, PlainSizes, PlainTimes, DedupNames> {
  static constexpr std::string_view kName = "names-dedup";
  using Composite::Composite;
};

struct NamesDictFront : Composite<PlainStructure, PlainSizes, PlainTimes, DictFrontNames> {
  static constexpr std::string_view kName = "names-dict-front";
  using Composite::Composite;
};

struct DirsSplit : Composite<DirStructure, PlainSizes, PlainTimes, PlainNames> {
  static constexpr std::string_view kName = "dirs-split";
  using Composite::Composite;
};

struct Compact : Composite<DirStructure, DerivedSizes, RunTimes, DictFrontNames> {
  static constexpr std::string_view kName = "compact";
  using Composite::Composite;
};

struct CompactDict : Composite<DirStructure, DerivedSizes, RunTimes, DictNames> {
  static constexpr std::string_view kName = "compact-dict";
  using Composite::Composite;
};

struct CompactDedup : Composite<DirStructure, DerivedSizes, RunTimes, DedupNames> {
  static constexpr std::string_view kName = "compact-dedup";
  using Composite::Composite;
};

// What a treemap request reads for each child in one 16-byte record (allocated, children,
// kind); the rest in arrays of their own.
class HotCold {
 public:
  static constexpr std::string_view kName = "hot-cold";

  explicit HotCold(const tree::Tree& tree);

  [[nodiscard]] std::size_t size() const { return hot_.size(); }
  [[nodiscard]] NodeKind kind(NodeRef node) const {
    return (hot_[node.value()].count_and_kind & kDirBit) != 0 ? NodeKind::dir : NodeKind::file;
  }
  [[nodiscard]] ChildRange children(NodeRef node) const {
    const Hot& hot = hot_[node.value()];
    return {hot.first_child, hot.first_child + (hot.count_and_kind & ~kDirBit)};
  }
  [[nodiscard]] ChildRange next_level(ChildRange range) const {
    if (range.empty()) return {};
    const NodeRef last((*range.begin()).value() + static_cast<std::uint32_t>(range.size()) - 1);
    return {(*children(*range.begin()).begin()).value(), (*children(last).end()).value()};
  }
  [[nodiscard]] NodeRef parent(NodeRef node) const;
  [[nodiscard]] std::uint64_t files(NodeRef node) const { return files_[node.value()]; }
  [[nodiscard]] std::uint64_t dirs(NodeRef node) const { return dirs_[node.value()]; }
  [[nodiscard]] std::uint64_t allocated(NodeRef node) const { return hot_[node.value()].allocated; }
  [[nodiscard]] std::uint64_t logical(NodeRef node) const { return logical_[node.value()]; }
  [[nodiscard]] std::optional<UnixTime> created(NodeRef node) const {
    return known_time(created_[node.value()]);
  }
  [[nodiscard]] std::optional<UnixTime> modified(NodeRef node) const {
    return known_time(modified_[node.value()]);
  }
  [[nodiscard]] std::string_view name(NodeRef node, NameScratch& scratch) const {
    return names_.name(node, scratch);
  }
  [[nodiscard]] FieldBytes bytes() const;

 private:
  static constexpr std::uint32_t kDirBit = 1U << 31;

  struct Hot {
    std::uint64_t allocated = 0;
    std::uint32_t first_child = 0;
    std::uint32_t count_and_kind = 0;
  };

  std::vector<Hot> hot_;
  std::vector<std::uint64_t> logical_;
  std::vector<std::uint32_t> files_;
  std::vector<std::uint32_t> dirs_;
  std::vector<UnixTime> created_;
  std::vector<UnixTime> modified_;
  PlainNames names_;
};

}  // namespace maior::layout
