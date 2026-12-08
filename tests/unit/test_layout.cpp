// SPDX-License-Identifier: Apache-2.0
// Topology, routing, lengths and bundle diameters (NET-17, NET-18, NET-19).
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>

#include "core/harness_io.h"
#include "core/uuid.h"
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

const core::Wire& wire(const core::Harness& h, const std::string& name) {
    for (const core::Wire& w : h.wires)
        if (w.name == name) return w;
    throw std::runtime_error("no wire " + name);
}

}  // namespace

TEST(NET_17, RoutesFollowTheTopology) {
    const core::Harness h = demo();
    const layout::Analysis a = layout::analyze(h, &library());
    const auto& w1 = a.routes.at(wire(h, "W1").id);
    ASSERT_TRUE(w1.routed);
    EXPECT_EQ(w1.segments.size(), 2u);
    EXPECT_DOUBLE_EQ(w1.routeLength, 450.0);  // B1 300 + B2 150
    // W2 ends at SP1, which has no node yet.
    EXPECT_FALSE(a.routes.at(wire(h, "W2").id).routed);
    // B1 carries W1 and both cores of C1.
    const auto& b1 = a.segments.at(h.segments[0].id);
    EXPECT_EQ(b1.conductors, 3);
    EXPECT_GT(b1.diameter, 0.0);
    EXPECT_TRUE(b1.estimated);
}

TEST(NET_18, AutoLengthsFollowSegmentsAndAllowances) {
    core::HarnessDocument doc(demo());
    // Splice SP1 gets a node; join it to the branch point.
    EXPECT_EQ(layout::ensureTerminationNodes(doc), 1u);
    const core::Id sp1Node = doc.harness().nodes.back().id;
    const core::Id branch = doc.harness().nodes[2].id;
    ASSERT_TRUE(layout::addSegment(doc, branch, sp1Node, 80.0));
    layout::setAllWireLengthMode(doc, core::LengthMode::Auto);
    const core::Harness& h = doc.harness();
    EXPECT_DOUBLE_EQ(wire(h, "W2").length, 380.0);  // P1 -> N3 -> SP1: 300 + 80
    EXPECT_DOUBLE_EQ(wire(h, "W3").length, 230.0);  // SP1 -> N3 -> P2: 80 + 150
    // An allowance at P1 lengthens every wire ending there, in the same undo step.
    const std::size_t steps = doc.undoCount();
    ASSERT_TRUE(layout::setAllowance(doc, h.connectors[0].id, 40.0));
    EXPECT_EQ(doc.undoCount(), steps + 1);
    EXPECT_DOUBLE_EQ(wire(doc.harness(), "W1").length, 490.0);
    EXPECT_DOUBLE_EQ(wire(doc.harness(), "W2").length, 420.0);
    // Changing a segment length updates the lengths too; undo restores both.
    core::Segment b1 = doc.harness().segments[0];
    b1.length = 350;
    ASSERT_TRUE(layout::updateSegment(doc, b1));
    EXPECT_DOUBLE_EQ(wire(doc.harness(), "W1").length, 540.0);
    doc.undo();
    EXPECT_DOUBLE_EQ(wire(doc.harness(), "W1").length, 490.0);
    EXPECT_DOUBLE_EQ(doc.harness().segments[0].length, 300.0);
    // Fixed wires keep their length.
    layout::setAllWireLengthMode(doc, core::LengthMode::Fixed);
    ASSERT_TRUE(layout::updateSegment(doc, b1));
    EXPECT_DOUBLE_EQ(wire(doc.harness(), "W1").length, 490.0);
}

