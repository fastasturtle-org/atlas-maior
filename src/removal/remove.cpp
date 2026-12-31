#include "removal/remove.h"

#include <format>
#include <optional>
#include <utility>

#include "removal/mount.h"
#include "util/utf8.h"

namespace maior::removal {
namespace {

bool denied(std::error_code error) {
  return error == std::errc::permission_denied || error == std::errc::operation_not_permitted;
}

struct Item {
  std::string name;
  os::Entry entry;  // its name points into the read buffer: do not use it
};

struct Frame {
  os::Dir dir;
  std::string name;
  std::int32_t dev = 0;
  std::uint64_t mount_id = 0;
  std::uint64_t allocated = 0;
  std::vector<Item> items;
  std::size_t next = 0;
  const KeepTree* keep = nullptr;  // what stays below this directory
  bool failed = false;             // something inside could not be removed
  bool stays = false;              // on the way to a kept item
  bool mode_asked = false;         // add_owner_write ran (once per directory)
  bool other_owner = false;
  std::optional<unsigned> old_mode;  // the removal added the owner's bits; put this back
};

enum class Cause : std::uint8_t { other, denied, locked };

class Remover {
 public:
  Remover(const Target& target, RemoveCounters& counters,
          FunctionRef<void(std::string_view)> on_top, std::stop_token stop, const KeepTree* keep)
      : target_(target),
        counters_(counters),
        on_top_(on_top),
        stop_(std::move(stop)),
        keep_(keep != nullptr && !keep->children.empty() ? keep : nullptr) {}

  RemoveReport run() {
    if (!target_.dir()) {
      remove_file(target_.parent(), nullptr, target_.name(), target_.entry());
      return std::move(report_);
    }
    // One descriptor per level of the path.
    os::raise_open_files_limit();
    if (!enter(target_.parent(), target_.name(), target_.entry(), keep_)) {
      return std::move(report_);
    }
    while (!stack_.empty()) {
      if (stop_.stop_requested()) {
        report_.stopped = true;
        break;
      }
      step();
    }
    return std::move(report_);
  }

 private:
  void step() {
    Frame& top = stack_.back();
    if (top.next == top.items.size()) {
      leave();
      return;
    }
    const Item item = std::move(top.items[top.next++]);
    if (stack_.size() == 1) on_top_(item.name);
    const KeepTree* keep = top.keep != nullptr ? top.keep->find(item.name) : nullptr;
    if (keep != nullptr && (keep->kept || !may_enter(top.dev, item.entry, top.mount_id))) {
      top.stays = true;
      return;
    }
    if (!on_mount(item.name, top.dev, top.mount_id, item.entry)) {
      top.failed = true;
      return;
    }
    if (item.entry.kind != os::Kind::dir) {
      if (!remove_file(top.dir, &top, item.name, item.entry)) top.failed = true;
      return;
    }
    const std::size_t depth = stack_.size();
    if (!enter(top.dir, item.name, item.entry, keep)) stack_[depth - 1].failed = true;
  }

  bool on_mount(std::string_view name, std::int32_t dev, std::uint64_t mount_id,
                const auto& child) {
    const auto mount = check_mount(dev, mount_id, child);
    if (mount == MountCheck::same) return true;
    fail(name, mount == MountCheck::unknown ? kUnknownMount
                                            : "a mount point or another volume; left as it is");
    return false;
  }

  // Opens a directory, checks that it is the one listed, and reads all its entries.
  bool enter(const os::Dir& parent, const std::string& name, const os::Entry& listed,
             const KeepTree* keep) {
    auto dir = stack_.empty() ? target_.enter_for_removal() : parent.open_at(name.c_str());
    if (!dir) {
      if (denied(dir.error())) {
        fail(name, "permission denied; left as it is", Cause::denied);
      } else {
        fail(name, dir.error().message());
      }
      return false;
    }
    const auto info = dir->info();
    if (!info || info->dev != listed.dev || info->file_id != listed.file_id) {
      fail(name, "changed while it was removed; left as it is");
      return false;
    }
    // The directory may have become a bind mount since it was listed, with the same identity.
    if (!on_mount(name, listed.dev, listed.mount_id, *info)) return false;
    Frame frame{.dir = std::move(*dir),
                .name = name,
                .dev = info->dev,
                .mount_id = info->mount_id,
                .allocated = listed.allocated,
                .keep = keep,
                .stays = keep != nullptr};
    bool entry_errors = false;
    const auto read =
        frame.dir.read_entries(buffer_, [&](const std::expected<os::Entry, os::EntryError>& entry) {
          if (!entry) {
            fail_inside(name, entry.error().name, entry.error().error.message());
            entry_errors = true;
            return;
          }
          frame.items.push_back(Item{.name = std::string(entry->name), .entry = *entry});
        });
    if (!read) {
      fail(name, read.error().message());
      return false;
    }
    frame.failed = entry_errors;
    stack_.push_back(std::move(frame));
    return true;
  }

