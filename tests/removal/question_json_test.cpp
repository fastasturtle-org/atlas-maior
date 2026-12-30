#include "removal/question_json.h"

#include <catch2/catch_test_macros.hpp>
#include <string>

namespace maior::removal {
namespace {

TEST_CASE("the question of an item goes out as JSON without the host and comes back") {
  const Question question{
      .host = "not sent", .path = "/home/u/a \"b\"\n", .dir = true, .allocated = 9, .files = 3};
  const std::string json = question_json(question);
  // Outside the macro: MSVC reads a raw string with \" in a macro argument as a plain one.
  const std::string expected =
      R"({"kind":"item","path":"/home/u/a \"b\"\n","dir":true,"allocated":9,"files":3})";
  CHECK(json == expected);
  const auto back = parse_question(json);
  REQUIRE(back);
  const Question& item = std::get<Question>(*back);
  CHECK(item.host.empty());
  CHECK(item.path == question.path);
  CHECK(item.dir);
  CHECK(item.allocated == 9);
  CHECK(item.files == 3);
}

TEST_CASE("the question of a set goes out as JSON and comes back") {
  const SetQuestion question{
      .places = 5,
      .allocated = 1'000,
      .files = 40,
      .largest = {{"/r/a", 600}, {"/r/b", 300}},
      .folders = {{.path = "~/dev", .places = 4, .below = true}, {.path = "/r", .places = 1}},
      .kept = 2};
  const std::string json = question_json(question);
  CHECK(json == R"({"kind":"set","places":5,"allocated":1000,"files":40,"largest":[{"path":"/r/a",)"
                R"("allocated":600},{"path":"/r/b","allocated":300}],"folders":[{"path":"~/dev",)"
                R"("places":4,"below":true},{"path":"/r","places":1,"below":false}],"kept":2})");
  const auto back = parse_question(json);
  REQUIRE(back);
  const SetQuestion& set = std::get<SetQuestion>(*back);
  CHECK(set.places == 5);
  CHECK(set.allocated == 1'000);
  CHECK(set.files == 40);
  REQUIRE(set.largest.size() == 2);
  CHECK(set.largest[1].path == "/r/b");
  CHECK(set.largest[1].allocated == 300);
  REQUIRE(set.folders.size() == 2);
  CHECK(set.folders[0].path == "~/dev");
  CHECK(set.folders[0].below);
  CHECK(set.kept == 2);
}

TEST_CASE("a question with an unknown, missing or bad field is refused") {
  const std::string item = R"("path":"/a","dir":false,"allocated":1,"files":1)";
  CHECK(parse_question("{\"kind\":\"item\"," + item + "}"));
  for (const std::string bad : {
           R"({"kind":"item","path":7,"dir":false,"allocated":1,"files":1})",
           R"({"kind":"item","path":"","dir":false,"allocated":1,"files":1})",
           R"({"kind":"item","path":"/a","dir":false,"allocated":1})",
           R"({"kind":"item","path":"/a","dir":false,"allocated":1,"files":1,"title":"x"})",
           R"({"kind":"item","path":"/a","dir":false,"allocated":-1,"files":1})",
           R"({"kind":"item","path":"/a","dir":false,"allocated":1.5,"files":1})",
           R"({"kind":"item","path":"/a","dir":"no","allocated":1,"files":1})",
           R"({"kind":"other","path":"/a","dir":false,"allocated":1,"files":1})",
           R"({"path":"/a","dir":false,"allocated":1,"files":1})",
           R"(["kind","item"])",
           R"({"kind":"item","path":"/a","dir":false,"allocated":1,"files":1} x)",
           "not json",
       }) {
    INFO(bad);
    CHECK_FALSE(parse_question(bad));
  }
  CHECK_FALSE(parse_question("{\"kind\":\"item\",\"path\":\"/" +
                             std::string(kQuestionPathLimit, 'x') +
                             "\",\"dir\":false,\"allocated\":1,\"files\":1}"));
}

TEST_CASE("a set question with counts out of range or too many paths is refused") {
  const auto set = [](std::string places, std::string largest, std::string folders) {
    return parse_question(R"({"kind":"set","places":)" + places +
                          R"(,"allocated":1,"files":1,"largest":[)" + largest + R"(],"folders":[)" +
                          folders + R"(],"kept":0})");
  };
  const std::string place = R"({"path":"/a","allocated":1})";
  const std::string folder = R"({"path":"/","places":1,"below":false})";
  CHECK(set("3", place + "," + place + "," + place, folder));
  CHECK_FALSE(set("0", "", ""));
  CHECK_FALSE(set("4", place + "," + place + "," + place + "," + place, folder));
  CHECK_FALSE(set("1", place + "," + place, folder));
  CHECK_FALSE(set("1", place, R"({"path":"/","places":2,"below":false})"));
  CHECK_FALSE(set("1", place, R"({"path":"/","places":0,"below":false})"));
  CHECK_FALSE(parse_question(R"({"kind":"set","places":1,"allocated":1,"files":1,)"
                             R"("largest":[],"folders":[],"kept":0,"label":"custom"})"));
  CHECK_FALSE(parse_question(R"({"kind":"set","places":1,"allocated":1,"files":1,)"
                             R"("largest":[],"folders":[]})"));
  std::string folders = folder;
  for (std::size_t i = 1; i < kSetDialogFolders; ++i) folders += "," + folder;
  CHECK(set("1", place, folders));
  CHECK_FALSE(set("1", place, folders + "," + folder));
  CHECK_FALSE(set("1", R"({"path":"/a","allocated":1,"x":1})", folder));
  CHECK_FALSE(set("1", R"({"path":"/a"})", folder));
}

}  // namespace
}  // namespace maior::removal
