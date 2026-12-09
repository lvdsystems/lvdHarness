// SPDX-License-Identifier: Apache-2.0
#pragma once
// Relay between an agent and the running application (SPEC AI-06): `lvdharness-cli mcp --connect <address>` passes
// every MCP message from standard input to the application's local socket (a named pipe on Windows, a Unix domain
// socket elsewhere; never TCP) and its replies back to standard output. Qt-free.
//
// Line protocol on the socket: the client first sends the session token, the application answers "ok"; then every
// message line gets exactly one reply line, empty for a notification.

#include <filesystem>
#include <functional>
#include <istream>
#include <optional>
#include <ostream>
#include <string>
#include <string_view>

#include "core/error.h"

namespace lvd::mcp {

// Runs until standard input ends or the application goes away. `address` is the full socket name
// (\\.\pipe\<name> on Windows, a file path elsewhere).
core::Result<void> relayStdio(const std::string& address, const std::string& token, std::istream& in, std::ostream& out);

// AI-12, `--connect auto`: the address and token come from the session file (mcp/agent_session.h), read before a
// message whenever there is no connection, so the agent can start before the application, and the application can
// be closed and opened again. While it cannot be reached, `offline` answers (initialize, tools/list, ping) and a tool
// call gets an error result that says how to let the agent connect. Runs until standard input ends.
using OfflineHandler = std::function<std::optional<std::string>(std::string_view message)>;
void relayAuto(const std::filesystem::path& sessionFile, const OfflineHandler& offline, std::istream& in, std::ostream& out);

}  // namespace lvd::mcp
