// SPDX-License-Identifier: Apache-2.0
// Native file format: round trip, versioning, hostile input (PRJ-01..03, PRJ-11).
#include <gtest/gtest.h>

#include <filesystem>

#include "core/harness_io.h"
#include "core/uuid.h"

namespace fs = std::filesystem;
using namespace lvd::core;

namespace {

const fs::path kDemo = fs::path(LVD_TEST_DATA_DIR) / "demo";

std::string readFile(const fs::path& p) {
    auto t = readTextFile(p);
    EXPECT_TRUE(t) << p << ": " << (t ? "" : t.error().message);
    return t ? *t : std::string{};
}

// A harness that uses every kind of object and every optional field.
Harness fullHarness() {
    Harness h;
    h.id = newUuid();
    h.info.partNumber = "PN-1";
    h.info.revision = "B";
    h.info.title = "Title with \"quotes\" and \xC3\xA8 accents";
    h.info.author = "me";
    h.info.status = HarnessStatus::Released;
    h.info.notes = "line 1\nline 2";
    h.info.history = {{"A", "2026-01-01", "me", "first"}, {"B", "2026-02-01", "", ""}};
    h.board = {1500, 450, 120};
    Connector c{newUuid(), "P1", {"dsub", "DE-9S"}, {newUuid(), newUuid()}, {}, {}, Point2{-120.5, 40}, 0.0, "note"};
    c.cavities = {{"1", {"", "M39029/63-368"}, CavityTreatment::Wired, ""},
                  {"9", {}, CavityTreatment::Plug, "sealed"}};
    c.cavities[0].name = "CAN_H";  // NET-04 pin name and direction
    c.cavities[0].direction = PinDirection::InOut;
    c.accessories = {{"", "BACKSHELL-1"}};
    h.connectors.push_back(c);
    h.splices.push_back({newUuid(), "SP1", {"", "SPLICE-1"}, SpliceKind::End, Point2{0, 0}, "n"});
    h.terminals.push_back({newUuid(), "T1", {"", "RING-1"}, TerminalKind::FlyingLead, std::nullopt, ""});
    Wire w;
    w.id = newUuid();
    w.name = "W1";
    w.kind = WireKind::Fibre;
    w.from = Endpoint::atCavity(c.id, "1");
    w.to = Endpoint::atTerminal(h.terminals[0].id);
    w.part = {"m22759_32", "M22759/32-22-2"};
    w.gauge = 0.0;  // 1/0 AWG (NET-05)
    w.color = "WH/BU";
    w.signal = "SIG";
    w.length = 123.25;
    w.lengthMode = LengthMode::Auto;
    w.notes = "n";
    w.diagramPath = {{250.0, 40.5}, {250.0, 120.0}};  // NET-01 manual bends
    Cable cab{newUuid(), "C1", CableKind::Twinax, {"", "CAB-1"}, {}, {}, 100.0, ""};
    Wire core = w;
    core.id = newUuid();
    core.name = "C1.1";
    core.kind = WireKind::Copper;
    core.cable = cab.id;
    core.to = Endpoint::atSplice(h.splices[0].id);
    cab.cores = {core.id};
    cab.shield.present = true;
    cab.shield.a = {ShieldTermination::Pigtail, Endpoint::atSplice(h.splices[0].id), {{310.0, 80.0}, {330.0, 80.0}}};  // drain bends
    cab.shield.b = {ShieldTermination::Band, {}};
    cab.diagramCompact = false;  // NET-21
    Cable outer{newUuid(), "C2", CableKind::Multicore, {"", "JACKET-1"}, {}, {}, 0.0, ""};
    cab.in = outer.id;  // NET-06 nested cable
    h.cables.push_back(cab);
    h.cables.push_back(outer);
    h.connectors[0].allowance = 35.5;
    Node n1{newUuid(), "N1", NodeKind::Connector, c.id, Point2{10, 20}}, n2{newUuid(), "N2", NodeKind::Branch, {}, std::nullopt};
    h.nodes = {n1, n2};
    Segment s{newUuid(), "B1", n1.id, n2.id, 200.0};
    s.fixed = false;  // NET-17 free length
    s.path3d = {{10, 20, 30.5}, {10, 120, 30.5}};  // R3D-03
    h.nodes[0].position3d = Point3{-5, 0, 12.25};   // R3D-02
    h.nodes[0].axis3d = Point3{0, 0, -1};
    h.nodes[0].roll3d = 90.0;  // key turned a quarter turn (R3D-02)
    h.segments = {s};
    w.path = {s.id};
    h.wires = {w, core};
    h.coverings.push_back({newUuid(), s.id, {"", "SLEEVE"}, 10.0, 190.0, ""});
    h.ties.push_back({newUuid(), s.id, 75.5, {"", "MS3367-4-9"}, "spot tie"});  // NET-19
    h.aids.push_back({newUuid(), s.id, {10, 20, 30.5}, {"", "MS21919WDG8"}, "bracket"});  // R3D-07
    h.items.push_back({newUuid(), {"", "GLUE"}, 0.5, "ml", "x"});
    h.context = MechanicalContext{"../mech/chassis.step", std::string(64, 'a'), {"Chassis/Cover"}, {"Chassis/Bracket#2"}};  // R3D-01
    return h;
}

}  // namespace

