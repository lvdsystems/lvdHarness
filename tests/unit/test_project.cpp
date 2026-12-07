// SPDX-License-Identifier: Apache-2.0
// Revision compare (PRJ-07), BOM templates, alternates, JSON and project BOM (BOM-04..08), system view (PRJ-05).
#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

#include "bom/bom.h"
#include "checks/checks.h"
#include "core/compare.h"
#include "core/harness_io.h"
#include "core/json.h"
#include "core/ops.h"
#include "core/uuid.h"

namespace fs = std::filesystem;
using namespace lvd;

namespace {

core::Harness demo() {
    auto h = core::loadHarnessFile(fs::path(LVD_TEST_DATA_DIR) / "demo" / "harnesses" / "W1.lvdhw");
    EXPECT_TRUE(h);
    return h ? *h : core::Harness{};
}

core::Project demoProject() {
    auto p = core::loadProjectFile(fs::path(LVD_TEST_DATA_DIR) / "demo" / "demo.lvdhp");
    EXPECT_TRUE(p);
    return p ? *p : core::Project{};
}

// Built-in library plus a company part with a unit of measure and alternates.
const lib::Library& library() {
    static const lib::Library* l = [] {
        const fs::path dir = fs::temp_directory_path() / ("lvdh_company_" + core::newUuid());
        fs::create_directories(dir);
        std::ofstream(dir / "company.json") << R"({"format": "lvdharness.parts", "version": 1, "parts": [
  {"kind": "accessory", "mpn": "CAP-9", "manufacturer": "ACME", "description": "dust cap",
   "attributes": {"internal_pn": "LVD-0042", "uom": "set", "status": "approved", "alternates": ["CAP-9B", "CAP-9C"]}}
]})";
        auto* x = new lib::Library;
        const lib::LibraryRoot roots[] = {{lib::Layer::Builtin, LVD_BUILTIN_LIBRARY_DIR}, {lib::Layer::Company, dir}};
        x->load(roots);
        return x;
    }();
    return *l;
}

const core::Difference* find(const std::vector<core::Difference>& d, const std::string& object, const std::string& name) {
    for (const core::Difference& x : d)
        if (x.object == object && x.name == name) return &x;
    return nullptr;
}

}  // namespace

TEST(PRJ_07, CompareListsAddedRemovedAndChanged) {
    const core::Harness a = demo();
    EXPECT_TRUE(core::compare(a, a).empty());
    core::Harness b = a;
    b.info.revision = "B";
    b.wires[0].length = 455;
    b.wires[0].color = "OG";
    b.wires[1].name = "W2A";              // renamed: changed, not removed and added
    b.wires.erase(b.wires.begin() + 2);  // W3 removed
    core::Wire w;
    w.id = core::newUuid();
    w.name = "W9";
    b.wires.push_back(w);
    b.connectors[1].part.mpn = "DA-15P";
    b.connectors[0].diagram = core::Point2{500, 500};  // position only: not a change
    b.segments[0].length = 300.04;                     // within the tolerance
    b.segments[1].length = 160;
    const auto d = core::compare(a, b);
    ASSERT_NE(find(d, "harness", "LVD-W1-001"), nullptr);
    EXPECT_EQ(find(d, "harness", "LVD-W1-001")->detail, "revision A -> B");
    const core::Difference* w1 = find(d, "wire", "W1");
    ASSERT_NE(w1, nullptr);
    EXPECT_EQ(w1->kind, core::Difference::Kind::Changed);
    EXPECT_EQ(w1->detail, "colour RD -> OG; length 450 -> 455");
    ASSERT_NE(find(d, "wire", "W2A"), nullptr);
    EXPECT_EQ(find(d, "wire", "W2A")->detail, "name W2 -> W2A");
    ASSERT_NE(find(d, "wire", "W3"), nullptr);
    EXPECT_EQ(find(d, "wire", "W3")->kind, core::Difference::Kind::Removed);
    ASSERT_NE(find(d, "wire", "W9"), nullptr);
    EXPECT_EQ(find(d, "wire", "W9")->kind, core::Difference::Kind::Added);
    EXPECT_EQ(find(d, "connector", "P2")->detail, "part DA-15S -> DA-15P");
    EXPECT_EQ(find(d, "connector", "P1"), nullptr);
    EXPECT_EQ(find(d, "segment", "B1"), nullptr);
    EXPECT_EQ(find(d, "segment", "B2")->detail, "length 150 -> 160");
    EXPECT_EQ(d.size(), 7u);
}

