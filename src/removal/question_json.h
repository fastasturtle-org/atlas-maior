#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

#include "removal/confirmation.h"

namespace maior::removal {

// The fields of a question as one line of JSON, for the confirmation channel of a host. The host
// field is not sent: the side that shows the dialog puts in the name that its human gave.
[[nodiscard]] std::string question_json(const Question& question);
[[nodiscard]] std::string question_json(const SetQuestion& question);

// A path of a question longer than this is refused; a real path is far shorter.
inline constexpr std::size_t kQuestionPathLimit = 16 * 1024;

using AnyQuestion = std::variant<Question, SetQuestion>;

// The question of a JSON text from a host: only the known fields, each of its type, counts in
// range, at most kSetDialogPaths largest places and kSetDialogFolders folders. Anything else
// gives nullopt. The host field stays empty.
[[nodiscard]] std::optional<AnyQuestion> parse_question(std::string_view json);

}  // namespace maior::removal
