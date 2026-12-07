// SPDX-License-Identifier: Apache-2.0
#include "script/api_json.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "script/lua_support.h"

namespace lvd::script {

namespace {

constexpr int kMaxDepth = 32;
constexpr std::size_t kMaxElements = 1'000'000;

struct Conv {
    lua_State* L;
    std::size_t elements = 0;

    [[noreturn]] void bad(const std::string& path, const std::string& msg) {
        lua::raise(L, "cannot convert to JSON at " + (path.empty() ? std::string("value") : path) + ": " + msg);
    }

    core::Json value(int idx, int depth, const std::string& path) {
        if (++elements > kMaxElements) bad(path, "too many elements");
        switch (lua_type(L, idx)) {
            case LUA_TNIL: return {};
            case LUA_TBOOLEAN: return core::Json(lua_toboolean(L, idx) != 0);
            case LUA_TNUMBER: {
                const double d = lua_tonumber(L, idx);
                if (!std::isfinite(d)) bad(path, "number is not finite");
                return core::Json(d);
            }
            case LUA_TSTRING: {
                std::size_t n = 0;
                const char* s = lua_tolstring(L, idx, &n);
                return core::Json(std::string(s, n));
            }
            case LUA_TTABLE: return table(idx, depth, path);
            default: bad(path, std::string("unsupported type ") + luaL_typename(L, idx));
        }
    }

    core::Json table(int idx, int depth, const std::string& path) {
        if (depth >= kMaxDepth) bad(path, "nesting too deep (or a cycle)");
        idx = lua_absindex(L, idx);
        luaL_checkstack(L, 6, "JSON conversion");
        // Classify keys.
        std::size_t count = 0;
        lua_Integer maxInt = 0;
        bool allInt = true, allString = true;
        std::vector<std::string> keys;
        lua_pushnil(L);
        while (lua_next(L, idx) != 0) {
            ++count;
            if (lua_type(L, -2) == LUA_TNUMBER && lua_isinteger(L, -2) && lua_tointeger(L, -2) >= 1) {
                maxInt = std::max(maxInt, lua_tointeger(L, -2));
                allString = false;
            } else if (lua_type(L, -2) == LUA_TSTRING) {
                allInt = false;
                keys.emplace_back(lua_tostring(L, -2));
            } else {
                lua_pop(L, 2);
                bad(path, "table keys must be strings or the integers 1..n");
            }
            lua_pop(L, 1);
            if (count > kMaxElements) {
                lua_pop(L, 1);
                bad(path, "too many elements");
            }
        }
        if (count == 0) return core::Json::array();
        if (allInt) {
            if (static_cast<std::size_t>(maxInt) != count) bad(path, "array has holes");
            core::Json a = core::Json::array();
            for (lua_Integer i = 1; i <= maxInt; ++i) {
                lua_rawgeti(L, idx, i);
                a.push(value(-1, depth + 1, path + "[" + std::to_string(i) + "]"));
                lua_pop(L, 1);
            }
            return a;
        }
        if (!allString) bad(path, "table mixes array items and named fields");
        std::sort(keys.begin(), keys.end());
        core::Json o = core::Json::object();
        for (const std::string& k : keys) {
            lua_getfield(L, idx, k.c_str());
            o.set(k, value(-1, depth + 1, path.empty() ? k : path + "." + k));
            lua_pop(L, 1);
        }
        return o;
    }
};

void push(lua_State* L, const core::Json& v, int depth) {
    luaL_checkstack(L, 4, "JSON conversion");
    if (depth > 64) lua::raise(L, "JSON nesting too deep");
    switch (v.type()) {
        case core::Json::Type::Null: lua_pushnil(L); break;
        case core::Json::Type::Bool: lua_pushboolean(L, v.boolean() ? 1 : 0); break;
        case core::Json::Type::Number: {
            const double d = v.num();
            const double r = std::floor(d);
            if (r == d && std::fabs(d) < 9.0e15)
                lua_pushinteger(L, static_cast<lua_Integer>(d));  // integral values stay integers in Lua
            else
                lua_pushnumber(L, d);
            break;
        }
        case core::Json::Type::String: lua_pushlstring(L, v.str().data(), v.str().size()); break;
        case core::Json::Type::Array: {
            const auto& items = v.items();
            lua_createtable(L, static_cast<int>(std::min<std::size_t>(items.size(), 1 << 20)), 0);
            lua_Integer i = 0;
            for (const core::Json& e : items) {
                push(L, e, depth + 1);
                lua_rawseti(L, -2, ++i);
            }
            break;
        }
        case core::Json::Type::Object: {
            lua_createtable(L, 0, static_cast<int>(std::min<std::size_t>(v.members().size(), 1 << 20)));
            for (const auto& [k, e] : v.members()) {
                push(L, e, depth + 1);
                lua_setfield(L, -2, k.c_str());
            }
            break;
        }
    }
}

int jsonEncode(lua_State* L) {
    luaL_checkany(L, 1);
    const bool pretty = lua_toboolean(L, 2) != 0;
    const core::Json j = toJson(L, 1);
    const std::string s = pretty ? j.dumpPretty() : j.dump();
    lua_pushlstring(L, s.data(), s.size());
    return 1;
}

int jsonDecode(lua_State* L) {
    const std::string_view text = lua::checkString(L, 1);
    core::Json::Limits lim;
    lim.maxBytes = std::size_t{16} << 20;
    lim.maxDepth = 32;
    auto j = core::Json::parse(text, lim);
    if (!j) lua::raise(L, j.error().message);
    pushJson(L, *j);
    return 1;
}

constexpr std::string_view kGroup = "JSON";

constexpr ApiEntry kEntries[] = {
    {kGroup, "lvd.json_encode", "lvd.json_encode(value [, pretty]) -> string",
     "Encodes a Lua value as JSON text. Tables with keys 1..n become arrays (an empty table is `[]`), tables "
     "with string keys become objects with sorted keys.",
     "0.1", jsonEncode,
     "`pretty = true` writes the multi-line format of lvdHarness files. Functions, userdata, NaN, mixed "
     "tables and cycles raise an error."},
    {kGroup, "lvd.json_decode", "lvd.json_decode(text) -> value",
     "Parses JSON text into Lua values (`null` becomes `nil`; integral numbers become integers).", "0.1",
     jsonDecode, "Input is limited to 16 MiB and 32 levels of nesting."},
};

}  // namespace

core::Json toJson(lua_State* L, int idx) {
    Conv c{L};
    return c.value(idx, 0, {});
}

void pushJson(lua_State* L, const core::Json& value) {
    push(L, value, 0);
}

const ApiSet& jsonApi() {
    static const ApiSet set{kEntries, {}};
    return set;
}

}  // namespace lvd::script
