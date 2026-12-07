// SPDX-License-Identifier: Apache-2.0
// Core Lua API: application information, logging and point helpers. Installed in every engine.
#include <algorithm>
#include <cmath>
#include <numbers>

#include <lualib.h>

#include "infra/log.h"
#include "script/api.h"
#include "script/lua_support.h"

namespace lvd::script {

namespace {

constexpr std::string_view kGroupApp = "Application";
constexpr std::string_view kGroupGeom = "Geometry helpers";

int apiVersion(lua_State* L) {
    lua_pushlstring(L, kApiVersion.data(), kApiVersion.size());
    return 1;
}

int appVersion(lua_State* L) {
    const std::string& v = engineOf(L).config().appVersion;
    lua_pushlstring(L, v.data(), v.size());
    return 1;
}

int luaVersion(lua_State* L) {
    lua_pushstring(L, LUA_RELEASE);
    return 1;
}

int logMessage(lua_State* L) {
    const std::string_view level = lua::checkString(L, 1);
    std::string_view text = lua::checkString(L, 2);
    constexpr std::size_t kMax = 4000;
    if (text.size() > kMax) text = text.substr(0, kMax);
    if (!engineOf(L).consumeLogBudget()) return 0;
    if (level == "debug")
        LVD_LOG_DEBUG("script", "{}", text);
    else if (level == "info")
        LVD_LOG_INFO("script", "{}", text);
    else if (level == "warn")
        LVD_LOG_WARN("script", "{}", text);
    else if (level == "error")
        LVD_LOG_ERROR("script", "{}", text);
    else
        lua::raise(L, "log level must be \"debug\", \"info\", \"warn\" or \"error\"");
    return 0;
}

struct P3 {
    double x = 0, y = 0, z = 0;
};

P3 readPoint(lua_State* L, int i, const char* what) {
    P3 p;
    lua::checkVec3(L, i, what, p.x, p.y, p.z);
    return p;
}

int distance(lua_State* L) {
    const P3 a = readPoint(L, 1, "argument #1"), b = readPoint(L, 2, "argument #2");
    lua_pushnumber(
        L, std::sqrt((b.x - a.x) * (b.x - a.x) + (b.y - a.y) * (b.y - a.y) + (b.z - a.z) * (b.z - a.z)));
    return 1;
}

int angle(lua_State* L) {
    const P3 a = readPoint(L, 1, "argument #1"), v = readPoint(L, 2, "argument #2"),
             c = readPoint(L, 3, "argument #3");
    const double ux = a.x - v.x, uy = a.y - v.y, uz = a.z - v.z;
    const double wx = c.x - v.x, wy = c.y - v.y, wz = c.z - v.z;
    const double lu = std::sqrt(ux * ux + uy * uy + uz * uz), lw = std::sqrt(wx * wx + wy * wy + wz * wz);
    double result = 0;
    if (lu > 0 && lw > 0) {
        const double cs = std::clamp((ux * wx + uy * wy + uz * wz) / (lu * lw), -1.0, 1.0);
        result = std::acos(cs);
    }
    lua_pushnumber(L, result);
    return 1;
}

constexpr ApiEntry kEntries[] = {
    {kGroupApp, "lvd.version", "lvd.version() -> string",
     "Version of the lvdHarness application that runs the script.", "0.1", appVersion},
    {kGroupApp, "lvd.api_version", "lvd.api_version() -> string",
     "Version of this Lua API (major.minor). Minor versions only add functions; a major version may remove "
     "or change them.",
     "0.1",apiVersion},
    {kGroupApp, "lvd.lua_version", "lvd.lua_version() -> string",
     "Version of the embedded Lua interpreter, e.g. `Lua 5.4.8`.", "0.1",luaVersion},
    {kGroupApp, "lvd.log", "lvd.log(level, message)",
     "Writes `message` to the application log in the category `script`. `level` is `\"debug\"`, `\"info\"`, "
     "`\"warn\"` or `\"error\"`.",
     "0.1",logMessage, "Messages are cut at 4000 bytes. Do not log secrets."},
    {kGroupGeom, "lvd.distance", "lvd.distance(a, b) -> number",
     "Euclidean distance in mm between two points `{x=, y=, z=}`.", "0.1",distance},
    {kGroupGeom, "lvd.angle", "lvd.angle(a, vertex, c) -> number",
     "Angle in radians (0 to pi) at `vertex` between the rays to `a` and `c`; 0 when an arm has zero length.",
     "0.1",angle},
};

}  // namespace

const ApiSet& coreApi() {
    static const ApiSet set{kEntries, {}};
    return set;
}

}  // namespace lvd::script
