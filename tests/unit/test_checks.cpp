// SPDX-License-Identifier: Apache-2.0
// Design checks (CHK-02..04, CHK-08), endpoint text (NET-04), grouped undo (PRJ-08).
#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

#include "checks/checks.h"
#include "core/document.h"
#include "core/harness_io.h"
#include "core/naming.h"
#include "core/ops.h"
#include "core/validate.h"
#include "core/uuid.h"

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
        auto* x = new lib::Library;  // lives for the whole test run
        const lib::LibraryRoot roots[] = {{lib::Layer::Builtin, LVD_BUILTIN_LIBRARY_DIR}};
        x->load(roots);
        return x;
    }();
    return *l;
}

int count(const std::vector<core::Issue>& issues, std::string_view code, core::Severity s) {
    int n = 0;
    for (const core::Issue& i : issues)
        if (i.code == code && i.severity == s) ++n;
    return n;
}

}  // namespace

TEST(CHK_01, DemoHasNoErrors) {
    for (const core::Issue& i : checks::run(demo(), library()))
        EXPECT_NE(i.severity, core::Severity::Error) << i.code << " " << i.message;
}

TEST(CHK_02, GaugeOutsideTheCavityRange) {
    core::Harness h = demo();
    h.wires[0].part = {"m22759_32", "M22759/32-16-2"};  // 16 AWG into size-20 contacts at both ends
    const auto issues = checks::run(h, library());
    EXPECT_EQ(count(issues, "CHK-02", core::Severity::Error), 2);
    EXPECT_EQ(*checks::wireAwg(h, h.wires[0], library()), 16.0);
}

TEST(CHK_02, GaugeChosenFirstAgainstThePart) {  // NET-05
    core::Harness h = demo();
    h.wires[0].part = {"m22759_32", "M22759/32-22-2"};
    h.wires[0].gauge = 22.0;
    EXPECT_EQ(count(checks::run(h, library()), "CHK-02", core::Severity::Warning), 0);
    h.wires[0].gauge = 20.0;
    EXPECT_EQ(count(checks::run(h, library()), "CHK-02", core::Severity::Warning), 1);
    // Gauge only: the AWG comes from the gauge until there is a part.
    h.wires[0].part = {};
    EXPECT_EQ(*checks::wireAwg(h, h.wires[0], library()), 20.0);
    EXPECT_FALSE(checks::partAwg(h, h.wires[0], library()));
}

TEST(CHK_03, SeveralConductorsInOneCavity) {
    core::Harness h = demo();
    h.wires[1].from.cavity = "1";  // W2 joins W1 in P1.1
    EXPECT_EQ(count(checks::run(h, library()), "CHK-03", core::Severity::Warning), 1);
}

TEST(CHK_04, CavityMissingOrDeclaredEmpty) {
    core::Harness h = demo();
    h.wires[0].from.cavity = "12";  // DE-9 has 9 cavities
    EXPECT_EQ(count(checks::run(h, library()), "CHK-04", core::Severity::Error), 1);
    h = demo();
    h.wires[0].from.cavity = "9";  // declared empty
    EXPECT_EQ(count(checks::run(h, library()), "CHK-04", core::Severity::Error), 1);
}

TEST(CHK_08, OpenEndsAndMissingLengths) {
    core::Harness h = demo();
    h.wires[0].to = core::Endpoint::open();
    h.wires[1].length = 0;
    const auto issues = checks::run(h, library());
    EXPECT_EQ(count(issues, "CHK-08", core::Severity::Warning), 2);
}

TEST(LIB_02, UnknownPartsAreReportedOnce) {
    core::Harness h = demo();
    h.wires[0].part = {"", "NOT-A-PART"};
    h.wires[1].part = {"", "NOT-A-PART"};
    EXPECT_EQ(count(checks::run(h, library()), "LIB-02", core::Severity::Warning), 1);
}

