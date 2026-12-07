// SPDX-License-Identifier: Apache-2.0
#pragma once
// Conversion between Lua values and core::Json, and the Lua functions lvd.json_encode / lvd.json_decode.
//
// Lua -> JSON: nil -> null, booleans, finite numbers, strings; a table whose keys are exactly 1..n is an
// array (an empty table is an empty array); a table with string keys only is an object, written with its
// keys sorted so that output is deterministic. Anything else (functions, userdata, mixed or non-integer
// keys, NaN, nesting deeper than 32) raises a Lua error naming the offending path.

#include "core/json.h"
#include "script/api.h"

namespace lvd::script {

// Converts the value at `idx`; raises a Lua error on unsupported values. For use inside API handlers.
core::Json toJson(lua_State* L, int idx);

// Pushes `value` as a Lua value (null -> nil).
void pushJson(lua_State* L, const core::Json& value);

// lvd.json_encode, lvd.json_decode.
const ApiSet& jsonApi();

}  // namespace lvd::script
