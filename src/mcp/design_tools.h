// SPDX-License-Identifier: Apache-2.0
#pragma once
// The design tools of the MCP server beyond the netlist (SPEC AI-08, CHK-15): harness creation and properties,
// project units and unit pins, topology (nodes, segments, wire paths), coverings, ties, labels, waivers, project part
// records, check explanations, checkpoints and revision compare. Registered by addHarnessTools.

#include "mcp/harness_tools.h"
#include "mcp/server.h"

namespace lvd::mcp {

void addDesignTools(Server& server, Workspace& workspace);

}  // namespace lvd::mcp
