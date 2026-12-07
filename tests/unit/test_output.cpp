// SPDX-License-Identifier: Apache-2.0
// BOM (BOM-01..07), CSV/XLSX tables, wire list import/export (IO-01, IO-02).
#include <gtest/gtest.h>

#include <filesystem>

#include "bom/bom.h"
#include "core/harness_io.h"
#include "core/naming.h"
#include "draw/dxf_reader.h"
#include "draw/dxf_writer.h"
#include "exchange/connection_list.h"
#include "exchange/pin_names.h"
#include "exchange/production.h"
#include "exchange/wirelist.h"
#include "table/table.h"
#include "table/unzip.h"

namespace fs = std::filesystem;
using namespace lvd;

namespace {

core::Harness demo() {
    auto h = core::loadHarnessFile(fs::path(LVD_TEST_DATA_DIR) / "demo" / "harnesses" / "W1.lvdhw");
    EXPECT_TRUE(h);
    return h ? *h : core::Harness{};
}

const lib::Library& library() {
    static const lib::Library* l = [] {
        auto* x = new lib::Library;
        const lib::LibraryRoot roots[] = {{lib::Layer::Builtin, LVD_BUILTIN_LIBRARY_DIR}};
        x->load(roots);
        return x;
    }();
    return *l;
}

const bom::Line* line(const bom::Bom& b, const std::string& mpn) {
    for (const bom::Line& l : b.lines)
        if (l.mpn == mpn) return &l;
    return nullptr;
}

}  // namespace

TEST(BOM_02, DerivedFromTheDesign) {
    const bom::Bom b = bom::derive(demo(), library());
    ASSERT_EQ(b.lines.size(), 5u);
    const bom::Line* p1 = line(b, "DE-9S");
    ASSERT_NE(p1, nullptr);
    EXPECT_EQ(p1->quantity, 1);
    EXPECT_EQ(p1->refs, std::vector<std::string>{"P1"});
    EXPECT_EQ(p1->description, "D-Sub 9-way, shell E, socket contacts, standard density");
    const bom::Line* black = line(b, "M22759/32-22-0");  // W2 300 + W3 150.5 mm
    ASSERT_NE(black, nullptr);
    EXPECT_EQ(black->unit, "m");
    EXPECT_EQ(black->refs, (std::vector<std::string>{"W2", "W3"}));
    EXPECT_DOUBLE_EQ(black->quantity, 0.5);  // 0.4505 m + 5 % = 0.473 -> 0.5
    const bom::Line* item = line(b, "M39029/63-368");
    ASSERT_NE(item, nullptr);
    EXPECT_EQ(item->category, bom::Category::Item);
    EXPECT_EQ(item->quantity, 2);
    // Items are numbered in category order.
    for (std::size_t i = 0; i < b.lines.size(); ++i) EXPECT_EQ(b.lines[i].item, static_cast<int>(i) + 1);
}

