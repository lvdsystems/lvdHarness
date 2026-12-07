// SPDX-License-Identifier: Apache-2.0
#pragma once
// Structural validation of a harness and a project: identifiers, references between objects, value ranges.
// These are the integrity rules that every file must satisfy whatever its design state. Design-rule checks
// that need the libraries (gauge against contact, mating, bend radius...) are SPEC CHK-xx and live in
// src/checks/ from milestone M1.

#include <string>
#include <vector>

#include "core/harness.h"

namespace lvd::core {

enum class Severity { Error, Warning };

struct Issue {
    Severity severity = Severity::Error;
    Id object;            // id of the object concerned (may be empty)
    std::string message;  // English
    std::string code;     // rule that fired: "CHK-02", "LIB-02"...; empty for structural integrity
    std::string waived;   // reason of the waiver that covers it (CHK-11); empty = not waived

    bool operator==(const Issue&) const = default;
};

std::vector<Issue> validate(const Harness& h);
std::vector<Issue> validate(const Project& p);

}  // namespace lvd::core
