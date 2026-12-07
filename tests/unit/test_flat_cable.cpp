// SPDX-License-Identifier: Apache-2.0
// Flat (ribbon) cables on IDC connectors, with connectors along the cable (SPEC NET-22..24, CHK-13, DRW-10).

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <set>
#include <string>

#include "bom/bom.h"
#include "checks/checks.h"
#include "core/document.h"
#include "core/harness_io.h"
#include "core/ops.h"
#include "core/validate.h"
#include "exchange/production.h"
#include "lib/flat_cable.h"
#include "lib/library.h"

using namespace lvd;

namespace {

const lib::Library& library() {
    static const lib::Library* l = [] {
        auto* x = new lib::Library;
        const lib::LibraryRoot roots[] = {{lib::Layer::Builtin, LVD_BUILTIN_LIBRARY_DIR}};
        x->load(roots);
        return x;
    }();
    return *l;
}

core::Id connector(core::HarnessDocument& doc, const std::string& refdes, const std::string& part) {
    core::Connector c;
    c.refdes = refdes;
    c.part = {"", part};
    return core::ops::addConnector(doc, c);
}

int count(const std::vector<core::Issue>& issues, const std::string& code, const std::string& text = {}) {
    return static_cast<int>(std::count_if(issues.begin(), issues.end(), [&](const core::Issue& i) {
        return i.code == code && i.message.find(text) != std::string::npos;
    }));
}

// Three 10-way IDC sockets in a row and a 10-conductor flat cable through them.
struct Chain {
    core::HarnessDocument doc{[] {
        core::Harness h;
        h.id = "flat-test";
        return h;
    }()};
    core::Id j1, j2, j3, cable;
    Chain() {
        j1 = connector(doc, "J1", "GEN-IDC-2X5-2.54-S");
        j2 = connector(doc, "J2", "GEN-IDC-2X5-2.54-S");
        j3 = connector(doc, "J3", "GEN-IDC-2X5-2.54-S");
        auto spec = lib::flatCableSpec(doc.harness(), library(), {"", "GEN-FC-1.27-10"}, {j1, j2, j3});
        EXPECT_TRUE(spec) << (spec ? "" : spec.error().message);
        if (!spec) return;
        auto r = core::ops::setFlatCable(doc, *spec);
        EXPECT_TRUE(r) << (r ? "" : r.error().message);
        if (r) cable = *r;
    }
    const core::Cable& flat() const { return *core::findById(doc.harness().cables, cable); }
};

}  // namespace

TEST(LIB_13, FlatCableAndIdcGenerators) {
    auto fc = library().find("GEN-FC-1.27-40");
    ASSERT_TRUE(fc) << fc.error().message;
    EXPECT_TRUE(lib::isFlatCable(*fc));
    EXPECT_EQ(fc->attributes.num("conductors", 0), 40.0);
    EXPECT_DOUBLE_EQ(fc->attributes.num("pitch_mm", 0), 1.27);
    EXPECT_DOUBLE_EQ(fc->attributes.num("width_mm", 0), 50.8);
    EXPECT_EQ(fc->attributes.find("core_colors")->items()[0].str(), "GY/RD");  // conductor 1 marked
    auto rainbow = library().find("GEN-FC-0.635-68-R");
    ASSERT_TRUE(rainbow);
    EXPECT_EQ(rainbow->attributes.find("core_colors")->items()[10].str(), "BN");  // the 10 colours repeat
    EXPECT_FALSE(library().find("GEN-FC-1.27-1"));
    EXPECT_FALSE(library().find("GEN-FC-1.30-10"));
    EXPECT_FALSE(library().find("GEN-FC-1.27-010"));

    // Two rows: contacts zig-zag, conductor n on contact n, cable pitch half the contact pitch (DIN 41651).
    auto idc = library().find("GEN-IDC-2X5-2.54-P");
    ASSERT_TRUE(idc && idc->connector);
    EXPECT_DOUBLE_EQ(idc->attributes.num("cable_pitch_mm", 0), 1.27);
    const lib::ConnectorDef& d = *idc->connector;
    EXPECT_NEAR(d.cavity("1")->x, d.cavity("2")->x, 1e-9);
    EXPECT_NEAR(d.cavity("1")->y - d.cavity("2")->y, 2.54, 1e-9);
    EXPECT_NEAR(d.cavity("3")->x - d.cavity("1")->x, 2.54, 1e-9);
    EXPECT_EQ(lib::conductorMap(*idc), (std::vector<std::string>{"1", "2", "3", "4", "5", "6", "7", "8", "9", "10"}));
    auto single = library().find("GEN-IDC-1X8-2.00-S");
    ASSERT_TRUE(single);
    EXPECT_DOUBLE_EQ(single->attributes.num("cable_pitch_mm", 0), 2.00);
    // D-Sub IDC (MIL-DTL-24308/27, /28): the conductors alternate between the two rows.
    auto dsub = library().find("DE-9S-IDC");
    ASSERT_TRUE(dsub && dsub->connector);
    EXPECT_EQ(lib::conductorMap(*dsub), (std::vector<std::string>{"1", "6", "2", "7", "3", "8", "4", "9", "5"}));
    EXPECT_EQ(dsub->connector->shell, "E");
    EXPECT_TRUE(library().find("DC-37P-IDC"));
    EXPECT_FALSE(library().find("DD-50P-IDC"));  // shells E to C only
}

