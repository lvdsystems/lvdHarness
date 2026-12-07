// SPDX-License-Identifier: Apache-2.0
// Sandboxed Lua 5.4 engine (INF-05, AI-03). See script/engine.h for the guarantees.
#include "script/engine.h"

#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>

#include <algorithm>
#include <atomic>
#include <clocale>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>

#include <exception>
#include <functional>

#ifdef _WIN32
#include <process.h>
#include <windows.h>

#include <locale.h>
#include <cwctype>
#else
#include <locale.h>
#include <pthread.h>
#endif

#include "infra/log.h"
#include "script/api.h"
#include "script/lua_support.h"

namespace lvd::script {

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

namespace {

constexpr int kHookCount = 1000;  // VM instructions between two checks of the limits
constexpr int kMaxResults = 64;   // returned values reported to the host
constexpr std::size_t kMaxResultBytes = 64 * 1024;
constexpr std::size_t kMaxTraceLines = 40;

enum Trip : int {
    kNoTrip = 0,
    kTripInstructions,
    kTripTimeout,
    kTripMemory,
    kTripOutput,
    kTripCancelled,
    kTripShutdown
};

const char* tripText(int t) {
    switch (t) {
        case kTripInstructions:
            return "instruction limit exceeded";
        case kTripTimeout:
            return "wall-clock time limit exceeded";
        case kTripMemory:
            return "memory limit exceeded";
        case kTripOutput:
            return "output limit exceeded";
        case kTripCancelled:
            return "script cancelled";
        case kTripShutdown:
            return "script engine is shutting down";
        default:
            return "script stopped";
    }
}

ErrorKind tripKind(int t) {
    switch (t) {
        case kTripInstructions:
            return ErrorKind::InstructionLimit;
        case kTripTimeout:
            return ErrorKind::Timeout;
        case kTripMemory:
            return ErrorKind::MemoryLimit;
        case kTripOutput:
            return ErrorKind::OutputLimit;
        case kTripCancelled:
            return ErrorKind::Cancelled;
        default:
            return ErrorKind::Internal;
    }
}

// ---- big-stack thread
// ---------------------------------------------------------------------------------------------

// Lua nests C calls up to 200 levels deep (pcall, metamethods, string.gsub callbacks); a debug build needs
// far more than the default 1 MiB stack for that, and the kernel calls made by API handlers can recurse too.
// Scripts therefore run on a thread of their own with a generous stack (reserved, committed on demand). The
// caller blocks until the run is over.
constexpr std::size_t kScriptStackBytes = std::size_t{32} << 20;

void runOnLargeStack(const std::function<void()>& fn) {
#ifdef _WIN32
    struct Arg {
        const std::function<void()>* fn;
    } arg{&fn};
    auto entry = [](void* p) -> unsigned {
        (*static_cast<Arg*>(p)->fn)();
        return 0;
    };
    const uintptr_t h = _beginthreadex(nullptr, static_cast<unsigned>(kScriptStackBytes), entry, &arg,
                                       STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
    if (h == 0) {
        fn();
        return;
    }
    WaitForSingleObject(reinterpret_cast<HANDLE>(h), INFINITE);
    CloseHandle(reinterpret_cast<HANDLE>(h));
#else
    pthread_attr_t attr;
    pthread_t thread;
    auto entry = [](void* p) -> void* {
        (*static_cast<const std::function<void()>*>(p))();
        return nullptr;
    };
    if (pthread_attr_init(&attr) != 0 || pthread_attr_setstacksize(&attr, kScriptStackBytes) != 0 ||
        pthread_create(&thread, &attr, entry, const_cast<std::function<void()>*>(&fn)) != 0) {
        pthread_attr_destroy(&attr);
        fn();
        return;
    }
    pthread_attr_destroy(&attr);
    pthread_join(thread, nullptr);
#endif
}

// ---- file policy helpers
// ---------------------------------------------------------------------------------------

bool sameComponent(const fs::path& a, const fs::path& b) {
#ifdef _WIN32
    const std::wstring x = a.native(), y = b.native();
    if (x.size() != y.size()) return false;
    for (std::size_t i = 0; i < x.size(); ++i) {
        wchar_t cx = x[i], cy = y[i];
        if (cx == L'/') cx = L'\\';
        if (cy == L'/') cy = L'\\';
        if (std::towlower(static_cast<wint_t>(cx)) != std::towlower(static_cast<wint_t>(cy))) return false;
    }
    return true;
#else
    return a == b;
#endif
}

bool isUnder(const fs::path& p, const fs::path& root) {
    auto pi = p.begin();
    for (auto ri = root.begin(); ri != root.end(); ++ri) {
        if (ri->empty()) continue;  // trailing separator
        if (pi == p.end() || !sameComponent(*pi, *ri)) return false;
        ++pi;
    }
    return true;
}

fs::path resolve(const fs::path& p, std::error_code& ec) {
    fs::path abs = fs::absolute(p, ec);
    if (ec) return {};
    return fs::weakly_canonical(abs, ec);
}

core::Result<fs::path> checkAgainst(const fs::path& p, const std::vector<fs::path>& roots, bool allowAll,
                                    bool denyAll, const char* what) {
    if (denyAll)
        return core::fail(core::ErrorCode::Unsupported,
                          "file access is not permitted in this script environment");
    std::error_code ec;
    fs::path r = resolve(p, ec);
    if (ec || r.empty()) return core::fail(core::ErrorCode::Io, "the path cannot be resolved");
    if (allowAll) return r;
    for (const fs::path& root : roots) {
        std::error_code e2;
        const fs::path rr = resolve(root, e2);
        if (!e2 && isUnder(r, rr)) return r;
    }
    return core::fail(core::ErrorCode::Unsupported,
                      std::string("the sandbox policy does not allow ") + what + " this path");
}

// ---- locale
// ----------------------------------------------------------------------------------------------------

// Number formatting and parsing inside Lua go through the C library, which honours the process/thread locale.
// A script must see
// '.' whatever the UI language is (I18N-03), so the running thread uses the "C" locale for the duration of a
// run.
class InvariantLocale {
public:
    InvariantLocale() {
#ifdef _WIN32
        m_prevMode = _configthreadlocale(_ENABLE_PER_THREAD_LOCALE);
        if (const char* cur = std::setlocale(LC_ALL, nullptr)) m_prev = cur;
        std::setlocale(LC_ALL, "C");
#else
        m_new = newlocale(LC_ALL_MASK, "C", static_cast<locale_t>(nullptr));
        if (m_new) m_old = uselocale(m_new);
#endif
    }
    ~InvariantLocale() {
#ifdef _WIN32
        if (!m_prev.empty()) std::setlocale(LC_ALL, m_prev.c_str());
        if (m_prevMode != -1) _configthreadlocale(m_prevMode);
#else
        if (m_new) {
            uselocale(m_old);
            freelocale(m_new);
        }
#endif
    }
    InvariantLocale(const InvariantLocale&) = delete;
    InvariantLocale& operator=(const InvariantLocale&) = delete;

private:
#ifdef _WIN32
    int m_prevMode = -1;
    std::string m_prev;
#else
    locale_t m_new = nullptr;
    locale_t m_old = nullptr;
#endif
};

// ---- allocator
// ---------------------------------------------------------------------------------------------------

struct MemState {
    std::size_t used = 0;
    std::size_t peak = 0;
    std::size_t limit = 0;
    std::atomic<int>* trip = nullptr;
};

void* luaAlloc(void* ud, void* ptr, std::size_t osize, std::size_t nsize) noexcept {
    auto* m = static_cast<MemState*>(ud);
    if (nsize == 0) {
        if (ptr) {
            m->used -= osize;
            std::free(ptr);
        }
        return nullptr;
    }
    const std::size_t old = ptr ? osize : 0;  // when ptr is null, osize encodes the type of the object
    if (nsize > old) {
        const std::size_t grow = nsize - old;
        if (grow > m->limit || m->used > m->limit - grow) {
            int expected = kNoTrip;
            if (m->trip) m->trip->compare_exchange_strong(expected, kTripMemory);
            return nullptr;
        }
    }
    void* np = std::realloc(ptr, nsize);
    if (!np) {
        if (nsize <= old) return ptr;  // shrinking must not fail
        int expected = kNoTrip;
        if (m->trip) m->trip->compare_exchange_strong(expected, kTripMemory);
        return nullptr;
    }
    m->used = m->used - old + nsize;
    m->peak = std::max(m->peak, m->used);
    return np;
}

}  // namespace

// ---- public small types
// ----------------------------------------------------------------------------------------------

core::Result<fs::path> FileAccess::checkRead(const fs::path& p) const {
    std::vector<fs::path> roots = m_read;
    roots.insert(roots.end(), m_write.begin(), m_write.end());
    return checkAgainst(p, roots, m_mode == Mode::Unrestricted, m_mode == Mode::Deny, "reading");
}

core::Result<fs::path> FileAccess::checkWrite(const fs::path& p) const {
    return checkAgainst(p, m_write, m_mode == Mode::Unrestricted, m_mode == Mode::Deny, "writing");
}

const char* toString(ErrorKind kind) {
    switch (kind) {
        case ErrorKind::Syntax:
            return "syntax";
        case ErrorKind::Runtime:
            return "runtime";
        case ErrorKind::InstructionLimit:
            return "instruction-limit";
        case ErrorKind::Timeout:
            return "timeout";
        case ErrorKind::MemoryLimit:
            return "memory-limit";
        case ErrorKind::OutputLimit:
            return "output-limit";
        case ErrorKind::Cancelled:
            return "cancelled";
        case ErrorKind::Internal:
            return "internal";
    }
    return "?";
}

std::string ScriptError::format() const {
    std::string out;
    if (!chunk.empty()) {
        out += chunk;
        if (line > 0) out += ":" + std::to_string(line);
        out += ": ";
    }
    out += message;
    return out;
}

core::Error ScriptError::toError() const {
    core::ErrorCode code = core::ErrorCode::Internal;
    if (kind == ErrorKind::Cancelled)
        code = core::ErrorCode::Cancelled;
    else if (kind == ErrorKind::Syntax)
        code = core::ErrorCode::InvalidFormat;
    return core::Error{code, format()};
}

std::string_view luaRelease() {
    return LUA_RELEASE;
}

std::string formatNumber(double v) {
    char buf[64];
    InvariantLocale loc;
    const int len = std::snprintf(buf, sizeof buf, "%.14g", v);
    std::string s(buf, static_cast<std::size_t>(len > 0 ? len : 0));
    if (s.find_first_of(".eEn") == std::string::npos) s += ".0";  // like Lua: floats keep a mark
    return s;
}

// ---- engine state
// --------------------------------------------------------------------------------------------------

struct Engine::State {
    Engine* owner = nullptr;
    EngineConfig cfg;
    lua_State* L = nullptr;
    MemState mem;
    std::atomic<int> trip{kNoTrip};
    std::uint64_t instructions = 0;
    Clock::time_point deadline;
    core::CancelToken userCancel;
    core::CancelToken opCancel;
    core::ProgressFn progress;
    OutputSink sink;
    std::string captured;
    bool needsReset = false;
    std::atomic<int> docs{0};
    std::size_t logMessages = 0;
    std::mutex runMutex;

