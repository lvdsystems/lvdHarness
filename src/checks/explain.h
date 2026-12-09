// SPDX-License-Identifier: Apache-2.0
#pragma once
// Explanations of the design checks (SPEC CHK-15): for every code an issue can carry, the rule, why it matters and
// the usual fixes, in English. Shown to the AI tools (explain_check) and listed by the command line.

#include <string>
#include <string_view>
#include <vector>

namespace lvd::checks {

struct CheckInfo {
    std::string code;   // "CHK-02"
    std::string title;  // "Wire gauge against the contact"
    std::string rule;   // what is checked
    std::string why;    // why it matters
    std::string fixes;  // what usually fixes it
    bool waivable = true;  // CHK-11: a structural problem cannot be waived
};

// Every check, in code order.
const std::vector<CheckInfo>& checkCatalog();
// The check with `code` (case ignored), or nullptr.
const CheckInfo* findCheck(std::string_view code);

}  // namespace lvd::checks
