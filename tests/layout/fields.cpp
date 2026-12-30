#include "layout/fields.h"

#include <algorithm>
#include <array>
#include <bit>
#include <stdexcept>
#include <unordered_map>

namespace maior::layout {
namespace {

std::uint64_t round_up(std::uint64_t value, std::uint64_t unit) {
  return (value + unit - 1) & ~(unit - 1);
}

UnixTime created_of(const tree::Tree& tree, NodeRef node) {
  return tree.created(node).value_or(kNoTime);
}

UnixTime modified_of(const tree::Tree& tree, NodeRef node) {
  return tree.modified(node).value_or(kNoTime);
}

}  // namespace

std::uint64_t allocation_unit(const tree::Tree& tree) {
  constexpr int kLargest = 12;
  std::array<std::size_t, kLargest + 1> by_zeros{};
  for (std::uint32_t i = 0; i < tree.size(); ++i) {
    const std::uint64_t allocated = tree.allocated(NodeRef(i));
    ++by_zeros[allocated == 0 ? kLargest : std::min(std::countr_zero(allocated), kLargest)];
  }
  const std::size_t allowed = tree.size() / 1000;
  std::size_t below = 0;  // values with fewer trailing zeros than `zeros`
  int zeros = 0;
  for (; zeros < kLargest; ++zeros) {
    if (below + by_zeros[zeros] > allowed) break;
    below += by_zeros[zeros];
  }
  return std::uint64_t{1} << zeros;
}

PlainSizes::PlainSizes(const tree::Tree& tree) {
  allocated_.reserve(tree.size());
  logical_.reserve(tree.size());
  for (std::uint32_t i = 0; i < tree.size(); ++i) {
    allocated_.push_back(tree.allocated(NodeRef(i)));
    logical_.push_back(tree.logical(NodeRef(i)));
  }
}

void PlainSizes::add_bytes(FieldBytes& bytes) const {
  bytes.allocated += capacity_bytes(allocated_);
  bytes.logical += capacity_bytes(logical_);
}

UnitSizes::UnitSizes(const tree::Tree& tree, bool narrow_logical)
    : allocated_(allocation_unit(tree)) {
  for (std::uint32_t i = 0; i < tree.size(); ++i) {
    allocated_.push_back(tree.allocated(NodeRef(i)));
    if (narrow_logical) {
      logical_.push_back(tree.logical(NodeRef(i)));
    } else {
      wide_logical_.push_back(tree.logical(NodeRef(i)));
    }
  }
  allocated_.shrink();
  logical_.shrink();
  wide_logical_.shrink_to_fit();
}

void UnitSizes::add_bytes(FieldBytes& bytes) const {
  bytes.allocated += allocated_.bytes();
  bytes.logical += logical_.bytes() + capacity_bytes(wide_logical_);
}

DerivedSizes::DerivedSizes(const tree::Tree& tree)
    : unit_(allocation_unit(tree)), other_allocated_(unit_) {
  std::vector<bool> other(tree.size());
  for (std::uint32_t i = 0; i < tree.size(); ++i) {
    const std::uint64_t logical = tree.logical(NodeRef(i));
    const std::uint64_t allocated = tree.allocated(NodeRef(i));
    logical_.push_back(logical);
    if (round_up(logical, unit_) != allocated) {
      other[i] = true;
      other_allocated_.push_back(allocated);
    }
  }
  other_ = BitRank(other);
  logical_.shrink();
  other_allocated_.shrink();
}

void DerivedSizes::add_bytes(FieldBytes& bytes) const {
  bytes.allocated += other_.bytes() + other_allocated_.bytes();
  bytes.logical += logical_.bytes();
}

PlainTimes::PlainTimes(const tree::Tree& tree) {
  created_.reserve(tree.size());
  modified_.reserve(tree.size());
  for (std::uint32_t i = 0; i < tree.size(); ++i) {
    created_.push_back(created_of(tree, NodeRef(i)));
    modified_.push_back(modified_of(tree, NodeRef(i)));
  }
}

void PlainTimes::add_bytes(FieldBytes& bytes) const {
  bytes.times += capacity_bytes(created_) + capacity_bytes(modified_);
}

CreatedColumn::CreatedColumn(const tree::Tree& tree) {
  std::vector<bool> differs(tree.size());
  for (std::uint32_t i = 0; i < tree.size(); ++i) {
    const UnixTime created = created_of(tree, NodeRef(i));
    if (created != modified_of(tree, NodeRef(i))) {
      differs[i] = true;
      other_.push_back(created);
    }
  }
  differs_ = BitRank(differs);
  other_.shrink_to_fit();
}

SameTimes::SameTimes(const tree::Tree& tree) : created_(tree) {
  modified_.reserve(tree.size());
  for (std::uint32_t i = 0; i < tree.size(); ++i) {
    modified_.push_back(modified_of(tree, NodeRef(i)));
  }
}

void SameTimes::add_bytes(FieldBytes& bytes) const {
  bytes.times += capacity_bytes(modified_) + created_.bytes();
}

RunTimes::RunTimes(const tree::Tree& tree) : created_(tree) {
  std::vector<bool> starts(tree.size());
  for (std::uint32_t i = 0; i < tree.size(); ++i) {
    const UnixTime time = modified_of(tree, NodeRef(i));
    if (i == 0 || time != runs_.back()) {
      starts[i] = true;
      runs_.push_back(time);
    }
  }
  starts_ = BitRank(starts);
  runs_.shrink_to_fit();
}

void RunTimes::add_bytes(FieldBytes& bytes) const {
  bytes.times += starts_.bytes() + capacity_bytes(runs_) + created_.bytes();
}

VarintTimes::VarintTimes(const tree::Tree& tree) : created_(tree) {
  UnixTime before = 0;
  for (std::uint32_t i = 0; i < tree.size(); ++i) {
    const UnixTime time = modified_of(tree, NodeRef(i));
    if (i % kBlock == 0) {
      if (deltas_.size() > UINT32_MAX) throw std::length_error("time deltas over 4 GiB");
      checkpoints_.push_back({.time = time, .offset = static_cast<std::uint32_t>(deltas_.size())});
    } else {
      put_varint(deltas_, zigzag(std::int64_t{time} - before));
    }
    before = time;
  }
  checkpoints_.shrink_to_fit();
  deltas_.shrink_to_fit();
}

UnixTime VarintTimes::raw_modified(NodeRef node) const {
  const std::uint32_t i = node.value();
  const Checkpoint& checkpoint = checkpoints_[i / kBlock];
  std::int64_t time = checkpoint.time;
  const std::uint8_t* at = deltas_.data() + checkpoint.offset;
  for (std::uint32_t k = i % kBlock; k > 0; --k) time += unzigzag(get_varint(at));
  return static_cast<UnixTime>(time);
}

void VarintTimes::add_bytes(FieldBytes& bytes) const {
  bytes.times += capacity_bytes(checkpoints_) + capacity_bytes(deltas_) + created_.bytes();
}

PlainNames::PlainNames(const tree::Tree& tree) {
  offsets_.reserve(tree.size());
  for (std::uint32_t i = 0; i < tree.size(); ++i) {
    const std::string_view name = tree.name(NodeRef(i));
    offsets_.push_back(static_cast<std::uint32_t>(text_.size()));
    text_.insert(text_.end(), name.begin(), name.end());
    text_.push_back('\0');
  }
  text_.shrink_to_fit();
}

void PlainNames::add_bytes(FieldBytes& bytes) const {
  bytes.names += capacity_bytes(offsets_) + capacity_bytes(text_);
}

FrontNames::FrontNames(const tree::Tree& tree) {
  for (std::uint32_t i = 0; i < tree.size(); ++i) names_.push_back(tree.name(NodeRef(i)));
  names_.shrink();
}

namespace {

// The distinct names in byte order, and the id of each node's name.
struct Dictionary {
  std::vector<std::string_view> names;
  std::vector<std::uint32_t> ids;
};

Dictionary make_dictionary(const tree::Tree& tree) {
  Dictionary dictionary;
  std::unordered_map<std::string_view, std::uint32_t> first_ids;
  dictionary.ids.reserve(tree.size());
  for (std::uint32_t i = 0; i < tree.size(); ++i) {
    const std::string_view name = tree.name(NodeRef(i));
    const auto [at, added] =
        first_ids.try_emplace(name, static_cast<std::uint32_t>(dictionary.names.size()));
    if (added) dictionary.names.push_back(name);
    dictionary.ids.push_back(at->second);
  }
  std::vector<std::uint32_t> order(dictionary.names.size());
  for (std::uint32_t k = 0; k < order.size(); ++k) order[k] = k;
  std::ranges::sort(order, {}, [&](std::uint32_t k) { return dictionary.names[k]; });
  std::vector<std::uint32_t> sorted_id(order.size());
  std::vector<std::string_view> sorted(order.size());
  for (std::uint32_t k = 0; k < order.size(); ++k) {
    sorted_id[order[k]] = k;
    sorted[k] = dictionary.names[order[k]];
  }
  for (std::uint32_t& id : dictionary.ids) id = sorted_id[id];
  dictionary.names = std::move(sorted);
  return dictionary;
}

}  // namespace

DedupNames::DedupNames(const tree::Tree& tree) {
  const Dictionary dictionary = make_dictionary(tree);
  std::vector<std::uint32_t> offset_of_id;
  offset_of_id.reserve(dictionary.names.size());
  for (const std::string_view name : dictionary.names) {
    offset_of_id.push_back(static_cast<std::uint32_t>(text_.size()));
    text_.insert(text_.end(), name.begin(), name.end());
    text_.push_back('\0');
  }
  text_.shrink_to_fit();
  offsets_.reserve(dictionary.ids.size());
  for (const std::uint32_t id : dictionary.ids) offsets_.push_back(offset_of_id[id]);
}

void DedupNames::add_bytes(FieldBytes& bytes) const {
  bytes.names += capacity_bytes(offsets_) + capacity_bytes(text_);
}

DictNames::DictNames(const tree::Tree& tree) {
  const Dictionary dictionary = make_dictionary(tree);
  ids_ = PackedIds(dictionary.ids);
  offsets_.reserve(dictionary.names.size());
  for (const std::string_view name : dictionary.names) {
    offsets_.push_back(static_cast<std::uint32_t>(text_.size()));
    text_.insert(text_.end(), name.begin(), name.end());
    text_.push_back('\0');
  }
  text_.shrink_to_fit();
}

void DictNames::add_bytes(FieldBytes& bytes) const {
  bytes.names += ids_.bytes() + capacity_bytes(offsets_) + capacity_bytes(text_);
}

DictFrontNames::DictFrontNames(const tree::Tree& tree) {
  const Dictionary dictionary = make_dictionary(tree);
  ids_ = PackedIds(dictionary.ids);
  for (const std::string_view name : dictionary.names) names_.push_back(name);
  names_.shrink();
}

}  // namespace maior::layout
