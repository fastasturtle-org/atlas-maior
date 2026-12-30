#pragma once

#include <condition_variable>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "api/backend.h"
#include "rules/catalog.h"
#include "server/rule_files.h"

namespace maior::server {

struct RuleSources {
  std::vector<rules::SourceFile> builtin;
  std::optional<RulePaths> paths;  // no user files and no settings file without them
  std::function<void(const std::string&)> log;
};

// The rules of the server and their matching thread. A new tree, new files or new settings start
// a new match; a match that is no longer wanted stops. Readers get an immutable state.
class RuleWork {
 public:
  explicit RuleWork(RuleSources sources);
  RuleWork(const RuleWork&) = delete;
  RuleWork& operator=(const RuleWork&) = delete;
  ~RuleWork();

  void set_tree(std::shared_ptr<const api::ReadyScan> scan);
  // Reads the rule files and the settings file again.
  std::uint64_t reload();
  [[nodiscard]] std::shared_ptr<const api::RulesState> state() const;

  [[nodiscard]] std::expected<std::uint64_t, api::RulesRefusal> set_off(std::string_view rule,
                                                                        bool off);

  // No match runs and none waits.
  void wait_idle() const;

 private:
  struct Loaded {
    std::shared_ptr<const rules::RuleSet> rules;
    std::vector<rules::LoadError> errors;
  };

  [[nodiscard]] Loaded load(const rules::Settings& settings) const;
  void publish_locked(api::RulesState next);
  void wake_locked();
  void run(const std::stop_token& stop);
  // One match, with the lock held at the start and at the end.
  void match_once(std::unique_lock<std::mutex>& lock);
  void end_failed(std::unique_lock<std::mutex>& lock, std::string_view what);

  const RuleSources sources_;
  std::shared_ptr<const rules::Catalog> catalog_;

  mutable std::mutex mutex_;
  mutable std::condition_variable_any changed_;
  std::shared_ptr<const api::RulesState> state_;
  std::shared_ptr<const api::ReadyScan> scan_;
  bool wanted_ = false;
  bool running_ = false;
  std::stop_source current_;
  std::jthread thread_;
};

}  // namespace maior::server