TEST(DRW_01, DxfReaderReadsWhatTheWriterWritesAndCommonEntities) {
    // Round trip through our own R12 writer: a frame, a circle, a text.
    draw::DxfWriter w;
    w.polyline("FRAME", {{0, 0}, {180, 0}, {180, 40}, {0, 40}}, true);
    w.line("FRAME", {0, 20}, {180, 20});
    w.circle("LOGO", {15, 30}, 5);
    w.text("TEXT", {5, 5}, 3.5, "{pn}  rev {rev}");
    auto r = draw::readDxf(w.finish());
    ASSERT_TRUE(r) << r.error().message;
    EXPECT_EQ(r->lines.size(), 2u);
    ASSERT_EQ(r->arcs.size(), 1u);
    EXPECT_DOUBLE_EQ(r->arcs[0].radius, 5);
    ASSERT_EQ(r->texts.size(), 1u);
    EXPECT_EQ(r->texts[0].text, "{pn}  rev {rev}");
    EXPECT_DOUBLE_EQ(r->texts[0].height, 3.5);
    EXPECT_NEAR(r->width(), 180, 1e-9);
    EXPECT_NEAR(r->height(), 40, 1e-9);

    // A newer file in inches: LWPOLYLINE, ARC, MTEXT with formatting, a block inserted scaled and turned, symbols.
    const std::string dxf = R"(0
SECTION
2
HEADER
9
$INSUNITS
70
1
0
ENDSEC
0
SECTION
2
BLOCKS
0
BLOCK
2
LOGO
10
1
20
1
0
LINE
10
1
20
1
11
2
21
1
0
ENDBLK
0
ENDSEC
0
SECTION
2
ENTITIES
0
LWPOLYLINE
90
4
70
1
10
0
20
0
10
4
20
0
10
4
20
2
10
0
20
2
0
ARC
10
2
20
1
40
0.5
50
0
51
90
0
MTEXT
10
0.1
20
1.9
40
0.125
71
1
3
{\fArial|b1;Drawn}
1
\PBy %%c \U+00B0
0
TEXT
10
2
20
0.5
40
0.1
1
{title}
72
1
11
2
21
0.5
0
INSERT
2
LOGO
10
3
20
1
41
2
42
2
50
90
0
CIRCLE
10
0
20
0
40
0
0
HATCH
0
ENDSEC
0
EOF
)";
    auto n = draw::readDxf(dxf);
    ASSERT_TRUE(n) << n.error().message;
    EXPECT_NEAR(n->lines[0].points[2].x, 4 * 25.4, 1e-9);  // inches to mm
    EXPECT_TRUE(n->lines[0].closed);
    ASSERT_EQ(n->arcs.size(), 1u);  // the zero-radius circle is dropped
    EXPECT_NEAR(n->arcs[0].radius, 12.7, 1e-9);
    EXPECT_DOUBLE_EQ(n->arcs[0].endDeg, 90);
    ASSERT_EQ(n->texts.size(), 2u);
    EXPECT_EQ(n->texts[0].text, "Drawn\nBy \xC3\x98 \xC2\xB0");
    EXPECT_EQ(n->texts[0].vAlign, 3);  // attachment top left
    EXPECT_EQ(n->texts[1].text, "{title}");
    EXPECT_EQ(n->texts[1].hAlign, 1);
    // The block line from (1,1)-(2,1) about its base (1,1), scaled 2, turned 90 degrees, at (3,1): (3,1)-(3,3) in.
    ASSERT_EQ(n->lines.size(), 2u);
    EXPECT_NEAR(n->lines[1].points[1].x, 3 * 25.4, 1e-9);
    EXPECT_NEAR(n->lines[1].points[1].y, 3 * 25.4, 1e-9);
    EXPECT_EQ(n->skipped, 1u);  // the HATCH

    // Hostile or unusable input: messages, no crash.
    EXPECT_FALSE(draw::readDxf("AutoCAD Binary DXF\r\n\x1a"));
    EXPECT_FALSE(draw::readDxf("AC1027\x00\x00"));
    EXPECT_FALSE(draw::readDxf("0\nSECTION\n2\nENTITIES\nxx\nLINE\n"));
    EXPECT_FALSE(draw::readDxf("0\nSECTION\n2\nENTITIES\n0\nLINE\n10\n"));  // ends inside a group
    EXPECT_FALSE(draw::readDxf("0\nSECTION\n2\nENTITIES\n0\nENDSEC\n0\nEOF\n"));  // nothing to draw
    std::string deep = "0\nSECTION\n2\nBLOCKS\n0\nBLOCK\n2\nA\n0\nINSERT\n2\nA\n0\nENDBLK\n0\nENDSEC\n0\nSECTION\n2\nENTITIES\n0\nINSERT\n2\nA\n0\nENDSEC\n0\nEOF\n";
    auto loop = draw::readDxf(deep);  // a block that inserts itself
    ASSERT_FALSE(loop);
    EXPECT_NE(loop.error().message.find("nested"), std::string::npos);
}

