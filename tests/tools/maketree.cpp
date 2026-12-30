// maior-maketree: makes a test tree of real files from a preset, for tests by hand.
#include <sys/xattr.h>

#include <cstdio>
#include <exception>
#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "support/disk_tree.h"
#include "util/arg_reader.h"

namespace {

namespace fs = std::filesystem;
using namespace maior;

// An extended attribute of each root, so --remove never removes a folder that this tool did not
// make. An attribute, not a file: the tree has only what its manifest lists.
constexpr const char* kMarker = "org.maior.maketree";

int usage() {
  std::fputs(
      "usage: maior-maketree <new folder> --preset <name> [--seed N] [--files N] [--depth N]\n"
      "                        [--manifest <file.json>]\n"
      "       maior-maketree --remove <folder>\n"
      "       maior-maketree --list\n",
      stderr);
  return 2;
}

int list() {
  for (const std::string_view name : test::preset_names()) {
    std::printf("%-14.*s %.*s\n", static_cast<int>(name.size()), name.data(),
                static_cast<int>(test::preset_description(name).size()),
                test::preset_description(name).data());
  }
  return 0;
}

int remove_made(const fs::path& root) {
  if (::getxattr(root.c_str(), kMarker, nullptr, 0, 0, XATTR_NOFOLLOW) < 0) {
    std::fprintf(stderr, "%s was not made by maior-maketree; not removed\n", root.c_str());
    return 1;
  }
  test::remove_tree(root);
  return 0;
}

int make(const fs::path& root, std::string_view preset, const test::PresetOptions& options,
         const std::optional<fs::path>& manifest_file) {
  std::error_code error;
  if (!fs::create_directory(root, error) || error) {
    std::fprintf(stderr, "%s: give a folder that does not exist yet\n", root.c_str());
    return 1;
  }
  if (::setxattr(root.c_str(), kMarker, "1", 1, 0, XATTR_NOFOLLOW) != 0) {
    std::fprintf(stderr, "%s: cannot mark the folder\n", root.c_str());
    return 1;
  }
  const auto manifest = test::make_preset(preset, fs::canonical(root), options);
  const test::DiskTotals totals = manifest.totals();
  std::printf("%s: %llu files, %llu folders, %llu bytes, %llu on disk\n", manifest.root.c_str(),
              static_cast<unsigned long long>(totals.files),
              static_cast<unsigned long long>(totals.dirs),
              static_cast<unsigned long long>(totals.logical),
              static_cast<unsigned long long>(totals.allocated));
  for (const std::string& reason : manifest.skipped) std::printf("skipped: %s\n", reason.c_str());
  if (manifest_file) {
    std::ofstream out(*manifest_file, std::ios::binary);
    out << manifest.json();
    if (!out) {
      std::fprintf(stderr, "cannot write %s\n", manifest_file->c_str());
      return 1;
    }
  }
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  const std::vector<std::string_view> args(argv + 1, argv + argc);
  ArgReader reader(args);
  std::optional<fs::path> root;
  std::optional<fs::path> manifest;
  std::string_view preset;
  test::PresetOptions options;
  bool removing = false;
  while (!reader.done()) {
    const std::string_view arg = reader.next();
    if (arg == "--list") return list();
    if (arg == "--remove") {
      removing = true;
    } else if (arg == "--preset") {
      preset = reader.value().value_or("");
    } else if (arg == "--manifest") {
      manifest = fs::path(reader.value().value_or(""));
    } else if (arg == "--seed" || arg == "--files" || arg == "--depth") {
      const auto number = reader.count();
      if (!number || *number > UINT32_MAX) return usage();
      auto& field = arg == "--seed"    ? options.seed
                    : arg == "--files" ? options.files
                                       : options.depth;
      field = static_cast<std::uint32_t>(*number);
    } else if (arg.starts_with("-") && !reader.positional()) {
      return usage();
    } else if (!root) {
      root = fs::path(arg);
    } else {
      return usage();
    }
  }
  if (!root) return usage();
  try {
    if (removing) return remove_made(*root);
    if (preset.empty()) return usage();
    return make(*root, preset, options, manifest);
  } catch (const std::exception& e) {
    std::fprintf(stderr, "maior-maketree: %s\n", e.what());
    return 1;
  }
}
