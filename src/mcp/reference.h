// SPDX-License-Identifier: Apache-2.0
#pragma once
// AI-08: the reference of the MCP tools, generated from the same registry the server uses, so the documentation
// (docs/api/mcp-tools.md, checked by ctest) cannot drift from what an agent is offered.

#include <memory>
#include <string>

#include "mcp/server.h"

namespace lvd::mcp {

// Markdown reference of the tools registered in `server`, in registration order.
std::string toolReference(const Server& server);

// The reference of every tool the command line and the application offer (harness, design and drawing tools).
std::string fullToolReference();

// A server with the same tools (and get_selection of the application) and no documents: `mcp --connect auto`
// answers initialize and tools/list with it while the application cannot be reached (AI-12).
std::shared_ptr<Server> offlineServer();

}  // namespace lvd::mcp