  void leave() {
    // Before the removal of the folder: if that fails, the folder stays as it was.
    std::error_code mode_error;
    if (const std::optional<unsigned> old_mode = stack_.back().old_mode) {
      if (const auto put_back = stack_.back().dir.set_mode(*old_mode); !put_back) {
        mode_error = put_back.error();
      }
    }
    const bool failed = stack_.back().failed;
    const bool stays = stack_.back().stays;
    const std::string name = std::move(stack_.back().name);
    const std::uint64_t allocated = stack_.back().allocated;
    stack_.pop_back();
    // Only for a folder that stays.
    const auto mode_not_put_back = [&] {
      if (mode_error) {
        fail(name, std::format("its mode could not be put back: {}", mode_error.message()));
      }
    };
    if (stays && !failed) {
      mode_not_put_back();
      if (!stack_.empty()) stack_.back().stays = true;
      return;
    }
    Frame* const parent_frame = stack_.empty() ? nullptr : &stack_.back();
    const os::Dir& parent = parent_frame == nullptr ? target_.parent() : parent_frame->dir;
    if (!failed) {
      auto removed = parent_frame ? parent.remove_at(name, true) : target_.remove_folder();
      if (!removed && parent_frame && open_up(parent_frame, removed.error()))
        removed = parent.remove_at(name, true);
      if (removed) {
        counters_.bytes.fetch_add(allocated, std::memory_order_relaxed);
        return;
      }
      fail_removal(parent, parent_frame, name, removed.error());
    }
    mode_not_put_back();
    if (parent_frame != nullptr) parent_frame->failed = true;
  }

  // frame: the directory of the entry when it is inside the item, else nullptr.
  bool remove_file(const os::Dir& parent, Frame* frame, const std::string& name,
                   const os::Entry& entry) {
    auto removed = parent.remove_at(name, false);
    if (!removed && open_up(frame, removed.error())) removed = parent.remove_at(name, false);
    if (!removed) {
      fail_removal(parent, frame, name, removed.error());
      return false;
    }
    counters_.files.fetch_add(1, std::memory_order_relaxed);
    if (entry.link_count <= 1)
      counters_.bytes.fetch_add(entry.allocated, std::memory_order_relaxed);
    return true;
  }

  // After a removal in the directory of frame failed for lack of permission: the owner's write and
  // search bits for that directory, asked once per directory. true when they were added now, so
  // one more try can work. Never for the parent of the item (frame is nullptr there).
  bool open_up(Frame* frame, std::error_code error) {
    if (frame == nullptr || frame->mode_asked || !denied(error)) return false;
    frame->mode_asked = true;
    const auto added = frame->dir.add_owner_write();
    if (!added) return false;
    frame->other_owner = !added->own;
    frame->old_mode = added->old_mode;
    return added->old_mode.has_value();
  }

  void fail_removal(const os::Dir& parent, const Frame* frame, const std::string& name,
                    std::error_code error) {
    if (!denied(error)) {
      fail(name, error.message());
      return;
    }
    switch (parent.lock_at(name)) {
      case os::Lock::entry:
        fail(name, "locked; left as it is", Cause::locked);
        return;
      case os::Lock::dir:
        fail(name, "its folder is locked; left as it is", Cause::locked);
        return;
      case os::Lock::none:
        break;
    }
    if (frame != nullptr && frame->other_owner) {
      fail(name, "permission denied: its folder belongs to another user; left as it is",
           Cause::denied);
    } else if (frame != nullptr && frame->old_mode) {
      fail(name, "permission denied, also with write permission on its folder; left as it is",
           Cause::denied);
    } else {
      fail(name, "permission denied; left as it is", Cause::denied);
    }
  }

  // The path from the target down to name, in the current directory; without a name, the current
  // directory.
  [[nodiscard]] std::string where(std::string_view name) const {
    std::string path;
    for (const Frame& frame : stack_) path += frame.name + '/';
    if (name.empty() && !path.empty()) path.pop_back();
    path += name;
    return to_utf8_lossy(path);
  }

  void fail(std::string_view name, std::string_view why, Cause cause = Cause::other) {
    add_error(where(name), why, cause);
  }

  void fail_inside(std::string_view dir, std::string_view name, std::string_view why) {
    add_error(where(std::string(dir) + '/' + std::string(name)), why, Cause::other);
  }

  void add_error(std::string place, std::string_view why, Cause cause) {
    ++report_.errors;
    if (cause == Cause::denied) ++report_.denied;
    if (cause == Cause::locked) ++report_.locked;
    if (report_.messages.size() < kMaxMessages) {
      report_.messages.push_back(std::format("{}: {}", place, why));
    }
  }

  const Target& target_;
  RemoveCounters& counters_;
  FunctionRef<void(std::string_view)> on_top_;
  std::stop_token stop_;
  const KeepTree* keep_;
  std::vector<Frame> stack_;
  os::EntryBuffer buffer_;
  RemoveReport report_;
};

}  // namespace

std::string causes(const RemoveReport& report) {
  std::string text;
  if (report.denied > 0) text = std::format("permission denied: {}", report.denied);
  if (report.locked > 0) {
    if (!text.empty()) text += ", ";
    text += std::format("locked: {}", report.locked);
  }
  return text;
}

void KeepTree::add(std::span<const std::string> names) {
  KeepTree* node = this;
  for (const std::string& name : names) {
    if (node->kept) return;
    node = &node->children[name];
  }
  node->kept = true;
  node->children.clear();
}

const KeepTree* KeepTree::find(std::string_view name) const {
  const auto found = children.find(name);
  return found == children.end() ? nullptr : &found->second;
}

bool may_enter(std::int32_t parent_dev, const os::Entry& child, std::uint64_t parent_mount) {
  return child.kind == os::Kind::dir &&
         check_mount(parent_dev, parent_mount, child) == MountCheck::same;
}

RemoveReport remove_target(const Target& target, RemoveCounters& counters,
                           FunctionRef<void(std::string_view)> on_top, std::stop_token stop,
                           const KeepTree* keep) {
  return Remover(target, counters, on_top, std::move(stop), keep).run();
}

}  // namespace maior::removal