TEST(PRJ_10, TablesAndBomInTheProjectUnits) {
    const core::Harness h = demo();
    const core::Units imperial{true, true};
    // Wire list: W1 is 450 mm of 22 AWG.
    const table::Sheet wl = exchange::wireListSheet(h, &library(), imperial);
    EXPECT_EQ(wl.headers[4], "Size (mm\xC2\xB2)");
    EXPECT_EQ(wl.headers[6], "Length (in)");
    ASSERT_FALSE(wl.rows.empty());
    EXPECT_EQ(wl.rows[0][6].display(), "17.72");
    EXPECT_EQ(wl.rows[0][4].display(), "0.33");
    // Default: millimetres and AWG, as before.
    const table::Sheet metric = exchange::wireListSheet(h, &library());
    EXPECT_EQ(metric.headers[6], "Length (mm)");
    EXPECT_EQ(metric.rows[0][6].display(), "450");
    // Cut list and pin-outs.
    const table::Sheet cut = exchange::cutListSheet(h, &library(), imperial);
    EXPECT_EQ(cut.headers[4], "Cut length (in)");
    EXPECT_EQ(cut.headers[6], "Strip A (in)");
    EXPECT_EQ(exchange::pinoutSheets(h, &library(), imperial)[0].headers[4], "Size (mm\xC2\xB2)");
    // BOM: lengths in feet, rounded up to 0.1 ft, with the scrap.
    bom::Options o;
    o.feet = true;
    o.scrapPercent = 0;
    const bom::Bom b = bom::derive(h, library(), o);
    const bom::Line* red = line(b, "M22759/32-22-2");  // W1 only: 450 mm = 1.476 ft
    ASSERT_TRUE(red);
    EXPECT_EQ(red->unit, "ft");
    EXPECT_DOUBLE_EQ(red->quantity, 1.5);
    // The project settings give the units.
    core::ProjectSettings s;
    s.lengthUnit = "in";
    EXPECT_TRUE(core::Units::of(s).inches);
    EXPECT_FALSE(core::Units::of(s).mm2);
}

TEST(BOM_03, ScrapAndRounding) {
    core::Harness h = demo();
    h.wires[0].length = 1000;  // W1 red, 1 m
    bom::Options o;
    o.scrapPercent = 10;
    o.lengthStepMetres = 0.5;
    EXPECT_DOUBLE_EQ(line(bom::derive(h, library(), o), "M22759/32-22-2")->quantity, 1.5);  // 1.1 m -> 1.5
    o.scrapPercent = 0;
    o.lengthStepMetres = 0.1;
    EXPECT_DOUBLE_EQ(line(bom::derive(h, library(), o), "M22759/32-22-2")->quantity, 1.0);  // exact, no extra step
}

TEST(BOM_02, CablesCountTheirLongestCore) {
    core::Harness h = demo();
    h.cables[0].part = {"", "M27500-24SC2T23"};
    h.wires[3].length = 520;
    const bom::Bom b = bom::derive(h, library());
    const bom::Line* c = line(b, "M27500-24SC2T23");
    ASSERT_NE(c, nullptr);
    EXPECT_DOUBLE_EQ(c->quantity, 0.6);  // 0.52 m + 5 % = 0.546 -> 0.6
    EXPECT_TRUE(c->inLibrary);
    EXPECT_NE(c->description.find("2 x 24 AWG M22759/33"), std::string::npos) << c->description;
}

TEST(NET_06, NestedCablesCountTheOuterCableOnly) {
    core::Harness h = demo();
    h.cables[0].part = {"", "M27500-24SC2T23"};  // the pair C1
    h.wires[3].length = 520;
    core::Cable outer;
    outer.id = "outer";
    outer.name = "C2";
    h.cables.push_back(outer);
    h.cables[0].in = outer.id;
    // The outer cable has no part: the pair is listed as before.
    EXPECT_NE(line(bom::derive(h, library()), "M27500-24SC2T23"), nullptr);
    // With a part on the outer cable, only that one, as long as the longest core inside it.
    h.cables[1].part = {"", "OUTER-JACKET"};
    const bom::Bom b = bom::derive(h, library());
    EXPECT_EQ(line(b, "M27500-24SC2T23"), nullptr);
    const bom::Line* c = line(b, "OUTER-JACKET");
    ASSERT_NE(c, nullptr);
    EXPECT_DOUBLE_EQ(c->quantity, 0.6);  // 0.52 m + 5 % -> 0.6
}

TEST(BOM_01, WiresWithoutPartAreReported) {
    core::Harness h = demo();
    h.wires[0].part = {};
    const bom::Bom b = bom::derive(h, library());
    ASSERT_EQ(b.warnings.size(), 1u);
    EXPECT_NE(b.warnings[0].find("1 wire(s)"), std::string::npos);
}

