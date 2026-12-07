// SPDX-License-Identifier: Apache-2.0
#pragma once
// Text forms of references as the user types and reads them in tables (NET-04):
//   "P1.3"  cavity 3 of connector P1        "SP1"  splice SP1        "T2"  terminal T2        ""  open end
// and natural ordering of names ("2" < "10", "A" < "B", "W9" < "W10").

#include <string>
#include <string_view>

#include "core/error.h"
#include "core/harness.h"

namespace lvd::core {

std::string endpointText(const Harness& h, const Endpoint& e);

// Parses the forms above. Connector reference designators are matched first (the text up to the first '.'
// is the refdes, the rest the cavity name), then splice and terminal names. Surrounding spaces are ignored.
Result<Endpoint> parseEndpoint(const Harness& h, std::string_view text);

// Natural order: digit runs compare by value, other characters case-insensitively.
bool naturalLess(std::string_view a, std::string_view b);

}  // namespace lvd::core