TEST(NET_24, AFlatCableRunsThroughItsConnectorsHopByHop) {
    Chain c;
    ASSERT_FALSE(c.cable.empty());
    const core::Cable& f = c.flat();
    EXPECT_EQ(f.kind, core::CableKind::Flat);
    EXPECT_EQ(f.name, "FC1");
    ASSERT_EQ(f.stops.size(), 3u);
    ASSERT_EQ(f.cores.size(), 20u);  // 10 conductors x 2 spans
    const core::Wire* first = core::findById(c.doc.harness().wires, f.cores[0]);
    const core::Wire* second = core::findById(c.doc.harness().wires, f.cores[10]);
    ASSERT_TRUE(first && second);
    EXPECT_EQ(first->name, "FC1.1");
    EXPECT_EQ(second->name, "FC1.1-2");
    EXPECT_EQ(first->from, core::Endpoint::atCavity(c.j1, "1"));
    EXPECT_EQ(first->to, core::Endpoint::atCavity(c.j2, "1"));
    EXPECT_EQ(second->from, core::Endpoint::atCavity(c.j2, "1"));
    EXPECT_EQ(second->to, core::Endpoint::atCavity(c.j3, "1"));
    EXPECT_EQ(first->color, "GY/RD");
    EXPECT_EQ(first->lengthMode, core::LengthMode::Auto);
    ASSERT_TRUE(first->gauge);
    EXPECT_EQ(*first->gauge, 28.0);
    for (const core::Issue& i : core::validate(c.doc.harness())) ADD_FAILURE() << i.message;
    // One undo step.
    c.doc.undo();
    EXPECT_TRUE(c.doc.harness().cables.empty());
    EXPECT_TRUE(c.doc.harness().wires.empty());
    c.doc.redo();
    EXPECT_EQ(c.doc.harness().wires.size(), 20u);

    // Terminated again without the middle connector: the first span keeps its wires (same ids), the second goes.
    const core::Id keep = c.flat().cores[3];
    auto spec = lib::flatCableSpec(c.doc.harness(), library(), {"", "GEN-FC-1.27-10"}, {c.j1, c.j3}, c.cable);
    ASSERT_TRUE(spec);
    ASSERT_TRUE(core::ops::setFlatCable(c.doc, *spec));
    EXPECT_EQ(c.doc.harness().cables.size(), 1u);
    EXPECT_EQ(c.flat().cores.size(), 10u);
    EXPECT_EQ(c.flat().cores[3], keep);
    EXPECT_EQ(core::findById(c.doc.harness().wires, keep)->to, core::Endpoint::atCavity(c.j3, "4"));
    EXPECT_EQ(c.doc.harness().wires.size(), 10u);
    EXPECT_TRUE(core::validate(c.doc.harness()).empty());
}