TEST(BOM_07, CsvIsRfc4180AndSafe) {
    table::Sheet s;
    s.headers = {"A", "B"};
    s.rows = {{table::Cell::of("x, \"y\""), table::Cell::num(1.5)}, {table::Cell::of("=HYPERLINK()"), table::Cell::empty()}};
    EXPECT_EQ(table::toCsv(s), "A,B\r\n\"x, \"\"y\"\"\",1.5\r\n'=HYPERLINK(),\r\n");
    auto back = table::parseCsv(table::toCsv(s));
    ASSERT_TRUE(back);
    ASSERT_EQ(back->size(), 3u);
    EXPECT_EQ((*back)[1][0], "x, \"y\"");
}

TEST(IO_01, CsvDelimiterDetectionAndErrors) {
    auto r = table::parseCsv("a;b;c\n1;2;3\n");
    ASSERT_TRUE(r);
    EXPECT_EQ((*r)[1][2], "3");
    r = table::parseCsv("a\tb\n\"multi\nline\"\tz");
    ASSERT_TRUE(r);
    EXPECT_EQ((*r)[1][0], "multi\nline");
    EXPECT_FALSE(table::parseCsv("a,\"open"));
}

TEST(BOM_07, XlsxIsAZipPackage) {
    auto x = table::toXlsx({bom::toSheet(bom::derive(demo(), library()))});
    ASSERT_TRUE(x);
    ASSERT_GT(x->size(), 500u);
    EXPECT_EQ((*x)[0], 'P');  // local file header "PK\3\4"
    EXPECT_EQ((*x)[1], 'K');
}

TEST(IO_01, XlsxRoundTripThroughOwnWriter) {
    const table::Sheet s = exchange::wireListSheet(demo(), &library());
    auto x = table::toXlsx({s});
    ASSERT_TRUE(x);
    auto rows = table::parseXlsx(*x);
    ASSERT_TRUE(rows) << rows.error().message;
    ASSERT_EQ(rows->size(), s.rows.size() + 1);
    EXPECT_EQ((*rows)[0][1], "From");
    EXPECT_EQ((*rows)[3][6], "150.5");
    EXPECT_EQ((*rows)[4][8], "C1");
}

TEST(IO_01, XlsxFromSpreadsheetProgram) {
    // tools/make_test_xlsx.py: dynamic Huffman blocks, sheet found through the workbook relationships, shared,
    // inline and rich-text strings, an empty row and an entity.
    auto rows = table::readRowsFile(fs::path(LVD_TEST_DATA_DIR) / "import" / "wirelist.xlsx");
    ASSERT_TRUE(rows) << rows.error().message;
    ASSERT_EQ(rows->size(), 4u);
    EXPECT_EQ((*rows)[0], (std::vector<std::string>{"Wire", "From", "To", "Colour", "Length (mm)", "Signal"}));
    EXPECT_EQ((*rows)[1][4], "460.5");
    EXPECT_TRUE((*rows)[2].empty());
    EXPECT_EQ((*rows)[3][5], "SPARE & 1");
    EXPECT_EQ((*rows)[3][3], "");  // no colour cell
    // And the import plan built from it.
    auto data = *rows;
    const exchange::ColumnMap m = exchange::guessColumns(data.front());
    data.erase(data.begin());
    const exchange::ImportPlan plan = exchange::planImport(demo(), data, m, &library());
    EXPECT_TRUE(plan.errors.empty());
    EXPECT_EQ(plan.changed.size(), 1u);
    EXPECT_EQ(plan.added.size(), 1u);
}

