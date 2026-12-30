#include "scan/windows_recent.h"

#include <algorithm>
#include <barrier>
#include <catch2/catch_test_macros.hpp>
#include <format>
#include <thread>

#include "scan/windows_util.h"
#include "support/files.h"
#include "support/temp_dir.h"

namespace maior::os::win {
namespace {

namespace fs = std::filesystem;
using Paths = std::vector<std::wstring>;

TEST_CASE("Windows recent folders remember only paths, newest first, including absent drives") {
  const test::TempDir temp;
  const auto data = temp.path() / "App";
  CHECK(recent_folders(data).empty());
  CHECK_FALSE(fs::exists(data));
  remember_folder(data, L"Z:\\Недоступно\\Archive 2025");
  remember_folder(data, L"C:\\");
  remember_folder(data, L"D:/alpha/.cache");
  remember_folder(data, L"z:\\недоступно\\Archive 2025");
  const Paths expected{L"z:\\недоступно\\Archive 2025", L"D:\\alpha\\.cache", L"C:\\"};
  CHECK(recent_folders(data) == expected);
  CHECK(test::read_text(data / "recent-folders.txt") ==
        "z:\\недоступно\\Archive 2025\nD:\\alpha\\.cache\nC:\\\n");
}

TEST_CASE("Windows recent folders cap the list at ten and clear only the list") {
  const test::TempDir temp;
  const auto root = temp.path() / "Test projects";
  const auto data = temp.path() / "App";
  test::write_text(root / "file", "intact");
  test::write_text(data / "delete-set.json", "intact");
  for (int i = 0; i < 13; ++i) remember_folder(data, std::format(L"C:\\project {}", i));
  const auto paths = recent_folders(data);
  REQUIRE(paths.size() == 10);
  CHECK(paths.front() == L"C:\\project 12");
  CHECK(paths.back() == L"C:\\project 3");
  remember_folder(data, root.native());
  REQUIRE(recent_folders(data).size() == 10);
  CHECK(clear_recent_folders(data));
  CHECK(recent_folders(data).empty());
  CHECK_FALSE(fs::exists(data / "recent-folders.txt"));
  CHECK(test::read_text(root / "file") == "intact");
  CHECK(test::read_text(data / "delete-set.json") == "intact");
}

TEST_CASE("Windows recent folders preserve long Unicode paths and bypass missing state") {
  const test::TempDir temp;
  const auto data = temp.path() / "App";
  std::wstring path = L"E:\\Αρχείο & Images";
  for (int i = 0; i < 32; ++i) path += L"\\Мои работы";
  remember_folder({}, path);
  clear_recent_folders({});
  CHECK(recent_folders({}).empty());
  test::write_text(data, "unrelated");
  remember_folder(data, path);
  clear_recent_folders(data);
  CHECK(test::read_text(data) == "unrelated");
  remember_folder(temp.path(), path);
  CHECK(recent_folders(temp.path()) == Paths{path});
}

TEST_CASE("Windows recent folders reject devices, relative paths and ambiguous names") {
  const test::TempDir temp;
  const auto& data = temp.path();
  for (const auto* path : {L"",
                           L".",
                           L"\\",
                           L"abc",
                           L"C:",
                           L"C:relative",
                           L"\\\\host\\share",
                           L"\\\\?\\C:\\long",
                           L"\\\\.\\PhysicalDrive0",
                           L"//host/share",
                           L"C:\\upper\\..\\lower",
                           L"C:\\.",
                           L"D:\\two\\\\parts",
                           L"X:\\a:b",
                           L"X:\\trailing.",
                           L"D:\\space ",
                           L"X:\\wild*",
                           L"C:\\Nul.txt",
                           L"X:\\COM1",
                           L"D:\\aux\\dir",
                           L"C:\\LPT².tmp",
                           L"C:\\line\nD:\\split",
                           L"C:\\foo\rbar"})
    remember_folder(data, path);
  remember_folder(data, std::wstring_view(L"C:\\a\0b", 6));
  remember_folder(data, L"C:\\" + std::wstring(1, static_cast<wchar_t>(0xd800)));
  remember_folder(data, L"C:\\" + std::wstring(256, L'a'));
  CHECK(recent_folders(data).empty());
  CHECK(fs::is_empty(data));
}

TEST_CASE("Windows recent folders ignore invalid, oversized and truncated records") {
  const test::TempDir temp;
  const auto& data = temp.path();
  const auto file = data / "recent-folders.txt";
  test::write_text(file, "C:\\one\nD:\\bad\xff\nC:\\..\\x\nc:\\ONE\nE:\\two\nZ:\\partial");
  CHECK(recent_folders(data) == Paths{L"C:\\one", L"E:\\two"});
  test::write_file(file, 1024 * 1024);
  CHECK(recent_folders(data).empty());
  remember_folder(data, L"E:\\fresh");
  CHECK(recent_folders(data) == Paths{L"E:\\fresh"});
}

TEST_CASE("Windows recent folders leave unavailable or shared state untouched") {
  const test::TempDir temp;
  const auto& data = temp.path();
  const auto file = data / "recent-folders.txt";
  test::write_text(file, "E:\\saved\n");
  {
    const auto held = own(::CreateFileW(file.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING,
                                        FILE_ATTRIBUTE_NORMAL, nullptr));
    REQUIRE(held.get() != -1);
    CHECK(recent_folders(data).empty());
    CHECK_FALSE(clear_recent_folders(data));
    remember_folder(data, L"D:\\next");
  }
  CHECK(recent_folders(data) == Paths{L"E:\\saved"});
  const auto other = data / "unrelated";
  fs::create_hard_link(file, other);
  CHECK(recent_folders(data).empty());
  remember_folder(data, L"D:\\next");
  CHECK(fs::equivalent(file, other));
  clear_recent_folders(data);
  CHECK(test::read_text(other) == "E:\\saved\n");
}

TEST_CASE("Windows recent folders serialize updates from simultaneous windows") {
  const test::TempDir temp;
  const auto data = temp.path() / "App";
  constexpr int count = 8;
  std::barrier start(count);
  Paths expected;
  std::vector<std::jthread> writers;
  for (int i = 0; i < count; ++i) {
    expected.push_back(std::format(L"C:\\Project {}", i));
    writers.emplace_back([&, path = expected.back()] {
      start.arrive_and_wait();
      remember_folder(data, path);
    });
  }
  writers.clear();
  auto paths = recent_folders(data);
  std::ranges::sort(paths);
  CHECK(paths == expected);
}

}  // namespace
}  // namespace maior::os::win
