// SPDX-License-Identifier: Apache-2.0
#pragma once
// AI-12: how an agent started outside lvdHarness (Claude Code in a terminal or an editor) finds the running
// application. When the user allows it, the application writes the address of its local socket and a token valid for
// the session into a file only the user can read; `lvdharness-cli mcp --connect auto` reads it, and reads it again
// whenever the connection is missing, so the agent may start before or after the application. Qt-free.

#include <cstdint>
#include <filesystem>
#include <string>

#include "core/error.h"

namespace lvd::mcp {

struct AgentSession {
    std::string address;  // local socket (\.\pipe\<name> on Windows, a Unix socket path elsewhere)
    std::string token;    // session token, sent first on the socket
    std::int64_t pid = 0;  // process of the application (information only)
};

// The per-user session file: $LVDHARNESS_AGENT_SESSION if set (tests), else %LOCALAPPDATA%\lvdHarness\agent-session.json
// on Windows, $XDG_RUNTIME_DIR/lvdharness/agent-session.json or ~/.cache/lvdharness/agent-session.json elsewhere.
std::filesystem::path agentSessionFile();

// Writes the file; on Unix the folder is made 0700 and the file 0600.
core::Result<void> writeAgentSession(const std::filesystem::path& file, const AgentSession& session);
// Reads and checks it field by field (IO-07).
core::Result<AgentSession> readAgentSession(const std::filesystem::path& file);
// Removes the file when it still holds `token` (another instance may have written its own since).
void removeAgentSession(const std::filesystem::path& file, const std::string& token);

// The tool of the application that tells the agent what the user has selected.
inline constexpr const char* kSelectionToolDescription = "The objects the user has selected in lvdHarness, and the current harness.";

// Why a tool cannot run while the application is not reachable.
std::string agentSessionMissingMessage();

}  // namespace lvd::mcp
