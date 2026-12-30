#include "scan/track.h"

#include <algorithm>

#include "scan/scan.h"

namespace maior {
namespace {

// One writer per counter: a load and a store, no read-modify-write.
template <class T>
void bump(std::atomic<T>& counter, T by) {
  counter.store(counter.load(std::memory_order_relaxed) + by, std::memory_order_release);
}

}  // namespace

TrackCounters::TrackCounters(std::size_t workers, std::uint32_t tracks) : tracks_(tracks) {
  rows_.reserve(workers);
  for (std::size_t w = 0; w < workers; ++w) {
    rows_.push_back({.bytes = std::make_unique<std::atomic<std::uint64_t>[]>(tracks),
                     .submitted = std::make_unique<std::atomic<std::uint64_t>[]>(tracks),
                     .finished = std::make_unique<std::atomic<std::uint64_t>[]>(tracks),
                     .listed = std::make_unique<std::atomic<std::uint8_t>[]>(tracks)});
  }
}

void TrackCounters::add_bytes(std::size_t worker, std::uint32_t track, std::uint64_t bytes) {
  bump(rows_[worker].bytes[track], bytes);
}

void TrackCounters::submitted(std::size_t worker, std::uint32_t track) {
  bump(rows_[worker].submitted[track], std::uint64_t{1});
}

void TrackCounters::finished(std::size_t worker, std::uint32_t track, bool listed) {
  if (listed) rows_[worker].listed[track].store(1, std::memory_order_release);
  bump(rows_[worker].finished[track], std::uint64_t{1});
}

void TrackCounters::sample(std::span<TrackSample> out) const {
  const std::size_t count = std::min<std::size_t>(out.size(), tracks_);
  for (std::size_t t = 0; t < count; ++t) {
    std::uint64_t finished = 0;
    for (const Row& row : rows_) finished += row.finished[t].load(std::memory_order_acquire);
    out[t].finished = finished;
  }
  for (std::size_t t = 0; t < count; ++t) {
    TrackSample& sample = out[t];
    sample.submitted = 0;
    sample.bytes = 0;
    sample.listed = false;
    for (const Row& row : rows_) {
      sample.submitted += row.submitted[t].load(std::memory_order_acquire);
      sample.bytes += row.bytes[t].load(std::memory_order_acquire);
      sample.listed = sample.listed || row.listed[t].load(std::memory_order_acquire) != 0;
    }
  }
}

TrackSample TrackCounters::sample(std::uint32_t track) const {
  TrackSample out;
  if (track >= tracks_) return out;
  for (const Row& row : rows_) out.finished += row.finished[track].load(std::memory_order_acquire);
  for (const Row& row : rows_) {
    out.submitted += row.submitted[track].load(std::memory_order_acquire);
    out.bytes += row.bytes[track].load(std::memory_order_acquire);
    out.listed = out.listed || row.listed[track].load(std::memory_order_acquire) != 0;
  }
  return out;
}

Tracker::Tracker(std::uint32_t tracks)
    : tracks_(tracks), dirs_(tracks, kNoParent), entries_(tracks, 0) {}

void Tracker::begin(std::size_t workers) {
  counters_ = std::make_unique<TrackCounters>(workers, tracks_);
  records_ = std::make_unique<RecordLog>(workers, tracks_);
  prepare(workers);
  begun_.store(true, std::memory_order_release);
}

void Tracker::end(const ScanResult& result) {
  totals_.assign(tracks_, 0);
  for (std::uint32_t t = 0; t < tracks_; ++t) {
    if (dirs_[t] < result.dirs.size()) totals_[t] = result.dirs[dirs_[t]].total.allocated;
  }
  ending(result);
  ended_.store(true, std::memory_order_release);
}

bool Tracker::sample(std::span<TrackSample> out) const {
  if (!begun_.load(std::memory_order_acquire)) return false;
  counters_->sample(out);
  return true;
}

TrackSample Tracker::sample(std::uint32_t track) const {
  if (!begun_.load(std::memory_order_acquire)) return {};
  return counters_->sample(track);
}

const RecordLog* Tracker::log() const {
  return begun_.load(std::memory_order_acquire) ? records_.get() : nullptr;
}

std::span<const std::uint64_t> Tracker::totals() const {
  if (!ended_.load(std::memory_order_acquire)) return {};
  return totals_;
}

}  // namespace maior
