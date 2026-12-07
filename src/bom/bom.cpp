// SPDX-License-Identifier: Apache-2.0
#include "bom/bom.h"

#include "label/label.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <set>
#include <tuple>

#include "core/json.h"
#include "core/naming.h"

namespace lvd::bom {

namespace {

struct Acc {
    Category category;
    core::PartRef part;
    double pieces = 0;
    double millimetres = 0;
    std::string unit;  // items only
    std::set<std::string> refs;
};

std::string join(const std::vector<std::string>& v, const char* sep) {
    std::string s;
    for (const std::string& x : v) {
        if (!s.empty()) s += sep;
        s += x;
    }
    return s;
}

}  // namespace

std::string_view toString(Category c) {
    switch (c) {
        case Category::Connector: return "connector";
        case Category::Contact: return "contact";
        case Category::Accessory: return "accessory";
        case Category::Splice: return "splice";
        case Category::Terminal: return "terminal";
        case Category::Component: return "component";
        case Category::Wire: return "wire";
        case Category::Cable: return "cable";
        case Category::Covering: return "covering";
        case Category::Tie: return "tie";
        case Category::Label: return "label";
        case Category::Item: return "item";
    }
    return "?";
}

Bom derive(const core::Harness& h, const lib::Library& library, const Options& o) {
    Bom out;
    // Key: category + part number (+ unit for items), so the same part in two roles stays on two lines.
    std::map<std::tuple<int, std::string, std::string>, Acc> acc;
    auto add = [&](Category c, const core::PartRef& p, double pieces, double mm, const std::string& ref, const std::string& unit = {}) {
        if (p.empty()) return;
        Acc& a = acc[{static_cast<int>(c), p.mpn, unit}];
        a.category = c;
        if (a.part.empty()) a.part = p;
        a.pieces += pieces;
        a.millimetres += mm;
        a.unit = unit;
        if (!ref.empty()) a.refs.insert(ref);
    };

    for (const core::Connector& c : h.connectors) {
        add(Category::Connector, c.part, 1, 0, c.refdes);
        for (const core::CavityUse& u : c.cavities)
            if (u.treatment != core::CavityTreatment::Empty) add(Category::Contact, u.contact, 1, 0, c.refdes);
        for (const core::PartRef& a : c.accessories) add(Category::Accessory, a, 1, 0, c.refdes);
    }
    for (const core::Splice& s : h.splices) add(Category::Splice, s.part, 1, 0, s.name);
    for (const core::Terminal& t : h.terminals) add(Category::Terminal, t.part, 1, 0, t.name);
    for (const core::Component& c : h.components) add(Category::Component, c.part, 1, 0, c.name);

    int unpartedWires = 0;
    double unpartedMm = 0;
    std::map<core::Id, double> cableLength;  // longest core = cut length of the cable
    for (const core::Wire& w : h.wires) {
        if (!w.cable.empty()) {
            cableLength[w.cable] = std::max(cableLength[w.cable], w.length);
            if (w.part.empty()) continue;  // the cable's part covers it
        }
        if (w.part.empty()) {
            ++unpartedWires;
            unpartedMm += w.length;
            continue;
        }
        add(Category::Wire, w.part, 0, w.length, w.name);
    }
    // NET-24: a flat cable runs through its connectors: its length is the sum of its spans.
    for (const core::Cable& c : h.cables)
        if (const auto st = core::flatCableStations(h, c); !st.empty()) cableLength[c.id] = st.back();
    // NET-06 nested cables: an outer cable is as long as the longest core of any cable inside it; a cable inside an
    // outer cable that has a part is part of that cable and is not listed on its own.
    for (const core::Cable& c : h.cables)
        for (const core::Cable* oc : core::outerCables(h, c)) cableLength[oc->id] = std::max(cableLength[oc->id], cableLength[c.id]);
    for (const core::Cable& c : h.cables) {
        if (c.part.empty()) continue;
        const auto outer = core::outerCables(h, c);
        if (std::any_of(outer.begin(), outer.end(), [](const core::Cable* oc) { return !oc->part.empty(); })) continue;
        add(Category::Cable, c.part, 0, cableLength[c.id], c.name);
    }
    for (const core::Covering& c : h.coverings) {
        const core::Segment* s = core::findById(h.segments, c.segment);
        add(Category::Covering, c.part, 0, std::max(0.0, c.end - c.start), s ? s->name : std::string{});
    }
    for (const core::Tie& t : h.ties) {  // one piece per tie
        const core::Segment* s = core::findById(h.segments, t.segment);
        add(Category::Tie, t.part, 1, 0, s ? s->name : std::string{});
    }
    // Labels with a stock part (LBL-04): one piece per label of one harness.
    for (const label::Instance& l : label::derive(h, &library))
        add(Category::Label, l.stock, 1, 0, l.kind == label::Kind::WireMarker ? std::string{} : l.target);
    for (const core::Item& i : h.items) add(Category::Item, i.part, i.quantity, 0, {}, i.unit);

    if (unpartedWires > 0)
        out.warnings.push_back(std::to_string(unpartedWires) + " wire(s) without a part number (" +
                               std::to_string(static_cast<long long>(std::llround(unpartedMm))) + " mm) are not in the BOM");

    for (auto& [key, a] : acc) {
        Line l;
        l.category = a.category;
        l.partNumber = a.part.mpn;
        l.mpn = a.part.mpn;
        if (auto p = library.resolve(a.part)) {
            // A library part with an internal part number (LIB-12): the harness refers to it by that number.
            l.mpn = p->mpn;
            l.manufacturer = p->manufacturer;
            l.description = p->description;
            l.internalPn = !p->internalPn.empty() ? p->internalPn : p->attributes.str("internal_pn");
            l.status = p->attributes.str("status");
            l.uom = p->attributes.str("uom");
            for (const lib::ManufacturerPn& m : p->otherMpns)
                l.alternates.push_back(m.manufacturer.empty() ? m.mpn : m.mpn + " (" + m.manufacturer + ")");
            if (const core::Json* alt = p->attributes.find("alternates"); alt && alt->isArray())
                for (const core::Json& x : alt->items())
                    if (x.isString() && !x.str().empty()) l.alternates.push_back(x.str());
        } else {
            l.inLibrary = false;
        }
        const bool byLength = a.category == Category::Wire || a.category == Category::Cable || a.category == Category::Covering;
        if (byLength && o.feet) {  // PRJ-10: imperial project, lengths in feet rounded up to 0.1 ft
            const double feet = a.millimetres / 304.8 * (1.0 + o.scrapPercent / 100.0);
            l.quantity = std::round(std::ceil(feet * 10.0 - 1e-9)) / 10.0;
            l.unit = "ft";
        } else if (byLength) {
            const double metres = a.millimetres / 1000.0 * (1.0 + o.scrapPercent / 100.0);
            const double step = o.lengthStepMetres > 0 ? o.lengthStepMetres : 0.001;
            l.quantity = std::ceil(metres / step - 1e-9) * step;
            l.quantity = std::round(l.quantity * 1000.0) / 1000.0;  // no binary noise in the output
            l.unit = "m";
        } else {
            l.quantity = a.pieces;
            l.unit = a.category == Category::Item ? a.unit : (l.uom.empty() ? "pcs" : l.uom);
        }
        l.refs.assign(a.refs.begin(), a.refs.end());
        std::sort(l.refs.begin(), l.refs.end(), [](const std::string& x, const std::string& y) { return core::naturalLess(x, y); });
        out.lines.push_back(std::move(l));
    }
    std::stable_sort(out.lines.begin(), out.lines.end(), [](const Line& a, const Line& b) {
        if (a.category != b.category) return a.category < b.category;
        return core::naturalLess(a.partNumber, b.partNumber);
    });
    int n = 0;
    for (Line& l : out.lines) l.item = ++n;
    return out;
}

namespace {

constexpr std::pair<Field, std::string_view> kFields[] = {
    {Field::Item, "item"},           {Field::Quantity, "quantity"},       {Field::Unit, "unit"},
    {Field::PartNumber, "part_number"}, {Field::InternalPn, "internal_pn"}, {Field::Description, "description"},
    {Field::Manufacturer, "manufacturer"}, {Field::References, "references"}, {Field::Category, "category"},
    {Field::Status, "status"},       {Field::Alternates, "alternates"}};

table::Cell cellOf(const Line& l, Field f) {
    switch (f) {
        case Field::Item: return table::Cell::num(l.item);
        case Field::Quantity: return table::Cell::num(l.quantity, (l.unit == "m" || l.unit == "ft") ? 1 : -1);
        case Field::Unit: return table::Cell::of(l.unit);
        case Field::PartNumber: return table::Cell::of(l.mpn);
        case Field::InternalPn: return table::Cell::of(l.internalPn);
        case Field::Description: return table::Cell::of(l.description);
        case Field::Manufacturer: return table::Cell::of(l.manufacturer);
        case Field::References: return table::Cell::of(join(l.refs, ", "));
        case Field::Category: return table::Cell::of(std::string(toString(l.category)));
        case Field::Status: return table::Cell::of(l.status);
        case Field::Alternates: return table::Cell::of(join(l.alternates, ", "));
    }
    return table::Cell::empty();
}

}  // namespace

std::vector<Template> builtinTemplates() {
    Template eng;
    eng.name = "engineering";
    eng.columns = {{Field::Item, "Item"},         {Field::Quantity, "Qty"},          {Field::Unit, "Unit"},
                   {Field::PartNumber, "Part number"}, {Field::InternalPn, "Internal P/N"}, {Field::Description, "Description"},
                   {Field::Manufacturer, "Manufacturer"}, {Field::References, "References"}, {Field::Category, "Category"}};
    Template buy;
    buy.name = "purchasing";
    buy.columns = {{Field::InternalPn, "Internal P/N"}, {Field::PartNumber, "Part number"}, {Field::Manufacturer, "Manufacturer"},
                   {Field::Description, "Description"}, {Field::Quantity, "Qty"},          {Field::Unit, "Unit"},
                   {Field::Status, "Status"},          {Field::Alternates, "Alternates"}};
    buy.groupByCategory = true;
    buy.sort = Template::Sort::InternalPn;
    return {eng, buy};
}

core::Result<Template> templateFromJson(std::string_view text) {
    auto doc = core::Json::parse(text);
    if (!doc) return std::unexpected(doc.error());
    const core::Json& j = *doc;
    if (!j.isObject() || j.str("format") != "lvdharness.bom-template")
        return core::fail(core::ErrorCode::InvalidFormat, "not a BOM template (format \"lvdharness.bom-template\")");
    if (j.num("version", 0) != 1) return core::fail(core::ErrorCode::Unsupported, "BOM template version must be 1");
    Template t;
    t.name = j.str("name");
    if (t.name.empty() || t.name.size() > 64) return core::fail(core::ErrorCode::InvalidFormat, "the template needs a name (max 64 characters)");
    const core::Json* cols = j.find("columns");
    if (!cols || !cols->isArray() || cols->items().empty() || cols->items().size() > 40)
        return core::fail(core::ErrorCode::InvalidFormat, "\"columns\" must be a list of 1 to 40 columns");
    for (const core::Json& c : cols->items()) {
        if (!c.isObject()) return core::fail(core::ErrorCode::InvalidFormat, "each column is {\"field\": ..., \"title\": ...}");
        const std::string field = c.str("field");
        const auto it = std::find_if(std::begin(kFields), std::end(kFields), [&](const auto& f) { return f.second == field; });
        if (it == std::end(kFields)) return core::fail(core::ErrorCode::InvalidFormat, "unknown BOM field \"" + field + "\"");
        std::string title = c.str("title", field);
        if (title.size() > 64) return core::fail(core::ErrorCode::InvalidFormat, "column title longer than 64 characters");
        t.columns.emplace_back(it->first, std::move(title));
    }
    const std::string group = j.str("group_by", "none");
    if (group != "none" && group != "category") return core::fail(core::ErrorCode::InvalidFormat, "group_by must be \"none\" or \"category\"");
    t.groupByCategory = group == "category";
    const std::string sort = j.str("sort", "item");
    if (sort == "item") t.sort = Template::Sort::Item;
    else if (sort == "part_number") t.sort = Template::Sort::PartNumber;
    else if (sort == "internal_pn") t.sort = Template::Sort::InternalPn;
    else if (sort == "description") t.sort = Template::Sort::Description;
    else return core::fail(core::ErrorCode::InvalidFormat, "unknown sort \"" + sort + "\"");
    return t;
}

table::Sheet toSheet(const Bom& bom, const Template& t, const std::string& name) {
    table::Sheet s;
    s.name = name;
    for (const auto& [f, title] : t.columns) s.headers.push_back(title);
    std::vector<const Line*> lines;
    for (const Line& l : bom.lines) lines.push_back(&l);
    std::stable_sort(lines.begin(), lines.end(), [&](const Line* a, const Line* b) {
        if (t.groupByCategory && a->category != b->category) return a->category < b->category;
        switch (t.sort) {
            case Template::Sort::Item: return a->item < b->item;
            case Template::Sort::PartNumber: return core::naturalLess(a->mpn, b->mpn);
            case Template::Sort::InternalPn: return core::naturalLess(a->internalPn.empty() ? a->mpn : a->internalPn, b->internalPn.empty() ? b->mpn : b->internalPn);
            case Template::Sort::Description: return core::naturalLess(a->description, b->description);
        }
        return false;
    });
    std::optional<Category> current;
    for (const Line* l : lines) {
        if (t.groupByCategory && current != l->category) {
            current = l->category;
            std::vector<table::Cell> heading(s.headers.size(), table::Cell::empty());
            if (!heading.empty()) heading[0] = table::Cell::of(std::string(toString(l->category)));
            s.rows.push_back(std::move(heading));
        }
        std::vector<table::Cell> row;
        for (const auto& [f, title] : t.columns) row.push_back(cellOf(*l, f));
        s.rows.push_back(std::move(row));
    }
    return s;
}

std::string toJson(const Bom& bom, const std::string& harnessPartNumber) {
    core::Json o = core::Json::object();
    o.set("format", "lvdharness.bom");
    o.set("version", 1);
    o.set("harness", harnessPartNumber);
    core::Json lines = core::Json::array();
    for (const Line& l : bom.lines) {
        core::Json j = core::Json::object();
        j.set("item", l.item);
        j.set("category", std::string(toString(l.category)));
        j.set("part_number", l.mpn);
        if (!l.internalPn.empty()) j.set("internal_pn", l.internalPn);
        if (!l.manufacturer.empty()) j.set("manufacturer", l.manufacturer);
        if (!l.description.empty()) j.set("description", l.description);
        j.set("quantity", l.quantity);
        j.set("unit", l.unit);
        if (!l.status.empty()) j.set("status", l.status);
        core::Json refs = core::Json::array();
        for (const std::string& r : l.refs) refs.push(r);
        j.set("references", std::move(refs));
        if (!l.alternates.empty()) {
            core::Json alt = core::Json::array();
            for (const std::string& a : l.alternates) alt.push(a);
            j.set("alternates", std::move(alt));
        }
        j.set("in_library", l.inLibrary);
        lines.push(std::move(j));
    }
    o.set("lines", std::move(lines));
    core::Json warnings = core::Json::array();
    for (const std::string& w : bom.warnings) warnings.push(w);
    o.set("warnings", std::move(warnings));
    return o.dumpPretty();
}

table::Sheet projectSheet(const std::vector<std::pair<std::string, Bom>>& harnesses, const std::string& name) {
    struct Row {
        Category category;
        std::string mpn, internalPn, description, unit;
        std::vector<double> qty;
    };
    std::map<std::tuple<int, std::string, std::string>, Row> rows;  // category, part number, unit
    for (std::size_t i = 0; i < harnesses.size(); ++i)
        for (const Line& l : harnesses[i].second.lines) {
            Row& r = rows[{static_cast<int>(l.category), l.partNumber, l.unit}];
            if (r.qty.empty()) {
                r = {l.category, l.mpn, l.internalPn, l.description, l.unit, std::vector<double>(harnesses.size(), 0.0)};
            }
            r.qty[i] += l.quantity;
        }
    std::vector<Row> sorted;
    for (auto& [k, r] : rows) sorted.push_back(std::move(r));
    std::stable_sort(sorted.begin(), sorted.end(), [](const Row& a, const Row& b) {
        if (a.category != b.category) return a.category < b.category;
        return core::naturalLess(a.mpn, b.mpn);
    });
    table::Sheet s;
    s.name = name;
    s.headers = {"Part number", "Internal P/N", "Description", "Unit"};
    for (const auto& [h, b] : harnesses) s.headers.push_back(h);
    s.headers.push_back("Total");
    for (const Row& r : sorted) {
        const bool metres = r.unit == "m" || r.unit == "ft";
        std::vector<table::Cell> row{table::Cell::of(r.mpn), table::Cell::of(r.internalPn), table::Cell::of(r.description),
                                     table::Cell::of(r.unit)};
        double total = 0;
        for (double q : r.qty) {
            row.push_back(q > 0 ? table::Cell::num(q, metres ? 1 : -1) : table::Cell::empty());
            total += q;
        }
        total = std::round(total * 1000.0) / 1000.0;
        row.push_back(table::Cell::num(total, metres ? 1 : -1));
        s.rows.push_back(std::move(row));
    }
    return s;
}

table::Sheet toSheet(const Bom& bom, const std::string& name) {
    table::Sheet s;
    s.name = name;
    s.headers = {"Item", "Qty", "Unit", "Part number", "Internal P/N", "Description", "Manufacturer", "References", "Category"};
    for (const Line& l : bom.lines) {
        const bool metres = l.unit == "m" || l.unit == "ft";
        s.rows.push_back({table::Cell::num(l.item), table::Cell::num(l.quantity, metres ? 1 : -1), table::Cell::of(l.unit),
                          table::Cell::of(l.mpn), table::Cell::of(l.internalPn), table::Cell::of(l.description),
                          table::Cell::of(l.manufacturer), table::Cell::of(join(l.refs, ", ")),
                          table::Cell::of(std::string(toString(l.category)))});
    }
    return s;
}

}  // namespace lvd::bom
