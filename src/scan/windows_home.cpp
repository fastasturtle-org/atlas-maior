#include "scan/windows_home.h"

#include <format>

#include "util/json.h"
#include "util/parse_count.h"

namespace maior::os::win {
namespace {

void write_row(JsonWriter& out, std::wstring_view name, std::wstring_view path, Place::Icon icon) {
  out.begin_object();
  out.key("name");
  out.string(to_utf8(display_place(name)));
  out.key("path");
  out.string(to_utf8(display_place(path)));
  out.key("kind");
  out.string(icon == Place::Icon::home ? "home" : icon == Place::Icon::drive ? "drive" : "folder");
  out.end_object();
}

std::optional<std::size_t> index_of(std::string_view part, std::size_t count) {
  if (part.size() > 1 && part.front() == '0') return std::nullopt;
  const auto index = parse_count(part);
  if (!index || *index >= count) return std::nullopt;
  return static_cast<std::size_t>(*index);
}

}  // namespace

std::string HomeSnapshot::json() const {
  JsonWriter out(JsonWriter::Style::compact);
  out.begin_object();
  out.key("generation");
  out.integer(generation);
  out.key("places");
  out.begin_array();
  for (const auto& place : places) write_row(out, place.name, place.path, place.icon);
  out.end_array();
  out.key("recent");
  out.begin_array();
  for (const auto& path : recent) {
    const bool drive = path.size() == 3;
    const std::wstring_view name =
        drive ? std::wstring_view(path) : std::wstring_view(path).substr(path.rfind(L'\\') + 1);
    write_row(out, name, path, drive ? Place::Icon::drive : Place::Icon::folder);
  }
  out.end_array();
  out.key("busy");
  out.boolean(state == State::busy);
  if (state == State::open_error || state == State::clear_error) {
    out.key("error");
    out.string(state == State::open_error ? "open" : "clear");
  }
  out.end_object();
  return out.text();
}

std::optional<HomeAction> HomeSnapshot::action(std::string_view origin, std::string_view url,
                                               bool initiated, bool redirected) const {
  if (!initiated || redirected || !generation || state == State::busy || origin.empty())
    return std::nullopt;
  const auto prefix = std::format("{}/.maior/places/{}/", origin, generation);
  if (!url.starts_with(prefix)) return std::nullopt;
  const auto part = url.substr(prefix.size());
  if (part == "browse") return HomeAction{HomeAction::Kind::browse};
  if (part == "clear") return HomeAction{HomeAction::Kind::clear};
  if (part.starts_with("place/")) {
    if (const auto i = index_of(part.substr(6), places.size()))
      return HomeAction{HomeAction::Kind::open, places[*i].path};
  }
  if (part.starts_with("recent/")) {
    if (const auto i = index_of(part.substr(7), recent.size()))
      return HomeAction{HomeAction::Kind::open, recent[*i]};
  }
  return std::nullopt;
}

}  // namespace maior::os::win
