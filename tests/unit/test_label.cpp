// SPDX-License-Identifier: Apache-2.0
// Labels: rules, positions, printer data, serial numbers, barcodes (LBL-01..07).
#include <gtest/gtest.h>

#include <filesystem>

#include "bom/bom.h"
#include "core/harness_io.h"
#include "core/uuid.h"
#include "core/validate.h"
#include "formboard/formboard.h"
#include "label/barcode.h"
#include "label/label.h"
#include "layout/layout.h"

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

// Demo with rules on, an identification label on B1 and a custom one on B2.
core::Harness labelled() {
    core::Harness h = demo();
    h.labelRules.wireMarker.enabled = true;
    h.labelRules.wireMarker.text = "{wire}-{end}";
    h.labelRules.wireMarker.offset = 30;
    h.labelRules.connectorFlag.enabled = true;
    h.labelRules.connectorFlag.text = "{refdes} {pn}";
    h.labelRules.cage = "A1B2C";
    core::Label id;
    id.id = core::newUuid();
    id.kind = core::LabelKind::Identification;
    id.segment = h.segments[0].id;
    id.position = 150;
    id.text = "{pn} REV {rev}\nS/N {serial} {date} CAGE {cage}";
    id.barcode = core::BarcodeKind::DataMatrix;
    id.barcodeData = "{pn}|{serial}";
    h.labels.push_back(id);
    core::Label c;
    c.id = core::newUuid();
    c.kind = core::LabelKind::Custom;
    c.segment = h.segments[1].id;
    c.position = 75;
    c.text = "DO NOT BEND {unknown}";
    h.labels.push_back(c);
    return h;
}

}  // namespace

TEST(LBL_01, TemplatesExpandFieldsAndReportUnknownOnes) {
    std::vector<std::string> unknown;
    EXPECT_EQ(label::expand("{wire} {{x}} {nope}/{to}", {{"wire", "W1"}, {"to", "P2.1"}}, &unknown), "W1 {x} {nope}/P2.1");
    EXPECT_EQ(unknown, std::vector<std::string>{"nope"});
    EXPECT_EQ(label::expand("open {brace", {}), "open {brace");
}

TEST(LBL_01, MarkersFlagsAndHandPlacedLabels) {
    const core::Harness h = labelled();
    const auto list = label::derive(h, &library(), {"SN0001", "2026-11-25"});
    // 1 identification + 2 flags + 10 marker ends (5 wires, both ends connected) + 1 custom.
    ASSERT_EQ(list.size(), 14u);
    EXPECT_EQ(list[0].kind, label::Kind::Identification);
    EXPECT_EQ(list[0].text, "LVD-W1-001 REV A\nS/N SN0001 2026-11-25 CAGE A1B2C");
    EXPECT_EQ(list[0].barcodeData, "LVD-W1-001|SN0001");
    EXPECT_EQ(list[1].kind, label::Kind::ConnectorFlag);
    EXPECT_EQ(list[1].text, "P1 LVD-W1-001");
    EXPECT_EQ(list[3].kind, label::Kind::WireMarker);
    EXPECT_EQ(list[3].text, "W1-P1.1");
    EXPECT_EQ(list[4].text, "W1-P2.1");
    EXPECT_EQ(list.back().kind, label::Kind::Custom);
    EXPECT_EQ(list.back().unknownFields, std::vector<std::string>{"unknown"});
    // Default sizes without a stock part.
    EXPECT_EQ(list[3].width, 25.0);
    EXPECT_EQ(list[0].height, 20.0);
}

TEST(LBL_05, PositionsAlongTheBundle) {
    const core::Harness h = labelled();
    const auto list = label::derive(h, &library());
    const core::Segment& b1 = h.segments[0];  // P1 (node a) -> N3, 300 mm
    const core::Segment& b2 = h.segments[1];  // N3 -> P2 (node b), 150 mm
    // Flag of P1 at 80 mm from P1 on B1; flag of P2 at 150 - 80 on B2.
    EXPECT_EQ(list[1].segment, b1.id);
    EXPECT_DOUBLE_EQ(list[1].position, 80.0);
    EXPECT_EQ(list[2].segment, b2.id);
    EXPECT_DOUBLE_EQ(list[2].position, 70.0);
    // W1 marker at P1: 30 mm from P1 on B1; at P2: 30 mm from P2 on B2.
    EXPECT_EQ(list[3].segment, b1.id);
    EXPECT_DOUBLE_EQ(list[3].position, 30.0);
    EXPECT_EQ(list[4].segment, b2.id);
    EXPECT_DOUBLE_EQ(list[4].position, 120.0);
    // The splice has no node in the demo: W2 is not routed, its markers are not placed.
    const auto w2 = std::find_if(list.begin(), list.end(), [](const label::Instance& i) { return i.target == "W2 at SP1"; });
    ASSERT_NE(w2, list.end());
    EXPECT_TRUE(w2->segment.empty());
    // Formboard: one mark per place and kind; the markers at P1 are together.
    const formboard::Board b = formboard::build(h, &library());
    const auto atP1 = std::find_if(b.labels.begin(), b.labels.end(), [](const formboard::LabelMark& m) {
        return m.kind == "wire marker" && std::fabs(m.distance - 30.0) < 1e-9 && m.texts.size() > 1;
    });
    ASSERT_NE(atP1, b.labels.end());
    EXPECT_EQ(atP1->texts.size(), 3u);  // W1, C1.1, C1.2 at P1 (W2 is not routed)
    EXPECT_NE(formboard::dxf(b, "W1").find("LABELS"), std::string::npos);
}

