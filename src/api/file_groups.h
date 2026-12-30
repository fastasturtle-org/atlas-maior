#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <span>
#include <vector>

#include "query/breakdown.h"
#include "tree/tree.h"

namespace maior::api {

// query::file_groups of one tree, made on the first call; safe from many threads.
class FileGroups {
 public:
  [[nodiscard]] std::span<const std::int8_t> of(const tree::Tree& tree) {
    std::call_once(once_, [&] {
      groups_ = query::file_groups(tree);
      ready_.store(true, std::memory_order_release);
    });
    return groups_;
  }

  // For a tree made from this one by without_subtree: the table is carried over when it was made
  // already, so the first breakdown after a delete does not pay for it again.
  [[nodiscard]] std::shared_ptr<FileGroups> pick(std::span<const std::uint32_t> old_of_new) const {
    auto picked = std::make_shared<FileGroups>();
    if (!ready_.load(std::memory_order_acquire)) return picked;
    std::vector<std::int8_t> groups(old_of_new.size());
    for (std::size_t i = 0; i < groups.size(); ++i) groups[i] = groups_[old_of_new[i]];
    std::call_once(picked->once_, [&] {
      picked->groups_ = std::move(groups);
      picked->ready_.store(true, std::memory_order_release);
    });
    return picked;
  }

 private:
  std::once_flag once_;
  std::atomic<bool> ready_{false};
  std::vector<std::int8_t> groups_;
};

}  // namespace maior::api
