#pragma once

#include "scan/windows_places.h"

namespace maior::os::win {

struct HomeAction {
  enum class Kind { browse, clear, open } kind;
  std::filesystem::path path;
};

struct HomeSnapshot {
  enum class State { idle, busy, open_error, clear_error };
  std::uint64_t generation = 0;
  std::vector<Place> places;
  std::vector<std::wstring> recent;
  State state = State::idle;

  [[nodiscard]] std::string json() const;
  [[nodiscard]] std::optional<HomeAction> action(std::string_view origin, std::string_view url,
                                                 bool initiated, bool redirected) const;
};

}  // namespace maior::os::win