TEST(PRJ_03, DemoHarnessRoundTripsByteIdentical) {
    const std::string text = readFile(kDemo / "harnesses" / "W1.lvdhw");
    ReadReport rep;
    auto h = readHarness(text, &rep);
    ASSERT_TRUE(h) << h.error().message;
    EXPECT_TRUE(rep.warnings.empty());
    EXPECT_EQ(writeHarness(*h), text);
    EXPECT_EQ(h->wires.size(), 5u);
    EXPECT_EQ(h->cables[0].cores.size(), 2u);
    EXPECT_DOUBLE_EQ(h->wires[2].length, 150.5);
}

TEST(PRJ_03, DemoProjectRoundTripsByteIdentical) {
    const std::string text = readFile(kDemo / "demo.lvdhp");
    auto p = readProject(text);
    ASSERT_TRUE(p) << p.error().message;
    EXPECT_EQ(writeProject(*p), text);
    ASSERT_EQ(p->units.size(), 2u);
    EXPECT_EQ(p->harnesses, std::vector<std::string>{"harnesses/W1.lvdhw"});
}

TEST(PRJ_02, EveryFieldSurvivesARoundTrip) {
    const Harness h = fullHarness();
    const std::string text = writeHarness(h);
    auto back = readHarness(text);
    ASSERT_TRUE(back) << back.error().message;
    EXPECT_EQ(*back, h);
    EXPECT_EQ(writeHarness(*back), text);
}

TEST(PRJ_09, SaveIsAtomicAndReloads) {
    const fs::path dir = fs::temp_directory_path() / ("lvdh_io_" + newUuid());
    fs::create_directories(dir);
    const fs::path f = dir / "x.lvdhw";
    const Harness h = fullHarness();
    ASSERT_TRUE(saveHarnessFile(f, h));
    ASSERT_TRUE(saveHarnessFile(f, h));  // overwrite an existing file
    EXPECT_FALSE(fs::exists(dir / "x.lvdhw.saving"));
    auto back = loadHarnessFile(f);
    ASSERT_TRUE(back);
    EXPECT_EQ(*back, h);
    fs::remove_all(dir);
}

TEST(PRJ_11, NewerVersionIsRefused) {
    auto r = readHarness(R"({"format": "lvdharness.harness", "version": 99, "id": "x"})");
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code, ErrorCode::SchemaVersion);
    EXPECT_NE(r.error().message.find("99"), std::string::npos);
}

TEST(PRJ_11, WrongFormatOrVersionIsRefused) {
    EXPECT_FALSE(readHarness(R"({"format": "lvdharness.project", "version": 1, "id": "x"})"));
    EXPECT_FALSE(readHarness(R"({"format": "lvdharness.harness", "id": "x"})"));
    EXPECT_FALSE(readHarness(R"({"format": "lvdharness.harness", "version": 1.5, "id": "x"})"));
    EXPECT_FALSE(readHarness(R"([1, 2])"));
    EXPECT_FALSE(readProject(R"({"format": "lvdharness.harness", "version": 1, "id": "x"})"));
}

