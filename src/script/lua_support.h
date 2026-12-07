// SPDX-License-Identifier: Apache-2.0
#pragma once
// Small helpers for API handlers: argument checks, table construction, errors. See script/api.h for the error
// model.

#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>

#include "script/api.h"

namespace lvd::script::lua {

// Raises a Lua error with the position of the calling Lua code. Never returns.
[[noreturn]] inline void raise(lua_State* L, std::string_view message) {
    luaL_where(L, 1);
    lua_pushlstring(L, message.data(), message.size());
    lua_concat(L, 2);
    lua_error(L);
    std::abort();  // unreachable: lua_error does not return
}

inline std::string_view checkString(lua_State* L, int i) {
    std::size_t n = 0;
    const char* s = luaL_checklstring(L, i, &n);
    return {s, n};
}
inline std::optional<std::string_view> optString(lua_State* L, int i) {
    if (lua_isnoneornil(L, i)) return std::nullopt;
    return checkString(L, i);
}
inline double checkNumber(lua_State* L, int i) {
    return luaL_checknumber(L, i);
}
inline lua_Integer checkInteger(lua_State* L, int i) {
    return luaL_checkinteger(L, i);
}
inline bool checkBool(lua_State* L, int i) {
    luaL_checktype(L, i, LUA_TBOOLEAN);
    return lua_toboolean(L, i) != 0;
}
inline void checkTable(lua_State* L, int i) {
    luaL_checktype(L, i, LUA_TTABLE);
}

// ---- table fields (reading); the table is at stack index `t`
// ------------------------------------------------------

inline bool hasField(lua_State* L, int t, const char* key) {
    lua_getfield(L, t, key);
    const bool has = !lua_isnil(L, -1);
    lua_pop(L, 1);
    return has;
}
inline std::optional<double> fieldNumber(lua_State* L, int t, const char* key) {
    lua_getfield(L, t, key);
    std::optional<double> out;
    if (lua_type(L, -1) == LUA_TNUMBER)
        out = lua_tonumber(L, -1);
    else if (!lua_isnil(L, -1)) {
        const char* tn = luaL_typename(L, -1);
        lua_pop(L, 1);
        raise(L, std::string("field '") + key + "' must be a number, got " + tn);
    }
    lua_pop(L, 1);
    return out;
}
inline std::optional<std::string> fieldString(lua_State* L, int t, const char* key) {
    lua_getfield(L, t, key);
    std::optional<std::string> out;
    if (lua_type(L, -1) == LUA_TSTRING)
        out = std::string(lua_tostring(L, -1));
    else if (!lua_isnil(L, -1)) {
        const char* tn = luaL_typename(L, -1);
        lua_pop(L, 1);
        raise(L, std::string("field '") + key + "' must be a string, got " + tn);
    }
    lua_pop(L, 1);
    return out;
}
inline std::optional<bool> fieldBool(lua_State* L, int t, const char* key) {
    lua_getfield(L, t, key);
    std::optional<bool> out;
    if (lua_type(L, -1) == LUA_TBOOLEAN)
        out = lua_toboolean(L, -1) != 0;
    else if (!lua_isnil(L, -1)) {
        const char* tn = luaL_typename(L, -1);
        lua_pop(L, 1);
        raise(L, std::string("field '") + key + "' must be a boolean, got " + tn);
    }
    lua_pop(L, 1);
    return out;
}

// ---- table construction (the table being built is on top of the stack)
// --------------------------------------------

inline void setNumber(lua_State* L, const char* key, double v) {
    lua_pushnumber(L, v);
    lua_setfield(L, -2, key);
}
inline void setInteger(lua_State* L, const char* key, long long v) {
    lua_pushinteger(L, static_cast<lua_Integer>(v));
    lua_setfield(L, -2, key);
}
inline void setBool(lua_State* L, const char* key, bool v) {
    lua_pushboolean(L, v ? 1 : 0);
    lua_setfield(L, -2, key);
}
inline void setString(lua_State* L, const char* key, std::string_view v) {
    lua_pushlstring(L, v.data(), v.size());
    lua_setfield(L, -2, key);
}

// {x = , y = , z = }
inline void pushVec3(lua_State* L, double x, double y, double z) {
    lua_createtable(L, 0, 3);
    setNumber(L, "x", x);
    setNumber(L, "y", y);
    setNumber(L, "z", z);
}
// Accepts {x=,y=,z=} or {x, y, z}; raises a Lua error naming `what` otherwise.
inline bool readVec3(lua_State* L, int idx, double& x, double& y, double& z) {
    if (lua_type(L, idx) != LUA_TTABLE) return false;
    idx = lua_absindex(L, idx);
    auto get = [&](const char* name, int pos, double& out) {
        lua_getfield(L, idx, name);
        if (lua_isnil(L, -1)) {
            lua_pop(L, 1);
            lua_geti(L, idx, pos);
        }
        const bool ok = lua_type(L, -1) == LUA_TNUMBER;
        if (ok) out = lua_tonumber(L, -1);
        lua_pop(L, 1);
        return ok;
    };
    return get("x", 1, x) && get("y", 2, y) && get("z", 3, z);
}
inline void checkVec3(lua_State* L, int idx, const char* what, double& x, double& y, double& z) {
    if (!readVec3(L, idx, x, y, z)) raise(L, std::string(what) + " must be a point {x=, y=, z=} of numbers");
}

}  // namespace lvd::script::lua
