// SPDX-License-Identifier: Apache-2.0
#pragma once
// Connector pin names and directions (NET-04): taken from a spreadsheet table (one row per pin, columns chosen by
// the user) and applied to a connector's cavity settings. Qt-free; the pin dialog and tests use it.

#include <optional>
#include <string>
#include <vector>

#include "core/harness.h"

namespace lvd::exchange {

struct PinName {
    std::string cavity;
    std::string name;
    core::PinDirection direction = core::PinDirection::Passive;
};

// "IN", "input", "I" -> In; "OUT", "output", "O" -> Out; "INOUT", "I/O", "IO", "bidir" -> InOut;
// "passive", "P", "PWR", "GND", "" -> Passive. nullopt for anything else.
std::optional<core::PinDirection> parsePinDirection(std::string_view text);
std::string_view pinDirectionName(core::PinDirection d);  // "passive", "in", "out", "inout"

// Which column holds what, guessed from a header row ("Pin", "Cavity", "Contact" / "Name", "Signal", "Function" /
// "Dir", "Direction", "I/O", "Type"). Columns are 0-based; -1 when not found; headerRow is -1 without headers.
struct PinColumns {
    int headerRow = -1;
    int cavity = -1;
    int name = -1;
    int direction = -1;
};
PinColumns guessPinColumns(const std::vector<std::vector<std::string>>& rows);

// Reads pins from `rows` starting at `firstRow` (0-based). Cavities are matched to `cavities` (the connector's,
// case-insensitive, "1.0" as "1"); when `cavities` is empty every cavity is taken. Rows without a cavity are skipped.
struct PinImport {
    std::vector<PinName> pins;               // in the order of the table, one per cavity (the last row wins)
    std::vector<std::string> unknownCavities;  // cavities the connector does not have
    std::vector<std::string> badDirections;  // "row 7: SOMETIMES"
};
PinImport readPinNames(const std::vector<std::vector<std::string>>& rows, const PinColumns& columns, int firstRow,
                       const std::vector<std::string>& cavities);

// The connector's cavity settings with these names and directions: settings that become all default are dropped,
// new ones are added for cavities that get a name or a direction; other settings are kept.
std::vector<core::CavityUse> withPinNames(const std::vector<core::CavityUse>& uses, const std::vector<PinName>& pins);

}  // namespace lvd::exchange