TEST(IO_07, ErrorsNameTheJsonPath) {
    auto r = readHarness(R"({"format": "lvdharness.harness", "version": 1, "id": "h",
        "wires": [{"id": "w1", "name": "W1"}, {"id": "w2", "length": -5}]})");
    ASSERT_FALSE(r);
    EXPECT_NE(r.error().message.find("$.wires[1].length"), std::string::npos) << r.error().message;

    r = readHarness(R"({"format": "lvdharness.harness", "version": 1, "id": "h",
        "wires": [{"id": "w1", "from": {"connector": "c", "splice": "s"}}]})");
    ASSERT_FALSE(r);
    EXPECT_NE(r.error().message.find("$.wires[0].from"), std::string::npos) << r.error().message;

    r = readHarness(R"({"format": "lvdharness.harness", "version": 1, "id": "h",
        "wires": [{"id": "w1", "name": "W1", "gauge": 99}]})");
    ASSERT_FALSE(r);
    EXPECT_NE(r.error().message.find("$.wires[0].gauge"), std::string::npos) << r.error().message;

    r = readHarness(R"({"format": "lvdharness.harness", "version": 1, "id": "h",
        "cables": [{"id": "c1", "name": "C1", "kind": "multicore", "cores": [], "diagram_view": "folded"}]})");
    ASSERT_FALSE(r);
    EXPECT_NE(r.error().message.find("$.cables[0].diagram_view"), std::string::npos) << r.error().message;

    r = readHarness(R"({"format": "lvdharness.harness", "version": 1, "id": "h",
        "cables": [{"id": "c1", "name": "C1", "kind": "multicore", "cores": [], "in": 5}]})");
    ASSERT_FALSE(r);
    EXPECT_NE(r.error().message.find("$.cables[0].in"), std::string::npos) << r.error().message;

    r = readHarness(R"({"format": "lvdharness.harness", "version": 1, "id": "h",
        "wires": [{"id": "w1", "name": "W1", "diagram_path": [{"x": 1, "y": 2}, {"x": "a", "y": 3}]}]})");
    ASSERT_FALSE(r);
    EXPECT_NE(r.error().message.find("$.wires[0].diagram_path[1].x"), std::string::npos) << r.error().message;

    r = readHarness(R"({"format": "lvdharness.harness", "version": 1, "id": "h",
        "connectors": [{"id": "c1", "refdes": "P1", "cavities": [{"cavity": "1", "direction": "sideways"}]}]})");
    ASSERT_FALSE(r);
    EXPECT_NE(r.error().message.find("$.connectors[0].cavities[0].direction"), std::string::npos) << r.error().message;

    r = readHarness(R"({"format": "lvdharness.harness", "version": 1, "id": "h",
        "segments": [{"id": "s1", "name": "B1", "a": "n1", "b": "n2", "length": 10, "fixed": "yes"}]})");
    ASSERT_FALSE(r);
    EXPECT_NE(r.error().message.find("$.segments[0].fixed"), std::string::npos) << r.error().message;

    r = readHarness(R"({"format": "lvdharness.harness", "version": 1, "id": "h",
        "segments": [{"id": "s1", "name": "B1", "a": "n1", "b": "n2", "length": 10, "path_3d": [{"x": 1, "y": 2, "z": 3}, {"x": 1, "y": 2}]}]})");
    ASSERT_FALSE(r);
    EXPECT_NE(r.error().message.find("$.segments[0].path_3d[1].z"), std::string::npos) << r.error().message;

    r = readHarness(R"({"format": "lvdharness.harness", "version": 1, "id": "h", "context": {"file": "C:/mech/chassis.step"}})");
    ASSERT_FALSE(r);
    EXPECT_NE(r.error().message.find("$.context"), std::string::npos) << r.error().message;
    r = readHarness(R"({"format": "lvdharness.harness", "version": 1, "id": "h", "context": {"file": "a.step", "hidden": [""]}})");
    ASSERT_FALSE(r);
    EXPECT_NE(r.error().message.find("$.context.hidden[0]"), std::string::npos) << r.error().message;

    r = readHarness(R"({"format": "lvdharness.harness", "version": 1, "id": "h", "ties": [{"id": "t1", "segment": "s1", "position": "mid"}]})");
    ASSERT_FALSE(r);
    EXPECT_NE(r.error().message.find("$.ties[0].position"), std::string::npos) << r.error().message;

    r = readHarness(R"({"format": "lvdharness.harness", "version": 1, "id": "h",
        "nodes": [{"id": "n1", "kind": "branch", "axis_3d": {"x": 0, "y": 0, "z": 0}}]})");
    ASSERT_FALSE(r);
    EXPECT_NE(r.error().message.find("$.nodes[0].axis_3d"), std::string::npos) << r.error().message;
    r = readHarness(R"({"format": "lvdharness.harness", "version": 1, "id": "h",
        "nodes": [{"id": "n1", "kind": "branch", "roll_3d": 360}]})");
    ASSERT_FALSE(r);
    EXPECT_NE(r.error().message.find("$.nodes[0].roll_3d"), std::string::npos) << r.error().message;
    r = readHarness(R"({"format": "lvdharness.harness", "version": 1, "id": "h", "aids_3d": [{"id": "a1", "segment": "s1"}]})");
    ASSERT_FALSE(r);
    EXPECT_NE(r.error().message.find("$.aids_3d[0].position"), std::string::npos) << r.error().message;

    r = readHarness(R"({"format": "lvdharness.harness", "version": 1, "id": "h", "status": "frozen"})");
    ASSERT_FALSE(r);
    EXPECT_NE(r.error().message.find("frozen"), std::string::npos);

    r = readHarness(R"({"format": "lvdharness.harness", "version": 1, "id": "has space"})");
    EXPECT_FALSE(r);
}