// IO-08: free-form sheets for the connection list: no header row, cell styles and merged ranges in the package;
// a merge that overlaps an earlier one or leaves the sheet is dropped (Excel refuses such files).
TEST(IO_08, XlsxWithStylesAndMerges) {
    table::Sheet s;
    s.name = "Form";
    const table::CellStyle title{.bold = true, .size = 16, .fill = 0xBFBFBF, .border = table::CellStyle::Border::All,
                                 .align = table::CellStyle::Align::Center};
    s.rows = {{table::Cell::empty(), table::Cell::of("Title").styled(title), table::Cell::empty().styled(title)},
              {table::Cell::of("a"), table::Cell::num(2.5, 1), table::Cell::of("c")}};
    s.merges = {{0, 1, 0, 2}, {0, 2, 1, 2}, {0, 0, 5, 0}};
    auto x = table::toXlsx({s});
    ASSERT_TRUE(x) << x.error().message;
    auto rows = table::parseXlsx(*x);
    ASSERT_TRUE(rows) << rows.error().message;
    ASSERT_EQ(rows->size(), 2u);  // no header row
    EXPECT_EQ((*rows)[0][1], "Title");
    EXPECT_EQ((*rows)[1][1], "2.5");
    auto zip = table::ZipReader::open(*x);
    ASSERT_TRUE(zip);
    auto text = [&](const char* name) {
        const table::ZipReadEntry* e = zip->find(name);
        if (!e) return std::string();
        auto b = zip->read(*e);
        return b ? std::string(b->begin(), b->end()) : std::string();
    };
    const std::string sheet = text("xl/worksheets/sheet1.xml"), styles = text("xl/styles.xml");
    EXPECT_NE(sheet.find("<mergeCells count=\"1\"><mergeCell ref=\"B1:C1\"/></mergeCells>"), std::string::npos);
    EXPECT_EQ(sheet.find("state=\"frozen\""), std::string::npos);
    EXPECT_NE(styles.find("<fgColor rgb=\"FFBFBFBF\"/>"), std::string::npos);
    EXPECT_NE(styles.find("<b/><sz val=\"16\"/>"), std::string::npos);
    EXPECT_NE(styles.find("horizontal=\"center\""), std::string::npos);
    // CSV of a free-form sheet: no header line, the widest row sets the columns.
    EXPECT_EQ(table::toCsv(s), ",Title,\r\na,2.5,c\r\n");
}

// IO-08: the connection list of the demo: connector list with part numbers, one row per wire in the wire's
// direction, the shielded pair with its polarity and colours, and the free pins of the "from" connectors as N.C.
// rows.
TEST(IO_08, ConnectionListOfTheDemo) {
    const core::Harness h = demo();
    const auto sheets = exchange::connectionListSheets(h, &library(), {}, {.project = "Demo"});
    ASSERT_EQ(sheets.size(), 2u);
    EXPECT_EQ(sheets[0].name, "HEADER");
    EXPECT_EQ(sheets[0].rows[13][2].text, "Demo");
    const table::Sheet& c = sheets[1];
    std::size_t head = 0;
    for (std::size_t r = 0; r < c.rows.size(); ++r)
        if (c.rows[r][0].text == "ID") head = r;
    ASSERT_GT(head, 0u);
    EXPECT_EQ(c.rows[2][1].text, "P1");
    EXPECT_EQ(c.rows[2][2].text, "DE-9S");
    int wires = 0, spares = 0;
    bool pos = false, neg = false;
    for (std::size_t r = head + 1; r < c.rows.size(); ++r) {
        const auto& row = c.rows[r];
        if (row[11].text == "N.C.") {
            ++spares;
            EXPECT_TRUE(row[3].text == "P1" || row[3].text == "P2");  // both start wires in the demo
            EXPECT_TRUE(row[7].text.empty());
            continue;
        }
        ++wires;
        if (row[11].text == "RS422_TX+") {
            pos = row[4].text == "Pos." && row[2].text.ends_with("TW") && row[10].text == "WH (+) / BU (-)";
            EXPECT_EQ(row[3].text + "." + row[5].text, "P1.2");
            EXPECT_EQ(row[8].text + "." + row[7].text, "P2.2");
        }
        if (row[11].text == "RS422_TX-") neg = row[9].text == "Neg.";
    }
    EXPECT_EQ(wires, static_cast<int>(h.wires.size()));
    EXPECT_GT(spares, 0);
    EXPECT_TRUE(pos);
    EXPECT_TRUE(neg);
    // Without the free pins.
    const auto lean = exchange::connectionListSheets(h, &library(), {}, {.unusedPins = false});
    EXPECT_EQ(lean[1].rows.size(), c.rows.size() - static_cast<std::size_t>(spares));
}

