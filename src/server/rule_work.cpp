#include "server/rule_work.h"

#include <chrono>
#include <format>

#include "rules/entities.h"
#include "rules/matcher.h"
#include "rules/probe_read.h"
#include "rules/settings.h"
#include "scan/os.h"
#include "server/state_file.h"

namespace maior::server {
namespace {

std::string home_of(const RuleSources& sources) {
  if (sources.paths) return sources.paths->home;
  return home_folder().value_or("");
}

// A rule of the catalog, on or off.
bool known_rule(const rules::Catalog& catalog, std::string_view id) {
  for (const rules::Group& group : catalog.groups) {
    for (const rules::Rule& rule : group.rules) {
      if (rules::full_id(group.id, rule.id) == id) return true;
    }
  }
  return false;
}

}  // namespace

RuleWork::RuleWork(RuleSources sources) : sources_(std::move(sources)) {
  api::RulesState first;
  if (sources_.paths) {
    SettingsFile settings = read_settings_file(sources_.paths->settings_file);
    first.settings = std::move(settings.settings);
    first.settings_error = std::move(settings.error);
  }
  Loaded loaded = load(first.settings);
  first.rules = std::move(loaded.rules);
  first.errors = std::move(loaded.errors);
  first.revision = 1;
  state_ = std::make_shared<const api::RulesState>(std::move(first));
  thread_ = std::jthread([this](std::stop_token stop) { run(stop); });
}

RuleWork::~RuleWork() {
  {
    const std::lock_guard lock(mutex_);
    current_.request_stop();
  }
  thread_.request_stop();
}

RuleWork::Loaded RuleWork::load(const rules::Settings& settings) const {
  Loaded loaded;
  std::vector<rules::SourceFile> user;
  if (sources_.paths) {
    UserRuleFiles files = read_user_rules(sources_.paths->rules_dir);
    user = std::move(files.files);
    loaded.errors = std::move(files.errors);
  }
  auto catalog = std::make_shared<rules::Catalog>(rules::load_catalog(sources_.builtin, user));
  loaded.errors.insert(loaded.errors.end(), catalog->errors.begin(), catalog->errors.end());
  loaded.rules =
      rules::RuleSet::compile(std::move(catalog), settings, home_of(sources_), loaded.errors);
  return loaded;
}

void RuleWork::set_tree(std::shared_ptr<const api::ReadyScan> scan) {
  const std::lock_guard lock(mutex_);
  scan_ = std::move(scan);
  wake_locked();
}

std::uint64_t RuleWork::reload() {
  const std::lock_guard lock(mutex_);
  api::RulesState next = *state_;
  next.settings = {};
  next.settings_error.reset();
  if (sources_.paths) {
    SettingsFile settings = read_settings_file(sources_.paths->settings_file);
    next.settings = std::move(settings.settings);
    next.settings_error = std::move(settings.error);
  }
  Loaded loaded = load(next.settings);
  next.rules = std::move(loaded.rules);
  next.errors = std::move(loaded.errors);
  publish_locked(std::move(next));
  wake_locked();
  return state_->revision;
}

std::shared_ptr<const api::RulesState> RuleWork::state() const {
  const std::lock_guard lock(mutex_);
  return state_;
}

std::expected<std::uint64_t, api::RulesRefusal> RuleWork::set_off(std::string_view rule, bool off) {
  const std::lock_guard lock(mutex_);
  if (!known_rule(state_->rules->catalog(), rule)) {
    return std::unexpected(api::RulesRefusal{.error = api::RulesError::not_found,
                                             .message = std::format("no rule '{}'", rule)});
  }
  rules::Settings settings;
  if (sources_.paths) {
    auto latest = set_rule_off_in_file(sources_.paths->settings_file, rule, off);
    if (!latest) {
      return std::unexpected(
          api::RulesRefusal{.error = api::RulesError::write_failed, .message = latest.error()});
    }
    settings = std::move(*latest);
    if (!state_->settings_error && settings.off == state_->settings.off &&
        settings.last_scan == state_->settings.last_scan)
      return state_->revision;
  } else {
    settings = state_->settings;
    if (!rules::set_off(settings, rule, off)) return state_->revision;
  }
  api::RulesState next = *state_;
  next.settings_error.reset();
  std::vector<rules::LoadError> errors;
  next.rules =
      rules::RuleSet::compile(state_->rules->shared_catalog(), settings, home_of(sources_), errors);
  next.settings = std::move(settings);
  publish_locked(std::move(next));
  wake_locked();
  return state_->revision;
}

void RuleWork::wait_idle() const {
  std::unique_lock lock(mutex_);
  changed_.wait(lock, [this] { return !wanted_ && !running_; });
}

void RuleWork::publish_locked(api::RulesState next) {
  next.revision = state_->revision + 1;
  state_ = std::make_shared<const api::RulesState>(std::move(next));
}

void RuleWork::wake_locked() {
  wanted_ = true;
  current_.request_stop();
  changed_.notify_all();
}

void RuleWork::run(const std::stop_token& stop) {
  // The probes read small files of places: never a download of a cloud file on this thread.
  os::stop_dataless_downloads_of_thread();
  os::run_thread_at_full_speed();
  std::unique_lock lock(mutex_);
  while (true) {
    changed_.wait(lock, stop, [this] { return wanted_; });
    if (stop.stop_requested()) return;
    wanted_ = false;
    // No exception leaves the thread: a failed match keeps the last result.
    try {
      match_once(lock);
    } catch (const std::exception& error) {
      end_failed(lock, error.what());
    } catch (...) {
      end_failed(lock, "an unknown error");
    }
    changed_.notify_all();
  }
}

void RuleWork::end_failed(std::unique_lock<std::mutex>& lock, std::string_view what) {
  if (!lock.owns_lock()) lock.lock();
  running_ = false;
  if (state_->phase == api::RulesPhase::matching && !wanted_) {
    api::RulesState done = *state_;
    done.phase = api::RulesPhase::ready;
    state_ = std::make_shared<const api::RulesState>(std::move(done));
  }
  if (sources_.log) {
    try {
      sources_.log(std::format("rules: the match failed: {}", what));
    } catch (...) {
      // Only a line of the log is lost.
    }
  }
}

void RuleWork::match_once(std::unique_lock<std::mutex>& lock) {
  const std::shared_ptr<const api::ReadyScan> scan = scan_;
  if (!scan) return;
  running_ = true;
  current_ = std::stop_source();
  const std::stop_token token = current_.get_token();
  const std::shared_ptr<const api::RulesState> state = state_;
  api::RulesState next = *state;
  next.phase = api::RulesPhase::matching;
  publish_locked(std::move(next));
  lock.unlock();

  const auto started = std::chrono::steady_clock::now();
  auto index = rules::match(*scan->tree, state->rules, token);
  const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::steady_clock::now() - started);
  std::shared_ptr<const rules::Entities> entities;
  const auto naming_start = std::chrono::steady_clock::now();
  if (index) {
    const rules::ProbeIo io =
        rules::disk_probe_io(*scan->tree, state->rules->home(), scan->not_entered);
    entities = rules::name_places(*index, *scan->tree, &io, {}, token);
    // Stopped while naming: a new match comes; this result is not published.
    if (!entities) index = nullptr;
  }
  const auto naming = std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::steady_clock::now() - naming_start);

  lock.lock();
  running_ = false;
  api::RulesState done = *state_;
  done.phase = wanted_ ? api::RulesPhase::matching : api::RulesPhase::ready;
  if (index) {
    done.index = std::move(index);
    done.entities = std::move(entities);
    done.index_scan = scan->id;
    done.match_ms = static_cast<std::uint64_t>(elapsed.count());
    done.naming_ms = static_cast<std::uint64_t>(naming.count());
  }
  publish_locked(std::move(done));
  if (sources_.log && state_->index && state_->index_scan == scan->id) {
    const rules::Index& found = *state_->index;
    sources_.log(std::format("rules: checked {} items in {} ms, {} matches", scan->tree->size(),
                             elapsed.count(), found.matches().size()));
    if (const auto& named = state_->entities; named && !named->empty()) {
      sources_.log(std::format("rules: {} named places in {} ms, {} files read",
                               named->places().size(), naming.count(), named->probed));
    }
  }
}

}  // namespace maior::server
