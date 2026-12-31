#pragma once

#include <mutex>

#include "server/service.h"

namespace maior::server {

// Synchronize with the actual publication point without sleeping in production code.
struct MarkCommitTest {
  static auto hold_publication(Service& service) { return std::unique_lock(service.publication_); }

  static bool publishing(Service& service) {
    const std::unique_lock lock(service.publication_, std::try_to_lock);
    return !lock.owns_lock();
  }

  static auto begin(Service& service, std::uint64_t revision, std::uint64_t scan,
                    tree::NodeRef node) {
    return service.begin_marks(revision, Service::MarkTarget{scan, node});
  }

  static auto commit(Service& service, Service::MarkEdit& draft) {
    return service.commit_marks(draft);
  }
};

}  // namespace maior::server
