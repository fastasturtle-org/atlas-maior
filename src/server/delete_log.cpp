#include "server/delete_log.h"

#include <format>

#include "scan/os.h"
#include "server/state_file.h"
#include "util/json.h"
#include "util/utf8.h"

namespace maior::server {

std::optional<std::filesystem::path> default_delete_log_file() { return state_file("deletes.log"); }

std::string delete_log_text(std::span<const DeleteLogLine> lines,
                            std::chrono::system_clock::time_point now) {
  const std::string time = std::format("{:%FT%TZ}", std::chrono::floor<std::chrono::seconds>(now));
  std::string text;
  for (const DeleteLogLine& line : lines) {
    JsonWriter w(JsonWriter::Style::compact);
    w.begin_object();
    w.key("time");
    w.string(time);
    w.key("path");
    w.string(line.path);
    w.key("bytes");
    w.integer(line.bytes);
    w.key("files");
    w.integer(line.files);
    w.key("result");
    w.string(line.result);
    if (line.set_places) {
      w.key("set_places");
      w.integer(*line.set_places);
    }
    w.end_object();
    text += w.text();
    text += '\n';
  }
  return text;
}

std::optional<std::string> append_delete_log(const std::filesystem::path& file,
                                             std::span<const DeleteLogLine> lines,
                                             std::chrono::system_clock::time_point now) {
  try {
    if (lines.empty()) return std::nullopt;
    if (auto made = make_private_dirs(file.parent_path()); !made) {
      return std::format("the delete log was not written: {}", made.error());
    }
    const auto written =
        os::append_private_file(file, delete_log_text(lines, now), kDeleteLogLimit);
    if (!written) {
      return std::format("the delete log {} was not written: {}",
                         to_utf8_lossy(file.generic_string()), written.error().message());
    }
    return std::nullopt;
  } catch (const std::exception& error) {
    return std::format("the delete log was not written: {}", error.what());
  }
}

}  // namespace maior::server
