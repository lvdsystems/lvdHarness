// SPDX-License-Identifier: Apache-2.0
#pragma once
// Labels of a harness (SPEC LBL-01..07). The harness holds rules (a marker at each wire end, a flag at each
// connector) and hand-placed labels (identification and custom). derive() expands them into label instances with
// their text, barcode data, stock size and position along the bundle (LBL-05), for the drawings, the formboard,
// the BOM (LBL-04) and the label printer export (LBL-06, LBL-07).
//
// Text templates use fields in braces, replaced per label:
//   every label:      {pn} {rev} {title} {serial} {date} {cage}
//   wire markers:     {wire} {signal} {color} {cable} {from} {to} {end} (this end) {other} (the other end)
//   connector flags:  {refdes} {part}
// "{{" and "}}" give literal braces. Unknown fields are kept as written and reported.

#include <string>
#include <vector>

#include "core/document.h"
#include "lib/library.h"
#include "table/table.h"

namespace lvd::label {

enum class Kind { WireMarker, ConnectorFlag, Identification, Custom };
std::string_view toString(Kind k);  // "wire marker", "connector flag", "identification", "custom"

struct Context {
    std::string serial;  // {serial}
    std::string date;    // {date}, ISO 8601
};

struct Instance {
    Kind kind = Kind::Custom;
    core::Id source;      // wire, connector or label id
    std::string target;   // what it marks: "W1 at P1.3", "P1", "B2"
    std::string text;
    core::BarcodeKind barcode = core::BarcodeKind::None;
    std::string barcodeData;
    core::PartRef stock;
    double width = 0.0, height = 0.0;  // mm: stock attributes width_mm/height_mm, else a default per kind
    // Position (LBL-05): on `segment` at `position` mm from its node a. Empty segment: not placed (no topology or
    // the wire is not routed).
    core::Id segment;
    double position = 0.0;
    std::vector<std::string> unknownFields;
};

// Replaces {field} by fields[field]; unknown names are kept and listed in `unknown` (when given).
std::string expand(const std::string& text, const std::vector<std::pair<std::string, std::string>>& fields,
                   std::vector<std::string>* unknown = nullptr);

// All labels in a stable order: identification, flags (refdes order), wire markers (wire order, from end first),
// custom.
std::vector<Instance> derive(const core::Harness& h, const lib::Library* library = nullptr, const Context& context = {});

// "SN0007", 3 -> SN0007, SN0008, SN0009: the trailing digits count up with their width kept (LBL-07). A start
// without trailing digits gets "-1", "-2"... Count is limited to 10000.
core::Result<std::vector<std::string>> serialRange(const std::string& first, int count);

// Label printer data (LBL-06): one row per label and serial. Columns: Serial, Kind, Target, Text, Barcode,
// Barcode data, Stock, Width (mm), Height (mm). Without serials, one set with an empty serial.
table::Sheet printerSheet(const core::Harness& h, const lib::Library* library, const std::vector<std::string>& serials,
                          const std::string& date);

// ---- edits (one undo step each; removal goes through layout::removeTopologyObjects) -----------------------------

// Checks offsets (0..10000 mm) and texts (max 500 characters); one undo step "Label rules".
core::Result<void> setRules(core::HarnessDocument& doc, const core::LabelSettings& rules);
// A label at `position` mm from node a of `segment` (clamped to the segment); default text by kind.
core::Result<core::Id> addLabel(core::HarnessDocument& doc, core::LabelKind kind, const core::Id& segment, double position);
core::Result<void> updateLabel(core::HarnessDocument& doc, const core::Label& l);

}  // namespace lvd::label