    // Filled by the message handler of the current run.
    std::string errChunk;
    int errLine = 0;
    std::vector<std::string> errTrace;

    // Watchdog: forwards cancellation and the wall-clock limit to running native operations.
    std::thread watchdog;
    std::mutex wm;
    std::condition_variable wcv;
    bool wstop = false;

    void setTrip(int t) {
        int expected = kNoTrip;
        trip.compare_exchange_strong(expected, t);
    }
    void stopWatchdog() {
        {
            std::lock_guard<std::mutex> lk(wm);
            wstop = true;
        }
        wcv.notify_all();
        if (watchdog.joinable()) watchdog.join();
    }
    void startWatchdog() {
        if (watchdog.joinable()) return;
        wstop = false;
        watchdog = std::thread([this] {
            std::unique_lock<std::mutex> lk(wm);
            while (!wstop) {
                wcv.wait_for(lk, std::chrono::milliseconds(5));
                if (wstop) break;
                if (userCancel.cancelled()) {
                    setTrip(kTripCancelled);
                    opCancel.cancel();
                    break;
                }
                if (Clock::now() >= deadline) {
                    setTrip(kTripTimeout);
                    opCancel.cancel();
                    break;
                }
                if (trip.load() != kNoTrip) {
                    opCancel.cancel();
                    break;
                }
            }
        });
    }
};

struct EngineAccess {
    static Engine::State& s(Engine& e) { return *e.m_s; }
};

Engine& engineOf(lua_State* L) {
    return **static_cast<Engine**>(lua_getextraspace(L));
}

namespace {

Engine::State& stateOf(lua_State* L) {
    return EngineAccess::s(engineOf(L));
}

// ---- hook
// ------------------------------------------------------------------------------------------------------------

void hookFn(lua_State* L, lua_Debug*) {
    Engine::State& s = stateOf(L);
    int t = s.trip.load(std::memory_order_relaxed);
    if (t == kNoTrip) {
        s.instructions += kHookCount;
        if (s.instructions > s.cfg.limits.maxInstructions)
            t = kTripInstructions;
        else if (Clock::now() >= s.deadline)
            t = kTripTimeout;
        else if (s.userCancel.cancelled())
            t = kTripCancelled;
        if (t != kNoTrip) {
            s.setTrip(t);
            t = s.trip.load();
        }
    }
    if (t != kNoTrip) {
        // From now on every instruction raises: a script cannot make progress inside a handler that catches
        // the error.
        lua_sethook(L, hookFn, LUA_MASKCOUNT, 1);
        lua_pushstring(L, tripText(t));
        lua_error(L);
    }
}

// ---- sandboxed replacements for base functions
// -----------------------------------------------------------------------

[[noreturn]] void rethrowTrip(lua_State* L, int t) {
    lua_settop(L, 0);
    lua_pushstring(L, tripText(t));
    lua_error(L);
    std::abort();
}

// pcall that cannot swallow a tripped limit (otherwise `while true do pcall(function() while true do end end)
// end` would run forever).
int safePcall(lua_State* L) {
    luaL_checkany(L, 1);
    lua_pushboolean(L, 1);
    lua_insert(L, 1);
    const int status = lua_pcall(L, lua_gettop(L) - 2, LUA_MULTRET, 0);
    if (const int t = stateOf(L).trip.load(); t != kNoTrip) rethrowTrip(L, t);
    if (status != LUA_OK) {
        lua_pushboolean(L, 0);
        lua_pushvalue(L, -2);
        return 2;
    }
    return lua_gettop(L);
}

// Message handler installed by xpcall. While a limit error unwinds, Lua keeps debug hooks disabled (the error
// was raised by the hook), so a script handler would run unmetered: after a trip it is not called at all.
int xpcallHandler(lua_State* L) {
    if (stateOf(L).trip.load() != kNoTrip) return 1;
    lua_pushvalue(L, lua_upvalueindex(1));
    lua_insert(L, 1);
    lua_call(L, 1, 1);
    return 1;
}

int safeXpcall(lua_State* L) {
    const int n = lua_gettop(L);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    lua_pushvalue(L, 2);
    lua_pushcclosure(L, xpcallHandler, 1);
    lua_replace(L, 2);
    lua_pushboolean(L, 1);
    lua_pushvalue(L, 1);
    lua_rotate(L, 3, 2);
    const int status = lua_pcall(L, n - 2, LUA_MULTRET, 2);
    if (const int t = stateOf(L).trip.load(); t != kNoTrip) rethrowTrip(L, t);
    if (status != LUA_OK) {
        lua_pushboolean(L, 0);
        lua_pushvalue(L, -2);
        return 2;
    }
    return lua_gettop(L) - 2;
}

// Finalizers (__gc) run with debug hooks disabled, so a script finalizer could loop for ever outside every
// limit: scripts cannot create them.
int safeSetmetatable(lua_State* L) {
    if (lua_type(L, 2) == LUA_TTABLE) {
        lua_pushliteral(L, "__gc");
        lua_rawget(L, 2);
        const bool hasGc = !lua_isnil(L, -1);
        lua_pop(L, 1);
        if (hasGc) lua::raise(L, "__gc metamethods are not available in scripts");
    }
    lua_pushvalue(L, lua_upvalueindex(1));
    lua_insert(L, 1);
    lua_call(L, lua_gettop(L) - 1, LUA_MULTRET);
    return lua_gettop(L);
}

// string.rep copies the string n times in C: with an empty string and a huge n that loop never allocates, so
// the memory limit does not end it.
int safeStringRep(lua_State* L) {
    std::size_t l = 0, lsep = 0;
    luaL_checklstring(L, 1, &l);
    const lua_Integer n = luaL_checkinteger(L, 2);
    luaL_optlstring(L, 3, "", &lsep);
    if (n <= 0 || l + lsep == 0) {
        lua_pushliteral(L, "");
        return 1;
    }
    lua_pushvalue(L, lua_upvalueindex(1));
    lua_insert(L, 1);
    lua_call(L, lua_gettop(L) - 1, 1);
    return 1;
}

int safePrint(lua_State* L) {
    Engine::State& s = stateOf(L);
    const int n = lua_gettop(L);
    std::string line;
    for (int i = 1; i <= n; ++i) {
        std::size_t len = 0;
        const char* str = luaL_tolstring(L, i, &len);
        if (i > 1) line.push_back('\t');
        line.append(str, len);
        lua_pop(L, 1);
        if (line.size() > s.cfg.limits.maxOutputBytes) break;
    }
    line.push_back('\n');
    if (s.captured.size() + line.size() > s.cfg.limits.maxOutputBytes) {
        s.setTrip(kTripOutput);
        rethrowTrip(L, kTripOutput);
    }
    s.captured += line;
    if (s.sink) s.sink(line);
    return 0;
}

// load(chunk [, chunkname [, mode [, env]]]): text chunks only. Binary chunks are the classic sandbox escape
// (crafted bytecode).
int safeLoad(lua_State* L) {
    Engine::State& s = stateOf(L);
    if (lua_type(L, 1) != LUA_TSTRING) {
        lua_pushnil(L);
        lua_pushliteral(L, "load() accepts only string chunks");
        return 2;
    }
    std::size_t len = 0;
    const char* src = lua_tolstring(L, 1, &len);
    const char* name = luaL_optstring(L, 2, src);
    const bool hasEnv = !lua_isnone(L, 4);
    if (len > s.cfg.limits.maxSourceBytes) {
        lua_pushnil(L);
        lua_pushliteral(L, "chunk is too large");
        return 2;
    }
    if (len > 0 && src[0] == LUA_SIGNATURE[0]) {
        lua_pushnil(L);
        lua_pushliteral(L, "attempt to load a binary chunk (not allowed)");
        return 2;
    }
    const int status = luaL_loadbufferx(L, src, len, name, "t");
    if (status != LUA_OK) {
        lua_pushnil(L);
        lua_insert(L, -2);
        return 2;
    }
    if (hasEnv) {
        lua_pushvalue(L, 4);
        if (!lua_setupvalue(L, -2, 1)) lua_pop(L, 1);
    }
    return 1;
}

int safeCollectGarbage(lua_State* L) {
    const char* opt = luaL_optstring(L, 1, "collect");
    if (std::strcmp(opt, "count") == 0) {
        lua_pushnumber(L, static_cast<lua_Number>(lua_gc(L, LUA_GCCOUNT)) +
                              static_cast<lua_Number>(lua_gc(L, LUA_GCCOUNTB)) / 1024.0);
        return 1;
    }
    if (std::strcmp(opt, "collect") == 0) {
        lua_gc(L, LUA_GCCOLLECT);
        lua_pushinteger(L, 0);
        return 1;
    }
    if (std::strcmp(opt, "step") == 0) {
        lua_pushboolean(L, lua_gc(L, LUA_GCSTEP, 0));
        return 1;
    }
    lua::raise(L, std::string("collectgarbage option '") + opt + "' is not available");
}

// ---- API installation
// ----------------------------------------------------------------------------------------------------

int dispatch(lua_State* L) {
    const auto* entry = static_cast<const ApiEntry*>(lua_touserdata(L, lua_upvalueindex(1)));
    std::string failure;
    try {
        return entry->handler(L);
    } catch (
        const std::exception& ex) {  // never catch(...): Lua errors are exceptions too and must pass through
        failure = ex.what();
    }
    lua::raise(L, "internal error in " + std::string(entry->name) + ": " + failure);
}

void installApi(lua_State* L, const ApiSet& set) {
    for (const ApiClass& c : set.classes) {
        const std::string mt = metatableName(c.name);
        if (!luaL_newmetatable(L, mt.c_str())) lua::raise(L, "duplicate API class " + std::string(c.name));
        lua_newtable(L);
        lua_setfield(L, -2, "__index");
        if (c.gc) {
            lua_pushcfunction(L, c.gc);
            lua_setfield(L, -2, "__gc");
        }
        lua_pushliteral(L, "locked");
        lua_setfield(L, -2, "__metatable");
        lua_pop(L, 1);
    }
    for (const ApiEntry& e : set.entries) {
        const std::size_t sep = e.name.find_first_of(".:");
        if (sep == std::string_view::npos) lua::raise(L, "malformed API name " + std::string(e.name));
        const std::string owner(e.name.substr(0, sep));
        const std::string field(e.name.substr(sep + 1));
        if (e.name[sep] == '.') {
            lua_getglobal(L, owner.c_str());
            if (lua_isnil(L, -1)) {
                lua_pop(L, 1);
                lua_newtable(L);
                lua_pushvalue(L, -1);
                lua_setglobal(L, owner.c_str());
            }
        } else {
            luaL_getmetatable(L, metatableName(owner).c_str());
            if (!lua_istable(L, -1)) lua::raise(L, "unknown API class " + owner);
            lua_getfield(L, -1, "__index");
            lua_remove(L, -2);
        }
        lua_pushlightuserdata(L, const_cast<ApiEntry*>(&e));
        lua_pushcclosure(L, dispatch, 1);
        lua_setfield(L, -2, field.c_str());
        lua_pop(L, 1);
    }
}

void openLibrary(lua_State* L, const char* name, lua_CFunction open) {
    luaL_requiref(L, name, open, 1);
    lua_pop(L, 1);
}

int setupState(lua_State* L) {
    openLibrary(L, LUA_GNAME, luaopen_base);
    openLibrary(L, LUA_TABLIBNAME, luaopen_table);
    openLibrary(L, LUA_STRLIBNAME, luaopen_string);
    openLibrary(L, LUA_MATHLIBNAME, luaopen_math);
    openLibrary(L, LUA_UTF8LIBNAME, luaopen_utf8);

    for (const char* name : {"dofile", "loadfile", "warn"}) {
        lua_pushnil(L);
        lua_setglobal(L, name);
    }
    const luaL_Reg replacements[] = {{"load", safeLoad},
                                     {"print", safePrint},
                                     {"pcall", safePcall},
                                     {"xpcall", safeXpcall},
                                     {"collectgarbage", safeCollectGarbage},
                                     {nullptr, nullptr}};
    lua_pushglobaltable(L);
    luaL_setfuncs(L, replacements, 0);
    lua_pop(L, 1);

    lua_getglobal(L, "setmetatable");
    lua_pushcclosure(L, safeSetmetatable, 1);
    lua_setglobal(L, "setmetatable");

    lua_getglobal(L, LUA_STRLIBNAME);
    lua_pushnil(L);  // no bytecode
    lua_setfield(L, -2, "dump");
    lua_getfield(L, -1, "rep");
    lua_pushcclosure(L, safeStringRep, 1);
    lua_setfield(L, -2, "rep");
    lua_pop(L, 1);

    // table.move loops in C without ever returning to the VM: replaced by a Lua version, which is metered by
    // the hook.
    static const char kMove[] = R"LUA(
local type, tointeger, maxinteger, error = type, math.tointeger, math.maxinteger, error
return function(a1, f, e, t, a2)
  if a2 == nil then a2 = a1 end
  if type(a1) ~= 'table' or type(a2) ~= 'table' then error("table expected", 2) end
  f = tointeger(f) or error("bad argument #2 to 'move' (number has no integer representation)", 2)
  e = tointeger(e) or error("bad argument #3 to 'move' (number has no integer representation)", 2)
  t = tointeger(t) or error("bad argument #4 to 'move' (number has no integer representation)", 2)
  if e >= f then
    if not (f > 0 or e < maxinteger + f) then error("too many elements to move", 2) end
    local n = e - f + 1
    if not (t <= maxinteger - n + 1) then error("destination wrap around", 2) end
    if t > e or t <= f or a1 ~= a2 then
      for i = 0, n - 1 do a2[t + i] = a1[f + i] end
    else
      for i = n - 1, 0, -1 do a2[t + i] = a1[f + i] end
    end
  end
  return a2
end
)LUA";
    if (luaL_loadbufferx(L, kMove, sizeof kMove - 1, "=table.move", "t") != LUA_OK) lua_error(L);
    lua_call(L, 0, 1);
    lua_getglobal(L, LUA_TABLIBNAME);
    lua_insert(L, -2);
    lua_setfield(L, -2, "move");
    lua_pop(L, 1);