TEST(NET_04, EndpointTextRoundTrip) {
    const core::Harness h = demo();
    for (const core::Wire& w : h.wires)
        for (const core::Endpoint* e : {&w.from, &w.to}) {
            auto back = core::parseEndpoint(h, core::endpointText(h, *e));
            ASSERT_TRUE(back);
            EXPECT_EQ(*back, *e);
        }
    EXPECT_TRUE(core::parseEndpoint(h, "  ")->isOpen());
    EXPECT_FALSE(core::parseEndpoint(h, "P1"));      // cavity missing
    EXPECT_FALSE(core::parseEndpoint(h, "P1."));
    EXPECT_FALSE(core::parseEndpoint(h, "X9.1"));
    EXPECT_EQ(core::parseEndpoint(h, " P2 . 12 ")->cavity, "12");
}

TEST(NET_01, NaturalOrder) {
    std::vector<std::string> v = {"10", "2", "A", "1", "b", "W10", "W9", "02"};
    std::sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return core::naturalLess(a, b); });
    EXPECT_EQ(v, (std::vector<std::string>{"1", "02", "2", "10", "A", "b", "W9", "W10"}));
}

TEST(PRJ_08, GroupsMakeOneUndoStep) {
    core::HarnessDocument doc(demo());
    const std::size_t before = doc.undoCount();
    std::vector<core::Id> ids = {doc.harness().connectors[0].id, doc.harness().cables[0].id, doc.harness().wires[0].id};
    EXPECT_EQ(core::ops::removeObjects(doc, ids), 3u);
    EXPECT_EQ(doc.undoCount(), before + 1);
    EXPECT_EQ(doc.harness().wires.size(), 2u);  // W1 and both cable cores gone
    doc.undo();
    EXPECT_EQ(doc.harness(), demo());
}

TEST(NET_01, DiagramPositionsAreSavedAndUndoable) {
    core::HarnessDocument doc(demo());
    const core::Id p1 = doc.harness().connectors[0].id;
    core::ops::moveOnDiagram(doc, {{p1, {120, -40}}});
    EXPECT_EQ(doc.harness().connectors[0].diagram, (core::Point2{120, -40}));
    auto back = core::readHarness(core::writeHarness(doc.harness()));
    ASSERT_TRUE(back);
    EXPECT_EQ(back->connectors[0].diagram, (core::Point2{120, -40}));
    doc.undo();
    EXPECT_FALSE(doc.harness().connectors[0].diagram.has_value());
}

// ---- M2 checks: mating (CHK-05), diameters (CHK-06), part status (CHK-10), waivers (CHK-11) -----------------------

namespace {

// Built-in library plus a company layer with a backshell, a covering and an obsolete accessory.
const lib::Library& companyLibrary() {
    static const lib::Library* l = [] {
        const fs::path dir = fs::temp_directory_path() / ("lvdh_company_" + core::newUuid());
        fs::create_directories(dir);
        std::ofstream(dir / "company.json") << R"({"format": "lvdharness.parts", "version": 1, "parts": [
  {"kind": "backshell", "mpn": "BS-9-SMALL", "description": "test backshell", "attributes": {"cable_entry_mm": 2.0}},
  {"kind": "backshell", "mpn": "BS-9-BIG", "description": "test backshell", "attributes": {"cable_entry_min_mm": 5.0, "cable_entry_mm": 9.0}},
  {"kind": "covering", "mpn": "SLEEVE-3", "description": "test sleeve", "attributes": {"id_min_mm": 1.0, "id_max_mm": 3.0}},
  {"kind": "covering", "mpn": "SLEEVE-5", "description": "test sleeve", "attributes": {"id_min_mm": 1.0, "id_max_mm": 5.0, "wall_mm": 1.0}},
  {"kind": "covering", "mpn": "SLEEVE-20", "description": "test sleeve", "attributes": {"id_min_mm": 12.0, "id_max_mm": 20.0}},
  {"kind": "accessory", "mpn": "OLD-CAP", "description": "test cap", "attributes": {"status": "obsolete"}},
  {"kind": "accessory", "mpn": "NFND-CAP", "description": "test cap", "attributes": {"status": "nfnd"}}
]})";
        auto* x = new lib::Library;
        const lib::LibraryRoot roots[] = {{lib::Layer::Builtin, LVD_BUILTIN_LIBRARY_DIR}, {lib::Layer::Company, dir}};
        x->load(roots);
        return x;
    }();
    return *l;
}

core::Project demoProject() {
    auto p = core::loadProjectFile(fs::path(LVD_TEST_DATA_DIR) / "demo" / "demo.lvdhp");
    EXPECT_TRUE(p);
    return p ? *p : core::Project{};
}

