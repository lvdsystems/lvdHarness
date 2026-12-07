// SPDX-License-Identifier: Apache-2.0
#pragma once
// Engineering BOM derived from a harness (SPEC BOM-01..04). Never edited by hand: hand-added material is a
// harness Item. Counted parts (connectors, contacts, accessories, splices, terminals) are in pieces; wire,
// cable and coverings are in metres with a scrap allowance and rounding (BOM-03).

#include <string>
#include <vector>

#include "core/harness.h"
#include "lib/library.h"
#include "table/table.h"

namespace lvd::bom {

enum class Category { Connector, Contact, Accessory, Splice, Terminal, Component, Wire, Cable, Covering, Tie, Label, Item };
std::string_view toString(Category c);

struct Line {
    int item = 0;  // 1-based item number
    Category category = Category::Item;
    std::string partNumber;  // as the harness refers to it: the library key (internal P/N when the part has one)
    std::string mpn;         // manufacturer part number (empty for a part known only by its internal P/N)
    std::string internalPn;  // internal part number of the part (company library, BOM-04, LIB-12)
    std::string manufacturer;
    std::string description;
    std::string status;  // part attribute "status": preferred, approved, nfnd, obsolete
    std::string uom;     // part attribute "uom": unit of measure of counted parts (default "pcs") (BOM-04)
    std::vector<std::string> alternates;  // part attribute "alternates": approved alternate part numbers (BOM-04)
    double quantity = 0.0;
    std::string unit;               // "pcs", "m" or the unit of a hand-added item
    std::vector<std::string> refs;  // reference designators or wire names, natural order
    bool inLibrary = true;
};

struct Options {
    double scrapPercent = 5.0;     // added to every length
    double lengthStepMetres = 0.1;  // lengths are rounded up to this step
    bool feet = false;              // PRJ-10: lengths in feet (0.1 ft steps) for a project in inches
};

struct Bom {
    std::vector<Line> lines;
    std::vector<std::string> warnings;  // e.g. wires without part number (English)
};

Bom derive(const core::Harness& h, const lib::Library& library, const Options& options = {});

// Columns: Item, Qty, Unit, Part number, Internal P/N, Description, Manufacturer, References, Category.
table::Sheet toSheet(const Bom& bom, const std::string& name = "BOM");

// ---- templates (BOM-06) -----------------------------------------------------------------------------------------

enum class Field { Item, Quantity, Unit, PartNumber, InternalPn, Description, Manufacturer, References, Category, Status, Alternates };

// Columns, grouping and sorting of a BOM table. Item numbers are those of derive() whatever the sorting, so that
// drawing balloons stay valid.
struct Template {
    std::string name;
    std::vector<std::pair<Field, std::string>> columns;  // field and column title
    bool groupByCategory = false;  // a heading row before each category
    enum class Sort { Item, PartNumber, InternalPn, Description } sort = Sort::Item;
};

// "engineering" (the toSheet() columns) and "purchasing" (internal P/N first, status, alternates, no references).
std::vector<Template> builtinTemplates();

// Template file, JSON:
//   {"format": "lvdharness.bom-template", "version": 1, "name": "...", "columns": [{"field": "internal_pn",
//    "title": "Code"}, ...], "group_by": "category" | "none", "sort": "item" | "part_number" | "internal_pn" |
//    "description"}
// Fields: item, quantity, unit, part_number, internal_pn, description, manufacturer, references, category, status,
// alternates.
core::Result<Template> templateFromJson(std::string_view text);

table::Sheet toSheet(const Bom& bom, const Template& t, const std::string& name = "BOM");

// BOM-07: the lines as JSON ({"format": "lvdharness.bom", "version": 1, "lines": [...]}), deterministic.
std::string toJson(const Bom& bom, const std::string& harnessPartNumber);

// BOM-08: one row per part over all harnesses; quantity columns per harness (named by `harnesses[i].first`) and a
// total. Rows sorted by category and part number.
table::Sheet projectSheet(const std::vector<std::pair<std::string, Bom>>& harnesses, const std::string& name = "Project BOM");

}  // namespace lvd::bom
