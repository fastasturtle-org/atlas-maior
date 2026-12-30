#include "scan/windows_links.h"

#include <algorithm>
#include <bit>
#include <iterator>
#include <map>
#include <optional>
#include <ranges>
#include <tuple>
#include <unordered_map>
#include <utility>

#include "scan/os.h"
#include "scan/windows_util.h"
#include "util/free_storage.h"

namespace maior::os::win {
namespace {

struct NameAndSize {
  std::string_view name;
  std::uint64_t allocated;
  std::uint64_t logical;
  std::uint32_t parent;
};

// NTFS record numbers are dense in the low bits. Two bits per bucket rule
// out most singletons. A collision only adds work to the exact comparison.
struct Bucket {
  std::uint64_t seen = 0;
  std::uint64_t repeated = 0;
};

class Paths {
 public:
  explicit Paths(const ScanResult& scan) : scan_(scan) {}

  bool before(const NameAndSize& a, const NameAndSize& b) {
    if (a.parent == b.parent) return a.name < b.name;
    parts(a, left_);
    parts(b, right_);
    return std::lexicographical_compare(left_.rbegin(), left_.rend(), right_.rbegin(),
                                        right_.rend());
  }

  std::optional<Dir> open(std::uint32_t parent) {
    auto dir = Dir::open(to_wide(scan_.root().name.view()));
    if (!dir) return {};
    parts({.name = {}, .parent = parent}, left_);
    for (auto it = left_.rbegin(); it != left_.rend() - 1; ++it) {
      auto child = dir->open_at(it->data());
      if (!child) return {};
      dir = std::move(child);
    }
    const auto current = dir->info();
    const auto& expected = scan_.dirs[parent].identity;
    if (!current || current->dev != expected.dev || current->file_id != expected.file_id) return {};
    return std::move(*dir);
  }

 private:
  void parts(const NameAndSize& file, std::vector<std::string_view>& out) const {
    out.clear();
    out.push_back(file.name);
    for (auto parent = file.parent; parent != 0; parent = scan_.dirs[parent].parent)
      out.push_back(scan_.dirs[parent].name.view());
  }

