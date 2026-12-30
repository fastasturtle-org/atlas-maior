#include "removal/dialog.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

namespace maior::removal {
namespace {

using Catch::Matchers::ContainsSubstring;

TEST_CASE("the dialog names the path, the size and the count") {
  const DialogText text = dialog_text(
      {.path = "/Users/me/work/build", .dir = true, .allocated = 1'234'567'890, .files = 5321});
  CHECK(text.title == "Delete forever?");
  CHECK_FALSE(text.message.contains("place"));
  CHECK_THAT(text.message, ContainsSubstring("/Users/me/work/build"));
  CHECK_THAT(text.message, ContainsSubstring("1.2 GB on disk, 5,321 files."));
  CHECK_THAT(text.message, ContainsSubstring("The files are erased now and cannot be restored."));
  CHECK_FALSE(text.message.contains("Trash"));

  const DialogText file =
      dialog_text({.path = "/r/f", .dir = false, .allocated = 4096, .files = 1});
  CHECK_THAT(file.message, ContainsSubstring("4.1 KB on disk."));
  CHECK_THAT(file.message, ContainsSubstring("The files are erased now and cannot be restored."));
  CHECK_FALSE(file.message.contains("Trash"));
  const DialogText one = dialog_text({.path = "/r/d", .dir = true, .allocated = 0, .files = 1});
  CHECK_THAT(one.message, ContainsSubstring("0 bytes on disk, 1 file."));
}

TEST_CASE("a long path in the set dialog is cut in the middle") {
  CHECK(shown_path("/r/abc", 6) == "/r/abc");
  CHECK(shown_path("/r/abcdef", 6) == "/r…def");
  CHECK(shown_path("/r/ééééé", 5) == "/r…éé");
  const std::string deep = "/Users/me/" + std::string(300, 'x') + "/end";
  const DialogText text = dialog_text(SetQuestion{
      .places = 1, .allocated = 1, .files = 1, .largest = {{deep, 1}}, .folders = {{deep, 1}}});
  CHECK(text.message.size() < 500);
  CHECK_THAT(text.message, ContainsSubstring("/Users/me/xx"));
  CHECK_THAT(text.message, ContainsSubstring("xx/end (1 byte"));
}

TEST_CASE("counts have thousands separators") {
  CHECK(grouped(0) == "0");
  CHECK(grouped(999) == "999");
  CHECK(grouped(1000) == "1,000");
  CHECK(grouped(80'371) == "80,371");
  CHECK(grouped(1'234'567) == "1,234,567");
}

TEST_CASE("sizes are in decimal units") {
  CHECK(shown_size(0) == "0 bytes");
  CHECK(shown_size(999) == "999 bytes");
  CHECK(shown_size(1000) == "1.0 KB");
  CHECK(shown_size(999'949) == "999.9 KB");
  CHECK(shown_size(999'950) == "1.0 MB");
  CHECK(shown_size(5'000'000'000'000) == "5.0 TB");
}

TEST_CASE("a name cannot change how the dialog reads") {
  CHECK(shown_path("/r/a\nDelete nothing") == "/r/a?Delete nothing");
  CHECK(shown_path("/r/\t\x7f") == "/r/??");
  CHECK(shown_path("/r/\xe2\x80\xaegpj.exe") == "/r/?gpj.exe");
  CHECK(shown_path("/r/\xe2\x81\xa6x\xe2\x81\xa9") == "/r/?x?");
  CHECK(shown_path("/r/\xe2\x80\x8fy") == "/r/?y");
  CHECK(shown_path("/r/\xff\xfe") == "/r/��");
  CHECK(shown_path("/r/café/日本") == "/r/café/日本");
}

TEST_CASE("invisible characters and slash look-alikes show as '?' in the dialog") {
  for (const std::string_view hidden :
       {"\u200B", "\u200C", "\u200D", "\u2060",     "\uFEFF",     "\u00AD",     "\u115F",
        "\u1160", "\u3164", "\uFFA0", "\U000E0001", "\U000E0041", "\U000E007F", "\u2215",
        "\u2044", "\uFF0F", "\u29F8", "\u061C",     "\u202E",     "\u2069",     "\u2028"}) {
    CAPTURE(hidden);
    CHECK(shown_path(std::string("/r/a") + std::string(hidden) + "b") == "/r/a?b");
  }
  CHECK(shown_path("/Users/me\u2215Documents") == "/Users/me?Documents");
}

}  // namespace
}  // namespace maior::removal

namespace maior::removal {
namespace {

TEST_CASE("the set dialog names the count, the size and the largest items, no excluded items") {
  const DialogText text = dialog_text(SetQuestion{
      .places = 5,
      .allocated = 12'300'000'000,
      .files = 4512,
      .largest = {{"/Users/x/Library/Caches/a", 8'100'000'000},
                  {"/Users/x/dev/build", 3'000'000'000},
                  {"/Users/x/tmp/old", 1'100'000'000}},
      .kept = 1,
  });
  CHECK(text.title == "Delete 5 items forever?");
  CHECK_THAT(text.message, ContainsSubstring("12.3 GB on disk, 4,512 files."));
  CHECK_THAT(text.message, ContainsSubstring("/Users/x/Library/Caches/a (8.1 GB)"));
  CHECK_THAT(text.message, ContainsSubstring("/Users/x/tmp/old (1.1 GB)"));
  CHECK_THAT(text.message, ContainsSubstring("and 2 more"));
  CHECK_FALSE(text.message.contains("kept"));
  CHECK_FALSE(text.message.contains("excluded"));
  CHECK_FALSE(text.message.contains("The page"));
  CHECK_FALSE(text.message.contains("place"));
  CHECK_FALSE(text.title.contains("place"));
  CHECK_THAT(text.message, ContainsSubstring("The files are erased now and cannot be restored."));
  CHECK_FALSE(text.message.contains("Trash"));
}

TEST_CASE("the folder summary leads directly to the final warning") {
  const auto text = dialog_text(SetQuestion{.places = 4,
                                            .allocated = 100,
                                            .files = 7,
                                            .largest = {{"/r/a", 80}},
                                            .folders = {{"/r", 4}}});
  CHECK(text.title == "Delete 4 items forever?");
  CHECK(text.message ==
        "100 bytes on disk, 7 files.\n\n/r/a (80 bytes)\nand 3 more\n\n"
        "In these folders:\n/r — 4 items\n\nThe files are erased now and cannot be restored.");
}

TEST_CASE("a small set dialog has no 'more' and no kept line") {
  const DialogText text = dialog_text(
      SetQuestion{.places = 1, .allocated = 500, .files = 1, .largest = {{"/r/a\n/b", 500}}});
  CHECK(text.title == "Delete 1 item forever?");
  CHECK(text.message ==
        "500 bytes on disk, 1 file.\n\n/r/a?/b (500 bytes)\n\n"
        "The files are erased now and cannot be restored.");
  CHECK_THAT(text.message, ContainsSubstring("1 file."));
  CHECK_FALSE(text.title.contains("place"));
  CHECK_FALSE(text.message.contains("more"));
  CHECK_FALSE(text.message.contains("kept"));
}

TEST_CASE("the set dialog lists the folders of all items, after the largest ones") {
  const DialogText text = dialog_text(SetQuestion{
      .places = 1204,
      .allocated = 30'000'000'000,
      .files = 80'371,
      .largest = {{"/Users/me/Library/Caches/a", 9'000'000'000},
                  {"/Users/me/dev/p1/node_modules", 3'000'000'000},
                  {"/Users/me/dev/p2/node_modules", 2'000'000'000}},
      .folders = {{.path = "~/dev", .places = 1200, .below = true},
                  {.path = "~/Library/Caches", .places = 2},
                  {.path = "/Volumes/X\nY", .places = 1},
                  {.path = "/", .places = 1, .below = true}},
      .kept = 2,
  });
  CHECK(text.title == "Delete 1,204 items forever?");
  CHECK(text.message ==
        "30.0 GB on disk, 80,371 files.\n"
        "\n/Users/me/Library/Caches/a (9.0 GB)"
        "\n/Users/me/dev/p1/node_modules (3.0 GB)"
        "\n/Users/me/dev/p2/node_modules (2.0 GB)"
        "\nand 1,201 more\n"
        "\nIn these folders:"
        "\n~/dev/… — 1,200 items"
        "\n~/Library/Caches — 2 items"
        "\n/Volumes/X?Y — 1 item"
        "\n/… — 1 item\n"
        "\nThe files are erased now and cannot be restored.");
}

TEST_CASE("the dialog of a host names the host right before the path") {
  const Question local{
      .path = "/home/u/cache", .dir = true, .allocated = 4'100'000'000, .files = 80'371};
  CHECK(dialog_text(local).message ==
        "/home/u/cache\n\n4.1 GB on disk, 80,371 files.\n\n"
        "The files are erased now and cannot be restored.");
  Question remote = local;
  remote.host = "build-host";
  const DialogText text = dialog_text(remote);
  CHECK(text.title == "Delete forever?");
  CHECK(text.message ==
        "On build-host:\n/home/u/cache\n\n4.1 GB on disk, 80,371 files.\n\n"
        "The files are erased now and cannot be restored.");
  remote.host = "evil\nhost";
  CHECK(dialog_text(remote).message.starts_with("On evil?host:\n/home/u/cache\n"));
}

TEST_CASE("the set dialog of a host starts with the host line") {
  SetQuestion question{.places = 5,
                       .allocated = 2'000'000,
                       .files = 12,
                       .largest = {{"/home/u/a", 1'000'000}},
                       .folders = {{.path = "~", .places = 5}}};
  const DialogText local = dialog_text(question);
  CHECK_FALSE(local.message.contains("On "));
  question.host = "build-host";
  const DialogText text = dialog_text(question);
  CHECK(text.title == "Delete 5 items forever?");
  CHECK(text.title == local.title);
  CHECK(text.message == "On build-host:\n" + local.message);
}

}  // namespace
}  // namespace maior::removal