TEST(BOM_04, AlternatesAndUnitOfMeasureFromTheCompanyPart) {
    core::Harness h = demo();
    h.connectors[0].accessories.push_back({"", "CAP-9"});
    const bom::Bom b = bom::derive(h, library());
    const auto cap = std::find_if(b.lines.begin(), b.lines.end(), [](const bom::Line& l) { return l.mpn == "CAP-9"; });
    ASSERT_NE(cap, b.lines.end());
    EXPECT_EQ(cap->unit, "set");
    EXPECT_EQ(cap->internalPn, "LVD-0042");
    EXPECT_EQ(cap->alternates, (std::vector<std::string>{"CAP-9B", "CAP-9C"}));
}

TEST(BOM_06, TemplatesChooseColumnsGroupingAndSorting) {
    core::Harness h = demo();
    h.connectors[0].accessories.push_back({"", "CAP-9"});
    const bom::Bom b = bom::derive(h, library());
    const auto builtins = bom::builtinTemplates();
    ASSERT_EQ(builtins.size(), 2u);
    // Purchasing: internal P/N first, a heading row per category, status and alternates.
    const table::Sheet s = bom::toSheet(b, builtins[1]);
    EXPECT_EQ(s.headers.front(), "Internal P/N");
    EXPECT_EQ(s.headers.back(), "Alternates");
    EXPECT_EQ(s.rows[0][0].display(), "connector");
    bool found = false;
    for (const auto& r : s.rows)
        if (r[1].display() == "CAP-9") {
            EXPECT_EQ(r[0].display(), "LVD-0042");
            EXPECT_EQ(r[6].display(), "approved");
            EXPECT_EQ(r[7].display(), "CAP-9B, CAP-9C");
            found = true;
        }
    EXPECT_TRUE(found);
    // The engineering template is the classic table.
    EXPECT_EQ(bom::toSheet(b, builtins[0]).headers, bom::toSheet(b).headers);
    EXPECT_EQ(bom::toSheet(b, builtins[0]).rows.size(), bom::toSheet(b).rows.size());
    // A template file.
    auto t = bom::templateFromJson(R"({"format": "lvdharness.bom-template", "version": 1, "name": "short",
        "columns": [{"field": "part_number", "title": "P/N"}, {"field": "quantity"}], "sort": "part_number"})");
    ASSERT_TRUE(t) << t.error().message;
    const table::Sheet st = bom::toSheet(b, *t);
    EXPECT_EQ(st.headers, (std::vector<std::string>{"P/N", "quantity"}));
    EXPECT_EQ(st.rows[0][0].display(), "CAP-9");  // natural sort by part number over all categories
    // Hostile templates.
    for (const char* bad : {R"({"format": "x", "version": 1})",
                            R"({"format": "lvdharness.bom-template", "version": 1, "name": "x", "columns": [{"field": "price"}]})",
                            R"({"format": "lvdharness.bom-template", "version": 1, "name": "x", "columns": []})",
                            R"({"format": "lvdharness.bom-template", "version": 1, "name": "x", "columns": [{"field": "item"}], "sort": "random"})",
                            R"({"format": "lvdharness.bom-template", "version": 2, "name": "x", "columns": [{"field": "item"}]})", "not json"})
        EXPECT_FALSE(bom::templateFromJson(bad)) << bad;
}

TEST(BOM_07, JsonExport) {
    const bom::Bom b = bom::derive(demo(), library());
    const std::string text = bom::toJson(b, "LVD-W1-001");
    auto j = core::Json::parse(text);
    ASSERT_TRUE(j);
    EXPECT_EQ(j->str("format"), "lvdharness.bom");
    ASSERT_EQ(j->find("lines")->items().size(), b.lines.size());
    EXPECT_EQ(j->find("lines")->items()[0].str("part_number"), b.lines[0].mpn);
    EXPECT_EQ(bom::toJson(b, "LVD-W1-001"), text);  // deterministic
}

