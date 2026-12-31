#include "server/set_store.h"

#include <chrono>
#include <format>
#include <map>
#include <stdexcept>
#include <utility>

#include "removal/protection.h"
#include "util/path_root.h"
#include "util/utf8.h"

namespace maior::server {
namespace {

// A revision after a restart differs from the one before, unless the set changed more than
// once per microsecond of the old run.
std::uint64_t first_revision() {
  return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
                                        std::chrono::system_clock::now().time_since_epoch())
                                        .count());
}

// This only bounds the stored text. The service must match both SIDs on the open folder.
bool sid_text(std::string_view text) {
  return text.size() >= 7 && text.size() <= 184 && text.starts_with("S-1-") &&
         text.find_first_not_of("0123456789-", 4) == text.npos && !text.ends_with('-') &&
         !text.contains("--");
}

std::optional<std::string> review_problem(const std::string& path,
                                          const std::optional<os::DriveReview>& review,
                                          std::string_view root, const SetStore::Refuse& refuse) {
  if (review &&
      (!refuse || !removal::drive_child(path, {.root = std::string(root)}) ||
       path.find_first_of("\\:", 3) != path.npos || path.contains('\0') ||
       !review->identity.file_id || !review->creation_ticks || !sid_text(review->account_sid) ||
       !sid_text(review->owner_sid) || review->account_sid == review->owner_sid))
    return "the drive folder review could not be verified";
  if (refuse) return refuse(path, review);
  return std::nullopt;
}

// Why a member of the file is left out, or nullopt.
std::optional<std::string> problem_of(const SavedMember& member, std::string_view root,
                                      const SetStore::Refuse& refuse) {
  if (!removal::plain_path(member.path)) return "not a plain path";
  if (member.path == root) return "the scanned folder cannot be deleted";
  if (!removal::is_inside(member.path, root)) return "it is not inside the scanned folder";
  for (const std::string& kept : member.kept) {
    if (!removal::plain_path(kept)) {
      return std::format("its excluded item {} is not a plain path", to_utf8_lossy(kept));
    }
    if (!removal::is_inside(kept, member.path)) {
      return std::format("its excluded item {} is not inside it", to_utf8_lossy(kept));
    }
  }
  return review_problem(member.path, member.drive_review, root, refuse);
}

}  // namespace

SetStore::SetStore(std::optional<std::filesystem::path> file, std::string root,
                   const Refuse& refuse)
    : file_(std::move(file)),
      root_(std::move(root)),
      refuse_(refuse),
      published_{.revision = first_revision()} {
  (void)refresh();
}

std::optional<api::DeleteRefusal> SetStore::refresh() {
  if (!file_ || reservation_.get() != -1) return std::nullopt;
  auto next = load_delete_set(*file_, root_);
  if (!next) return next.error();
  if (saved_ == *next) return std::nullopt;

  std::size_t entries = next->members.size();
  for (const auto& member : next->members) entries += member.kept.size();
  if (entries > removal::kMaxSetEntries) {
    return api::DeleteRefusal{.error = api::DeleteError::set_unavailable,
                              .message = "too many saved entries to load every exclusion"};
  }
  removal::DeleteSet loaded = set_;
  loaded.clear();  // Do not reuse the entry numbers of an earlier view.
  std::vector<std::string> warnings;
  std::map<std::string_view, std::size_t> reviewed;
  for (const auto& member : next->members) {
    if (member.drive_review) reviewed.emplace(member.path, 0);
  }
  if (!reviewed.empty()) {
    for (const auto& member : next->members) {
      if (auto at = reviewed.find(member.path); at != reviewed.end()) ++at->second;
    }
  }
  for (const SavedMember& member : next->members) {
    // Taking either duplicate could lose a review or an exclusion on the other one.
    if (const auto at = reviewed.find(member.path); at != reviewed.end() && at->second > 1) {
      if (member.drive_review)
        warnings.emplace_back("A drive folder has more than one saved mark.");
      continue;
    }
    if (auto problem = problem_of(member, root_, refuse_)) {
      const std::string_view shown =
          removal::is_inside(member.path, root_)
              ? std::string_view(member.path).substr(root_.size() + (is_root(root_) ? 0 : 1))
              : std::string_view(member.path);
      warnings.push_back(
          std::format("{} was not marked to delete: {}", to_utf8_lossy(shown), *problem));
      continue;
    }
    // Both an ownership review and a child exclusion imply that the mark was a folder.
    auto kind = member.kind;
    if (kind == removal::MarkKind::unknown && (member.drive_review || !member.kept.empty()))
      kind = removal::MarkKind::folder;
    (void)loaded.add(member.path, member.drive_review, kind);
    for (const std::string& kept : member.kept) (void)loaded.keep(kept);
  }
  saved_ = std::move(*next);
  set_ = std::move(loaded);
  warnings_ = std::move(warnings);
  undo_.clear();
  publish();
  return std::nullopt;
}

SetStore::Access::Access(SetStore& store)
    : store_(store), lock_(store.mutex_), error_(store.refresh()) {}

