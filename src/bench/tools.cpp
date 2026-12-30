#include "bench/tools.h"

#include <format>
#include <ranges>

#include "cli/summary.h"
#include "scan/os.h"
#include "scan/timing.h"

namespace maior::bench {
namespace {

bool is_executable(const std::filesystem::path& path) {
  namespace fs = std::filesystem;
  std::error_code error;
  const fs::file_status status = fs::status(path, error);
  constexpr auto kExec = fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec;
  return !error && fs::is_regular_file(status) && (status.permissions() & kExec) != fs::perms::none;
}

std::string_view trim(std::string_view text) {
  const auto first = text.find_first_not_of(" \t\r\n");
  if (first == std::string_view::npos) return {};
  return text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
}

}  // namespace

std::vector<std::string> Tool::argv(const std::filesystem::path& path) const {
  std::vector<std::string> args{program.string()};
  args.insert(args.end(), before.begin(), before.end());
  args.push_back(path.string());
  args.insert(args.end(), after.begin(), after.end());
  return args;
}

std::string Tool::command_line(const std::filesystem::path& path) const {
  std::string text;
  for (const std::string& arg : argv(path)) text += (text.empty() ? "" : " ") + arg;
  return text;
}

std::vector<Spec> reference_specs() {
  return {
      // Absolute: a Homebrew coreutils install can shadow du with GNU du.
      {"du", {"/usr/bin/du"}, {"-s", "-k", "-x"}},
      // With coreutils installed, Homebrew's Go gdu is gdu-go and plain gdu is GNU du.
      {"gdu",
       {"gdu-go", "gdu"},
       {"--non-interactive", "--no-progress", "--summarize", "--no-cross"}},
      {"dua", {"dua"}, {"aggregate", "--stay-on-filesystem"}},
      {"pdu",
       {"pdu"},
       {"--one-file-system", "--deduplicate-hardlinks", "--quantity=block-size", "--max-depth=1"}},
  };
}

std::optional<std::filesystem::path> find_program(std::string_view name,
                                                  std::string_view search_path) {
  if (name.contains('/')) {
    const std::filesystem::path path(name);
    return is_executable(path) ? std::optional(path) : std::nullopt;
  }
  for (const auto dir : std::views::split(search_path, ':')) {
    if (dir.empty()) continue;
    const std::filesystem::path path = std::filesystem::path(std::string_view(dir)) / name;
    if (is_executable(path)) return path;
  }
  return std::nullopt;
}

bool is_gnu_coreutils(std::string_view version_text) {
  return version_text.contains("GNU coreutils");
}

std::string version_text(const std::filesystem::path& program) {
  const std::vector<std::string> argv{program.string(), "--version"};
  const auto output = os::run_command(argv, os::Output::capture);
  if (!output) return std::format("unknown ({})", cli::error_message(output.error()));
  return output->text;
}

std::string version_line(std::string_view name, std::string_view text, std::string_view macos) {
  if (name == "du" && !is_gnu_coreutils(text)) return std::format("BSD du of macOS {}", macos);
  std::string_view line = "unknown";
  for (const auto part : std::views::split(text, '\n')) {
    const std::string_view trimmed = trim(std::string_view(part));
    if (!trimmed.empty()) {
      line = trimmed;
      break;
    }
  }
  // gdu prints "Version:\t v5.39.0".
  if (line.starts_with("Version:")) return std::format("{} {}", name, trim(line.substr(8)));
  return std::string(line);
}

std::vector<Found> detect(const std::vector<Spec>& specs, std::string_view search_path,
                          std::string_view macos) {
  std::vector<Found> found;
  for (const Spec& spec : specs) {
    std::string reasons;
    const auto skip = [&](std::string reason) {
      reasons += (reasons.empty() ? "" : ", ") + reason;
    };
    std::optional<Tool> tool;
    for (const std::string& name : spec.programs) {
      const auto program = find_program(name, search_path);
      if (!program) {
        skip(std::format("`{}` not found", name));
        continue;
      }
      const std::string text = version_text(*program);
      if (spec.name == "gdu" && is_gnu_coreutils(text)) {
        skip(std::format("`{}` is GNU coreutils du, not gdu", name));
        continue;
      }
      tool = Tool{spec.name, *program, spec.args, {}, version_line(spec.name, text, macos)};
      break;
    }
    if (tool) {
      found.emplace_back(std::move(*tool));
    } else {
      found.emplace_back(Skipped{spec.name, reasons});
    }
  }
  return found;
}

std::expected<Sample, std::string> run_once(const Tool& tool, const std::filesystem::path& path) {
  const Timer timer;
  const auto child = os::spawn(tool.argv(path), os::Output::discard, os::Output::discard);
  if (!child) {
    return std::unexpected(std::format("cannot start {}: {}", tool.program.string(),
                                       cli::error_message(child.error())));
  }
  const auto status = os::wait_child(child->pid);
  const Span span = timer.elapsed();
  if (!status) {
    return std::unexpected(
        std::format("wait for {} failed: {}", tool.name, cli::error_message(status.error())));
  }
  return Sample{
      .wall = span.wall,
      .max_rss = status->max_rss,
      .code = status->code,
      .user = static_cast<double>(status->user_us) / 1e6,
      .system = static_cast<double>(status->system_us) / 1e6,
      .slept = span.slept(),
  };
}

}  // namespace maior::bench