TEST(IO_07, CorruptZipIsRejected) {
    auto x = table::toXlsx({bom::toSheet(bom::derive(demo(), library()))});
    ASSERT_TRUE(x);
    std::vector<std::uint8_t> bad = *x;
    for (std::size_t i = 60; i < bad.size() / 2; i += 37) bad[i] ^= 0x5A;  // damage compressed data
    EXPECT_FALSE(table::parseXlsx(bad));
    std::vector<std::uint8_t> cut(x->begin(), x->begin() + static_cast<std::ptrdiff_t>(x->size() / 2));
    EXPECT_FALSE(table::parseXlsx(cut));
    for (std::size_t n = 0; n < 64; ++n) EXPECT_FALSE(table::parseXlsx(std::vector<std::uint8_t>(n, 0x50)));
}

TEST(IO_02, WireListExportImportRoundTrip) {
    const core::Harness h = demo();
    const table::Sheet s = exchange::wireListSheet(h, &library());
    ASSERT_EQ(s.rows.size(), h.wires.size());
    auto rows = table::parseCsv(table::toCsv(s));
    ASSERT_TRUE(rows);
    const exchange::ColumnMap map = exchange::guessColumns(rows->front());
    EXPECT_EQ(map.name, 0);
    EXPECT_EQ(map.from, 1);
    EXPECT_EQ(map.to, 2);
    EXPECT_EQ(map.color, 5);
    EXPECT_EQ(map.length, 6);
    rows->erase(rows->begin());
    // Re-importing the export changes nothing.
    const exchange::ImportPlan plan = exchange::planImport(h, *rows, map, &library());
    EXPECT_TRUE(plan.errors.empty()) << plan.errors.front().message;
    EXPECT_TRUE(plan.empty());
    EXPECT_EQ(plan.unchanged, static_cast<int>(h.wires.size()));
}

TEST(IO_01, ImportPlanAddsChangesAndCreatesConnectors) {
    const core::Harness h = demo();
    const std::vector<std::vector<std::string>> rows = {
        {"W1", "P1.1", "P2.1", "RD", "460,5"},  // changed length
        {"", "P3.1", "P2.4", "GN", "300"},      // new wire, new connector P3
        {"W9", "P1.2", "nowhere", "", ""},      // rejected
        {"W10", "P3.2", "SP1", "BK", "12"},     // P3 now exists
    };
    exchange::ColumnMap m;
    m.name = 0;
    m.from = 1;
    m.to = 2;
    m.color = 3;
    m.length = 4;
    const exchange::ImportPlan plan = exchange::planImport(h, rows, m, &library());
    ASSERT_EQ(plan.errors.size(), 1u);
    EXPECT_EQ(plan.errors[0].row, 3);
    ASSERT_EQ(plan.newConnectors.size(), 1u);
    EXPECT_EQ(plan.newConnectors[0].refdes, "P3");
    ASSERT_EQ(plan.changed.size(), 1u);
    EXPECT_DOUBLE_EQ(plan.changed[0].second.length, 460.5);
    ASSERT_EQ(plan.added.size(), 2u);
    EXPECT_EQ(plan.added[0].name, "W4");  // next free name
    core::HarnessDocument doc(h);
    exchange::applyImport(doc, plan);
    EXPECT_EQ(doc.harness().wires.size(), h.wires.size() + 2);
    EXPECT_EQ(core::endpointText(doc.harness(), doc.harness().wires.back().from), "P3.2");
    doc.undo();
    EXPECT_EQ(doc.harness(), h);
}

TEST(DRW_05, CutListWithStripLengthsAndTools) {
    core::Harness h = demo();
    h.connectors[0].cavities.push_back({"1", {"", "M39029/63-368"}, core::CavityTreatment::Wired, {}});
    const table::Sheet s = exchange::cutListSheet(h, &library());
    ASSERT_EQ(s.headers.size(), 13u);
    std::vector<std::string> names;
    for (const auto& r : s.rows) names.push_back(r[0].display());
    // The cable first (natural order C1 < W1), its cores indented under it.
    EXPECT_EQ(names, (std::vector<std::string>{"C1", "  C1.1", "  C1.2", "W1", "W2", "W3"}));
    EXPECT_EQ(s.rows[0][4].display(), "450");  // jacket = longest core
    const auto& w1 = s.rows[3];
    EXPECT_EQ(w1[1].display(), "M22759/32-22-2");
    EXPECT_EQ(w1[5].display(), "P1.1");
    EXPECT_EQ(w1[6].display(), "3.2");
    EXPECT_EQ(w1[7].display(), "M39029/63-368");
    EXPECT_EQ(w1[8].display(), "M22520/2-01 + M22520/2-08");
    EXPECT_EQ(w1[9].display(), "P2.1");
    EXPECT_EQ(w1[11].display(), "");  // no contact assigned at P2.1
    EXPECT_EQ(s.rows[4][9].display(), "SP1");
}