TEST(NET_17, UserPathAndLoops) {
    core::Harness h = demo();
    core::Wire& w1 = h.wires[0];
    w1.path = {h.segments[1].id};  // not continuous from P1
    auto a = layout::analyze(h);
    EXPECT_FALSE(a.routes.at(w1.id).routed);
    w1.path = {h.segments[0].id, h.segments[1].id};
    a = layout::analyze(h);
    EXPECT_TRUE(a.routes.at(w1.id).routed);
    // A segment straight from P1 to P2 closes a loop: reported, and the shorter way is taken.
    h.wires[0].path.clear();
    h.segments.push_back({"loop", "B3", h.nodes[0].id, h.nodes[1].id, 200.0});
    a = layout::analyze(h);
    EXPECT_DOUBLE_EQ(a.routes.at(h.wires[0].id).routeLength, 200.0);
    bool loop = false;
    for (const core::Issue& i : a.issues) loop = loop || i.message.find("loop") != std::string::npos;
    EXPECT_TRUE(loop);
}

TEST(NET_19, DiametersUseCableFactors) {
    core::Harness h = demo();
    h.cables[0].part = {"m27500", "M27500-22SB2T23"};  // 2 cores, shield, jacket 23
    bool est = false;
    const double od = layout::cableOd(h, h.cables[0], &library(), est);
    bool e2 = false;
    const double core = layout::wireOd(h, h.wires[3], &library(), e2);
    EXPECT_NEAR(od, 2.00 * core + 1.0, 1e-9);  // Table IV factor A for 2 conductors, + shield + jacket
    EXPECT_TRUE(est);
}

TEST(NET_06, NestedCableCountsOnceInTheBundle) {
    core::Harness h = demo();
    const core::Id b1 = h.segments[0].id;
    const double alone = layout::analyze(h, &library()).segments.at(b1).diameter;
    // C1 inside an outer cable without a part: the outer estimate holds the pair plus one wire, and the bundle
    // counts the outer cable instead of the pair.
    core::Wire extra = h.wires[0];
    extra.id = "extra";
    extra.name = "C2.1";
    extra.cable = "outer";
    core::Cable outer;
    outer.id = "outer";
    outer.name = "C2";
    outer.cores = {extra.id};
    h.wires.push_back(extra);
    h.cables.push_back(outer);
    h.cables[0].in = outer.id;
    bool est = false;
    const double pair = layout::cableOd(h, h.cables[0], &library(), est);
    const double od = layout::cableOd(h, h.cables[1], &library(), est);
    EXPECT_NEAR(od, 2.00 * pair, 1e-9);  // two elements, the pair the larger
    const auto a = layout::analyze(h, &library());
    const auto& seg = a.segments.at(b1);
    EXPECT_EQ(seg.conductors, 4);  // W1, C1.1, C1.2, C2.1
    bool e = false;
    const double w1 = layout::wireOd(h, h.wires[0], &library(), e);
    EXPECT_GT(seg.diameter, alone);
    // Outer cable and W1 only: the pair is inside the outer cable.
    EXPECT_NEAR(seg.diameter, std::sqrt(od * od + w1 * w1) * 1.2, 1e-6);
}

