// SPDX-License-Identifier: Apache-2.0
#pragma once
// Declarative Lua API (SCR-02, SCR-04). Every binding is one ApiEntry: the same table installs the function in
// the sandbox and produces docs/api/lua-reference.md (tool: `lvdharness-cli luadoc`).
//
// Handlers are plain lua_CFunctions. The Lua library is built as C++ (vcpkg feature `cpp`), so a Lua error is
// a C++ exception and locals are destroyed while it propagates: handlers may use std::string, vectors and so
// on and may call raise() freely. A handler must not catch(...) (that would swallow Lua errors); the
// dispatcher turns std::exception into a Lua error. Handlers never throw C++ exceptions of their own across
// the boundary: they return or raise().

#include <lauxlib.h>
#include <lua.h>

#include <span>
#include <string_view>

#include "script/engine.h"

namespace lvd::script {

struct ApiEntry {
    std::string_view group;  // section of the reference, e.g. "Documents"
    std::string_view
        name;  // "lvd.open" (function of the lvd table) or "Document:measure" (method of a handle type)
    std::string_view signature;  // "lvd.open(path [, options]) -> Document"
    std::string_view summary;    // one sentence, English
    std::string_view since;      // API version that introduced it, e.g. "1.0"
    lua_CFunction handler;
    std::string_view details = {};  // optional Markdown: option tables, notes, a short example
};

// A handle type (userdata). Methods are the entries named "<Class>:<method>".
struct ApiClass {
    std::string_view name;  // "Document"
    std::string_view summary;
    lua_CFunction gc;  // finalizer of the userdata (may be null)
};

struct ApiSet {
    std::span<const ApiEntry> entries;
    std::span<const ApiClass> classes;
};

// The functions every engine has (lvd.version, lvd.log, ...).
const ApiSet& coreApi();

// Metatable name of a handle class in the Lua registry.
inline std::string metatableName(std::string_view cls) {
    return "lvd." + std::string(cls);
}

}  // namespace lvd::script