bool has(const std::vector<core::Issue>& issues, std::string_view code, std::string_view text) {
    for (const core::Issue& i : issues)
        if (i.code == code && i.message.find(text) != std::string::npos) return true;
    return false;
}

}  // namespace

TEST(CHK_05, MatingWithTheUnitConnector) {
    const core::Harness h = demo();
    core::Project p = demoProject();
    // The demo mates DE-9S with DE-9P and DA-15S with DA-15P: no mating issue.
    EXPECT_EQ(count(checks::run(h, library(), &p), "CHK-05", core::Severity::Error), 0);
    // Same gender.
    p.units[0].connectors[0].part.mpn = "DE-9S";
    EXPECT_TRUE(has(checks::run(h, library(), &p), "CHK-05", "both have socket contacts"));
    // Other shell and arrangement.
    p.units[0].connectors[0].part.mpn = "DA-15P";
    const auto issues = checks::run(h, library(), &p);
    EXPECT_TRUE(has(issues, "CHK-05", "different shells"));
    EXPECT_TRUE(has(issues, "CHK-05", "different insert arrangements (9 and 15 cavities)"));
    // D38999: polarization key.
    core::Harness d = h;
    d.connectors[0].part = {"d38999", "D38999/26WA35SN"};
    d.connectors[0].cavities.clear();
    p.units[0].connectors[0].part = {"d38999", "D38999/20WA35PA"};
    EXPECT_TRUE(has(checks::run(d, library(), &p), "CHK-05", "different polarization keys (N, A)"));
    p.units[0].connectors[0].part = {"d38999", "D38999/20WA35PN"};
    EXPECT_EQ(count(checks::run(d, library(), &p), "CHK-05", core::Severity::Error), 0);
}

TEST(CHK_12, BackshellAgainstItsConnector) {
    core::Harness h = demo();
    ASSERT_FALSE(h.connectors.empty());
    auto cp = companyLibrary().resolve(h.connectors[0].part);
    ASSERT_TRUE(cp && cp->connector);
    const std::string shell = cp->connector->shell;
    const std::string other = shell == "B" ? "A" : "B";
    // A hood of its own shell: nothing to report.
    h.connectors[0].accessories = {{"", "GEN-DHOOD-" + shell + "-S-P-JS"}};
    EXPECT_FALSE(has(checks::run(h, companyLibrary()), "CHK-12", ""));
    // Another shell: an error naming both.
    h.connectors[0].accessories = {{"", "GEN-DHOOD-" + other + "-90T-M-TS"}};
    EXPECT_TRUE(has(checks::run(h, companyLibrary()), "CHK-12", "is for shell " + other + "; " + h.connectors[0].refdes));
    // Two backshells on one connector.
    h.connectors[0].accessories = {{"", "GEN-DHOOD-" + shell + "-S-P-JS"}, {"", "BS-9-BIG"}};
    const auto issues = checks::run(h, companyLibrary());
    EXPECT_TRUE(has(issues, "CHK-12", "has 2 backshells"));
    // CHK-06: a bundle smaller than the cable clamp is not held.
    EXPECT_TRUE(has(issues, "CHK-06", "is smaller than the cable clamp of BS-9-BIG (5.0 mm)"));
}