    lua_pushliteral(L, "");  // getmetatable("") must not hand out the string metatable
    lua_getmetatable(L, -1);
    lua_pushliteral(L, "locked");
    lua_setfield(L, -2, "__metatable");
    lua_pop(L, 2);

    lua_getglobal(L, LUA_MATHLIBNAME);  // reproducible scripts: Lua 5.4 seeds randomly otherwise
    lua_getfield(L, -1, "randomseed");
    lua_pushinteger(L, 0);
    lua_call(L, 1, 0);
    lua_pop(L, 1);

    Engine& e = engineOf(L);
    installApi(L, coreApi());
    for (const ApiSet* set : e.config().apis)
        if (set) installApi(L, *set);
    return 0;
}

// ---- message handler and value formatting
// -------------------------------------------------------------------------------

int errorHandler(lua_State* L) {
    Engine::State& s = stateOf(L);
    const char* msg = lua_tostring(L, 1);
    if (!msg) {
        if (luaL_callmeta(L, 1, "__tostring") && lua_type(L, -1) == LUA_TSTRING) {
            msg = lua_tostring(L, -1);
        } else {
            msg = lua_pushfstring(L, "(error object is a %s value)", luaL_typename(L, 1));
        }
    }
    s.errChunk.clear();
    s.errLine = 0;
    lua_Debug ar;
    for (int level = 1; lua_getstack(L, level, &ar); ++level) {
        lua_getinfo(L, "Sl", &ar);
        if (ar.currentline > 0) {
            s.errChunk = ar.short_src;
            s.errLine = ar.currentline;
            break;
        }
    }
    s.errTrace.clear();
    luaL_traceback(L, L, msg, 1);
    std::size_t tl = 0;
    const char* tb = lua_tolstring(L, -1, &tl);
    std::string_view rest(tb, tl);
    bool first = true;
    while (!rest.empty() && s.errTrace.size() < kMaxTraceLines) {
        const std::size_t nl = rest.find('\n');
        std::string_view line = rest.substr(0, nl);
        rest = nl == std::string_view::npos ? std::string_view{} : rest.substr(nl + 1);
        if (first) {  // the first line is the message itself
            first = false;
            continue;
        }
        while (!line.empty() && (line.front() == '\t' || line.front() == ' ')) line.remove_prefix(1);
        if (line == "stack traceback:") continue;
        s.errTrace.emplace_back(line);
    }
    lua_pop(L, 1);
    lua_pushstring(L, msg);
    return 1;
}

void describeValue(lua_State* L, int idx, int depth, int& budget, std::string& out, bool top);

void describeTable(lua_State* L, int idx, int depth, int& budget, std::string& out) {
    idx = lua_absindex(L, idx);
    if (luaL_getmetafield(L, idx, "__tostring") != LUA_TNIL) {
        lua_pop(L, 1);
        luaL_tolstring(L, idx, nullptr);
        out += lua_tostring(L, -1);
        lua_pop(L, 1);
        return;
    }
    if (depth >= 4) {
        out += "{...}";
        return;
    }
    if (!lua_checkstack(L, 8)) {
        out += "{...}";
        return;
    }
    out += "{";
    bool firstItem = true;
    const lua_Unsigned n = lua_rawlen(L, idx);
    lua_Unsigned i = 1;
    for (; i <= n && budget > 0; ++i, --budget) {
        if (!firstItem) out += ", ";
        firstItem = false;
        lua_rawgeti(L, idx, static_cast<lua_Integer>(i));
        describeValue(L, -1, depth + 1, budget, out, false);
        lua_pop(L, 1);
    }
    lua_pushnil(L);
    while (lua_next(L, idx) != 0) {
        const bool arrayKey = lua_isinteger(L, -2) && lua_tointeger(L, -2) >= 1 &&
                              static_cast<lua_Unsigned>(lua_tointeger(L, -2)) <= n;
        if (!arrayKey) {
            if (budget <= 0) {
                lua_pop(L, 2);
                out += firstItem ? "..." : ", ...";
                break;
            }
            --budget;
            if (!firstItem) out += ", ";
            firstItem = false;
            if (lua_type(L, -2) == LUA_TSTRING) {
                out += lua_tostring(L, -2);
            } else {
                out += "[";
                lua_pushvalue(L, -2);
                describeValue(L, -1, depth + 1, budget, out, false);
                lua_pop(L, 1);
                out += "]";
            }
            out += " = ";
            describeValue(L, -1, depth + 1, budget, out, false);
        }
        lua_pop(L, 1);
    }
    out += "}";
}

void describeValue(lua_State* L, int idx, int depth, int& budget, std::string& out, bool top) {
    switch (lua_type(L, idx)) {
        case LUA_TSTRING:
            if (top) {
                std::size_t n = 0;
                const char* s = lua_tolstring(L, idx, &n);
                out.append(s, n);
            } else {
                out += '"';
                std::size_t n = 0;
                const char* s = lua_tolstring(L, idx, &n);
                out.append(s, n);
                out += '"';
            }
            break;
        case LUA_TTABLE:
            describeTable(L, idx, depth, budget, out);
            break;
        default: {
            std::size_t n = 0;
            const char* s = luaL_tolstring(L, idx, &n);
            out.append(s, n);
            lua_pop(L, 1);
        }
    }
    if (out.size() > kMaxResultBytes) {
        out.resize(kMaxResultBytes);
        out += "...";
    }
}

// Arguments: the returned values. Returns one string per value.
int formatResults(lua_State* L) {
    const int n = lua_gettop(L);
    luaL_checkstack(L, n + 4, "too many results");
    for (int i = 1; i <= n; ++i) {
        std::string text;
        int budget = 200;
        describeValue(L, i, 0, budget, text, true);
        lua_pushlstring(L, text.data(), text.size());
    }
    return n;
}

// "name:12: message" -> line 12, "message".
bool splitPosition(const std::string& message, const std::string& chunk, int& line, std::string& rest) {
    if (chunk.empty() || message.compare(0, chunk.size(), chunk) != 0) return false;
    std::size_t p = chunk.size();
    if (p >= message.size() || message[p] != ':') return false;
    ++p;
    std::size_t q = p;
    int v = 0;
    while (q < message.size() && message[q] >= '0' && message[q] <= '9' && q - p < 9)
        v = v * 10 + (message[q++] - '0');
    if (q == p || q + 1 >= message.size() || message[q] != ':' || message[q + 1] != ' ') return false;
    line = v;
    rest = message.substr(q + 2);
    return true;
}

}  // namespace

// ---- Engine
// --------------------------------------------------------------------------------------------------------------

namespace {

void createState(Engine::State& s) {
    s.mem = MemState{};
    s.mem.limit = s.cfg.limits.maxMemoryBytes;
    s.mem.trip = &s.trip;
    s.trip.store(kNoTrip);
    s.L = lua_newstate(luaAlloc, &s.mem);
    if (!s.L) return;
    *static_cast<Engine**>(lua_getextraspace(s.L)) = s.owner;
    lua_pushcfunction(s.L, setupState);
    if (lua_pcall(s.L, 0, 0, 0) != LUA_OK) {
        LVD_LOG_ERROR("script", "sandbox setup failed: {}",
                      lua_tostring(s.L, -1) ? lua_tostring(s.L, -1) : "?");
        lua_close(s.L);
        s.L = nullptr;
    }
}

void destroyState(Engine::State& s) {
    if (!s.L) return;
    // Finalizers (__gc) run script code during lua_close: keep the hook armed so that they cannot loop.
    s.trip.store(kTripShutdown);
    lua_sethook(s.L, hookFn, LUA_MASKCOUNT, 1);
    lua_close(s.L);
    s.L = nullptr;
}

}  // namespace

Engine::Engine(EngineConfig config) : m_s(std::make_unique<State>()) {
    m_s->owner = this;
    m_s->cfg = std::move(config);
    createState(*m_s);
}

Engine::~Engine() {
    if (!m_s) return;
    m_s->stopWatchdog();
    destroyState(*m_s);
}

void Engine::reset() {
    std::lock_guard<std::mutex> lk(m_s->runMutex);
    m_s->stopWatchdog();
    destroyState(*m_s);
    m_s->docs.store(0);
    m_s->needsReset = false;
    createState(*m_s);
}

const EngineConfig& Engine::config() const {
    return m_s->cfg;
}

core::OpContext Engine::opContext() {
    m_s->startWatchdog();
    core::OpContext ctx;
    ctx.cancel = m_s->opCancel;
    ctx.progress = m_s->progress;
    return ctx;
}

bool Engine::acquireDocumentSlot() {
    int cur = m_s->docs.load();
    while (cur < static_cast<int>(m_s->cfg.limits.maxOpenDocuments)) {
        if (m_s->docs.compare_exchange_weak(cur, cur + 1)) return true;
    }
    return false;
}

bool Engine::consumeLogBudget() {
    if (m_s->logMessages >= m_s->cfg.limits.maxLogMessages) {
        if (m_s->logMessages++ == m_s->cfg.limits.maxLogMessages)
            LVD_LOG_WARN("script", "log messages of this run are dropped from now on");
        return false;
    }
    ++m_s->logMessages;
    return true;
}

void Engine::releaseDocumentSlot() {
    int cur = m_s->docs.load();
    while (cur > 0 && !m_s->docs.compare_exchange_weak(cur, cur - 1)) {
    }
}

std::expected<RunOutput, ScriptError> Engine::run(const RunRequest& request) {
    std::expected<RunOutput, ScriptError> result{std::unexpected(ScriptError{})};
    runOnLargeStack([&] {
        try {
            result = runHere(request);
        } catch (const std::exception& e) {  // nothing may leave this boundary as an exception
            result = std::unexpected(ScriptError{ErrorKind::Internal,
                                                 std::string("internal error: ") + e.what(),
                                                 request.chunkName,
                                                 0,
                                                 {},
                                                 {}});
        } catch (...) {
            result = std::unexpected(
                ScriptError{ErrorKind::Internal, "internal error", request.chunkName, 0, {}, {}});
        }
    });
    return result;
}

std::expected<RunOutput, ScriptError> Engine::runHere(const RunRequest& req) {
    State& s = *m_s;
    std::lock_guard<std::mutex> runLock(s.runMutex);
    const auto t0 = Clock::now();
    auto internal = [&](std::string msg) {
        return std::unexpected(ScriptError{ErrorKind::Internal, std::move(msg), req.chunkName, 0, {}});
    };

    if (s.needsReset || !s.L) {
        s.stopWatchdog();
        destroyState(s);
        s.docs.store(0);
        s.needsReset = false;
        createState(s);
    }
    if (!s.L) return internal("the Lua state could not be created");
    if (req.ctx.cancelled())
        return std::unexpected(
            ScriptError{ErrorKind::Cancelled, tripText(kTripCancelled), req.chunkName, 0, {}, {}});
    if (req.source.size() > s.cfg.limits.maxSourceBytes) {
        return std::unexpected(
            ScriptError{ErrorKind::Syntax, "the script is too large", req.chunkName, 0, {}});
    }

    InvariantLocale locale;
    lua_State* L = s.L;
    s.trip.store(kNoTrip);
    s.instructions = 0;
    s.deadline = t0 + s.cfg.limits.maxWallClock;
    s.userCancel = req.ctx.cancel;
    s.opCancel = core::CancelToken::create();
    s.progress = req.ctx.progress;
    s.sink = req.onOutput;
    s.logMessages = 0;
    s.captured.clear();
    s.errChunk.clear();
    s.errLine = 0;
    s.errTrace.clear();
    s.wstop = false;

    LVD_LOG_INFO("script", "run started ({} bytes)", req.source.size());

    lua_settop(L, 0);
    lua_pushcfunction(L, errorHandler);  // stack base: [handler]
    const int handlerIdx = 1;

    const std::string chunkId = "=" + req.chunkName;
    bool loaded = false;
    if (req.replMode) {
        const std::string expr = "return " + req.source;
        if (luaL_loadbufferx(L, expr.data(), expr.size(), chunkId.c_str(), "t") == LUA_OK)
            loaded = true;
        else
            lua_pop(L, 1);
    }
    if (!loaded) {
        if (!req.source.empty() && req.source[0] == LUA_SIGNATURE[0]) {
            lua_settop(L, 0);
            return std::unexpected(
                ScriptError{ErrorKind::Syntax, "binary chunks are not allowed", req.chunkName, 0, {}});
        }
        const int st = luaL_loadbufferx(L, req.source.data(), req.source.size(), chunkId.c_str(), "t");
        if (st != LUA_OK) {
            ScriptError err;
            err.kind = ErrorKind::Syntax;
            err.chunk = req.chunkName;
            const char* m = lua_tostring(L, -1);
            std::string text = m ? m : "syntax error";
            std::string rest;
            int line = 0;
            if (splitPosition(text, req.chunkName, line, rest)) {
                err.line = line;
                err.message = rest;
            } else {
                err.message = text;
            }
            lua_settop(L, 0);
            LVD_LOG_INFO("script", "run failed: syntax error");
            return std::unexpected(std::move(err));
        }
    }

    // args
    lua_createtable(L, static_cast<int>(req.args.size()), 0);
    for (std::size_t i = 0; i < req.args.size(); ++i) {
        lua_pushlstring(L, req.args[i].data(), req.args[i].size());
        lua_rawseti(L, -2, static_cast<lua_Integer>(i + 1));
    }
    lua_setglobal(L, "args");

    lua_sethook(L, hookFn, LUA_MASKCOUNT, kHookCount);
    int status = lua_pcall(L, 0, LUA_MULTRET, handlerIdx);
    const int nres = lua_gettop(L) - handlerIdx;

    std::expected<RunOutput, ScriptError> result{std::unexpected(ScriptError{})};
    const int trip = s.trip.load();
    if (status == LUA_OK && trip == kNoTrip) {
        RunOutput out;
        // Format the returned values inside a protected call: __tostring may fail.
        const int count = std::min(nres, kMaxResults);
        lua_settop(L, handlerIdx + count);
        lua_pushcfunction(L, formatResults);
        lua_insert(L, handlerIdx + 1);
        if (lua_pcall(L, count, count, 0) == LUA_OK) {
            for (int i = 0; i < count; ++i) {
                std::size_t n = 0;
                const char* str = lua_tolstring(L, handlerIdx + 1 + i, &n);
                out.results.emplace_back(str ? std::string(str, n) : std::string());
            }
        } else {
            out.results.emplace_back("(result could not be printed)");
        }
        result = std::move(out);
    } else {
        ScriptError err;
        err.chunk = req.chunkName;
        if (trip != kNoTrip) {
            err.kind = tripKind(trip);
            err.message = tripText(trip);
        } else {
            err.kind = status == LUA_ERRMEM ? ErrorKind::MemoryLimit : ErrorKind::Runtime;
            const char* m = lua_tostring(L, -1);
            std::string text = m ? m : "error";
            if (status == LUA_ERRMEM) text = "not enough memory";
            if (status == LUA_ERRERR) text = "error in error handling";
            std::string rest;
            int line = 0;
            if (!s.errChunk.empty() && splitPosition(text, s.errChunk, line, rest)) {
                err.message = rest;
            } else {
                err.message = text;
            }
            err.line = s.errLine;
            err.traceback = s.errTrace;
        }
        if (trip != kNoTrip && s.errLine > 0) {
            err.line = s.errLine;
            err.traceback = s.errTrace;
        }
        err.output = s.captured;
        if (err.kind == ErrorKind::MemoryLimit)
            s.needsReset = true;  // garbage of the aborted script may still be reachable
        result = std::unexpected(std::move(err));
    }

    lua_settop(L, 0);
    lua_gc(L, LUA_GCCOLLECT);  // finalizers (__gc) run script code: the limits stay armed until here
    lua_sethook(L, nullptr, 0, 0);
    s.stopWatchdog();

    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t0);
    if (result) {
        result->output = std::move(s.captured);
        result->instructions = s.instructions;
        result->elapsed = elapsed;
        result->peakMemoryBytes = s.mem.peak;
        LVD_LOG_INFO("script", "run finished in {} ms", elapsed.count());
    } else {
        LVD_LOG_INFO("script", "run failed ({})", toString(result.error().kind));
    }
    s.sink = nullptr;
    s.progress = nullptr;
    s.userCancel = core::CancelToken();
    return result;
}

}  // namespace lvd::script