TEST(NET_22, FlatCableFilesAndValidation) {
    Chain c;
    ASSERT_FALSE(c.cable.empty());
    // Written with its stops, read back the same.
    const std::string text = core::writeHarness(c.doc.harness());
    EXPECT_NE(text.find("\"kind\": \"flat\""), std::string::npos);
    EXPECT_NE(text.find("\"stops\""), std::string::npos);
    auto back = core::readHarness(text);
    ASSERT_TRUE(back) << back.error().message;
    EXPECT_EQ(*back, c.doc.harness());
    // Hostile files: a flat cable with one stop, cores that do not split into its spans, a span off its stops.
    core::Harness h = c.doc.harness();
    h.cables[0].stops.pop_back();
    EXPECT_FALSE(core::validate(h).empty());
    h = c.doc.harness();
    h.cables[0].cores.pop_back();
    EXPECT_FALSE(core::validate(h).empty());
    h = c.doc.harness();
    for (core::Wire& w : h.wires)
        if (w.id == h.cables[0].cores[12]) w.to = core::Endpoint::atCavity(c.j1, "3");
    EXPECT_FALSE(core::validate(h).empty());
    h = c.doc.harness();
    h.cables[0].kind = core::CableKind::Multicore;  // stops on another cable
    EXPECT_FALSE(core::validate(h).empty());
    // Refused operations.
    core::ops::FlatCableSpec bad;
    bad.stops = {c.j1};
    EXPECT_FALSE(core::ops::setFlatCable(c.doc, bad));
    bad.stops = {c.j1, c.j1};
    bad.cavities = {{"1"}, {"1"}};
    EXPECT_FALSE(core::ops::setFlatCable(c.doc, bad));  // the same connector twice
    bad.stops = {c.j1, c.j2};
    bad.cavities = {{"1", "1"}, {"1", "2"}};
    EXPECT_FALSE(core::ops::setFlatCable(c.doc, bad));  // two conductors on one cavity
    // The library side: not a flat cable, a connector without a conductor map, too few positions.
    EXPECT_FALSE(lib::flatCableSpec(c.doc.harness(), library(), {"", "GEN-WIRE-22AWG-PTFE-C2T-WH"}, {c.j1, c.j2}));
    const core::Id plain = connector(c.doc, "P1", "DE-9P");
    EXPECT_FALSE(lib::flatCableSpec(c.doc.harness(), library(), {"", "GEN-FC-1.27-10"}, {c.j1, plain}));
    EXPECT_FALSE(lib::flatCableSpec(c.doc.harness(), library(), {"", "GEN-FC-1.27-20"}, {c.j1, c.j2}));
}

TEST(CHK_13, FlatCableAgainstItsConnectors) {
    Chain c;
    ASSERT_FALSE(c.cable.empty());
    auto issues = checks::run(c.doc.harness(), library());
    EXPECT_EQ(count(issues, "CHK-13"), 0);
    // CHK-03: the conductor passing through J2 is one conductor in each contact.
    EXPECT_EQ(count(issues, "CHK-03"), 0);
    // A connector for another cable pitch.
    core::Connector j2 = *core::findById(c.doc.harness().connectors, c.j2);
    j2.part = {"", "GEN-IDC-2X5-2.00-S"};
    ASSERT_TRUE(core::ops::updateConnector(c.doc, j2));
    EXPECT_EQ(count(checks::run(c.doc.harness(), library()), "CHK-13", "has a 1.27 mm pitch; J2"), 1);
    c.doc.undo();
    // A larger connector: positions left free.
    j2.part = {"", "GEN-IDC-2X10-2.54-S"};
    ASSERT_TRUE(core::ops::updateConnector(c.doc, j2));
    EXPECT_EQ(count(checks::run(c.doc.harness(), library()), "CHK-13", "uses 10 of the 20 positions of J2"), 1);
    c.doc.undo();
    // Conductors that do not follow the connector's map (cable turned over at J3).
    core::Harness h = c.doc.harness();
    for (core::Wire& w : h.wires)
        for (std::size_t k = 0; k < 10; ++k)
            if (w.id == h.cables[0].cores[10 + k]) w.to = core::Endpoint::atCavity(c.j3, std::to_string(10 - k));
    EXPECT_EQ(count(checks::run(h, library()), "CHK-13", "pin 1 side reversed"), 1);
}

