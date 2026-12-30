#include "layout/tree_dump.h"

#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstring>
#include <format>
#include <fstream>
#include <span>
#include <vector>

namespace maior::layout {
namespace {

static_assert(std::endian::native == std::endian::little);

using tree::NodeColumns;
using tree::NodeRef;

constexpr std::uint32_t kVersion = 1;

struct Header {
  std::uint32_t version = kVersion;
  std::uint32_t scan_time = kNoTime;
  std::uint32_t time_limit = kNoTime;
  std::uint32_t reserved = 0;
  std::uint64_t nodes = 0;
  std::uint64_t name_bytes = 0;
};

// FNV-1a over all bytes after the magic.
class Checksum {
 public:
  void add(std::span<const char> bytes) {
    for (const char c : bytes) {
      hash_ ^= static_cast<unsigned char>(c);
      hash_ *= 0x100000001b3ULL;
    }
  }
  [[nodiscard]] std::uint64_t value() const { return hash_; }

 private:
  std::uint64_t hash_ = 0xcbf29ce484222325ULL;
};

class Writer {
 public:
  explicit Writer(std::ofstream& out) : out_(out) {}

  template <class T>
  void column(const std::vector<T>& values) {
    raw(std::span(reinterpret_cast<const char*>(values.data()), values.size() * sizeof(T)));
  }
  void raw(std::span<const char> bytes) {
    sum_.add(bytes);
    out_.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
  }
  [[nodiscard]] std::uint64_t sum() const { return sum_.value(); }

 private:
  std::ofstream& out_;
  Checksum sum_;
};

class Reader {
 public:
  explicit Reader(std::ifstream& in) : in_(in) {}

  bool raw(std::span<char> bytes) {
    if (!in_.read(bytes.data(), static_cast<std::streamsize>(bytes.size()))) return false;
    sum_.add(bytes);
    return true;
  }
  template <class T, class Store>
  bool column(std::size_t count, Store store) {
    std::vector<T> chunk(std::min<std::size_t>(count, 1 << 16));
    for (std::size_t at = 0; at < count; at += chunk.size()) {
      const std::size_t take = std::min(chunk.size(), count - at);
      if (!raw(std::span(reinterpret_cast<char*>(chunk.data()), take * sizeof(T)))) return false;
      for (std::size_t i = 0; i < take; ++i) store(at + i, chunk[i]);
    }
    return true;
  }
  [[nodiscard]] std::uint64_t sum() const { return sum_.value(); }