// NET-17 (report from real use, 2026-12-08): a wire with one open end that runs along a branch is in the bundle of
// every segment of its path, and only those; its path may be listed from either end. Without a path it is in no
// segment, and that is reported instead of being silent.
TEST(NET_17, OpenEndedWireWithPathLoadsItsSegments) {
    core::Harness h = demo();
    const core::Id b1 = h.segments[0].id, b2 = h.segments[1].id, mid = h.segments[0].b;
    core::Node n4;
    n4.id = "n4";
    n4.name = "N4";
    h.nodes.push_back(n4);
    h.segments.push_back({"b3", "B3", mid, n4.id, 100.0});
    const double before = layout::analyze(h, &library()).segments.at(b1).diameter;
    core::Wire loose = h.wires[0];  // W1 starts at P1.1
    loose.id = "loose";
    loose.name = "W9";
    loose.from = core::Endpoint::atCavity(h.wires[0].from.target, "4");
    loose.to = core::Endpoint::open();
    loose.cable.clear();
    loose.path = {b1, "b3"};
    h.wires.push_back(loose);
    auto a = layout::analyze(h, &library());
    const auto& r = a.routes.at("loose");
    ASSERT_TRUE(r.routed) << r.problem;
    EXPECT_EQ(r.segments, (std::vector<core::Id>{b1, "b3"}));
    EXPECT_DOUBLE_EQ(r.routeLength, 400.0);
    auto has = [&](const core::Id& seg) {
        const auto& w = a.segments.at(seg).wires;
        return std::find(w.begin(), w.end(), core::Id("loose")) != w.end();
    };
    EXPECT_TRUE(has(b1));
    EXPECT_TRUE(has("b3"));
    EXPECT_FALSE(has(b2));
    EXPECT_GT(a.segments.at(b1).diameter, before);
    bool e = false;
    EXPECT_NEAR(a.segments.at("b3").diameter, layout::wireOd(h, loose, &library(), e), 1e-9);  // alone: no bundle factor

    // Listed from the open end, or with the open end first: the same route, kept from the "from" end.
    h.wires.back().path = {"b3", b1};
    a = layout::analyze(h, &library());
    EXPECT_EQ(a.routes.at("loose").segments, (std::vector<core::Id>{b1, "b3"}));
    std::swap(h.wires.back().from, h.wires.back().to);
    a = layout::analyze(h, &library());
    EXPECT_EQ(a.routes.at("loose").segments, (std::vector<core::Id>{"b3", b1}));
    h.wires.back().path = {b1, "b3"};
    a = layout::analyze(h, &library());
    EXPECT_EQ(a.routes.at("loose").segments, (std::vector<core::Id>{"b3", b1}));
    // A path that does not start at the connected end is refused.
    h.wires.back().path = {"b3", b2};
    a = layout::analyze(h, &library());
    EXPECT_FALSE(a.routes.at("loose").routed);

    // No path: in no segment, with a warning that says what to do.
    h.wires.back().path.clear();
    a = layout::analyze(h, &library());
    EXPECT_FALSE(a.routes.at("loose").routed);
    EXPECT_FALSE(has("b3"));
    bool warned = false;
    for (const core::Issue& i : a.issues)
        warned = warned || (i.object == "loose" && i.message.find("give it the path") != std::string::npos);
    EXPECT_TRUE(warned);
}

// NET-19: a cable alone on a segment is its own diameter; the bundle factor is for several elements, and the cable's
// lay-up is already in its diameter (it was applied on top: +20%).
TEST(NET_19, LoneCableHasNoBundleFactor) {
    core::Harness h = demo();
    h.wires.erase(h.wires.begin());  // W1: B1 now carries only C1
    const auto a = layout::analyze(h, &library());
    const auto& b1 = a.segments.at(h.segments[0].id);
    EXPECT_EQ(b1.conductors, 2);
    bool e = false;
    EXPECT_NEAR(b1.diameter, layout::cableOd(h, h.cables[0], &library(), e), 1e-9);
}

TEST(NET_18, LargeGaugesFromThePartAreNotTakenFor22Awg) {
    // A wire part with only its gauge, 2/0 AWG (-1): the estimate uses it (11.7 mm conductor), not 22 AWG.
    const fs::path dir = fs::temp_directory_path() / ("lvdh_layout_" + core::newUuid());
    fs::create_directories(dir);
    std::ofstream(dir / "wires.json", std::ios::binary)
        << R"({"format": "lvdharness.parts", "version": 1, "parts": [{"kind": "wire", "mpn": "BIG-2/0", "attributes": {"awg": -1}}]})";
    lib::Library l;
    const lib::LibraryRoot roots[] = {{lib::Layer::Project, dir}};
    l.load(roots);
    core::Harness h = demo();
    h.wires[0].part = {"", "BIG-2/0"};
    bool est = false;
    const double od = layout::wireOd(h, h.wires[0], &l, est);
    EXPECT_TRUE(est);
    EXPECT_NEAR(od, 0.127 * std::pow(92.0, 37.0 / 39.0) + 0.5, 1e-9);
    std::error_code ec;
    fs::remove_all(dir, ec);
}

