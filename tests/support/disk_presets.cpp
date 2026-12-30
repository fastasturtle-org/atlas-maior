#include <array>
#include <chrono>
#include <format>
#include <random>
#include <stdexcept>
#include <string>

#include "support/disk_tree.h"

namespace maior::test {
namespace {

constexpr std::uint64_t KiB = 1024;
constexpr std::uint64_t MiB = 1024 * KiB;
constexpr std::int64_t kDay = 86'400;

std::int64_t now() {
  return std::chrono::duration_cast<std::chrono::seconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

void tiny(DiskTreeMaker& m, const PresetOptions&) {
  m.file("top.bin", 50'000);
  m.file("empty-top", 0);
  m.file("a/a1.bin", 10'000);
  m.file("a/aa/aa1.bin", 200'000);
  m.dir("a/aa/aaa");
  m.file("b/bb/bbb/deep.bin", 70'000);
  m.sparse("b/sparse.bin", 64 * MiB);
  m.dir("c");
}

// One entry of each kind that a scan has to handle.
void shapes(DiskTreeMaker& m, const PresetOptions&) {
  for (const std::uint64_t size : std::to_array<std::uint64_t>({0, 1, 4095, 4096, 4097, MiB})) {
    m.file(std::format("sizes/{}.bin", size), size);
  }
  m.dir("empty");
  m.sparse("sparse/64m.bin", 64 * MiB);
  m.holes("sparse/holes.bin", 8 * MiB);
  m.file("links/data.bin", 300 * KiB);
  m.hard_link("links/other-name.bin", "links/data.bin");
  m.clone("links/clone.bin", "links/data.bin");
  m.symlink("links/to-file", "data.bin");
  m.symlink("links/to-dir", "../sizes");
  m.symlink("links/dangling", "missing/nowhere");
  m.file("locked/inside.bin", 100 * KiB, "hidden");
  m.dir("locked/sub");
  m.lock("locked");
  m.file("times/old.txt", 10);
  m.modified("times/old.txt", 631'152'000);  // 1990-01-01
  m.file("times/future.txt", 10, "future");
  m.modified("times/future.txt", now() + 30 * kDay);
  m.file(".hidden", 5);
  m.file(std::string(255, 'n'), 3, "long-name");
}

// Names that break naive code: escapes, normal forms, bytes, length, case, direction.
void hostile_names(DiskTreeMaker& m, const PresetOptions&) {
  constexpr std::array<std::string_view, 27> kNames = {
      "name with spaces.txt",
      "Кириллица файл.txt",
      "Отчёт 2026.pdf",
      "emoji 📦🚀.png",
      "family 👩‍👩‍👧 zwj.txt",
      "שלום עולם.txt",
      "mixed RTL שלום abc 123.txt",
      "100% done.txt",
      "hash#tag?.txt",
      "quote\"double\".txt",
      "quote'single'.txt",
      "<img src=x onerror=alert(1)> & <b>.html",
      "back\\slash.txt",
      "colon:name.txt",
      "tab\tname.txt",
      "line\nbreak.txt",
      "bell\x07 control.txt",
      "  leading spaces.txt",
      "trailing space .txt",
      "-rf",
      "...",
      "%2F encoded%20name.txt",
      "zero​width.txt",
      "\xe2\x80\xaeright-to-left override.txt",
      "slash look-alike ∕ x.txt",
      "*star|pipe>.txt",
      ".hidden",
  };
  std::uint64_t size = 1000;
  for (const std::string_view name : kNames) m.file(std::format("names/{}", name), size += 1000);

  // café and й, composed (NFC) and decomposed (NFD), each in its own folder.
  m.file("nfc/café.txt", 11);
  m.file("nfc/йогурт.txt", 12);
  m.file("nfd/café.txt", 13);
  m.file("nfd/йогурт.txt", 14);
  m.file("both/café.txt", 15);
  m.try_file("both/café.txt", 16, "composed and decomposed name in one folder");

  m.file("case/Twin.txt", 17);
  m.try_file("case/twin.txt", 18, "case twins: names that differ only in case");

  m.try_file("bytes/bad\xff\xfe name.bin", 19, "a name that is not valid UTF-8");
  m.try_file("bytes/cut \xd0.bin", 20, "a name that ends inside a UTF-8 sequence");

  m.file(std::format("long/{}", std::string(255, 'a')), 21, "long-name");
  std::string cyrillic;
  for (int i = 0; i < 127; ++i) cyrillic += "я";
  m.file(std::format("long/{}", cyrillic), 22, "long-name");
  m.try_file(std::format("long/{}", std::string(256, 'b')), 23, "a name of 256 bytes");

  m.file("dirs/Папка с файлами/внутри.mov", 2 * MiB);
  m.file("dirs/dir #?%/inner.txt", 700 * KiB);
  m.file("dirs/node_modules /not really.js", 900);
}

void links(DiskTreeMaker& m, const PresetOptions&) {
  m.file("data/big.bin", MiB);
  m.file("data/small.txt", 100);
  m.hard_link("other/big-link.bin", "data/big.bin");
  m.hard_link("other/deeper/big-link-2.bin", "data/big.bin");
  m.hard_link("data/big-same-folder.bin", "data/big.bin");
  m.clone("clones/big-clone.bin", "data/big.bin");
  m.symlink("sym/to-file", "../data/small.txt");
  m.symlink("sym/to-dir", "../data");
  m.symlink("sym/to-root", "/");
  m.symlink("sym/to-parent", "..");
  m.symlink("sym/to-self", "to-self", "loop");
  m.symlink("sym/loop-a", "loop-b", "loop");
  m.symlink("sym/loop-b", "loop-a", "loop");
  m.symlink("sym/dangling", "../no/such/file", "dangling");
  m.symlink("sym/long-target", std::string(1000, 'x'), "long-target");
}

void times(DiskTreeMaker& m, const PresetOptions&) {
  const std::int64_t t = now();
  struct Timed {
    std::string_view name;
    std::int64_t seconds;
    std::string_view tag;
  };
  const std::array<Timed, 9> files = {{
      {"epoch.txt", 0, "epoch"},
      {"before-epoch.txt", -365 * kDay, "before-epoch"},
      {"1990.txt", 631'152'000, "past"},
      {"yesterday.txt", t - kDay, "recent"},
      {"in-an-hour.txt", t + 3600, "near-future"},
      {"next-month.txt", t + 30 * kDay, "future"},
      {"2099.txt", 4'070'908'800, "future"},
      {"2106.txt", 4'294'967'295, "end-of-32-bits"},
      {"2200.txt", 7'258'118'400, "after-32-bits"},
  }};
  for (const Timed& file : files) {
    const std::string path = std::format("files/{}", file.name);
    m.file(path, 100, file.tag);
    m.modified(path, file.seconds);
  }
  m.file("old-folder/inside.txt", 10);
  m.modified("old-folder/inside.txt", 946'684'800);  // 2000
  m.modified("old-folder", 631'152'000);
  m.file("future-folder/inside.txt", 10);
  m.modified("future-folder", t + 365 * kDay);
}

void wide(DiskTreeMaker& m, const PresetOptions& options) {
  const std::uint32_t count = options.files == 0 ? 100'000 : options.files;
  m.dir("files");
  for (std::uint32_t i = 0; i < count; ++i) m.file(std::format("files/f{:06}", i), i % 7);
  const std::uint32_t dirs = std::max<std::uint32_t>(1, count / 100);
  for (std::uint32_t i = 0; i < dirs; ++i) m.dir(std::format("dirs/d{:05}", i));
}

// A chain deeper than PATH_MAX (1024 bytes) with files on the way, and a wide fan at the end.
void deep(DiskTreeMaker& m, const PresetOptions& options) {
  const std::uint32_t depth = options.depth == 0 ? 200 : options.depth;
  std::string path = "chain";
  m.dir(path);
  for (std::uint32_t level = 1; level <= depth; ++level) {
    path += std::format("/level-{:04}", level);
    m.dir(path);
    if (level % 50 == 0) m.file(path + "/marker.bin", level);
  }
  m.file(path + "/bottom.bin", 4096, "bottom");
  for (int i = 0; i < 20; ++i) m.file(std::format("{}/fan/f{:02}", path, i), 10);
  std::string single = "single";
  for (int level = 0; level < 30; ++level) single += "/only";
  m.file(single + "/payload.bin", 1000, "chain-end");
}

// A fake home folder with the projects and caches that the built-in rules know.
void projects(DiskTreeMaker& m, const PresetOptions&) {
  m.file("work/web/package.json", 900);
  m.file("work/web/pnpm-lock.yaml", 40 * KiB);
  m.file("work/web/src/index.ts", 2 * KiB);
  m.file("work/web/node_modules/react/index.js", 90 * KiB);
  m.file("work/web/node_modules/lodash/lodash.js", 500 * KiB);
  m.symlink("work/web/node_modules/.bin/tsc", "../typescript/bin/tsc");
  m.file("work/web/node_modules/typescript/bin/tsc", 3 * KiB);
  m.file("work/web/dist/app.js", 120 * KiB);
  m.file("work/web/.next/cache/x", 10 * KiB);
  m.file("work/loose/node_modules/orphan.js", KiB);

  m.file("work/gradle-app/build.gradle.kts", 2 * KiB);
  m.file("work/gradle-app/settings.gradle.kts", 300);
  m.file("work/gradle-app/.gradle/8.5/checksums/c.bin", 30 * KiB);
  m.file("work/gradle-app/build/classes/Main.class", 8 * KiB);
  m.file("work/gradle-app/src/main/kotlin/Main.kt", KiB);

  m.file("work/repo/README.md", 500);
  m.file("work/repo/.git/HEAD", 23);
  m.file("work/repo/.git/config", 300);
  m.file("work/repo/.git/objects/pack/pack-3f2a.pack", 2 * MiB);
  m.file("work/repo/.git/objects/pack/pack-3f2a.idx", 40 * KiB);

  m.file("work/py/pyproject.toml", 700);
  m.file("work/py/app/__pycache__/main.cpython-312.pyc", 4 * KiB);
  m.file("work/py/.venv/pyvenv.cfg", 200);
  m.file("work/py/.venv/lib/site.py", 30 * KiB);

  m.file("work/tool/Cargo.toml", 400);
  m.file("work/tool/target/debug/tool", 900 * KiB);
  m.file("work/lone/target/x", 10);
  m.file("work/mvn/pom.xml", 3 * KiB);
  m.file("work/mvn/target/classes/A.class", 2 * KiB);
  m.file("work/cpp/CMakeLists.txt", KiB);
  m.file("work/cpp/build/release/CMakeCache.txt", 40 * KiB);
  m.file("work/cpp/build/release/app.o", 200 * KiB);

  m.file("Library/Developer/Xcode/DerivedData/App-abcdef/Build/Products/App", 300 * KiB);
  m.file("Library/Developer/Xcode/DerivedData/App-abcdef/Index.noindex/i", 50 * KiB);
  m.file("Library/Caches/com.example.app/Cache.db", 200 * KiB);
  m.file("Library/Caches/Homebrew/downloads/x.tar.gz", 500 * KiB);
  m.file("Library/Caches/pip/http/p", 20 * KiB);
  m.file("Library/Logs/Example/app.log", 10 * KiB);
  m.file("Library/Application Support/Example/data.db", 100 * KiB);
  m.file(".Trash/old.pdf", 300 * KiB);
  m.file(".gradle/caches/modules-2/m.jar", 100 * KiB);
  m.file(".npm/_cacache/index", 10 * KiB);
  m.file(".m2/repository/org/x.jar", 50 * KiB);
  m.file(".cache/uv/u", 5 * KiB);
  m.file("Desktop/.DS_Store", 6 * KiB);
  m.file("Documents/notes.txt", 2 * KiB);
}

// A tree of folders and files with sizes, depths and names close to a home folder.
void random(DiskTreeMaker& m, const PresetOptions& options) {
  const std::uint32_t count = options.files == 0 ? 2000 : options.files;
  std::mt19937 random(options.seed);
  constexpr std::array<std::string_view, 12> kExtensions = {
      "txt", "jpg", "mov", "js", "o", "pdf", "json", "png", "log", "dat", "zip", "md"};
  constexpr std::array<std::string_view, 10> kFolders = {
      "src", "build", "Photos", "node_modules", "Отчёты", "cache", "assets", "lib", "docs", "data"};
  std::vector<std::string> folders{""};
  std::vector<std::uint32_t> depth{0};
  std::size_t at = 0;
  for (std::uint32_t i = 0; i < count; ++i) {
    // A walk: mostly stay, sometimes go down into a new folder or back to a random one.
    const std::uint32_t step = random() % 100;
    if (step < 12 && depth[at] < 14) {
      const std::string& parent = folders[at];
      std::string name = std::format("{}-{}", kFolders[random() % kFolders.size()], i);
      folders.push_back(parent.empty() ? name : parent + "/" + name);
      depth.push_back(depth[at] + 1);
      m.dir(folders.back());
      at = folders.size() - 1;
    } else if (step < 20) {
      at = random() % folders.size();
    }
    // Many small files, a few large ones: about log-uniform from 1 byte to 4 MiB.
    const std::uint64_t size = (1ULL << (random() % 22)) + random() % 1024;
    const std::string name =
        std::format("file-{}.{}", i, kExtensions[random() % kExtensions.size()]);
    m.file(folders[at].empty() ? name : folders[at] + "/" + name, size);
  }
}

struct Preset {
  std::string_view name;
  std::string_view description;
  void (*make)(DiskTreeMaker&, const PresetOptions&);
};

constexpr std::array<Preset, 9> kPresets = {{
    {"tiny", "8 files in a few folders, one sparse file", tiny},
    {"shapes",
     "file sizes, empty folder, sparse, holes, hard link, clone, symlinks, locked "
     "folder, old and future times",
     shapes},
    {"hostile-names",
     "spaces, Cyrillic, emoji, RTL, control bytes, composed and decomposed, "
     "case twins, invalid UTF-8, 255-byte names",
     hostile_names},
    {"links",
     "hard links in several folders, clones, symlinks to files, folders, /, loops, "
     "dangling",
     links},
    {"times", "file times from before 1970 to after 2106, folders with old and future times",
     times},
    {"wide", "one folder with --files entries (100000), and a folder of empty folders", wide},
    {"deep", "a chain of --depth folders (200; paths past PATH_MAX) and a long single chain", deep},
    {"projects", "a fake home: node, Gradle, git, Python, Cargo, Maven, CMake, Xcode, caches",
     projects},
    {"random", "--files files (2000) in a random tree, the same for each --seed", random},
}};

const Preset& find_preset(std::string_view name) {
  for (const Preset& preset : kPresets) {
    if (preset.name == name) return preset;
  }
  throw std::invalid_argument(std::format("no preset '{}'", name));
}

}  // namespace

std::span<const std::string_view> preset_names() {
  static const auto names = [] {
    std::array<std::string_view, kPresets.size()> list{};
    for (std::size_t i = 0; i < kPresets.size(); ++i) list[i] = kPresets[i].name;
    return list;
  }();
  return names;
}

std::string_view preset_description(std::string_view name) { return find_preset(name).description; }

DiskManifest make_preset(std::string_view name, const std::filesystem::path& root,
                         const PresetOptions& options) {
  const Preset& preset = find_preset(name);
  DiskTreeMaker maker(root);
  preset.make(maker, options);
  return std::move(maker).finish();
}

}  // namespace maior::test