TEST(LBL_04, LabelStockIsCountedInTheBom) {
    core::Harness h = labelled();
    h.labelRules.wireMarker.stock = {"", "HS-MARKER-1"};
    h.labelRules.connectorFlag.stock = {"", "FLAG-1"};
    const bom::Bom b = bom::derive(h, library());
    auto line = [&](const std::string& pn) {
        for (const bom::Line& l : b.lines)
            if (l.mpn == pn) return l;
        return bom::Line{};
    };
    EXPECT_EQ(line("HS-MARKER-1").quantity, 10.0);
    EXPECT_EQ(line("HS-MARKER-1").category, bom::Category::Label);
    EXPECT_EQ(line("FLAG-1").quantity, 2.0);
    EXPECT_EQ(line("FLAG-1").refs, (std::vector<std::string>{"P1", "P2"}));
}

TEST(LBL_07, SerialRanges) {
    EXPECT_EQ(*label::serialRange("SN0098", 3), (std::vector<std::string>{"SN0098", "SN0099", "SN0100"}));
    EXPECT_EQ(*label::serialRange("99", 2), (std::vector<std::string>{"99", "100"}));
    EXPECT_EQ(*label::serialRange("LOT", 2), (std::vector<std::string>{"LOT-1", "LOT-2"}));
    EXPECT_FALSE(label::serialRange("SN1", 0));
    EXPECT_FALSE(label::serialRange("SN1", 10001));
}

TEST(LBL_06, PrinterSheetHasOneSetPerSerial) {
    const core::Harness h = labelled();
    const auto serials = label::serialRange("SN0001", 3);
    ASSERT_TRUE(serials);
    const table::Sheet s = label::printerSheet(h, &library(), *serials, "2026-11-25");
    ASSERT_EQ(s.rows.size(), 14u * 3u);
    EXPECT_EQ(s.headers[3], "Text");
    EXPECT_EQ(s.rows[14][0].display(), "SN0002");
    EXPECT_EQ(s.rows[14][4].display(), "datamatrix");
    EXPECT_EQ(s.rows[14][5].display(), "LVD-W1-001|SN0002");
}

TEST(LBL_03, BarcodesEncode) {
    auto c128 = label::encode(core::BarcodeKind::Code128, "LVD-W1-001");
    ASSERT_TRUE(c128) << c128.error().message;
    EXPECT_TRUE(c128->linear());
    EXPECT_GT(c128->width, 60);
    EXPECT_TRUE(c128->dark(0, 0));  // starts with a bar (no quiet zone)
    auto qr = label::encode(core::BarcodeKind::QrCode, "LVD-W1-001|SN0001");
    ASSERT_TRUE(qr) << qr.error().message;
    EXPECT_EQ(qr->width, qr->height);
    EXPECT_GE(qr->width, 21);  // version 1 or more
    EXPECT_TRUE(qr->dark(0, 0) && qr->dark(6, 6));  // finder pattern corner
    auto dm = label::encode(core::BarcodeKind::DataMatrix, "LVD-W1-001");
    ASSERT_TRUE(dm) << dm.error().message;
    EXPECT_GE(dm->width, 10);
    // Bad input fails with a message, never an exception.
    EXPECT_FALSE(label::encode(core::BarcodeKind::Code128, "\xC3\x98 6"));
    EXPECT_FALSE(label::encode(core::BarcodeKind::QrCode, ""));
    EXPECT_FALSE(label::encode(core::BarcodeKind::QrCode, std::string(600, 'x')));
    EXPECT_FALSE(label::encode(core::BarcodeKind::None, "x"));
}

TEST(LBL_01, LabelsRoundTripAndValidate) {
    const core::Harness h = labelled();
    const std::string text = core::writeHarness(h);
    auto back = core::readHarness(text);
    ASSERT_TRUE(back) << back.error().message;
    EXPECT_EQ(*back, h);
    EXPECT_EQ(core::writeHarness(*back), text);
    // Files without labels keep their form (no new keys).
    EXPECT_EQ(core::writeHarness(demo()).find("label"), std::string::npos);
    // Hostile input.
    std::string bad = text;
    bad.replace(bad.find("\"datamatrix\""), 12, "\"pdf417\"");
    EXPECT_FALSE(core::readHarness(bad));
    core::Harness missing = h;
    missing.labels[0].segment = "nope";
    bool found = false;
    for (const core::Issue& i : core::validate(missing)) found = found || i.message.find("missing segment") != std::string::npos;
    EXPECT_TRUE(found);
    // Deleting the segment removes its labels, undoably.
    core::HarnessDocument doc(h);
    ASSERT_TRUE(layout::removeTopologyObjects(doc, {h.segments[0].id}));
    EXPECT_EQ(doc.harness().labels.size(), 1u);
    doc.undo();
    EXPECT_EQ(doc.harness(), h);
}