TEST(DRW_06, PinoutListsEveryCavity) {
    const core::Harness h = demo();
    const auto sheets = exchange::pinoutSheets(h, &library());
    ASSERT_EQ(sheets.size(), 2u);
    const table::Sheet& p1 = sheets[0];
    EXPECT_EQ(p1.name, "P1  DE-9S");
    ASSERT_EQ(p1.rows.size(), 9u);  // DE-9: every cavity once, none with two wires
    auto row = [&](const std::string& cav) {
        for (const auto& r : p1.rows)
            if (r[0].display() == cav) return r;
        return std::vector<table::Cell>{};
    };
    EXPECT_EQ(row("1")[1].display(), "W1");
    EXPECT_EQ(row("1")[6].display(), "P2.1");
    EXPECT_EQ(row("2")[2].display(), "RS422_TX+");
    EXPECT_EQ(row("4")[7].display(), "spare");
    EXPECT_EQ(row("5")[1].display(), "C1 shield");
    EXPECT_EQ(row("9")[7].display(), "empty");
    EXPECT_EQ(p1.rows[0][0].display(), "1");  // definition order
    EXPECT_EQ(sheets[1].rows.size(), 15u);
    // Without a library the used cavities are still listed.
    EXPECT_EQ(exchange::pinoutSheets(h, nullptr)[0].rows.size(), 6u);  // 1, 2, 3, 5, 6, 9
}

TEST(DRW_08, DxfWriterNumbersTextAndStructure) {
    EXPECT_EQ(draw::dxfNumber(1.5), "1.5");
    EXPECT_EQ(draw::dxfNumber(-0.00001), "0");
    EXPECT_EQ(draw::dxfNumber(2.0), "2");
    EXPECT_EQ(draw::dxfNumber(0.12345), "0.1235");
    // UTF-8 to Windows-1252: Latin-1 kept, others replaced, control characters blanked.
    EXPECT_EQ(draw::toCp1252("\xC3\x98 6 mm"), std::string("\xD8 6 mm"));
    EXPECT_EQ(draw::toCp1252("a\nb\xE2\x82\xAC\xE2\x9C\x93"), std::string("a b\x80?"));
    EXPECT_EQ(draw::toCp1252("\xC3"), "?");  // truncated sequence
    draw::DxfWriter w;
    w.layer("BOARD", 1);
    w.line("BOARD", {0, 0}, {10, 0});
    w.polyline("X", {{0, 0}, {1, 0}, {1, 1}}, true);
    w.text("TEXT", {1, 2}, 2.5, "P1", 90);
    w.text("TEXT", {1, 2}, 2.5, "   ");  // blank: not written
    EXPECT_EQ(w.entityCount(), 3u);
    const std::string s = w.finish();
    EXPECT_NE(s.find("ANSI_1252"), std::string::npos);
    EXPECT_NE(s.find("2\r\nX\r\n"), std::string::npos);  // layer declared on first use
    EXPECT_NE(s.find("50\r\n90\r\n"), std::string::npos);
    EXPECT_NE(s.find("SEQEND"), std::string::npos);
    EXPECT_EQ(s.substr(s.size() - 5), "EOF\r\n");
}
// ---- NET-04 pin names from a spreadsheet ----------------------------------------------------------------------

