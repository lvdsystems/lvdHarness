// SPDX-License-Identifier: Apache-2.0
#include "mcp/server.h"

#include <algorithm>
#include <cmath>
#include <exception>

namespace lvd::mcp {

using core::Json;

namespace {

// JSON-RPC error codes.
constexpr int kParseError = -32700;
constexpr int kInvalidRequest = -32600;
constexpr int kMethodNotFound = -32601;
constexpr int kInvalidParams = -32602;
constexpr int kInternalError = -32603;

constexpr std::string_view kKnownVersions[] = {"2024-11-05", "2025-03-26", "2025-06-18"};

Json reply(const Json& id, Json result) {
    Json r = Json::object();
    r.set("jsonrpc", "2.0");
    r.set("id", id);
    r.set("result", std::move(result));
    return r;
}

Json errorReply(const Json& id, int code, std::string message) {
    Json e = Json::object();
    e.set("code", code);
    e.set("message", std::move(message));
    Json r = Json::object();
    r.set("jsonrpc", "2.0");
    r.set("id", id);
    r.set("error", std::move(e));
    return r;
}

Json textContent(std::string text, bool isError) {
    Json item = Json::object();
    item.set("type", "text");
    item.set("text", std::move(text));
    Json content = Json::array();
    content.push(std::move(item));
    Json result = Json::object();
    result.set("content", std::move(content));
    if (isError) result.set("isError", true);
    return result;
}

core::Error badArg(std::string_view key, std::string_view what) {
    return core::Error{core::ErrorCode::InvalidFormat, "argument \"" + std::string(key) + "\" " + std::string(what)};
}

}  // namespace

Server::Server(std::string name, std::string version, std::string instructions)
    : m_name(std::move(name)), m_version(std::move(version)), m_instructions(std::move(instructions)) {}

void Server::addTool(Tool tool) {
    m_tools.push_back(std::move(tool));
}

std::optional<std::string> Server::handle(std::string_view message) {
    try {
        Json::Limits lim;
        lim.maxBytes = std::size_t{16} << 20;
        lim.maxDepth = 32;
        auto parsed = Json::parse(message, lim);
        if (!parsed) return errorReply(nullptr, kParseError, "parse error: " + parsed.error().message).dump();
        const Json& req = *parsed;
        if (!req.isObject()) return errorReply(nullptr, kInvalidRequest, "a request must be a JSON object").dump();
        const Json* idp = req.find("id");
        const Json* method = req.find("method");
        if (!method || !method->isString()) {
            if (!idp) return std::nullopt;  // a response to us (we send no requests) or junk without an id
            return errorReply(*idp, kInvalidRequest, "missing \"method\"").dump();
        }
        if (!idp) return std::nullopt;  // notification: notifications/initialized, notifications/cancelled...
        if (!idp->isString() && !idp->isNumber()) return errorReply(nullptr, kInvalidRequest, "\"id\" must be a string or a number").dump();
        return dispatch(req, *idp).dump();
    } catch (const std::exception& e) {
        return errorReply(nullptr, kInternalError, std::string("internal error: ") + e.what()).dump();
    } catch (...) {
        return errorReply(nullptr, kInternalError, "internal error").dump();
    }
}

Json Server::dispatch(const Json& req, const Json& id) {
    const std::string& method = req.find("method")->str();
    static const Json kNoParams = Json::object();
    const Json* pp = req.find("params");
    const Json& params = pp ? *pp : kNoParams;
    if (pp && !pp->isObject()) return errorReply(id, kInvalidParams, "\"params\" must be an object");

    if (method == "initialize") {
        std::string version(kProtocolVersion);
        const std::string asked = params.str("protocolVersion");
        if (std::find(std::begin(kKnownVersions), std::end(kKnownVersions), asked) != std::end(kKnownVersions)) version = asked;
        Json tools = Json::object();
        tools.set("listChanged", false);
        Json caps = Json::object();
        caps.set("tools", std::move(tools));
        Json info = Json::object();
        info.set("name", m_name);
        info.set("version", m_version);
        Json result = Json::object();
        result.set("protocolVersion", version);
        result.set("capabilities", std::move(caps));
        result.set("serverInfo", std::move(info));
        if (!m_instructions.empty()) result.set("instructions", m_instructions);
        return reply(id, std::move(result));
    }
    if (method == "ping") return reply(id, Json::object());
    if (method == "tools/list") {
        Json list = Json::array();
        for (const Tool& t : m_tools) {
            Json j = Json::object();
            j.set("name", t.name);
            j.set("description", t.description);
            j.set("inputSchema", t.inputSchema);
            Json ann = Json::object();
            ann.set("readOnlyHint", t.readOnly);
            if (!t.readOnly) ann.set("destructiveHint", false);  // edits undo in one step (AI-04)
            j.set("annotations", std::move(ann));
            list.push(std::move(j));
        }
        Json result = Json::object();
        result.set("tools", std::move(list));
        return reply(id, std::move(result));
    }
    if (method == "tools/call") return callTool(params, id);
    return errorReply(id, kMethodNotFound, "method not found: " + method);
}

core::Result<ToolReply> Server::call(std::string_view name, const Json& arguments) const {
    const auto it = std::find_if(m_tools.begin(), m_tools.end(), [&](const Tool& t) { return t.name == name; });
    if (it == m_tools.end()) return core::fail(core::ErrorCode::NotFound, "unknown tool: " + std::string(name));
    static const Json kNoArgs = Json::object();
    if (!arguments.isObject() && !arguments.isNull()) return core::fail(core::ErrorCode::InvalidFormat, "the arguments must be an object");
    const Json& a = arguments.isObject() ? arguments : kNoArgs;
    try {
        if (it->runReply) return it->runReply(a);
        if (!it->run) return core::fail(core::ErrorCode::Internal, "the tool has no implementation");
        auto r = it->run(a);
        if (!r) return std::unexpected(r.error());
        return ToolReply{std::move(*r), {}};
    } catch (const std::exception& e) {  // a tool must not take the server down (AI-05)
        return core::fail(core::ErrorCode::Internal, std::string("internal error: ") + e.what());
    }
}

Json Server::callTool(const Json& params, const Json& id) {
    const Json* name = params.find("name");
    if (!name || !name->isString()) return errorReply(id, kInvalidParams, "tools/call needs the tool \"name\"");
    if (std::none_of(m_tools.begin(), m_tools.end(), [&](const Tool& t) { return t.name == name->str(); }))
        return errorReply(id, kInvalidParams, "unknown tool: " + name->str());
    const Json* args = params.find("arguments");
    auto r = call(name->str(), args ? *args : Json{});
    if (!r) return reply(id, textContent(r.error().message, true));
    Json content = Json::array();
    Json text = Json::object();
    text.set("type", "text");
    text.set("text", std::move(r->text));
    content.push(std::move(text));
    for (const ToolImage& img : r->images) {
        Json item = Json::object();
        item.set("type", "image");
        item.set("data", base64(img.bytes));
        item.set("mimeType", img.mimeType);
        content.push(std::move(item));
    }
    Json result = Json::object();
    result.set("content", std::move(content));
    return reply(id, std::move(result));
}

std::string base64(std::string_view bytes) {
    static constexpr char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((bytes.size() + 2) / 3 * 4);
    std::size_t i = 0;
    for (; i + 2 < bytes.size(); i += 3) {
        const unsigned v = (static_cast<unsigned char>(bytes[i]) << 16) | (static_cast<unsigned char>(bytes[i + 1]) << 8) |
                           static_cast<unsigned char>(bytes[i + 2]);
        out += kAlphabet[(v >> 18) & 63];
        out += kAlphabet[(v >> 12) & 63];
        out += kAlphabet[(v >> 6) & 63];
        out += kAlphabet[v & 63];
    }
    if (i < bytes.size()) {
        unsigned v = static_cast<unsigned char>(bytes[i]) << 16;
        if (i + 1 < bytes.size()) v |= static_cast<unsigned char>(bytes[i + 1]) << 8;
        out += kAlphabet[(v >> 18) & 63];
        out += kAlphabet[(v >> 12) & 63];
        out += i + 1 < bytes.size() ? kAlphabet[(v >> 6) & 63] : '=';
        out += '=';
    }
    return out;
}

// ---- argument helpers ---------------------------------------------------------------------------------------------

core::Result<std::optional<std::string>> optString(const Json& args, std::string_view key) {
    const Json* j = args.find(key);
    if (!j || j->isNull()) return std::optional<std::string>{};
    if (!j->isString()) return std::unexpected(badArg(key, "must be a string"));
    if (j->str().size() > 4096) return std::unexpected(badArg(key, "is too long"));
    return std::optional<std::string>(j->str());
}

core::Result<std::string> reqString(const Json& args, std::string_view key) {
    auto s = optString(args, key);
    if (!s) return std::unexpected(s.error());
    if (!*s || (*s)->empty()) return std::unexpected(badArg(key, "is required"));
    return **s;
}

core::Result<std::optional<double>> optNumber(const Json& args, std::string_view key) {
    const Json* j = args.find(key);
    if (!j || j->isNull()) return std::optional<double>{};
    if (!j->isNumber() || !std::isfinite(j->num())) return std::unexpected(badArg(key, "must be a number"));
    return std::optional<double>(j->num());
}

core::Result<std::optional<bool>> optBool(const Json& args, std::string_view key) {
    const Json* j = args.find(key);
    if (!j || j->isNull()) return std::optional<bool>{};
    if (!j->isBool()) return std::unexpected(badArg(key, "must be true or false"));
    return std::optional<bool>(j->boolean());
}

core::Result<std::vector<Json>> optArray(const Json& args, std::string_view key, std::size_t maxItems) {
    const Json* j = args.find(key);
    if (!j || j->isNull()) return std::vector<Json>{};
    if (!j->isArray()) return std::unexpected(badArg(key, "must be an array"));
    if (j->items().size() > maxItems) return std::unexpected(badArg(key, "has too many items"));
    return std::vector<Json>(j->items().begin(), j->items().end());
}

Json schemaObject(std::vector<std::pair<std::string, Json>> properties, std::vector<std::string> required) {
    Json props = Json::object();
    for (auto& [k, v] : properties) props.set(k, std::move(v));
    Json s = Json::object();
    s.set("type", "object");
    s.set("properties", std::move(props));
    if (!required.empty()) {
        Json req = Json::array();
        for (std::string& r : required) req.push(std::move(r));
        s.set("required", std::move(req));
    }
    s.set("additionalProperties", false);
    return s;
}

Json schemaString(std::string description, std::vector<std::string> allowed) {
    Json s = Json::object();
    s.set("type", "string");
    s.set("description", std::move(description));
    if (!allowed.empty()) {
        Json e = Json::array();
        for (std::string& a : allowed) e.push(std::move(a));
        s.set("enum", std::move(e));
    }
    return s;
}

Json schemaNumber(std::string description) {
    Json s = Json::object();
    s.set("type", "number");
    s.set("description", std::move(description));
    return s;
}

Json schemaBool(std::string description) {
    Json s = Json::object();
    s.set("type", "boolean");
    s.set("description", std::move(description));
    return s;
}

Json schemaArray(std::string description, Json items) {
    Json s = Json::object();
    s.set("type", "array");
    s.set("description", std::move(description));
    s.set("items", std::move(items));
    return s;
}

}  // namespace lvd::mcp
