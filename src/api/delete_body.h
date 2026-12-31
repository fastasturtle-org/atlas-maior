#pragma once

#include <string>
#include <string_view>

#include "api/backend.h"
#include "api/message.h"
#include "util/json.h"
#include "util/json_value.h"

namespace maior::api {

[[nodiscard]] std::string_view delete_state_name(DeleteState state);
[[nodiscard]] Response delete_off();
[[nodiscard]] Response delete_refused(const DeleteRefusal& refusal);

// GET /api/v1/delete.
[[nodiscard]] std::string progress_body(const DeleteProgress& progress);
// The same public fields are written for HTTP and the local agent. Only the envelope differs.
void write_set_fields(JsonWriter& writer, const Backend& backend, const SetView& view);
[[nodiscard]] std::string set_body(const Backend& backend, const SetView& view);
// Copy just those public fields from the agent reply to the CLI. No session internals.
[[nodiscard]] bool copy_set_fields(JsonWriter& writer, const JsonValue& reply);
// POST /api/v1/set/add and /set/keep.
[[nodiscard]] Response edit_body(const SetEditDone& done);
// POST /api/v1/set/remove.
[[nodiscard]] Response remove_body(const SetRemoveDone& done);
// GET /api/v1/set/delete.
[[nodiscard]] std::string set_progress_body(const SetDeleteProgress& progress);

}  // namespace maior::api