TEST(DRW_10, FlatCableInTheBomAndTheCutList) {
    Chain c;
    ASSERT_FALSE(c.cable.empty());
    core::Harness h = c.doc.harness();
    // Spans of 300 and 450 mm.
    for (core::Wire& w : h.wires) {
        const auto at = std::find(h.cables[0].cores.begin(), h.cables[0].cores.end(), w.id) - h.cables[0].cores.begin();
        w.length = at < 10 ? 300.0 : 450.0;
    }
    EXPECT_EQ(core::flatCableStations(h, h.cables[0]), (std::vector<double>{0.0, 300.0, 750.0}));
    bom::Options exact;
    exact.scrapPercent = 0;
    exact.lengthStepMetres = 0.001;
    const bom::Bom b = bom::derive(h, library(), exact);
    const auto line = std::find_if(b.lines.begin(), b.lines.end(), [](const bom::Line& l) { return l.partNumber == "GEN-FC-1.27-10"; });
    ASSERT_NE(line, b.lines.end());
    EXPECT_NEAR(line->quantity, 0.75, 1e-9);  // metres: the two spans
    EXPECT_EQ(line->unit, "m");
    const table::Sheet cut = exchange::cutListSheet(h, &library());
    int flatRows = 0, coreRows = 0;
    for (const auto& row : cut.rows) {
        if (row[0].text == "FC1") {
            ++flatRows;
            EXPECT_EQ(row[5].text, "IDC J1 0 / J2 300 / J3 750 mm");
        }
        if (row[0].text.find("FC1.") != std::string::npos) ++coreRows;
    }
    EXPECT_EQ(flatRows, 1);
    EXPECT_EQ(coreRows, 0);  // mass terminated: no line per conductor
}

