// SPDX-License-Identifier: Apache-2.0
#pragma once
// Relay between an agent and the running application (SPEC AI-06): `lvdharness-cli mcp --connect <address>` passes
// every MCP message from standard input to the application's local socket (a named pipe on Windows, a Unix domain
// socket elsewhere; never TCP) and its replies back to standard output. Qt-free.
//
// Line protocol on the socket: the client first sends the session token, the application answers "ok"; then every
// message line gets exactly one reply line, empty for a notification.

#include <istream>
#include <ostream>
#include <string>

#include "core/error.h"

namespace lvd::mcp {

// Runs until standard input ends or the application goes away. `address` is the full socket name
// (\\.\pipe\<name> on Windows, a file path elsewhere).
core::Result<void> relayStdio(const std::string& address, const std::string& token, std::istream& in, std::ostream& out);

}  // namespace lvd::mcp
