// SPDX-License-Identifier: Apache-2.0
#pragma once
// SCR-02, AI-08: the MCP tools in Lua. lvd.tool(name, args) runs a tool of the same registry the MCP server and
// docs/api/mcp-tools.md use, so a script can do whatever an agent can. The engine's EngineConfig::hostContext
// must point at the mcp::Server (lvdharness-cli script --project); without it the functions raise an error.

#include "script/api.h"

namespace lvd::mcp {

const script::ApiSet& toolsLuaApi();

}  // namespace lvd::mcp