TEST(LIB_08f, ScsiConnectorsAndTheirHoods) {
    // Families: ways and contact pitch; two rows, the second numbered after the first.
    struct Case {
        const char* pn;
        std::size_t ways;
        double pitch;
    };
    for (const Case& k : {Case{"GEN-SCSI-C50-P", 50, 2.16}, Case{"GEN-SCSI-HD50-P", 50, 1.27}, Case{"GEN-SCSI-HD68-P", 68, 1.27},
                          Case{"GEN-SCSI-VHDCI68-P", 68, 0.8}}) {
        auto p = library().find(k.pn);
        ASSERT_TRUE(p && p->connector) << k.pn;
        ASSERT_EQ(p->connector->cavities.size(), k.ways) << k.pn;
        const lib::ConnectorDef& d = *p->connector;
        EXPECT_NEAR(d.cavity("2")->x - d.cavity("1")->x, k.pitch, 2e-3) << k.pn;          // left to right on the pin face
        EXPECT_GT(d.cavity("1")->y, d.cavity(std::to_string(k.ways / 2 + 1))->y) << k.pn;  // row 2 below row 1
        EXPECT_TRUE(lib::conductorMap(*p).empty()) << k.pn;                               // not for flat cable
        EXPECT_FALSE(p->attributes.find("signal_names")) << k.pn;                         // physical only
    }
    // IDC versions: the conductors alternate between the rows.
    auto idc = library().find("GEN-SCSI-HD50-IDC-S");
    ASSERT_TRUE(idc);
    const auto map = lib::conductorMap(*idc);
    ASSERT_EQ(map.size(), 50u);
    EXPECT_EQ(map[0], "1");
    EXPECT_EQ(map[1], "26");
    EXPECT_EQ(map[2], "2");
    EXPECT_DOUBLE_EQ(idc->attributes.num("cable_pitch_mm", 0), 0.635);
    EXPECT_EQ(idc->connector->shell, "HD50");  // takes the hood of its family

    // A 50-conductor 0.635 mm flat cable between two of them, with the right hood on one and a wrong one on the other.
    core::Harness start;
    start.id = "scsi-test";
    core::HarnessDocument doc(std::move(start));
    const core::Id a = connector(doc, "J1", "GEN-SCSI-HD50-IDC-S");
    const core::Id b = connector(doc, "J2", "GEN-SCSI-HD50-IDC-S");
    auto spec = lib::flatCableSpec(doc.harness(), library(), {"", "GEN-FC-0.635-50"}, {a, b});
    ASSERT_TRUE(spec) << spec.error().message;
    ASSERT_TRUE(core::ops::setFlatCable(doc, *spec));
    core::Connector j1 = *core::findById(doc.harness().connectors, a);
    j1.accessories = {{"", "GEN-SHOOD-HD50-S-M"}};
    ASSERT_TRUE(core::ops::updateConnector(doc, j1));
    core::Connector j2 = *core::findById(doc.harness().connectors, b);
    j2.accessories = {{"", "GEN-SHOOD-HD68-90T-M"}};
    ASSERT_TRUE(core::ops::updateConnector(doc, j2));
    const auto issues = checks::run(doc.harness(), library());
    EXPECT_EQ(count(issues, "CHK-13"), 0);
    EXPECT_EQ(count(issues, "CHK-12", "is for shell HD68; J2"), 1);
    EXPECT_EQ(count(issues, "CHK-12", "J1"), 0);
    auto hood = library().find("GEN-SHOOD-VHDCI68-90L-M");
    ASSERT_TRUE(hood);
    EXPECT_EQ(hood->kind, lib::PartKind::Backshell);
    EXPECT_EQ(hood->attributes.str("fastening"), "jackscrew");
    EXPECT_FALSE(library().find("GEN-SHOOD-HD80-S-M"));
}

TEST(NET_24, DeletingAConnectorOfAFlatCableTerminatesItAgain) {
    Chain c;
    ASSERT_FALSE(c.cable.empty());
    const std::size_t undo = c.doc.undoCount();
    // The middle connector goes: the cable runs from J1 to J3, the same cavities at both, in one undo step.
    ASSERT_TRUE(core::ops::removeConnector(c.doc, c.j2));
    EXPECT_EQ(c.doc.undoCount(), undo + 1);
    ASSERT_EQ(c.doc.harness().cables.size(), 1u);
    EXPECT_EQ(c.flat().stops, (std::vector<core::Id>{c.j1, c.j3}));
    ASSERT_EQ(c.flat().cores.size(), 10u);
    const core::Wire* w = core::findById(c.doc.harness().wires, c.flat().cores[4]);
    ASSERT_TRUE(w);
    EXPECT_EQ(w->from, core::Endpoint::atCavity(c.j1, "5"));
    EXPECT_EQ(w->to, core::Endpoint::atCavity(c.j3, "5"));
    EXPECT_EQ(c.doc.harness().wires.size(), 10u);
    for (const core::Issue& i : core::validate(c.doc.harness())) ADD_FAILURE() << i.message;
    // With two connectors left, deleting one removes the cable and its conductors.
    ASSERT_TRUE(core::ops::removeConnector(c.doc, c.j3));
    EXPECT_TRUE(c.doc.harness().cables.empty());
    EXPECT_TRUE(c.doc.harness().wires.empty());
    c.doc.undo();
    c.doc.undo();
    EXPECT_EQ(c.flat().stops.size(), 3u);
    EXPECT_EQ(c.doc.harness().wires.size(), 20u);
}