namespace {
double dist(const layout::Flat& f, const core::Id& a, const core::Id& b) {
    return std::hypot(f.pos.at(a).x - f.pos.at(b).x, f.pos.at(a).y - f.pos.at(b).y);
}
}  // namespace

TEST(FRM_01, FlattenKeepsEverySegmentLength) {
    core::HarnessDocument doc(demo());
    layout::ensureTerminationNodes(doc);
    ASSERT_TRUE(layout::addSegment(doc, doc.harness().nodes[2].id, doc.harness().nodes.back().id, 80.0));
    const core::Harness& h = doc.harness();
    const layout::Flat f = layout::flatten(h);
    ASSERT_EQ(f.pos.size(), h.nodes.size());
    for (const core::Segment& s : h.segments) EXPECT_NEAR(dist(f, s.a, s.b), s.length, 1e-6) << s.name;
    EXPECT_TRUE(f.cut.empty());
}

TEST(FRM_02, DragRotatesAndTheSubtreeFollows) {
    core::HarnessDocument doc(demo());
    layout::ensureTerminationNodes(doc);
    const core::Id p1 = doc.harness().nodes[0].id, p2 = doc.harness().nodes[1].id, branch = doc.harness().nodes[2].id;
    const core::Id sp1 = doc.harness().nodes.back().id;
    ASSERT_TRUE(layout::addSegment(doc, branch, sp1, 80.0));
    const layout::Flat before = layout::flatten(doc.harness());
    // Drag the branch point somewhere else: P2 and SP1 hang from it and keep their relative positions.
    const core::Point2 target{before.pos.at(p1).x + 100, before.pos.at(p1).y + 250};
    layout::dragNodes(doc, {{branch, target}});
    const layout::Flat after = layout::flatten(doc.harness());
    EXPECT_NEAR(dist(after, p1, branch), 300.0, 1e-6);  // B1 length unchanged
    EXPECT_NEAR(dist(after, branch, p2), 150.0, 1e-6);
    EXPECT_NEAR(dist(after, branch, sp1), 80.0, 1e-6);
    const double dx0 = before.pos.at(p2).x - before.pos.at(sp1).x, dy0 = before.pos.at(p2).y - before.pos.at(sp1).y;
    const double dx1 = after.pos.at(p2).x - after.pos.at(sp1).x, dy1 = after.pos.at(p2).y - after.pos.at(sp1).y;
    EXPECT_NEAR(dx0, dx1, 0.2);  // positions are stored to 0.1 mm
    EXPECT_NEAR(dy0, dy1, 0.2);
    // The branch point now lies on the line from P1 towards the drop point.
    const double ang = std::atan2(target.y - after.pos.at(p1).y, target.x - after.pos.at(p1).x);
    const double got = std::atan2(after.pos.at(branch).y - after.pos.at(p1).y, after.pos.at(branch).x - after.pos.at(p1).x);
    EXPECT_NEAR(ang, got, 1e-3);
    // No wire length changed.
    EXPECT_EQ(doc.harness().wires, demo().wires);
}

