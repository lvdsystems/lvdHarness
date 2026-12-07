// SPDX-License-Identifier: Apache-2.0
#pragma once
// Revision compare (SPEC PRJ-07): what changed between two versions of a harness. Objects are matched by their
// persistent id (PRJ-02), so a renamed wire is "changed", not "removed and added". Lengths are compared with a
// 0.05 mm tolerance.

#include <string>
#include <vector>

#include "core/harness.h"

namespace lvd::core {

struct Difference {
    enum class Kind { Added, Removed, Changed };
    Kind kind = Kind::Changed;
    std::string object;  // "wire", "connector", "cable", "segment", "harness"...
    std::string name;    // name in the newer version (the older one when removed)
    std::string detail;  // "length 450 -> 455; colour RD -> OG"

    bool operator==(const Difference&) const = default;
};

// Differences from `older` to `newer`, grouped by object type: harness properties, connectors, splices,
// terminals, components, cables, wires, segments, coverings, ties, labels, BOM items.
std::vector<Difference> compare(const Harness& older, const Harness& newer);

std::string_view toString(Difference::Kind k);  // "added", "removed", "changed"

}  // namespace lvd::core
