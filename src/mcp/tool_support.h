// SPDX-License-Identifier: Apache-2.0
#pragma once
// Helpers shared by the MCP tool sets (harness_tools.cpp, design_tools.cpp). Internal to lvd_mcp.

#include <functional>
#include <optional>
#include <string>
#include <string_view>

#include "core/document.h"
#include "core/error.h"
#include "core/harness.h"
#include "core/json.h"
#include "lib/library.h"
#include "mcp/harness_tools.h"

namespace lvd::mcp::detail {

core::Error err(std::string message);
std::string lower(std::string s);
std::string gaugeText(double awg);

// The name a user reads for the object `id` (connector, splice, terminal, component, cable, wire, segment, node), or
// the id.
std::string objectName(const core::Harness& h, const core::Id& id);
// A connector, splice, terminal, component, cable or wire by name (or id).
std::optional<core::Id> findObject(const core::Harness& h, std::string_view text);
const core::Wire* findWire(const core::Harness& h, std::string_view text);
const core::Connector* findConnector(const core::Harness& h, std::string_view text);

// Runs `fn` as one undo step (AI-04); when it fails, what it did is taken back. Then the workspace saves and the
// checks are counted for the answer.
core::Result<std::string> step(Workspace& ws, core::HarnessDocument& doc, const std::string& text,
                               const std::function<core::Result<std::string>()>& fn);
// The harness named by the argument "harness".
core::Result<core::HarnessDocument*> docOf(Workspace& ws, const core::Json& args);
core::Json harnessArg();
// Resolves a part number to a library part of kind `kind`.
core::Result<lib::Part> partOfKind(const lib::Library& library, const std::string& pn, lib::PartKind kind);

}  // namespace lvd::mcp::detail