TEST(NET_17, FixedAndFreeSegmentsWhenDraggingAnEndNode) {
    core::HarnessDocument doc(demo());
    layout::ensureTerminationNodes(doc);
    const core::Id p1 = doc.harness().nodes[0].id, p2 = doc.harness().nodes[1].id, branch = doc.harness().nodes[2].id;
    const core::Id sp1 = doc.harness().nodes.back().id;
    ASSERT_TRUE(layout::addSegment(doc, branch, sp1, 80.0));
    const layout::Flat before = layout::flatten(doc.harness());
    // P1 is the root but the end of a branch: dragging it moves it alone, about the branch point.
    const layout::DragSide side = layout::dragSide(doc.harness(), before, p1, {p1});
    EXPECT_EQ(side.anchor, branch);
    EXPECT_EQ(side.nodes, std::vector<core::Id>{p1});
    const core::Point2 target{before.pos.at(branch).x - 200, before.pos.at(branch).y + 100};
    layout::dragNodes(doc, {{p1, target}});
    layout::Flat after = layout::flatten(doc.harness());
    for (const core::Id& id : {branch, p2, sp1}) {
        EXPECT_NEAR(after.pos.at(id).x, before.pos.at(id).x, 0.2);
        EXPECT_NEAR(after.pos.at(id).y, before.pos.at(id).y, 0.2);
    }
    EXPECT_NEAR(dist(after, p1, branch), 300.0, 1e-6);
    // Free B1 stretches to the drop point; Auto wire lengths follow in the same step.
    const core::Id b1 = doc.harness().segments[0].id;
    ASSERT_TRUE(layout::setSegmentsFixed(doc, {b1}, false));
    layout::setAllWireLengthMode(doc, core::LengthMode::Auto);
    const double wire = doc.harness().wires[0].length;
    layout::dragNodes(doc, {{p1, target}});
    after = layout::flatten(doc.harness());
    const double expected = std::round(std::hypot(200.0, 100.0));
    EXPECT_EQ(doc.harness().segments[0].length, expected);
    EXPECT_NEAR(dist(after, p1, branch), expected, 1e-6);
    EXPECT_NEAR(after.pos.at(p2).x, before.pos.at(p2).x, 0.2);
    EXPECT_NEAR(doc.harness().wires[0].length, wire + expected - 300.0, 1e-6);
    doc.undo();
    EXPECT_EQ(doc.harness().segments[0].length, 300.0);
    EXPECT_EQ(doc.harness().wires[0].length, wire);
    // The formboard only turns branches, even a free one.
    layout::dragNodes(doc, {{p1, target}}, false);
    EXPECT_EQ(doc.harness().segments[0].length, 300.0);
}

TEST(NET_17, RemovingANodeRemovesItsSegmentsAndCoverings) {
    core::HarnessDocument doc(demo());
    ASSERT_TRUE(layout::removeTopologyObjects(doc, {doc.harness().nodes[2].id}));  // the branch point
    EXPECT_TRUE(doc.harness().segments.empty());
    EXPECT_TRUE(doc.harness().coverings.empty());
    doc.undo();
    EXPECT_EQ(doc.harness(), demo());
}

TEST(NET_19, CoveringsAreAddedEditedNestedAndRemoved) {
    core::HarnessDocument doc(demo());
    const core::Segment b2 = doc.harness().segments[1];  // 150 mm
    const std::size_t before = doc.harness().coverings.size();
    auto outer = layout::addCovering(doc, b2.id, {"", "DR-25-3/8"});
    ASSERT_TRUE(outer);
    const core::Covering* c = core::findById(doc.harness().coverings, *outer);
    ASSERT_NE(c, nullptr);
    EXPECT_EQ(c->start, 0.0);
    EXPECT_EQ(c->end, b2.length);  // whole segment by default
    auto inner = layout::addCovering(doc, b2.id, {}, 20.0, 60.0);  // nested on the same segment
    ASSERT_TRUE(inner);
    EXPECT_EQ(doc.harness().coverings.size(), before + 2);
    // Invalid extents are refused with a message, the model is unchanged.
    EXPECT_FALSE(layout::addCovering(doc, b2.id, {}, 50.0, 40.0));
    EXPECT_FALSE(layout::addCovering(doc, b2.id, {}, 0.0, 151.0));
    EXPECT_FALSE(layout::addCovering(doc, "missing", {}));
    core::Covering e = *core::findById(doc.harness().coverings, *inner);
    e.end = 200.0;
    EXPECT_FALSE(layout::updateCovering(doc, e));
    e.end = 90.0;
    e.notes = "under the flag label";
    ASSERT_TRUE(layout::updateCovering(doc, e));
    EXPECT_EQ(core::findById(doc.harness().coverings, *inner)->end, 90.0);
    // Removing a covering by id leaves its segment.
    ASSERT_TRUE(layout::removeTopologyObjects(doc, {*outer}));
    EXPECT_EQ(core::findById(doc.harness().coverings, *outer), nullptr);
    EXPECT_NE(core::findById(doc.harness().segments, b2.id), nullptr);
    while (doc.canUndo()) doc.undo();
    EXPECT_EQ(doc.harness(), demo());
}

