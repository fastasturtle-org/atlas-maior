#include "removal/delete_set.h"

#include <algorithm>
#include <iterator>
#include <unordered_set>

#include "util/path_root.h"

namespace maior::removal {
namespace {

bool at_or_inside(std::string_view path, std::string_view folder) {
  return path == folder || is_inside(path, folder);
}

}  // namespace

bool is_inside(std::string_view path, std::string_view folder) {
  if (is_root(folder)) return path.size() > folder.size() && path.starts_with(folder);
  return path.size() > folder.size() && path.starts_with(folder) && path[folder.size()] == '/';
}

std::size_t DeleteSet::entries() const {
  std::size_t count = members_.size();
  for (const SetMember& member : members_) count += member.kept.size();
  return count;
}

const SetMember* DeleteSet::holder(std::string_view path) const {
  const auto found = std::ranges::find_if(
      members_, [&](const SetMember& member) { return is_inside(path, member.path); });
  return found == members_.end() ? nullptr : &*found;
}

SetEdit DeleteSet::add(std::string path, std::optional<os::DriveReview> drive_review,
                       MarkKind kind) {
  for (const SetMember& member : members_) {
    if (member.path == path) return {.change = SetChange::present};
    if (is_inside(path, member.path)) return {.change = SetChange::inside};
  }
  SetMember added{.entry = next_entry_,
                  .path = std::move(path),
                  .drive_review = std::move(drive_review),
                  .kind = kind};
  std::size_t absorbed = 0;
  std::erase_if(members_, [&](SetMember& member) {
    if (!is_inside(member.path, added.path)) return false;
    std::ranges::move(member.kept, std::back_inserter(added.kept));
    ++absorbed;
    return true;
  });
  if (absorbed == 0 && entries() >= kMaxSetEntries) return {.change = SetChange::full};
  ++next_entry_;
  members_.push_back(std::move(added));
  return {.change = SetChange::added, .absorbed = absorbed};
}

std::optional<SetEdit> DeleteSet::keep(std::string path) {
  const auto member =
      std::ranges::find_if(members_, [&](const SetMember& m) { return is_inside(path, m.path); });
  if (member == members_.end()) return std::nullopt;
  for (const KeptPlace& kept : member->kept) {
    if (kept.path == path) return SetEdit{.change = SetChange::present};
    if (is_inside(path, kept.path)) return SetEdit{.change = SetChange::inside};
  }
  const std::size_t absorbed = std::erase_if(
      member->kept, [&](const KeptPlace& kept) { return is_inside(kept.path, path); });
  if (absorbed == 0 && entries() >= kMaxSetEntries) return SetEdit{.change = SetChange::full};
  member->kept.push_back(KeptPlace{.entry = next_entry_++, .path = std::move(path)});
  return SetEdit{.change = SetChange::added, .absorbed = absorbed};
}

bool DeleteSet::remove(std::uint64_t entry) {
  return std::erase_if(members_, [&](const SetMember& m) { return m.entry == entry; }) > 0;
}

std::optional<std::size_t> DeleteSet::remove_selected(const SetSelection& selection) {
  std::unordered_set<std::uint64_t> chosen;
  if (const auto* entries = std::get_if<EntryNumbers>(&selection)) {
    if (entries->size() == 1) return remove(entries->front()) ? 1 : 0;
    chosen.insert(entries->begin(), entries->end());
  } else {
    const auto& mask = std::get<MemberMask>(selection).selected;
    if (mask.size() != members_.size()) return std::nullopt;
    std::vector<std::uint64_t> order;
    order.reserve(members_.size());
    for (const auto& member : members_) order.push_back(member.entry);
    std::ranges::sort(order);
    for (std::size_t i = 0; i < order.size(); ++i) {
      if (mask[i]) chosen.insert(order[i]);
    }
  }
  return std::erase_if(members_, [&](const SetMember& m) { return chosen.contains(m.entry); });
}

bool DeleteSet::unkeep(std::uint64_t entry) {
  for (SetMember& member : members_) {
    if (std::erase_if(member.kept, [&](const KeptPlace& k) { return k.entry == entry; }) > 0) {
      return true;
    }
  }
  return false;
}

bool DeleteSet::forget(std::string_view path) {
  bool changed = false;
  changed |=
      std::erase_if(members_, [&](const SetMember& m) { return at_or_inside(m.path, path); }) > 0;
  for (SetMember& member : members_) {
    changed |= std::erase_if(member.kept,
                             [&](const KeptPlace& k) { return at_or_inside(k.path, path); }) > 0;
  }
  return changed;
}

}  // namespace maior::removal
