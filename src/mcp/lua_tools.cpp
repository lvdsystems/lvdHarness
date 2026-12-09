// SPDX-License-Identifier: Apache-2.0
#include "mcp/lua_tools.h"

#include "mcp/server.h"
#include "script/api_json.h"
#include "script/lua_support.h"

namespace lvd::mcp {

namespace {

const Server& serverOf(lua_State* L) {
    const auto* server = static_cast<const Server*>(script::engineOf(L).config().hostContext);
    if (!server) script::lua::raise(L, "the harness tools need a project: lvdharness-cli script --project <file.lvdhp> <script.lua>");
    return *server;
}

int tool(lua_State* L) {
    const std::string name(script::lua::checkString(L, 1));
    core::Json args = core::Json::object();
    if (!lua_isnoneornil(L, 2)) {
        script::lua::checkTable(L, 2);
        args = script::toJson(L, 2);
        if (args.isArray() && args.items().empty()) args = core::Json::object();  // {} reads as an empty array
        if (!args.isObject()) script::lua::raise(L, "lvd.tool: the arguments must be a table with string keys");
    }
    auto r = serverOf(L).call(name, args);
    if (!r) script::lua::raise(L, name + ": " + r.error().message);
    lua_pushlstring(L, r->text.data(), r->text.size());
    return 1;
}

int tools(lua_State* L) {
    const Server& server = serverOf(L);
    lua_createtable(L, static_cast<int>(server.tools().size()), 0);
    lua_Integer i = 0;
    for (const Tool& t : server.tools()) {
        lua_pushlstring(L, t.name.data(), t.name.size());
        lua_rawseti(L, -2, ++i);
    }
    return 1;
}

constexpr std::string_view kGroup = "Harness tools";

constexpr script::ApiEntry kEntries[] = {
    {kGroup, "lvd.tool", "lvd.tool(name [, args]) -> string",
     "Runs a harness tool, the same the MCP server offers to AI agents, and returns its answer text; an error of the "
     "tool raises a Lua error.",
     "0.2", tool,
     "The tools and their arguments are listed in `docs/api/mcp-tools.md` (`lvdharness-cli mcpdoc`). Available in "
     "`lvdharness-cli script --project <file.lvdhp> <script.lua>`; edits are undo steps saved to the files at once.\n\n"
     "```lua\n"
     "lvd.tool(\"add_wires\", {harness = \"W1\", wires = {{from = \"J1.1\", to = \"J2.1\", gauge_awg = 22}}})\n"
     "print(lvd.tool(\"run_checks\", {harness = \"W1\"}))\n"
     "```"},
    {kGroup, "lvd.tools", "lvd.tools() -> {string}", "The names of the harness tools, in the order of the reference.", "0.2",
     tools},
};

}  // namespace

const script::ApiSet& toolsLuaApi() {
    static const script::ApiSet set{kEntries, {}};
    return set;
}

}  // namespace lvd::mcp