TEST(NET_19, TiesAreAddedMovedAndRemovedWithTheirSegment) {
    core::HarnessDocument doc(demo());
    const core::Segment b2 = doc.harness().segments[1];  // 150 mm
    auto tie = layout::addTie(doc, b2.id, 75.0, {"", "MS3367-4-9"});
    ASSERT_TRUE(tie);
    ASSERT_EQ(doc.harness().ties.size(), 1u);
    EXPECT_EQ(doc.harness().ties[0].position, 75.0);
    EXPECT_FALSE(layout::addTie(doc, b2.id, 151.0, {}));  // beyond the end
    EXPECT_FALSE(layout::addTie(doc, b2.id, -1.0, {}));
    EXPECT_FALSE(layout::addTie(doc, "missing", 1.0, {}));
    core::Tie t = doc.harness().ties[0];
    t.position = 140.0;
    ASSERT_TRUE(layout::updateTie(doc, t));
    EXPECT_EQ(doc.harness().ties[0].position, 140.0);
    for (const core::Issue& i : core::validate(doc.harness())) EXPECT_NE(i.object, *tie) << i.message;
    // Removed by id, or with its segment.
    ASSERT_TRUE(layout::removeTopologyObjects(doc, {*tie}));
    EXPECT_TRUE(doc.harness().ties.empty());
    doc.undo();
    ASSERT_TRUE(layout::removeTopologyObjects(doc, {b2.id}));
    EXPECT_TRUE(doc.harness().ties.empty());
    while (doc.canUndo()) doc.undo();
    EXPECT_EQ(doc.harness(), demo());
}

TEST(LIB_10, BuiltInCoveringsAndTiesAreSizedForTheBundle) {
    const lib::Library& lib = library();
    using layout::BundlePart;
    // Heat-shrink: the smallest that slides over the bundle and shrinks onto it.
    const lib::Part* hs = layout::suggestBundlePart(lib, BundlePart::HeatShrink, 8.0);
    ASSERT_NE(hs, nullptr);
    EXPECT_GE(hs->attributes.num("id_max_mm", 0.0), 8.0);
    EXPECT_LE(hs->attributes.num("id_min_mm", 0.0), 8.0);
    for (const lib::Part* p : layout::bundleParts(lib, BundlePart::HeatShrink))  // nothing smaller would do
        if (p->attributes.num("id_max_mm", 0.0) < hs->attributes.num("id_max_mm", 0.0))
            EXPECT_TRUE(p->attributes.num("id_max_mm", 0.0) < 8.0 || p->attributes.num("id_min_mm", 0.0) > 8.0) << p->mpn;
    EXPECT_EQ(layout::bundlePartOf(*hs), BundlePart::HeatShrink);
    // Braid, tube and tie exist and fit; nothing fits a 500 mm bundle.
    for (BundlePart t : {BundlePart::Braid, BundlePart::Tube, BundlePart::Tie}) {
        EXPECT_FALSE(layout::bundleParts(lib, t).empty());
        EXPECT_NE(layout::suggestBundlePart(lib, t, 6.0), nullptr);
        EXPECT_EQ(layout::suggestBundlePart(lib, t, 500.0), nullptr);
    }
    const lib::Part* tie = layout::suggestBundlePart(lib, BundlePart::Tie, 6.0);
    ASSERT_NE(tie, nullptr);
    EXPECT_EQ(tie->kind, lib::PartKind::Consumable);
    EXPECT_EQ(layout::suggestBundlePart(lib, BundlePart::HeatShrink, 0.0), nullptr);  // unknown diameter, several sizes
}