TEST(BOM_08, ProjectBomHasAColumnPerHarnessAndATotal) {
    core::Harness h2 = demo();
    h2.connectors.erase(h2.connectors.begin());  // no DE-9S
    const table::Sheet s = bom::projectSheet({{"W1", bom::derive(demo(), library())}, {"W2", bom::derive(h2, library())}});
    EXPECT_EQ(s.headers, (std::vector<std::string>{"Part number", "Internal P/N", "Description", "Unit", "W1", "W2", "Total"}));
    auto row = [&](const std::string& pn) {
        for (const auto& r : s.rows)
            if (r[0].display() == pn) return r;
        return std::vector<table::Cell>{};
    };
    EXPECT_EQ(row("DA-15S")[6].display(), "2");
    EXPECT_EQ(row("DE-9S")[4].display(), "1");
    EXPECT_EQ(row("DE-9S")[5].display(), "");
    EXPECT_EQ(row("DE-9S")[6].display(), "1");
    EXPECT_EQ(row("M22759/32-22-2")[6].display(), "1.0");  // 0.5 m + 0.5 m, metres with one decimal
}

TEST(PRJ_05, SystemConnections) {
    core::Project p = demoProject();
    const core::Harness h = demo();
    auto c = checks::systemConnections(p, {{"W1", &h}}, library());
    ASSERT_EQ(c.size(), 2u);
    EXPECT_EQ(c[0].unit, "A1");
    EXPECT_EQ(c[0].connector, "P1");
    EXPECT_TRUE(c[0].problems.empty());
    // A unit connector nothing plugs into, and two harness connectors on one unit connector.
    p.units[0].connectors.push_back({core::newUuid(), "J2", {"dsub", "DB-25P"}, {}});
    core::Harness twice = h;
    twice.connectors[1].mate = twice.connectors[0].mate;
    c = checks::systemConnections(p, {{"W1", &twice}}, library());
    ASSERT_EQ(c.size(), 4u);  // P1 and P2 on A1.J1; A1.J2 and A2.J1 free
    const auto free = std::find_if(c.begin(), c.end(), [](const checks::Connection& x) { return x.unitConnector == "J2"; });
    ASSERT_NE(free, c.end());
    EXPECT_TRUE(free->harness.empty());
    bool dup = false;
    for (const checks::Connection& x : c)
        for (const std::string& m : x.problems) dup = dup || m.find("another harness connector") != std::string::npos;
    EXPECT_TRUE(dup);
}

TEST(DRW_07, ViewPlacementsAreSavedUndoableAndChecked) {
    core::HarnessDocument doc(demo());
    core::ViewPlacement v;
    v.view = "bom";
    v.x = 20;
    v.y = 150;
    ASSERT_TRUE(core::ops::placeView(doc, v));
    v.x = 25;  // same view again: replaced, not added
    ASSERT_TRUE(core::ops::placeView(doc, v));
    ASSERT_EQ(doc.harness().sheetLayout.size(), 1u);
    EXPECT_EQ(doc.harness().sheetLayout[0].x, 25.0);
    core::ViewPlacement h{"assembly", "harness", 15, 30, 200, 150};
    ASSERT_TRUE(core::ops::placeView(doc, h));
    // Saved with the harness; files without a layout have no key.
    auto back = core::readHarness(core::writeHarness(doc.harness()));
    ASSERT_TRUE(back) << back.error().message;
    EXPECT_EQ(back->sheetLayout, doc.harness().sheetLayout);
    EXPECT_EQ(core::writeHarness(demo()).find("sheet_layout"), std::string::npos);
    // Out of range is refused.
    v.x = -1;
    EXPECT_FALSE(core::ops::placeView(doc, v));
    v.x = 6000;
    EXPECT_FALSE(core::ops::placeView(doc, v));
    std::string text = core::writeHarness(doc.harness());
    text.replace(text.find("\"x\": 25"), 7, "\"x\": 9999");
    EXPECT_FALSE(core::readHarness(text));
    // Reset, then undo the reset.
    core::ops::resetSheetLayout(doc, "assembly");
    EXPECT_TRUE(doc.harness().sheetLayout.empty());
    doc.undo();
    EXPECT_EQ(doc.harness().sheetLayout.size(), 2u);
}