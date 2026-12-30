#include "query/groups.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <string>

namespace maior::query {
namespace {

enum GroupId : int {
  kOther = kOtherGroup,
  kImages,
  kMedia,
  kArchives,
  kDocuments,
  kSource,
  kBuild,
  kApps,
  kDiskImages,
  kData,
  kCaches,
  kPackages,
};

constexpr std::array kGroups{
    Group{kOther, "other"},
    Group{kImages, "images"},
    Group{kMedia, "audio and video"},
    Group{kArchives, "archives"},
    Group{kDocuments, "documents"},
    Group{kSource, "source code"},
    Group{kBuild, "build output"},
    Group{kApps, "applications and binaries"},
    Group{kDiskImages, "disk images and VM"},
    Group{kData, "data and databases"},
    Group{kCaches, "caches and indexes"},
    Group{kPackages, "packages and dependencies"},
};

static_assert(kGroups.size() == kGroupCount);

struct Extension {
  std::string_view text;
  int group = kOther;
};

constexpr std::array kExtensions{
    Extension{"3gp", kMedia},
    Extension{"7z", kArchives},
    Extension{"a", kBuild},
    Extension{"aac", kMedia},
    Extension{"aar", kPackages},
    Extension{"adoc", kDocuments},
    Extension{"ai", kImages},
    Extension{"aif", kMedia},
    Extension{"aiff", kMedia},
    Extension{"apk", kApps},
    Extension{"app", kApps},
    Extension{"appx", kApps},
    Extension{"arrow", kData},
    Extension{"arw", kImages},
    Extension{"asar", kApps},
    Extension{"asm", kSource},
    Extension{"avi", kMedia},
    Extension{"avif", kImages},
    Extension{"avro", kData},
    Extension{"bash", kSource},
    Extension{"bazel", kSource},
    Extension{"bin", kApps},
    Extension{"bitmap", kData},
    Extension{"blob", kCaches},
    Extension{"bm25", kCaches},
    Extension{"bmp", kImages},
    Extension{"bz2", kArchives},
    Extension{"bzl", kSource},
    Extension{"c", kSource},
    Extension{"caf", kMedia},
    Extension{"cc", kSource},
    Extension{"cjs", kSource},
    Extension{"ckpt", kData},
    Extension{"class", kBuild},
    Extension{"clj", kSource},
    Extension{"cmake", kSource},
    Extension{"conda", kPackages},
    Extension{"cpp", kSource},
    Extension{"cr2", kImages},
    Extension{"cr3", kImages},
    Extension{"crate", kPackages},
    Extension{"cs", kSource},
    Extension{"csproj", kSource},
    Extension{"css", kSource},
    Extension{"csv", kData},
    Extension{"cts", kSource},
    Extension{"cxx", kSource},
    Extension{"d", kBuild},
    Extension{"dart", kSource},
    Extension{"dat", kData},
    Extension{"db", kData},
    Extension{"db-wal", kData},
    Extension{"deb", kPackages},
    Extension{"dense", kCaches},
    Extension{"dex", kBuild},
    Extension{"dll", kApps},
    Extension{"dmg", kDiskImages},
    Extension{"dng", kImages},
    Extension{"doc", kDocuments},
    Extension{"docx", kDocuments},
    Extension{"dsym", kBuild},
    Extension{"dylib", kApps},
    Extension{"eps", kImages},
    Extension{"epub", kDocuments},
    Extension{"erl", kSource},
    Extension{"ex", kSource},
    Extension{"exe", kApps},
    Extension{"exs", kSource},
    Extension{"ext4", kDiskImages},
    Extension{"f", kSource},
    Extension{"f90", kSource},
    Extension{"feather", kData},
    Extension{"fig", kImages},
    Extension{"flac", kMedia},
    Extension{"flv", kMedia},
    Extension{"fs", kSource},
    Extension{"gch", kBuild},
    Extension{"gem", kPackages},
    Extension{"gguf", kData},
    Extension{"gif", kImages},
    Extension{"go", kSource},
    Extension{"gradle", kSource},
    Extension{"groovy", kSource},
    Extension{"gz", kArchives},
    Extension{"h", kSource},
    Extension{"h5", kData},
    Extension{"hdd", kDiskImages},
    Extension{"hdf5", kData},
    Extension{"hds", kDiskImages},
    Extension{"heic", kImages},
    Extension{"heif", kImages},
    Extension{"hh", kSource},
    Extension{"hpp", kSource},
    Extension{"hprof", kData},
    Extension{"hs", kSource},
    Extension{"htm", kDocuments},
    Extension{"html", kDocuments},
    Extension{"hxx", kSource},
    Extension{"icns", kImages},
    Extension{"ico", kImages},
    Extension{"idx", kData},
    Extension{"img", kDiskImages},
    Extension{"iml", kSource},
    Extension{"ini", kData},
    Extension{"inl", kSource},
    Extension{"ipa", kApps},
    Extension{"ipynb", kSource},
    Extension{"iso", kDiskImages},
    Extension{"jar", kPackages},
    Extension{"java", kSource},
    Extension{"jmod", kPackages},
    Extension{"jpeg", kImages},
    Extension{"jpg", kImages},
    Extension{"js", kSource},
    Extension{"jsa", kApps},
    Extension{"json", kData},
    Extension{"jsonl", kData},
    Extension{"jsx", kSource},
    Extension{"jxl", kImages},
    Extension{"key", kDocuments},
    Extension{"keystream", kCaches},
    Extension{"klib", kPackages},
    Extension{"knm", kBuild},
    Extension{"kotlincristorage", kCaches},
    Extension{"kt", kSource},
    Extension{"kts", kSource},
    Extension{"ldb", kData},
    Extension{"len", kCaches},
    Extension{"less", kSource},
    Extension{"lib", kBuild},
    Extension{"lmdb", kData},
    Extension{"log", kData},
    Extension{"lua", kSource},
    Extension{"lz4", kArchives},
    Extension{"lzma", kArchives},
    Extension{"m", kSource},
    Extension{"m4a", kMedia},
    Extension{"m4v", kMedia},
    Extension{"map", kBuild},
    Extension{"markdown", kDocuments},
    Extension{"mat", kData},
    Extension{"md", kDocuments},
    Extension{"mdb", kData},
    Extension{"mid", kMedia},
    Extension{"midi", kMedia},
    Extension{"mjs", kSource},
    Extension{"mkv", kMedia},
    Extension{"mm", kSource},
    Extension{"model", kData},
    Extension{"mov", kMedia},
    Extension{"mp3", kMedia},
    Extension{"mp4", kMedia},
    Extension{"mpeg", kMedia},
    Extension{"mpg", kMedia},
    Extension{"msi", kApps},
    Extension{"mts", kSource},
    Extension{"ndjson", kData},
    Extension{"nef", kImages},
    Extension{"nim", kSource},
    Extension{"ninja", kBuild},
    Extension{"node", kApps},
    Extension{"npy", kData},
    Extension{"npz", kData},
    Extension{"numbers", kDocuments},
    Extension{"nupkg", kPackages},
    Extension{"o", kBuild},
    Extension{"obj", kBuild},
    Extension{"odp", kDocuments},
    Extension{"ods", kDocuments},
    Extension{"odt", kDocuments},
    Extension{"ogg", kMedia},
    Extension{"onnx", kData},
    Extension{"opus", kMedia},
    Extension{"orf", kImages},
    Extension{"ova", kDiskImages},
    Extension{"pack", kData},
    Extension{"pages", kDocuments},
    Extension{"pak", kApps},
    Extension{"parquet", kData},
    Extension{"pch", kBuild},
    Extension{"pcm", kBuild},
    Extension{"pdb", kBuild},
    Extension{"pdf", kDocuments},
    Extension{"php", kSource},
    Extension{"pickle", kData},
    Extension{"pkg", kPackages},
    Extension{"pkl", kData},
    Extension{"pl", kSource},
    Extension{"plist", kData},
    Extension{"png", kImages},
    Extension{"ppt", kDocuments},
    Extension{"pptx", kDocuments},
    Extension{"properties", kSource},
    Extension{"props", kSource},
    Extension{"proto", kSource},
    Extension{"ps1", kSource},
    Extension{"psd", kImages},
    Extension{"pt", kData},
    Extension{"pth", kData},
    Extension{"pxd", kSource},
    Extension{"py", kSource},
    Extension{"pyc", kBuild},
    Extension{"pyi", kSource},
    Extension{"pyo", kBuild},
    Extension{"pyx", kSource},
    Extension{"qcow2", kDiskImages},
    Extension{"r", kSource},
    Extension{"raf", kImages},
    Extension{"rar", kArchives},
    Extension{"raw", kDiskImages},
    Extension{"rb", kSource},
    Extension{"rbs", kSource},
    Extension{"realm", kData},
    Extension{"resx", kSource},
    Extension{"rev", kData},
    Extension{"rlib", kBuild},
    Extension{"rmeta", kBuild},
    Extension{"rpm", kPackages},
    Extension{"rs", kSource},
    Extension{"rst", kDocuments},
    Extension{"rtf", kDocuments},
    Extension{"rw2", kImages},
    Extension{"s", kSource},
    Extension{"safetensors", kData},
    Extension{"sass", kSource},
    Extension{"scala", kSource},
    Extension{"scss", kSource},
    Extension{"sh", kSource},
    Extension{"shard", kCaches},
    Extension{"sketch", kImages},
    Extension{"sln", kSource},
    Extension{"so", kApps},
    Extension{"sol", kSource},
    Extension{"sparseimage", kDiskImages},
    Extension{"sql", kData},
    Extension{"sqlite", kData},
    Extension{"sqlite-wal", kData},
    Extension{"sqlite3", kData},
    Extension{"sst", kData},
    Extension{"storage_i", kCaches},
    Extension{"storagedata", kCaches},
    Extension{"svelte", kSource},
    Extension{"svg", kImages},
    Extension{"swift", kSource},
    Extension{"swiftdoc", kBuild},
    Extension{"swiftmodule", kBuild},
    Extension{"tar", kArchives},
    Extension{"targets", kSource},
    Extension{"tbz2", kArchives},
    Extension{"tex", kDocuments},
    Extension{"tflite", kData},
    Extension{"tgz", kArchives},
    Extension{"tif", kImages},
    Extension{"tiff", kImages},
    Extension{"toml", kData},
    Extension{"ts", kSource},
    Extension{"tsbuildinfo", kBuild},
    Extension{"tsv", kData},
    Extension{"tsx", kSource},
    Extension{"txt", kDocuments},
    Extension{"txz", kArchives},
    Extension{"usearch", kCaches},
    Extension{"utm", kDiskImages},
    Extension{"values", kCaches},
    Extension{"vb", kSource},
    Extension{"vdi", kDiskImages},
    Extension{"vhd", kDiskImages},
    Extension{"vhdx", kDiskImages},
    Extension{"vmdk", kDiskImages},
    Extension{"vmem", kDiskImages},
    Extension{"vmsn", kDiskImages},
    Extension{"vue", kSource},
    Extension{"wal", kData},
    Extension{"war", kBuild},
    Extension{"wasm", kBuild},
    Extension{"wav", kMedia},
    Extension{"webm", kMedia},
    Extension{"webp", kImages},
    Extension{"whl", kPackages},
    Extension{"wma", kMedia},
    Extension{"wmv", kMedia},
    Extension{"xaml", kSource},
    Extension{"xcf", kImages},
    Extension{"xls", kDocuments},
    Extension{"xlsx", kDocuments},
    Extension{"xml", kData},
    Extension{"xpc", kApps},
    Extension{"xz", kArchives},
    Extension{"yaml", kData},
    Extension{"yml", kData},
    Extension{"zig", kSource},
    Extension{"zip", kArchives},
    Extension{"zsh", kSource},
    Extension{"zst", kArchives},
    Extension{"zstd", kArchives},
};

static_assert(std::ranges::is_sorted(kExtensions, {}, &Extension::text));

constexpr std::size_t kLongestExtension = 16;

// Files without an extension, by exact name.
constexpr std::array kNames{
    Extension{"BUILD", kSource},          Extension{"Dockerfile", kSource},
    Extension{"Gemfile", kSource},        Extension{"LICENSE", kDocuments},
    Extension{"Makefile", kSource},       Extension{"README", kDocuments},
    Extension{"Rakefile", kSource},       Extension{"WORKSPACE", kSource},
    Extension{"multi-pack-index", kData},
};

static_assert(std::ranges::is_sorted(kNames, {}, &Extension::text));

// A hidden name (".zshrc") or a long suffix (a hash) is not an extension.
std::size_t extension_dot(std::string_view file_name) {
  const std::size_t dot = file_name.rfind('.');
  if (dot == std::string_view::npos || dot == 0) return std::string_view::npos;
  const std::size_t length = file_name.size() - dot - 1;
  return length == 0 || length > kLongestExtension ? std::string_view::npos : dot;
}

bool is_hex(std::string_view text) {
  return !text.empty() && std::ranges::all_of(text, [](char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
  });
}

std::string ascii_lower(std::string_view text) {
  std::string lower(text);
  for (char& c : lower) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return lower;
}

bool contains_cache(std::string_view dir) { return ascii_lower(dir).contains("cache"); }

// Most files without an extension are programs, objects of a store or cache entries; the
// directory tells which.
int group_without_extension(std::string_view name, std::string_view parent) {
  const auto exact = std::ranges::lower_bound(kNames, name, {}, &Extension::text);
  if (exact != kNames.end() && exact->text == name) return exact->group;
  if (parent == "bin" || parent == "sbin" || parent == "MacOS") return kApps;
  if (parent.ends_with(".framework") && parent.substr(0, parent.size() - 10) == name) return kApps;
  if (parent == "deps") return kBuild;  // Cargo
  // A content-addressed store (build caches, Git objects): xx/<hash>. A loose Git object has a
  // SHA-1 name of 38 characters after its folder; it is history, not a cache.
  if (parent.size() == 2 && is_hex(parent) && name.size() >= 32 && is_hex(name)) {
    return name.size() == 38 ? kData : kCaches;
  }
  if (parent == ".git") return kData;
  if (contains_cache(parent)) return kCaches;
  return kOther;
}

}  // namespace

std::span<const Group> groups() { return kGroups; }

int group_of(std::string_view file_name, std::string_view parent_name) {
  const std::size_t dot = extension_dot(file_name);
  if (dot == std::string_view::npos) return group_without_extension(file_name, parent_name);
  const std::string lower = ascii_lower(file_name.substr(dot + 1));
  const auto found = std::ranges::lower_bound(kExtensions, lower, {}, &Extension::text);
  return found != kExtensions.end() && found->text == lower ? found->group : kOther;
}

int file_type_key(const tree::Tree& tree, tree::NodeRef node) {
  if (tree.is_dir(node)) return kNoGroup;
  const std::string_view name = tree.name(node);
  if (extension_dot(name) != std::string_view::npos) return group_of(name);
  const tree::NodeRef parent = tree.parent(node);
  return group_of(name, parent == tree::kNoNode ? std::string_view() : tree.name(parent));
}

}  // namespace maior::query