TEST(CHK_06, BundleAgainstBackshellAndCovering) {
    core::Harness h = demo();
    // B1 carries W1, W2 and the pair C1: about 2.5 mm, estimated from the gauges.
    h.connectors[0].accessories.push_back({"", "BS-9-SMALL"});
    h.coverings[0].part = {"", "SLEEVE-20"};
    auto issues = checks::run(h, companyLibrary());
    EXPECT_TRUE(has(issues, "CHK-06", "larger than the cable entry of BS-9-SMALL (2.0 mm)"));
    EXPECT_TRUE(has(issues, "CHK-06", "it will be loose"));
    // B1 is 3.6 mm (estimated): too big for a 3 mm sleeve (a warning, as the diameter is an estimate), right for 1..5 mm.
    h.coverings[0].part = {"", "SLEEVE-3"};
    issues = checks::run(h, companyLibrary());
    EXPECT_TRUE(has(issues, "CHK-06", "(3.6 mm, estimated) does not fit in SLEEVE-3 (max 3.0 mm)"));
    EXPECT_EQ(count(issues, "CHK-06", core::Severity::Error), 0);
    h.coverings[0].part = {"", "SLEEVE-5"};
    EXPECT_FALSE(has(checks::run(h, companyLibrary()), "CHK-06", "SLEEVE"));
    // Nested: SLEEVE-5 (wall 1 mm) under a second SLEEVE-5 on the same extent: 3.6 + 2 = 5.6 mm > 5 mm.
    core::Covering outer = h.coverings[0];
    outer.id = core::newUuid();
    h.coverings.push_back(outer);
    issues = checks::run(h, companyLibrary());
    EXPECT_TRUE(has(issues, "CHK-06", "bundle on B1 over SLEEVE-5 (5.6 mm, estimated) does not fit in SLEEVE-5"));
    // Not overlapping: no nesting.
    h.coverings[1].start = 285;
    h.coverings[1].end = 295;
    EXPECT_FALSE(has(checks::run(h, companyLibrary()), "CHK-06", "over SLEEVE-5"));
    // Without a topology nothing is measured.
    h.segments.clear();
    h.coverings.clear();
    EXPECT_FALSE(has(checks::run(h, companyLibrary()), "CHK-06", ""));
}

TEST(CHK_10, ObsoleteAndNotForNewDesignParts) {
    core::Harness h = demo();
    h.connectors[0].accessories.push_back({"", "OLD-CAP"});
    h.connectors[1].accessories.push_back({"", "NFND-CAP"});
    const auto issues = checks::run(h, companyLibrary());
    EXPECT_EQ(count(issues, "CHK-10", core::Severity::Error), 1);
    EXPECT_EQ(count(issues, "CHK-10", core::Severity::Warning), 1);
    EXPECT_TRUE(has(issues, "CHK-10", "OLD-CAP is obsolete"));
}

TEST(CHK_10, GenericPartsAreFlaggedBeforeRelease) {
    core::Harness h = demo();
    h.connectors[0].part = {"", "GEN-CONN-1X9-2.54-S"};  // a placeholder with the cavities 1..9 of the DE-9S it replaces
    const auto issues = checks::run(h, companyLibrary());
    EXPECT_TRUE(has(issues, "CHK-10", "GEN-CONN-1X9-2.54-S is a generic part"));
    EXPECT_EQ(count(issues, "CHK-10", core::Severity::Error), 0);
}

