// SPDX-License-Identifier: Apache-2.0
#pragma once
// Lua 5.4 scripting engine (SPEC SCR-01, LIB-05). Qt-free and OCCT-free. Copied from lvdCAD (docs/PROVENANCE.md).
//
// An Engine owns one sandboxed Lua state:
//   * only the base, table, string, math and utf8 libraries exist: no os, io, debug, package, coroutine,
//   require, dofile,
//     loadfile; `load` accepts text chunks only (no bytecode); string.dump is removed; collectgarbage is
//     restricted;
//   * every run is bounded by an instruction budget, a wall-clock limit, a memory limit enforced by the
//   allocator, an
//     output limit and a CancelToken. A tripped limit cannot be swallowed by pcall (pcall/xpcall are
//     replaced);
//   * string patterns have a step budget (overlay port patch), so catastrophic backtracking is an error, not
//   a hang;
//   * numbers are formatted and parsed with the "C" locale while a script runs (I18N-03);
//   * errors are returned as ScriptError with chunk, line and traceback. Nothing throws across this boundary.
// One Engine is driven by one thread at a time (run() is serialised by a mutex); cancellation may come from
// any thread.

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/error.h"
#include "core/progress.h"

struct lua_State;

namespace lvd::script {

struct ApiSet;

// Version of the Lua API surface (docs/api/lua-reference.md). Minor: additions. Major: removals or changed
// meaning.
inline constexpr std::string_view kApiVersion = "0.2";  // 0.1: core API, JSON helpers, library generators; 0.2: harness tools

struct Limits {
    std::uint64_t maxInstructions = 500'000'000;          // VM instructions per run
    std::chrono::milliseconds maxWallClock{60'000};       // per run, native operations included
    std::size_t maxMemoryBytes = std::size_t{256} << 20;  // Lua heap
    std::size_t maxOutputBytes = std::size_t{4} << 20;    // captured print() output per run
    std::size_t maxSourceBytes = std::size_t{4} << 20;    // script and load() chunk size
    std::size_t maxOpenDocuments = 8;                     // Document handles alive at once
    std::size_t maxLogMessages = 1000;                    // lvd.log calls per run
};

// Which files a script may read and write through the API (the Lua io library does not exist). Default: none.
class FileAccess {
public:
    enum class Mode { Deny, Roots, Unrestricted };

    static FileAccess denyAll() { return {}; }
    static FileAccess unrestricted() {
        FileAccess f;
        f.m_mode = Mode::Unrestricted;
        return f;
    }
    // Reads and writes below `roots` (symbolic links and ".." are resolved before the comparison).
    static FileAccess underRoots(std::vector<std::filesystem::path> readRoots,
                                 std::vector<std::filesystem::path> writeRoots) {
        FileAccess f;
        f.m_mode = Mode::Roots;
        f.m_read = std::move(readRoots);
        f.m_write = std::move(writeRoots);
        return f;
    }

    Mode mode() const { return m_mode; }
    // The resolved absolute path, or an error (English) when the policy forbids the access.
    core::Result<std::filesystem::path> checkRead(const std::filesystem::path& p) const;
    core::Result<std::filesystem::path> checkWrite(const std::filesystem::path& p) const;

private:
    Mode m_mode = Mode::Deny;
    std::vector<std::filesystem::path> m_read, m_write;  // write roots are readable too
};

struct EngineConfig {
    Limits limits;
    FileAccess files;
    std::vector<const ApiSet*>
        apis;  // bindings to install (see script/api.h); the core set is always installed
    std::string appVersion = "0.0.0";
    // Opaque pointer for API handlers of the embedding host (e.g. the library generator host collects the
    // value passed to lvd.emit here). Not owned; must outlive the engine runs that use it.
    void* hostContext = nullptr;
};

enum class ErrorKind {
    Syntax,
    Runtime,
    InstructionLimit,
    Timeout,
    MemoryLimit,
    OutputLimit,
    Cancelled,
    Internal
};
const char* toString(ErrorKind kind);

struct ScriptError {
    ErrorKind kind = ErrorKind::Runtime;
    std::string message;                 // English; without the "chunk:line:" prefix
    std::string chunk;                   // chunk name as given in the request ("" when unknown)
    int line = 0;                        // 0 = unknown
    std::vector<std::string> traceback;  // innermost first, capped
    std::string output;                  // what print() wrote before the failure

    std::string format() const;   // "chunk:line: message"
    core::Error toError() const;  // for callers that only speak core::Error
};

struct RunOutput {
    std::vector<std::string>
        results;                     // returned values, printed locale-invariantly (tables as {1, 2, k = v})
    std::string output;              // everything print() wrote (bounded by Limits::maxOutputBytes)
    std::uint64_t instructions = 0;  // executed VM instructions (rounded up to the hook granularity)
    std::chrono::milliseconds elapsed{0};
    std::size_t peakMemoryBytes = 0;  // peak Lua heap of the engine
};

using OutputSink =
    std::function<void(std::string_view text)>;  // called from the running thread, one call per print()

struct RunRequest {
    std::string source;                // UTF-8 Lua text
    std::string chunkName = "script";  // shown in error messages
    std::vector<std::string> args;     // available to the script as the global table `args`
    bool replMode = false;  // compile "return <source>" first, so that expressions print their value
    core::OpContext ctx;    // cancellation; progress is forwarded from native operations
    OutputSink onOutput;    // optional live output
};

class Engine {
public:
    explicit Engine(EngineConfig config = {});
    ~Engine();
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    // Globals survive between runs (console sessions) unless a limit error forced a reset (memory) or reset()
    // is called.
    std::expected<RunOutput, ScriptError> run(const RunRequest& request);
    // Drops the state: globals and open documents are gone.
    void reset();

    struct State;  // opaque

    const EngineConfig& config() const;

    // ---- for API handlers (script/api.h)
    // ------------------------------------------------------------------- Context for native operations:
    // cancelled by the request's token, by the wall-clock limit and by shutdown; forwards progress.
    core::OpContext opContext();
    bool acquireDocumentSlot();  // false when Limits::maxOpenDocuments are alive
    void releaseDocumentSlot();
    bool consumeLogBudget();  // lvd.log: false once a run has written Limits::maxLogMessages messages

private:
    std::expected<RunOutput, ScriptError> runHere(const RunRequest& request);  // on the calling thread
    std::unique_ptr<State> m_s;
    friend struct EngineAccess;
};

// Engine that is running a script on this lua_State (declared for handlers, see script/api.h).
Engine& engineOf(lua_State* L);

// Locale-invariant text of a number as Lua prints it (tostring). Utility for hosts and tests.
std::string formatNumber(double v);

// "Lua 5.4.8" (the embedded interpreter).
std::string_view luaRelease();

}  // namespace lvd::script