TEST(NET_04, PinDirectionsFromText) {
    using D = core::PinDirection;
    EXPECT_EQ(exchange::parsePinDirection("in"), D::In);
    EXPECT_EQ(exchange::parsePinDirection(" Output "), D::Out);
    EXPECT_EQ(exchange::parsePinDirection("I/O"), D::InOut);
    EXPECT_EQ(exchange::parsePinDirection("bidir"), D::InOut);
    EXPECT_EQ(exchange::parsePinDirection(""), D::Passive);
    EXPECT_EQ(exchange::parsePinDirection("GND"), D::Passive);
    EXPECT_FALSE(exchange::parsePinDirection("sometimes"));
}

TEST(NET_04, PinColumnsAreGuessedAndPinsMatched) {
    const std::vector<std::vector<std::string>> rows = {
        {"Pin-out of J1"},
        {},
        {"Pin", "Pin Name", "Dir", "Notes"},
        {"1.0", "CAN_H", "I/O", ""},
        {"2", "CAN_L", "inout", ""},
        {"a", "28V", "in", ""},  // the connector has "A": case-insensitive
        {"99", "SPARE", "", ""},  // not on the connector
        {"3", "GND", "maybe", ""},
        {"", "no cavity", "", ""},
    };
    const exchange::PinColumns c = exchange::guessPinColumns(rows);
    EXPECT_EQ(c.headerRow, 2);
    EXPECT_EQ(c.cavity, 0);
    EXPECT_EQ(c.name, 1);  // "Pin Name" is the name, not the cavity
    EXPECT_EQ(c.direction, 2);
    const auto r = exchange::readPinNames(rows, c, c.headerRow + 1, {"1", "2", "3", "A"});
    ASSERT_EQ(r.pins.size(), 4u);
    EXPECT_EQ(r.pins[0].cavity, "1");
    EXPECT_EQ(r.pins[0].direction, core::PinDirection::InOut);
    EXPECT_EQ(r.pins[2].cavity, "A");
    EXPECT_EQ(r.pins[2].name, "28V");
    EXPECT_EQ(r.pins[3].direction, core::PinDirection::Passive);
    EXPECT_EQ(r.unknownCavities, std::vector<std::string>{"99"});
    ASSERT_EQ(r.badDirections.size(), 1u);
    EXPECT_EQ(r.badDirections[0], "row 8: maybe");

    // Applied to the cavity settings: other settings stay, all-default ones go.
    std::vector<core::CavityUse> uses = {{"1", {"", "M39029/63-368"}, core::CavityTreatment::Wired, {}}, {"9", {}, core::CavityTreatment::Plug, {}}};
    auto out = exchange::withPinNames(uses, r.pins);
    ASSERT_EQ(out.size(), 5u);  // 1 (contact kept), 9 (plug), then 2, 3 and A
    EXPECT_EQ(out[0].name, "CAN_H");
    EXPECT_EQ(out[0].contact.mpn, "M39029/63-368");
    EXPECT_EQ(out[1].treatment, core::CavityTreatment::Plug);
    out = exchange::withPinNames(out, {{"2", "", core::PinDirection::Passive}, {"1", "", core::PinDirection::Passive}});
    EXPECT_EQ(out.size(), 4u);  // 2 is all default again and goes; 1 keeps its contact
}

TEST(NET_04, EveryWorksheetOfAWorkbook) {
    table::Sheet a, b;
    a.name = "Notes";
    a.headers = {"Text"};
    a.rows = {{table::Cell::of("nothing here")}};
    b.name = "J1 pins";
    b.headers = {"Pin", "Signal"};
    b.rows = {{table::Cell::num(1), table::Cell::of("CAN_H")}, {table::Cell::num(2), table::Cell::of("CAN_L")}};
    auto bytes = table::toXlsx({a, b});
    ASSERT_TRUE(bytes);
    auto sheets = table::parseXlsxSheets(*bytes);
    ASSERT_TRUE(sheets) << sheets.error().message;
    ASSERT_EQ(sheets->size(), 2u);
    EXPECT_EQ((*sheets)[1].name, "J1 pins");
    ASSERT_EQ((*sheets)[1].rows.size(), 3u);
    EXPECT_EQ((*sheets)[1].rows[2][1], "CAN_L");
    // The first-sheet reader still reads the first one.
    auto first = table::parseXlsx(*bytes);
    ASSERT_TRUE(first);
    EXPECT_EQ((*first)[0][0], "Text");
}