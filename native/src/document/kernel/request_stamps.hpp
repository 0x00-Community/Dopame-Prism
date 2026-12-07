#pragma once

#include "editor/base/json_types.hpp"
#include "editor/document/kernel/persistence.hpp"

namespace editor {
namespace request_stamps {

const char *state_name(StampState s);
Json reserve_json(const KeyStamp &s);
Json stamp_json(const KeyStamp &s);
// Reads a `reserve` or a `stamp` line of the request log.
bool stamp_from_json(const Json &j, KeyStamp &out);

}
}