TEST(CHK_11, WaiversMarkIssuesAndFollowTheirObject) {
    core::Harness h = demo();
    h.connectors[0].accessories.push_back({"", "OLD-CAP"});
    core::HarnessDocument doc(h);
    const core::Id p1 = h.connectors[0].id;
    EXPECT_FALSE(core::ops::addWaiver(doc, p1, "CHK-10", "  ", "LVD", "2026-11-25"));  // a reason is required
    ASSERT_TRUE(core::ops::addWaiver(doc, p1, "CHK-10", "last-time buy in stock", "LVD", "2026-11-25"));
    ASSERT_TRUE(core::ops::addWaiver(doc, p1, "CHK-10", "stock for 20 harnesses", "LVD", "2026-11-26"));  // replaces
    ASSERT_EQ(doc.harness().waivers.size(), 1u);
    bool waived = false;
    for (const core::Issue& i : checks::run(doc.harness(), companyLibrary()))
        if (i.code == "CHK-10") {
            EXPECT_EQ(i.waived, "stock for 20 harnesses");
            waived = true;
        }
    EXPECT_TRUE(waived);
    // Saved and read back; files without waivers have no key.
    auto back = core::readHarness(core::writeHarness(doc.harness()));
    ASSERT_TRUE(back);
    EXPECT_EQ(back->waivers, doc.harness().waivers);
    EXPECT_EQ(core::writeHarness(demo()).find("waivers"), std::string::npos);
    // Deleting the connector removes its waiver in the same undo step.
    core::ops::removeObjects(doc, {p1});
    EXPECT_TRUE(doc.harness().waivers.empty());
    doc.undo();
    EXPECT_EQ(doc.harness().waivers.size(), 1u);
    ASSERT_TRUE(core::ops::removeWaiver(doc, p1, "CHK-10"));
    EXPECT_FALSE(core::ops::removeWaiver(doc, p1, "CHK-10"));
}
TEST(CHK_05, SignalsAcrossTheMatedPair) {
    const core::Harness h = demo();
    core::Project p = demoProject();
    // No pin signals on the unit: nothing compared.
    EXPECT_FALSE(has(checks::run(h, library(), &p), "CHK-05", "signal"));
    // A1.J1 mates P1: pin 1 agrees (case aside), pin 2 differs, pin 4 is not wired, P1.6 has no unit signal.
    p.units[0].connectors[0].pins = {{"1", "28v"}, {"2", "TX_P"}, {"3", "RS422_TX-"}, {"4", "SPARE_SIG"}, {"5", "SHIELD"}};
    const auto issues = checks::run(h, library(), &p);
    EXPECT_FALSE(has(issues, "CHK-05", "P1.1"));
    EXPECT_TRUE(has(issues, "CHK-05", "signal at P1.2 is RS422_TX+, but A1.J1 pin 2 carries TX_P"));
    EXPECT_TRUE(has(issues, "CHK-05", "A1.J1 pin 4 carries SPARE_SIG, but P1.4 is not wired"));
    EXPECT_TRUE(has(issues, "CHK-05", "P1.6 carries 28V_RTN, but A1.J1 has no signal on pin 6"));
    EXPECT_FALSE(has(issues, "CHK-05", "P1.3"));
    EXPECT_FALSE(has(issues, "CHK-05", "pin 5"));  // P1.5 has only the shield drain, which has no signal
    // Pins are saved with the project; a pin listed twice is an error.
    const std::string text = core::writeProject(p);
    auto back = core::readProject(text);
    ASSERT_TRUE(back) << back.error().message;
    EXPECT_EQ(back->units[0].connectors[0].pins, p.units[0].connectors[0].pins);
    p.units[0].connectors[0].pins.push_back({"2", "X"});
    bool twice = false;
    for (const core::Issue& i : core::validate(p)) twice = twice || i.message.find("lists pin 2 twice") != std::string::npos;
    EXPECT_TRUE(twice);
}
TEST(NET_09, DifferentialPairsFromSignalNames) {
    core::Harness h = demo();
    const core::Id p1 = h.connectors[0].id, p2 = h.connectors[1].id;
    auto wire = [&](const std::string& id, const std::string& signal, const std::string& a, const std::string& b, const core::Id& to) {
        core::Wire w;
        w.id = id;
        w.name = "W" + id;
        w.signal = signal;
        w.from = core::Endpoint::atCavity(p1, a);
        w.to = core::Endpoint::atCavity(to, b);
        w.length = 100;
        h.wires.push_back(w);
    };
    wire("10", "can_h", "4", "10", p2);   // case-insensitive
    wire("11", "CAN_L", "7", "11", p2);
    wire("12", "LVDS+", "8", "12", p2);
    wire("13", "LVDS\xE2\x88\x92", "8", "13", p2);  // U+2212 minus
    wire("14", "SYNC_P", "4", "14", p2);
    wire("15", "SYNC-", "7", "15", p2);  // another suffix family: no pair
    wire("16", "CLK_P", "4", "1", p1);   // P1 to P1
    wire("17", "CLK_N", "7", "2", p2);   // P1 to P2: not the same ends
    const auto pairs = checks::differentialPairs(h);
    ASSERT_EQ(pairs.size(), 2u);
    EXPECT_EQ(pairs[0].positive, "10");
    EXPECT_EQ(pairs[0].negative, "11");
    EXPECT_EQ(pairs[1].positive, "12");
    EXPECT_EQ(pairs[1].negative, "13");
    // The cores of the demo's C1 (RS422_TX+ / RS422_TX-) are already a pair.
    auto issues = checks::run(h, library());
    EXPECT_TRUE(has(issues, "NET-09", "W10 (can_h) and W11 (CAN_L)"));
    EXPECT_FALSE(has(issues, "NET-09", "RS422"));
    // A waiver on the positive wire rejects the suggestion.
    h.waivers.push_back({"wv", "10", "NET-09", "not a differential pair", "", ""});
    issues = checks::run(h, library());
    for (const core::Issue& i : issues)
        if (i.code == "NET-09" && i.object == "10") EXPECT_FALSE(i.waived.empty());
}
