// SPDX-License-Identifier: Apache-2.0
#pragma once
// From-to wire list exchange with spreadsheets (SPEC IO-01, IO-02).
//
// Export: one row per wire (name, from, to, part, AWG, colour, length, signal, cable, notes).
// Import: rows of text with a column mapping (guessed from the header). A plan is computed first and shown to
// the user (added, changed, unchanged wires, connectors to create, rejected rows); applying it is one undo
// step. Wires are matched by name; endpoints use the table text form "P1.3", "SP1", "T1".

#include <optional>
#include <string>
#include <vector>

#include "core/document.h"
#include "core/units.h"
#include "lib/library.h"
#include "table/table.h"

namespace lvd::exchange {

// Lengths and wire sizes in the project units `u` (PRJ-10; default mm and AWG).
table::Sheet wireListSheet(const core::Harness& h, const lib::Library* library = nullptr, const core::Units& u = {});

struct ColumnMap {
    int name = -1, from = -1, to = -1, part = -1, color = -1, length = -1, signal = -1, notes = -1;
    bool valid() const { return from >= 0 && to >= 0; }
};

// Recognises usual English and Italian headings ("From", "Da", "Source", "Colour", "Colore", "Length (mm)"...).
ColumnMap guessColumns(const std::vector<std::string>& headers);

struct ImportOptions {
    bool createConnectors = true;  // "P7.3" with no P7 creates connector P7 (without part number)
    double lengthFactor = 1.0;     // multiply lengths (e.g. 25.4 for inches); results are mm
};

struct RowError {
    int row = 0;  // 1-based data row (the header is row 0)
    std::string message;
};

struct ImportPlan {
    std::vector<core::Connector> newConnectors;
    std::vector<core::Wire> added;
    std::vector<std::pair<core::Wire, core::Wire>> changed;  // before, after
    int unchanged = 0;
    std::vector<RowError> errors;

    bool empty() const { return newConnectors.empty() && added.empty() && changed.empty(); }
};

// `rows` excludes the header row.
ImportPlan planImport(const core::Harness& h, const std::vector<std::vector<std::string>>& rows, const ColumnMap& map,
                      const lib::Library* library, const ImportOptions& options = {});

// Applies the plan as one undo step "Import wire list".
void applyImport(core::HarnessDocument& doc, const ImportPlan& plan);

}  // namespace lvd::exchange
