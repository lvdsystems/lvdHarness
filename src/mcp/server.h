// SPDX-License-Identifier: Apache-2.0
#pragma once
// Model Context Protocol server core (SPEC AI-02): JSON-RPC 2.0 messages in, replies out, independent of the
// transport (standard input and output for lvdharness-cli mcp, a local pipe for the application). Qt-free.
//
// Supported: initialize, ping, tools/list, tools/call and the notifications (ignored). Every message is hostile
// input (AI-05): a malformed one gets a JSON-RPC error, never an exception or a crash.

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "core/error.h"
#include "core/json.h"

namespace lvd::mcp {

// The newest protocol revision implemented; older revisions a client asks for are answered in their own terms.
inline constexpr std::string_view kProtocolVersion = "2025-06-18";

// An image in a tool result (AI-07): raw bytes, sent base64-encoded.
struct ToolImage {
    std::string mimeType = "image/png";
    std::string bytes;
};

// A tool result with images after the text.
struct ToolReply {
    std::string text;
    std::vector<ToolImage> images;
};

struct Tool {
    std::string name;         // snake_case, e.g. "add_wires"
    std::string description;  // English, for the model
    core::Json inputSchema = core::Json::object();  // JSON Schema of the arguments object
    bool readOnly = false;
    // Runs the tool. The text is the answer for the model; an error becomes a tool result with isError set.
    std::function<core::Result<std::string>(const core::Json& arguments)> run;
    // Instead of `run`, for a tool that also returns images.
    std::function<core::Result<ToolReply>(const core::Json& arguments)> runReply;
};

// RFC 4648 base64 with padding.
std::string base64(std::string_view bytes);

class Server {
public:
    Server(std::string name, std::string version, std::string instructions = {});

    void addTool(Tool tool);
    const std::vector<Tool>& tools() const { return m_tools; }
    // Runs a tool directly (the Lua binding lvd.tool, SCR-02/AI-08): the reply, or the tool's error.
    core::Result<ToolReply> call(std::string_view name, const core::Json& arguments) const;

    // Handles one message (a JSON object). Returns the reply, or nullopt for a notification. Never throws.
    std::optional<std::string> handle(std::string_view message);

private:
    core::Json dispatch(const core::Json& request, const core::Json& id);
    core::Json callTool(const core::Json& params, const core::Json& id);

    std::string m_name, m_version, m_instructions;
    std::vector<Tool> m_tools;
};

// ---- helpers for tool implementations: checked access to the arguments (AI-05) ---------------------------------

// The string member `key`; nullopt when absent, an error when present with another type.
core::Result<std::optional<std::string>> optString(const core::Json& args, std::string_view key);
core::Result<std::string> reqString(const core::Json& args, std::string_view key);
core::Result<std::optional<double>> optNumber(const core::Json& args, std::string_view key);
core::Result<std::optional<bool>> optBool(const core::Json& args, std::string_view key);
// The array member `key` (empty when absent), at most `maxItems` long.
core::Result<std::vector<core::Json>> optArray(const core::Json& args, std::string_view key, std::size_t maxItems = 2000);

// Small JSON Schema builders.
core::Json schemaObject(std::vector<std::pair<std::string, core::Json>> properties, std::vector<std::string> required = {});
core::Json schemaString(std::string description, std::vector<std::string> allowed = {});
core::Json schemaNumber(std::string description);
core::Json schemaBool(std::string description);
core::Json schemaArray(std::string description, core::Json items);

}  // namespace lvd::mcp