TEST(IO_07, UnknownKeysAreReportedNotFatal) {
    ReadReport rep;
    auto r = readHarness(R"({"format": "lvdharness.harness", "version": 1, "id": "h", "future": 1})", &rep);
    ASSERT_TRUE(r) << r.error().message;
    ASSERT_EQ(rep.warnings.size(), 1u);
    EXPECT_NE(rep.warnings[0].find("future"), std::string::npos);
}

TEST(IO_07, TruncatedInputNeverCrashes) {
    const std::string text = readFile(kDemo / "harnesses" / "W1.lvdhw");
    for (std::size_t n = 0; n < text.size(); n += 7) {
        auto r = readHarness(std::string_view(text).substr(0, n));
        EXPECT_FALSE(r) << "prefix " << n;
    }
}

TEST(PRJ_11, Version1FilesTakeTheGenNumbersOfGenericParts) {
    EXPECT_EQ(renamedGenericPart("PET-EXP-06"), "GEN-PET-EXP-06");
    EXPECT_EQ(renamedGenericPart("PA-CONV-NW07"), "GEN-PA-CONV-NW07");
    EXPECT_EQ(renamedGenericPart("TB-28"), "GEN-TB-28");
    EXPECT_EQ(renamedGenericPart("GROMMET-22"), "GEN-GROMMET-22");
    EXPECT_EQ(renamedGenericPart("GC-2X8-2.54-S-A"), "GEN-CONN-2X8-2.54-S-A");
    EXPECT_EQ(renamedGenericPart("GW-0.5MM2-PVC-C5B-RD"), "GEN-WIRE-0.5MM2-PVC-C5B-RD");
    for (const char* other : {"TB-", "TB-19A", "DE-9P", "GEN-TB-19", "GC-X", "M23053/5-101-0", "PET-EXP-"})
        EXPECT_EQ(renamedGenericPart(other), "") << other;
    // A version 1 file is read with the new numbers and written as version 2.
    auto h0 = readHarness(readFile(kDemo / "harnesses" / "W1.lvdhw"));
    ASSERT_TRUE(h0) << h0.error().message;
    ASSERT_FALSE(h0->connectors.empty());
    // A connector with an old generic number and two accessories: the generic ones renamed, others untouched.
    Harness h = *h0;
    h.connectors[0].part = {"generic_connector", "GC-1X9-2.54-S"};
    h.connectors[0].accessories = {{"", "TB-19"}, {"", "MS3367-1-9"}};
    std::string v1 = writeHarness(h);
    const std::string current = "\"version\": " + std::to_string(kHarnessFormatVersion);
    const auto v = v1.find(current);
    ASSERT_NE(v, std::string::npos);
    v1.replace(v, current.size(), "\"version\": 1");
    auto back = readHarness(v1);
    ASSERT_TRUE(back) << back.error().message;
    EXPECT_EQ(back->connectors[0].part.mpn, "GEN-CONN-1X9-2.54-S");
    EXPECT_EQ(back->connectors[0].part.library, "generic_connector");
    ASSERT_EQ(back->connectors[0].accessories.size(), 2u);
    EXPECT_EQ(back->connectors[0].accessories[0].mpn, "GEN-TB-19");
    EXPECT_EQ(back->connectors[0].accessories[1].mpn, "MS3367-1-9");
    EXPECT_NE(writeHarness(*back).find(current), std::string::npos);
}

TEST(PRJ_01, FileExtensionsIgnoreCase) {
    EXPECT_TRUE(hasExtension("a/demo.lvdhp", kProjectExtension));
    EXPECT_TRUE(hasExtension("A/DEMO.LVDHP", kProjectExtension));
    EXPECT_TRUE(hasExtension("w1.LvdHw", kHarnessExtension));
    EXPECT_FALSE(hasExtension("demo.lvdhw", kProjectExtension));
    EXPECT_FALSE(hasExtension("demo.lvdhpx", kProjectExtension));
    EXPECT_FALSE(hasExtension("lvdhp", kProjectExtension));
    EXPECT_FALSE(hasExtension(std::filesystem::path(u8"demo.èvdhp"), kProjectExtension));  // not ASCII: no match, no throw
}

TEST(PRJ_01, ProjectPathsMustBeRelative) {
    auto r = readProject(R"({"format": "lvdharness.project", "version": 1, "id": "p",
        "harnesses": ["C:/abs/W1.lvdhw"]})");
    EXPECT_FALSE(r);
    r = readProject(R"({"format": "lvdharness.project", "version": 1, "id": "p", "harnesses": ["/abs/W1.lvdhw"]})");
    EXPECT_FALSE(r);
}