std::optional<api::DeleteRefusal> SetStore::Access::check(std::uint64_t revision) const {
  if (error_) return error_;
  if (revision == store_.published_.revision) return std::nullopt;
  return api::DeleteRefusal{.error = api::DeleteError::stale_revision,
                            .message = "the marked items changed; reload them"};
}

std::expected<Fd, api::DeleteRefusal> SetStore::Access::reserve_delete() const {
  if (error_) return std::unexpected(*error_);
  if (!store_.file_) return Fd{};
  return reserve_delete_set(*store_.file_, store_.root_, store_.saved_);
}

void SetStore::Access::hold_delete(Fd reservation) noexcept {
  store_.reservation_ = std::move(reservation);
}

void SetStore::release_delete() {
  const std::lock_guard lock(mutex_);
  reservation_ = Fd{};
}

removal::DeleteSet& SetStore::Access::set() {
  if (!draft_) draft_ = store_.set_;
  return *draft_;
}

SetStore::Written SetStore::Access::commit(bool remember) {
  if (remember) store_.undo_.push_back(store_.set_.members());
  Written done;
  try {
    done = write();
  } catch (...) {
    if (remember) store_.undo_.pop_back();
    draft_.reset();
    throw;
  }
  if (!done) {
    draft_.reset();
    if (remember) store_.undo_.pop_back();
  }
  if (done && !remember) drop_undo();
  if (store_.undo_.size() > kUndoSteps) store_.undo_.pop_front();
  return done;
}

SetStore::Written SetStore::Access::undo() {
  if (store_.undo_.empty()) {
    return std::unexpected(
        api::DeleteRefusal{.error = api::DeleteError::nothing_to_undo,
                           .message = "no change to the To delete list to undo"});
  }
  set().restore(store_.undo_.back());
  auto done = write(true);
  if (done)
    store_.undo_.pop_back();
  else
    draft_.reset();
  return done;
}

SetStore::Written SetStore::Access::write(bool restoring) {
  if (error_) return std::unexpected(*error_);
  // A review can be removed, but cannot move to another name or be edited into
  // an ordinary mark. Recheck new or restored reviews under the current account.
  std::map<std::string_view, const os::DriveReview*> previous;
  std::map<std::pair<std::int32_t, std::uint64_t>, std::string_view> pinned;
  for (const auto& member : store_.set_.members()) {
    if (!member.drive_review) continue;
    previous.emplace(member.path, &*member.drive_review);
    const auto id = member.drive_review->identity;
    pinned.emplace(std::pair{id.dev, id.file_id}, member.path);
  }
  for (const auto& member : set().members()) {
    const auto old = previous.find(member.path);
    if (old != previous.end() && member.drive_review != *old->second)
      return std::unexpected(api::DeleteRefusal{.error = api::DeleteError::changed,
                                                .message = "the drive folder review changed"});
    if (!member.drive_review || (!restoring && old != previous.end())) continue;
    const auto id = member.drive_review->identity;
    const auto [name, added] = pinned.emplace(std::pair{id.dev, id.file_id}, member.path);
    if ((!added && name->second != member.path) ||
        review_problem(member.path, member.drive_review, store_.root_, store_.refuse_))
      return std::unexpected(
          api::DeleteRefusal{.error = api::DeleteError::protected_item,
                             .message = "the drive folder review could not be verified"});
  }
  if (store_.file_) {
    std::vector<SavedMember> members;
    for (const removal::SetMember& member : set().members()) {
      SavedMember entry{
          .path = member.path, .drive_review = member.drive_review, .kind = member.kind};
      for (const removal::KeptPlace& kept : member.kept) entry.kept.push_back(kept.path);
      members.push_back(std::move(entry));
    }
    auto saved = save_delete_set(*store_.file_, store_.root_, std::move(members), store_.saved_,
                                 store_.reservation_);
    if (!saved) return std::unexpected(saved.error());
    store_.saved_ = std::move(*saved);
  }
  store_.set_ = std::move(set());
  draft_.reset();
  store_.warnings_.clear();
  return store_.publish();
}

std::uint64_t SetStore::publish() {
  const std::lock_guard lock(summary_mutex_);
  published_.places = set_.members().size();
  return ++published_.revision;
}

std::expected<SetStore::Copy, api::DeleteRefusal> SetStore::copy() {
  const std::lock_guard lock(mutex_);
  if (auto error = refresh()) return std::unexpected(*error);
  return Copy{.members = set_.members(), .revision = published_.revision, .warnings = warnings_};
}

api::SetSummary SetStore::summary() {
  const std::unique_lock lock(mutex_, std::try_to_lock);
  if (lock) (void)refresh();
  const std::lock_guard read(summary_mutex_);
  return published_;
}

void SetStore::forget(const std::vector<std::string>& paths) {
  Access access = lock();
  if (auto error = access.check(access.revision())) throw std::runtime_error(error->message);
  bool changed = false;
  for (const std::string& path : paths) changed |= access.set().forget(path);
  if (changed) {
    if (auto done = access.commit(false); !done) throw std::runtime_error(done.error().message);
  }
}

}  // namespace maior::server
