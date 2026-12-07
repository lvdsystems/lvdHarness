// SPDX-License-Identifier: Apache-2.0
#pragma once
// Generator of docs/api/lua-reference.md from the API tables (INF-05; AI-02: the same text, versioned, is the
// AI context).

#include <span>
#include <string>

#include "script/api.h"

namespace lvd::script {

// Deterministic Markdown (LF line endings, no dates): the core API first, then `sets` in order.
std::string generateReference(std::span<const ApiSet* const> sets);

}  // namespace lvd::script