  const ScanResult& scan_;
  std::vector<std::string_view> left_, right_;
};

}  // namespace

LinkIndex::LinkIndex(std::pmr::memory_resource* memory)
    : memory_(memory && memory != std::pmr::new_delete_resource() ? memory : page_memory()) {}

void LinkIndex::folder(std::uint32_t child, std::string_view name) {
  children_.push_back({child, names_.size()});
  names_.append(name);
  names_.push_back('\0');
}

void LinkIndex::summary(std::uint64_t id, std::uint32_t parent, std::string_view name,
                        std::uint64_t allocated, std::uint64_t logical) {
  if (!id || id == UINT64_MAX) return;
  if (chunks_.empty() || chunks_.back().ids.size() == chunks_.back().ids.capacity()) {
    new_chunk(32768);
    chunks_.back().summaries.reserve(32768);
  }
  auto& chunk = chunks_.back();
  chunk.ids.push_back(id);
  if (allocated > UINT32_MAX || logical >= UINT32_MAX) {
    chunk.summaries.push_back(
        {static_cast<std::uint32_t>(chunk.large.size()), UINT32_MAX, parent, kNoParent});
    chunk.large.push_back({allocated, logical});
  } else {
    chunk.summaries.push_back({static_cast<std::uint32_t>(allocated),
                               static_cast<std::uint32_t>(logical), parent, kNoParent});
  }
  offsets_.push_back(names_.size());
  names_.append(name);
  names_.push_back('\0');
}

void LinkIndex::end_folder() {
  // For subtree totals the order of two files in one directory is immaterial.
  // Against a descendant we need just the first folder sorting after the
  // file. Its path, as a prefix, sorts before everything inside that folder.
  if (!children_.empty() && !offsets_.empty()) {
    const auto name = [&](const Child& child) {
      return std::string_view(names_.data() + child.offset);
    };
    std::ranges::sort(children_, {}, name);
    auto block = chunks_.size();
    std::size_t next = 0;
    for (auto offset : std::views::reverse(offsets_)) {
      if (!next) next = chunks_[--block].summaries.size();
      auto& file = chunks_[block].summaries[--next];
      const auto child =
          std::ranges::upper_bound(children_, std::string_view(names_.data() + offset), {}, name);
      if (child != children_.end()) file.next = child->id;
    }
  }
  offsets_.clear();
  children_.clear();
  names_.clear();
}

void LinkIndex::append(LinkIndex&& other) {
  std::ranges::move(other.chunks_, std::back_inserter(chunks_));
  // Each directory belongs to just one worker.
  if (!other.carry_.empty()) carry_.merge(other.carry_);
  free_storage(other.names_);
  free_storage(other.offsets_);
  free_storage(other.children_);
}

bool LinkIndex::collect(std::stop_token stop) {
  if (chunks_.empty()) return true;
  std::size_t files = 0;
  for (const auto& part : chunks_) files += part.ids.size();
  const auto width = std::bit_ceil(std::clamp<std::size_t>(files * 2, 64, 1u << 25));
  std::vector<Bucket> filter(width / 64);
  const auto bucket = [&](std::uint64_t id) -> Bucket& { return filter[(id & (width - 1)) >> 6]; };
  std::size_t repeated = 0;
  for (const auto& part : chunks_) {
    if (stop.stop_requested()) return false;
    for (auto id : part.ids) {
      if (!id) continue;
      auto& slot = bucket(id);
      const auto bit = std::uint64_t{1} << (id & 63);
      if (slot.seen & bit) {
        repeated += (slot.repeated & bit) ? 1 : 2;
        slot.repeated |= bit;
      }
      slot.seen |= bit;
    }
  }
  if (repeated) {
    // Number the set bits to get a compact array of candidate groups. The
    // first mask is no longer needed, so it can store the base of each word.
    for (auto& word : filter) {
      word.seen = group_count_;
      group_count_ += static_cast<std::uint32_t>(std::popcount(word.repeated));
    }
    hits_.reserve(repeated);
    if (!chunks_.front().summaries.empty()) summaries_.reserve(repeated);
    for (std::uint32_t b = 0; b < chunks_.size(); ++b) {
      if (stop.stop_requested()) return false;
      auto& part = chunks_[b];
      for (std::uint32_t i = 0; i < part.ids.size(); ++i) {
        const auto id = part.ids[i];
        const auto& word = bucket(id);
        const auto bit = std::uint64_t{1} << (id & 63);
        if (!id || !(word.repeated & bit)) continue;
        const auto group =
            static_cast<std::uint32_t>(word.seen + std::popcount(word.repeated & (bit - 1)));
        if (part.summaries.empty()) {
          hits_.push_back({id, b, i, group});
        } else {
          hits_.push_back({id, 0, static_cast<std::uint32_t>(summaries_.size()), group});
          const auto& file = part.summaries[i];
          const auto sizes = file.logical == UINT32_MAX ? part.large[file.allocated]
                                                        : Sizes{file.allocated, file.logical};
          summaries_.push_back({sizes, file.parent, file.next});
        }
      }
      free_storage(part.ids);
      free_storage(part.summaries);
    }
  }
  chunks_.clear();
  return !stop.stop_requested();
}

bool LinkIndex::resolve(ScanResult& result, std::stop_token stop) {
  if (hits_.empty() && carry_.empty()) return true;
  const auto get = [&](const Candidate& hit) -> NameAndSize {
    if (!result.files) {
      const auto& file = summaries_[hit.index];
      const auto bound =
          file.next == kNoParent ? std::string_view("\xff") : result.dirs[file.next].name.view();
      return {bound, file.sizes.allocated, file.sizes.logical, file.parent};
    }
    const auto& chunk = (*result.files)[hit.block];
    const auto& r = chunk.records[hit.index];
    return {chunk.name(r), r.allocated, r.logical, r.parent};
  };
  struct Group {
    const Candidate* owner = nullptr;
    Sizes sizes{};
    std::int32_t volume = 0;
    bool shared = false;
    bool disagree = false;
    bool verified_times = false;
  };
  Paths paths(result);
  std::vector<Group> groups(group_count_);
  std::map<std::pair<std::int32_t, std::uint64_t>, std::uint32_t> collisions;
  for (auto& hit : hits_) {
    if (stop.stop_requested()) return false;
    const auto item = get(hit);
    const auto volume = result.dirs[item.parent].identity.dev;
    // Low bits are only a filter. Different volumes or record generations
    // sharing a bucket use an exact side table.
    const auto& slot = groups[hit.group];
    if (slot.owner && (slot.volume != volume || slot.owner->id != hit.id)) {
      const auto [it, added] = collisions.try_emplace(std::pair(volume, hit.id),
                                                      static_cast<std::uint32_t>(groups.size()));
      if (added) groups.emplace_back();
      hit.group = it->second;
    }
    auto& group = groups[hit.group];
    if (!group.owner) {
      group = {&hit, {item.allocated, item.logical}, volume};
      continue;
    }
    group.shared = true;
    if (paths.before(item, get(*group.owner))) group.owner = &hit;
    if (item.logical != group.sizes.logical || item.allocated != group.sizes.allocated) {
      group.disagree = true;
      // Use a deterministic listing if the identity disappears before the check.
      if (std::tie(item.logical, item.allocated) >
          std::tie(group.sizes.logical, group.sizes.allocated))
        group.sizes = {item.allocated, item.logical};
    }
  }

  // Hard links can return stale sizes. Check only conflicting identities,
  // opening their parent once and looking up all missing names together.
  std::map<std::uint32_t, std::vector<Group*>> conflicts;
  for (auto& group : groups) {
    if (group.disagree) conflicts[get(*group.owner).parent].push_back(&group);
  }
  for (auto& [parent, pending] : conflicts) {
    if (stop.stop_requested()) return false;
    const auto dir = paths.open(parent);
    if (!dir) continue;
    std::unordered_map<std::uint64_t, std::string> names;
    if (!result.files) {
      for (const auto* group : pending) names.try_emplace(group->owner->id);
      EntryBuffer buffer;
      const auto read = dir->read_entries(buffer, [&](const std::expected<Entry, EntryError>& e) {
        if (!e || e->kind != Kind::file) return;
        const auto found = names.find(e->file_id);
        if (found != names.end() && found->second.empty()) found->second.assign(e->name);
      });
      if (!read) continue;
    }
    for (auto* group : pending) {
      if (stop.stop_requested()) return false;
      const auto& hit = *group->owner;
      const auto name = result.files ? std::string(get(hit).name) : names.at(hit.id);
      if (name.empty()) continue;
      const auto live = dir->stat_at(name);
      if (live && live->kind == Kind::file && live->file_id == hit.id &&
          live->dev == group->volume) {
        group->sizes = {live->allocated, live->logical};
        if (result.files) {
          auto& record = (*result.files)[hit.block].records[hit.index];
          record.created = live->created;
          record.modified = live->modified;
          group->verified_times = true;
        }
      }
    }
  }

  // Hits remain in file insertion order, including across worker chunks.
  // This also produces the sparse list used by the tree in the required order.
  for (const auto& hit : hits_) {
    const auto& group = groups[hit.group];
    if (!group.shared) continue;
    const bool owner = &hit == group.owner;
    const auto item = get(hit);
    if (!owner || item.allocated != group.sizes.allocated || item.logical != group.sizes.logical) {
      auto& own = result.dirs[item.parent].own;
      if (own.allocated < item.allocated) --carry_.at(item.parent).allocated;
      if (own.logical < item.logical) --carry_.at(item.parent).logical;
      own.allocated -= item.allocated;
      own.logical -= item.logical;
      if (owner) count(own, item.parent, group.sizes.allocated, group.sizes.logical);
      result.dirs[item.parent].total = own;
    }
    if (result.files) {
      auto& chunk = (*result.files)[hit.block];
      auto& record = chunk.records[hit.index];
      record.allocated = owner ? group.sizes.allocated : 0;
      record.logical = owner ? group.sizes.logical : 0;
      // Other names can cache the old timestamp along with the old size.
      if (!owner && group.verified_times) {
        const auto& verified = (*result.files)[group.owner->block].records[group.owner->index];
        record.created = verified.created;
        record.modified = verified.modified;
      }
      chunk.hard_links.push_back({hit.index, group.volume, hit.id, group.sizes.logical});
    }
  }
  for (const auto& [parent, high] : carry_) {
    auto& own = result.dirs[parent].own;
    if (high.allocated) own.allocated = UINT64_MAX;
    if (high.logical) own.logical = UINT64_MAX;
    result.dirs[parent].total = own;
  }
  return !stop.stop_requested();
}

}  // namespace maior::os::win
