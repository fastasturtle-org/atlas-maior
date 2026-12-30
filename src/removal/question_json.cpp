#include "removal/question_json.h"

#include <algorithm>
#include <initializer_list>

#include "util/json.h"
#include "util/json_value.h"

namespace maior::removal {
namespace {

bool only_keys(const JsonValue& value, std::initializer_list<std::string_view> keys) {
  const JsonValue::Object* object = value.object();
  if (object == nullptr || object->size() != keys.size()) return false;
  return std::ranges::all_of(
      *object, [&](const JsonMember& member) { return std::ranges::contains(keys, member.key); });
}

bool good_path(const std::string& path) {
  return !path.empty() && path.size() <= kQuestionPathLimit;
}

std::optional<AnyQuestion> parse_item(const JsonValue& value) {
  if (!only_keys(value, {"kind", "path", "dir", "allocated", "files"})) return std::nullopt;
  JsonFields fields(&value);
  Question question{.path = fields.text("path"),
                    .dir = fields.boolean("dir"),
                    .allocated = fields.count("allocated"),
                    .files = fields.count("files")};
  if (!fields.ok() || !good_path(question.path)) return std::nullopt;
  return question;
}

std::optional<SetPlace> parse_place(const JsonValue& value) {
  if (!only_keys(value, {"path", "allocated"})) return std::nullopt;
  JsonFields fields(&value);
  SetPlace place{.path = fields.text("path"), .allocated = fields.count("allocated")};
  if (!fields.ok() || !good_path(place.path)) return std::nullopt;
  return place;
}

std::optional<SetFolder> parse_folder(const JsonValue& value, std::uint64_t places) {
  if (!only_keys(value, {"path", "places", "below"})) return std::nullopt;
  JsonFields fields(&value);
  SetFolder folder{.path = fields.text("path"),
                   .places = fields.count("places"),
                   .below = fields.boolean("below")};
  if (!fields.ok() || !good_path(folder.path)) return std::nullopt;
  if (folder.places == 0 || folder.places > places) return std::nullopt;
  return folder;
}

std::optional<AnyQuestion> parse_set(const JsonValue& value) {
  if (!only_keys(value, {"kind", "places", "allocated", "files", "largest", "folders", "kept"})) {
    return std::nullopt;
  }
  JsonFields fields(&value);
  SetQuestion question{.places = fields.count("places"),
                       .allocated = fields.count("allocated"),
                       .files = fields.count("files"),
                       .kept = fields.count("kept")};
  const JsonValue* largest_value = fields.get("largest");
  const JsonValue* folders_value = fields.get("folders");
  if (!fields.ok()) return std::nullopt;
  const JsonValue::Array* largest = largest_value->array();
  const JsonValue::Array* folders = folders_value->array();
  if (largest == nullptr || folders == nullptr) return std::nullopt;
  if (question.places == 0) return std::nullopt;
  if (largest->size() > kSetDialogPaths || largest->size() > question.places) return std::nullopt;
  if (folders->size() > kSetDialogFolders) return std::nullopt;
  for (const JsonValue& item : *largest) {
    auto place = parse_place(item);
    if (!place) return std::nullopt;
    question.largest.push_back(std::move(*place));
  }
  for (const JsonValue& item : *folders) {
    auto folder = parse_folder(item, question.places);
    if (!folder) return std::nullopt;
    question.folders.push_back(std::move(*folder));
  }
  return question;
}

}  // namespace

std::string question_json(const Question& question) {
  JsonWriter json(JsonWriter::Style::compact);
  json.begin_object();
  json.key("kind");
  json.string("item");
  json.key("path");
  json.string(question.path);
  json.key("dir");
  json.boolean(question.dir);
  json.key("allocated");
  json.integer(question.allocated);
  json.key("files");
  json.integer(question.files);
  json.end_object();
  return json.text();
}

std::string question_json(const SetQuestion& question) {
  JsonWriter json(JsonWriter::Style::compact);
  json.begin_object();
  json.key("kind");
  json.string("set");
  json.key("places");
  json.integer(question.places);
  json.key("allocated");
  json.integer(question.allocated);
  json.key("files");
  json.integer(question.files);
  json.key("largest");
  json.begin_array();
  for (const SetPlace& place : question.largest) {
    json.begin_object();
    json.key("path");
    json.string(place.path);
    json.key("allocated");
    json.integer(place.allocated);
    json.end_object();
  }
  json.end_array();
  json.key("folders");
  json.begin_array();
  for (const SetFolder& folder : question.folders) {
    json.begin_object();
    json.key("path");
    json.string(folder.path);
    json.key("places");
    json.integer(folder.places);
    json.key("below");
    json.boolean(folder.below);
    json.end_object();
  }
  json.end_array();
  json.key("kept");
  json.integer(question.kept);
  json.end_object();
  return json.text();
}

std::optional<AnyQuestion> parse_question(std::string_view json) {
  const auto value = parse_json(json);
  if (!value) return std::nullopt;
  const JsonValue* kind = value->find("kind");
  const std::string* name = kind != nullptr ? kind->string() : nullptr;
  if (name == nullptr) return std::nullopt;
  if (*name == "item") return parse_item(*value);
  if (*name == "set") return parse_set(*value);
  return std::nullopt;
}

}  // namespace maior::removal
