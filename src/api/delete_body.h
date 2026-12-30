#pragma once

#include <string>
#include <string_view>

#include "api/backend.h"
#include "api/message.h"
#include "util/json.h"

namespace maior::api {

[[nodiscard]] std::string_view delete_state_name(DeleteState state);
[[nodiscard]] Response delete_off();
[[nodiscard]] Response delete_refused(const DeleteRefusal& refusal);

// GET /api/v1/delete.
[[nodiscard]] std::string progress_body(const DeleteProgress& progress);
// GET /api/v1/set. With an index of the tree of the view, each member gets its own rule.
void write_set_fields(JsonWriter& writer, const SetView& view, const rules::Index* index = nullptr);
[[nodiscard]] std::string set_body(const SetView& view, const rules::Index* index = nullptr);
// POST /api/v1/set/add and /set/keep.
[[nodiscard]] Response edit_body(const SetEditDone& done);
// POST /api/v1/set/remove.
[[nodiscard]] Response remove_body(const SetRemoveDone& done);
// GET /api/v1/set/delete.
[[nodiscard]] std::string set_progress_body(const SetDeleteProgress& progress);

}  // namespace maior::api
