// SPDX-License-Identifier: Apache-2.0
#pragma once
// Manufacturing tables derived from a harness: cut list (SPEC DRW-05) and connector pin-out tables (DRW-06).
// Both are table::Sheet values, so the drawing sheets, CSV and XLSX exports share one source.
//
// Contact preparation comes from the library: contact, splice and terminal parts may carry the attributes
// "strip_mm" (insulation strip length), "crimp_tool" and "positioner" (or "die"); see docs/formats/library.md.

#include <string>
#include <vector>

#include "core/harness.h"
#include "core/units.h"
#include "lib/library.h"
#include "table/table.h"

namespace lvd::exchange {

// Preparation of one wire end.
struct EndPrep {
    std::string end;      // "P1.3", "SP1", "T1"
    std::string contact;  // part number of the contact, splice or terminal at this end
    double stripMm = 0.0; // 0 = not known
    std::string tool;     // "M22520/2-01 + M22520/2-08"
};
EndPrep endPrep(const core::Harness& h, const core::Endpoint& e, const lib::Library* library);

// Cut list: one row per cable (jacket cut length = longest core) followed by its cores, and one row per wire,
// in natural name order. Columns: Wire, Part number, AWG, Colour, Cut length (mm), End A, Strip A (mm),
// Contact A, Tool A, End B, Strip B (mm), Contact B, Tool B. Lengths and wire sizes in the project units `u`
// (PRJ-10): "Cut length (in)", "Size (mm²)"...
table::Sheet cutListSheet(const core::Harness& h, const lib::Library* library = nullptr, const core::Units& u = {});

// One pin-out table per connector, in refdes order; sheet name "P1  <part number>". Every cavity of the part
// definition is listed (definition order), followed by cavities that the definition lacks. Columns: Cavity,
// Wire, Signal, Colour, AWG, Contact, To, Note. A cavity without a wire shows its treatment (plug, empty,
// unwired contact) or "spare"; a cavity with several wires has one row per wire. Shield drains appear as
// "C1 shield".
std::vector<table::Sheet> pinoutSheets(const core::Harness& h, const lib::Library* library = nullptr, const core::Units& u = {});

}  // namespace lvd::exchange
