// SPDX-License-Identifier: Apache-2.0
#include "mcp/agent_session.h"

#include <cstdlib>
#include <system_error>

#include "core/harness_io.h"
#include "core/json.h"

namespace lvd::mcp {

namespace fs = std::filesystem;

namespace {

std::string env(const char* name) {
#ifdef _WIN32
    char* value = nullptr;
    std::size_t n = 0;
    if (_dupenv_s(&value, &n, name) != 0 || !value) return {};
    std::string out(value);
    std::free(value);
    return out;
#else
    const char* value = std::getenv(name);
    return value ? std::string(value) : std::string{};
#endif
}

fs::path fromUtf8(const std::string& s) {
    return fs::path(std::u8string(s.begin(), s.end()));
}

}  // namespace

fs::path agentSessionFile() {
    if (const std::string over = env("LVDHARNESS_AGENT_SESSION"); !over.empty()) return fromUtf8(over);
#ifdef _WIN32
    const std::string base = env("LOCALAPPDATA");
    if (!base.empty()) return fromUtf8(base) / "lvdHarness" / "agent-session.json";
    return fromUtf8(env("USERPROFILE")) / "AppData" / "Local" / "lvdHarness" / "agent-session.json";
#else
    if (const std::string run = env("XDG_RUNTIME_DIR"); !run.empty()) return fs::path(run) / "lvdharness" / "agent-session.json";
    return fs::path(env("HOME")) / ".cache" / "lvdharness" / "agent-session.json";
#endif
}

core::Result<void> writeAgentSession(const fs::path& file, const AgentSession& session) {
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    if (ec) return core::fail(core::ErrorCode::Io, "cannot create " + file.parent_path().string() + ": " + ec.message());
#ifndef _WIN32
    // The token is the only protection of the socket: the folder and the file are for this user only. (On Windows
    // %LOCALAPPDATA% is private to the user already.)
    fs::permissions(file.parent_path(), fs::perms::owner_all, fs::perm_options::replace, ec);
#endif
    core::Json j = core::Json::object();
    j.set("format", "lvdharness.agent-session");
    j.set("version", 1.0);
    j.set("address", session.address);
    j.set("token", session.token);
    j.set("pid", static_cast<double>(session.pid));
    if (auto r = core::writeTextFileAtomic(file, j.dumpPretty()); !r) return r;
#ifndef _WIN32
    fs::permissions(file, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace, ec);
#endif
    return {};
}

core::Result<AgentSession> readAgentSession(const fs::path& file) {
    auto text = core::readTextFile(file, 64 * 1024);
    if (!text) return std::unexpected(text.error());
    auto j = core::Json::parse(*text);
    if (!j) return std::unexpected(j.error());
    if (!j->isObject() || j->str("format") != "lvdharness.agent-session")
        return core::fail(core::ErrorCode::InvalidFormat, file.string() + ": not an lvdHarness agent session file");
    if (j->num("version", 0) != 1) return core::fail(core::ErrorCode::SchemaVersion, file.string() + ": unsupported version");
    AgentSession s;
    s.address = j->str("address");
    s.token = j->str("token");
    s.pid = static_cast<std::int64_t>(j->num("pid", 0));
    if (s.address.empty() || s.address.size() > 1024 || s.token.empty() || s.token.size() > 256 ||
        s.token.find_first_of("\r\n") != std::string::npos)
        return core::fail(core::ErrorCode::InvalidFormat, file.string() + ": bad address or token");
    return s;
}

void removeAgentSession(const fs::path& file, const std::string& token) {
    auto s = readAgentSession(file);
    if (!s || s->token != token) return;
    std::error_code ec;
    fs::remove(file, ec);
}

std::string agentSessionMissingMessage() {
    return "lvdHarness is not running, or it does not let agents connect: open lvdHarness and, in the Assistant panel, "
           "turn on \"Let agents started outside lvdHarness connect\". Then call the tool again.";
}

}  // namespace lvd::mcp