 private:
  std::ifstream& in_;
  Checksum sum_;
};

template <class T>
std::span<const char> bytes_of(const T& value) {
  return {reinterpret_cast<const char*>(&value), sizeof(T)};
}

template <class T>
std::span<char> bytes_of(T& value) {
  return {reinterpret_cast<char*>(&value), sizeof(T)};
}

}  // namespace

std::expected<void, std::string> write_dump(const std::filesystem::path& file, const Dump& dump) {
  const tree::Tree& tree = dump.tree;
  if (std::filesystem::exists(file))
    return std::unexpected(std::format("{} exists", file.string()));
  std::ofstream out(file, std::ios::binary);
  if (!out) return std::unexpected(std::format("cannot create {}", file.string()));
  // Before any byte goes in: the names are private.
  std::error_code error;
  std::filesystem::permissions(
      file, std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
      std::filesystem::perm_options::replace, error);
  if (error) return std::unexpected(std::format("chmod {}: {}", file.string(), error.message()));

  const std::size_t n = tree.size();
  std::vector<std::uint64_t> allocated(n);
  std::vector<std::uint64_t> logical(n);
  std::vector<std::uint32_t> first_child(n);
  std::vector<std::uint32_t> child_count(n);
  std::vector<std::uint32_t> files(n);
  std::vector<std::uint32_t> dirs(n);
  std::vector<std::uint32_t> created(n);
  std::vector<std::uint32_t> modified(n);
  std::vector<std::uint8_t> kind(n);
  std::vector<char> names;
  for (std::uint32_t i = 0; i < n; ++i) {
    const NodeRef node(i);
    allocated[i] = tree.allocated(node);
    logical[i] = tree.logical(node);
    const tree::ChildRange children = tree.children(node);
    first_child[i] = (*children.begin()).value();
    child_count[i] = static_cast<std::uint32_t>(children.size());
    files[i] = static_cast<std::uint32_t>(tree.files(node));
    dirs[i] = static_cast<std::uint32_t>(tree.dirs(node));
    created[i] = tree.created(node).value_or(kNoTime);
    modified[i] = tree.modified(node).value_or(kNoTime);
    kind[i] = static_cast<std::uint8_t>(tree.kind(node));
    const std::string_view name = tree.name(node);
    names.insert(names.end(), name.begin(), name.end());
    names.push_back('\0');
  }

  out.write(kDumpMagic.data(), static_cast<std::streamsize>(kDumpMagic.size()));
  Writer writer(out);
  const Header header{.scan_time = dump.scan_time,
                      .time_limit = dump.time_limit,
                      .nodes = n,
                      .name_bytes = names.size()};
  writer.raw(bytes_of(header));
  writer.column(allocated);
  writer.column(logical);
  writer.column(first_child);
  writer.column(child_count);
  writer.column(files);
  writer.column(dirs);
  writer.column(created);
  writer.column(modified);
  writer.column(kind);
  writer.column(names);
  const std::uint64_t sum = writer.sum();
  out.write(reinterpret_cast<const char*>(&sum), sizeof(sum));
  out.close();
  if (!out) return std::unexpected(std::format("cannot write {}", file.string()));
  return {};
}

std::expected<Dump, std::string> read_dump(const std::filesystem::path& file) {
  std::ifstream in(file, std::ios::binary);
  if (!in) return std::unexpected(std::format("cannot open {}", file.string()));
  std::string magic(kDumpMagic.size(), '\0');
  if (!in.read(magic.data(), static_cast<std::streamsize>(magic.size())) || magic != kDumpMagic) {
    return std::unexpected(
        std::format("{} is not a tree dump of version {}", file.string(), kVersion));
  }
  Reader reader(in);
  Header header;
  if (!reader.raw(bytes_of(header)) || header.version != kVersion) {
    return std::unexpected("unknown dump version");
  }
  if (header.nodes >= tree::kNoNode.value() || header.name_bytes >= tree::kNoNode.value()) {
    return std::unexpected("dump too large");
  }
  const std::size_t n = header.nodes;
  // Straight into the tree's arrays, a chunk at a time: the load adds no peak of its own, so a
  // build measured after it starts from the size of the tree.
  NodeColumns columns(n);
  const auto into = [](auto& column) {
    return [&column](std::size_t i, auto v) { column[i] = v; };
  };
  bool ok = reader.column<std::uint64_t>(n, into(columns.allocated)) &&
            reader.column<std::uint64_t>(n, into(columns.logical)) &&
            reader.column<std::uint32_t>(n, into(columns.first_child)) &&
            reader.column<std::uint32_t>(n, into(columns.child_count)) &&
            reader.column<std::uint32_t>(n, into(columns.files)) &&
            reader.column<std::uint32_t>(n, into(columns.dirs)) &&
            reader.column<std::uint32_t>(n, into(columns.created)) &&
            reader.column<std::uint32_t>(n, into(columns.modified));
  bool bad_kind = false;
  ok = ok && reader.column<std::uint8_t>(n, [&](std::size_t i, auto v) {
    bad_kind = bad_kind || v > 1;
    columns.kind[i] = static_cast<tree::NodeKind>(v);
  });
  Buffer<char> names(header.name_bytes);
  ok = ok && reader.raw(std::span(names.data(), names.size()));
  std::uint64_t sum = 0;
  if (!ok || !in.read(reinterpret_cast<char*>(&sum), sizeof(sum))) {
    return std::unexpected("dump is cut short");
  }
  if (sum != reader.sum()) return std::unexpected("dump checksum does not match");
  if (in.peek() != std::char_traits<char>::eof()) return std::unexpected("bytes after the dump");
  if (bad_kind) return std::unexpected("bad node kind");

  // Breadth-first: the children of node i start where those of i - 1 end.
  std::uint32_t next_child = 1;
  std::size_t name_at = 0;
  for (std::size_t i = 0; i < n; ++i) {
    const std::uint32_t count = columns.child_count[i];
    if (columns.first_child[i] != next_child || count > n - next_child) {
      return std::unexpected(std::format("node {}: children out of order", i));
    }
    if (columns.kind[i] == tree::NodeKind::file && count != 0) {
      return std::unexpected(std::format("node {}: a file with children", i));
    }
    next_child += count;
    const char* end = std::find(names.begin() + name_at, names.end(), '\0');
    if (end == names.end()) return std::unexpected(std::format("node {}: name cut short", i));
    columns.name_offset[i] = static_cast<std::uint32_t>(name_at);
    name_at = static_cast<std::size_t>(end - names.begin()) + 1;
  }
  if (n > 0 && next_child != n) return std::unexpected("not every node is a child");
  if (name_at != names.size()) return std::unexpected("names left over");
  return Dump{
      .tree = tree::Tree(std::move(columns), std::move(names)),
      .scan_time = header.scan_time,
      .time_limit = header.time_limit,
  };
}

tree::Tree copy_tree(const tree::Tree& tree) {
  const std::size_t n = tree.size();
  NodeColumns columns(n);
  std::size_t name_bytes = 0;
  for (std::uint32_t i = 0; i < n; ++i) name_bytes += tree.name(NodeRef(i)).size() + 1;
  Buffer<char> names(name_bytes);
  std::size_t name_at = 0;
  for (std::uint32_t i = 0; i < n; ++i) {
    const NodeRef node(i);
    const tree::ChildRange children = tree.children(node);
    columns.allocated[i] = tree.allocated(node);
    columns.logical[i] = tree.logical(node);
    columns.first_child[i] = (*children.begin()).value();
    columns.child_count[i] = static_cast<std::uint32_t>(children.size());
    columns.name_offset[i] = static_cast<std::uint32_t>(name_at);
    columns.files[i] = static_cast<std::uint32_t>(tree.files(node));
    columns.dirs[i] = static_cast<std::uint32_t>(tree.dirs(node));
    columns.created[i] = tree.created(node).value_or(kNoTime);
    columns.modified[i] = tree.modified(node).value_or(kNoTime);
    columns.kind[i] = tree.kind(node);
    const std::string_view name = tree.name(node);
    std::ranges::copy(name, names.data() + name_at);
    name_at += name.size();
    names[name_at++] = '\0';
  }
  return tree::Tree(std::move(columns), std::move(names));
}

}  // namespace maior::layout
