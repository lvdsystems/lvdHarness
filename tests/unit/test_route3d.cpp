// SPDX-License-Identifier: Apache-2.0
// 3D stage: mechanical context from STEP (R3D-01), file record (PRJ-03), hostile input (IO-07).
#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

#include "core/document.h"
#include "core/harness_io.h"
#include "core/ops.h"
#include "core/uuid.h"
#include "geom/kernel.h"
#include "io/step/step_export.h"
#include "route3d/context.h"
#include "route3d/harness3d.h"
#include "route3d/interference.h"
#include "route3d/step_export.h"
#include "io/step/step_import.h"
#include "checks/checks.h"
#include "formboard/formboard.h"
#include "lib/flat_cable.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <numbers>

namespace fs = std::filesystem;
using namespace lvd;

namespace {

struct TempDir {
    fs::path dir = fs::temp_directory_path() / ("lvdh_r3d_" + core::newUuid());
    TempDir() { fs::create_directories(dir); }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

// Chassis { Bracket, Bracket (moved 200 mm along X), Cover (red) }
fs::path writeChassis(const fs::path& dir) {
    namespace step = io::step_iges;
    auto box = geom::makeBox(100, 50, 20);
    auto plate = geom::makeBox(300, 200, 2);
    EXPECT_TRUE(box && plate);
    step::ImportedNode root;
    root.name = "Chassis";
    step::ImportedNode a;
    a.name = "Bracket";
    a.shape = *box;
    step::ImportedNode b = a;
    b.transform = geom::Transform::translation(200, 0, 0);
    step::ImportedNode cover;
    cover.name = "Cover";
    cover.shape = *plate;
    cover.transform = geom::Transform::translation(0, 0, 100);
    cover.color = step::Color{1.0f, 0.0f, 0.0f, 1.0f};
    root.children = {a, b, cover};
    const fs::path file = dir / "chassis.step";
    auto r = step::exportStep(root, file);
    EXPECT_TRUE(r) << (r ? "" : r.error().message);
    return file;
}

int partIndex(const route3d::LoadedContext& c, const std::string& path) {
    for (std::size_t i = 0; i < c.parts.size(); ++i)
        if (c.parts[i].path == path) return static_cast<int>(i);
    return -1;
}

}  // namespace

TEST(R3D_01, ContextTreeWithStablePathsVisibilityAndTransparency) {
    TempDir tmp;
    const fs::path file = writeChassis(tmp.dir);
    auto c = route3d::loadContext(file);
    ASSERT_TRUE(c) << c.error().message;
    std::vector<std::string> paths;
    for (const auto& p : c->parts) paths.push_back(p.path);
    const int bracket = partIndex(*c, "Chassis/Bracket"), bracket2 = partIndex(*c, "Chassis/Bracket#2"), cover = partIndex(*c, "Chassis/Cover");
    ASSERT_GE(bracket, 0) << ::testing::PrintToString(paths);
    ASSERT_GE(bracket2, 0) << ::testing::PrintToString(paths);
    ASSERT_GE(cover, 0) << ::testing::PrintToString(paths);
    EXPECT_EQ(c->scene->liveInstanceCount(), 3u);
    EXPECT_EQ(c->scene->meshCount(), 2u);  // the two brackets share one mesh
    EXPECT_EQ(c->sha256, route3d::fileSha256(file));
    const core::Aabb box = c->scene->worldBounds();
    ASSERT_TRUE(box.valid);
    EXPECT_NEAR(box.max[0], 300.0, 0.5);
    EXPECT_NEAR(box.max[2], 102.0, 0.5);
    EXPECT_EQ(route3d::subtree(*c, 0).size(), c->parts.size());

    // Hidden cover; the whole chassis transparent.
    core::MechanicalContext state{"chassis.step", c->sha256, {"Chassis/Cover"}, {"Chassis"}};
    route3d::applyState(*c, state);
    const auto& coverInst = c->scene->instance(c->parts[static_cast<std::size_t>(cover)].instances.at(0));
    EXPECT_FALSE(coverInst.visible);
    const auto& b2 = c->scene->instance(c->parts[static_cast<std::size_t>(bracket2)].instances.at(0));
    EXPECT_TRUE(b2.visible);
    EXPECT_GT(b2.rgba & 0xFFu, 0u);
    EXPECT_LT(b2.rgba & 0xFFu, 0xFFu);  // ghost
    EXPECT_EQ(c->parts[static_cast<std::size_t>(cover)].rgba, 0xFF0000FFu);
    // Back to normal.
    route3d::applyState(*c, core::MechanicalContext{"chassis.step", {}, {}, {}});
    EXPECT_TRUE(c->scene->instance(c->parts[static_cast<std::size_t>(cover)].instances.at(0)).visible);
    EXPECT_EQ(c->scene->instance(c->parts[static_cast<std::size_t>(bracket)].instances.at(0)).rgba & 0xFFu,
              c->parts[static_cast<std::size_t>(bracket)].instanceRgba & 0xFFu);
}

TEST(IO_07, ContextFromABrokenFileFailsWithAMessage) {
    TempDir tmp;
    const fs::path bad = tmp.dir / "bad.step";
    std::ofstream(bad) << "ISO-10303-21;\nHEADER;\nthis is not STEP\n";
    auto c = route3d::loadContext(bad);
    ASSERT_FALSE(c);
    EXPECT_FALSE(c.error().message.empty());
    EXPECT_FALSE(route3d::loadContext(tmp.dir / "missing.step"));
}

TEST(R3D_01, ContextRecordIsOneUndoStepAndChecked) {
    core::HarnessDocument doc(core::Harness{core::newUuid()});
    ASSERT_TRUE(core::ops::setContext(doc, core::MechanicalContext{"mech/chassis.step", {}, {"Chassis/Cover"}, {}}));
    ASSERT_TRUE(doc.harness().context);
    EXPECT_EQ(doc.harness().context->hidden.size(), 1u);
    EXPECT_FALSE(core::ops::setContext(doc, core::MechanicalContext{"C:/mech/chassis.step", {}, {}, {}}));
    EXPECT_FALSE(core::ops::setContext(doc, core::MechanicalContext{"/mech/chassis.step", {}, {}, {}}));
    EXPECT_FALSE(core::ops::setContext(doc, core::MechanicalContext{"a.step", "xyz", {}, {}}));
    doc.undo();
    EXPECT_FALSE(doc.harness().context);
}

namespace {
core::Harness demoHarness() {
    auto h = core::loadHarnessFile(fs::path(LVD_TEST_DATA_DIR) / "demo" / "harnesses" / "W1.lvdhw");
    EXPECT_TRUE(h);
    return h ? *h : core::Harness{};
}
}  // namespace

TEST(R3D_02, UnplacedNodesFollowTheLayoutAndPlacingStoresThem) {
    core::HarnessDocument doc(demoHarness());
    const core::Id p1 = doc.harness().nodes[0].id, branch = doc.harness().nodes[2].id;
    route3d::Placement p = route3d::place(doc.harness());
    const layout::Flat flat = layout::flatten(doc.harness());
    EXPECT_EQ(p.node.at(p1).x, flat.pos.at(p1).x);
    EXPECT_EQ(p.node.at(p1).y, -flat.pos.at(p1).y);  // layout Y down, 3D Y up
    EXPECT_EQ(p.node.at(p1).z, 0.0);
    EXPECT_FALSE(p.placed.at(p1));
    EXPECT_TRUE(p.length3d.empty());
    EXPECT_EQ(route3d::placeFromLayout(doc), doc.harness().nodes.size());
    p = route3d::place(doc.harness());
    EXPECT_TRUE(p.placed.at(p1));
    // The layout keeps every segment at its length, so the 3D lengths agree and nothing is reported.
    EXPECT_NEAR(p.length3d.at(doc.harness().segments[0].id), doc.harness().segments[0].length, 0.2);
    EXPECT_TRUE(route3d::fixedLengthNotes(doc.harness()).empty());
    doc.undo();
    EXPECT_FALSE(doc.harness().nodes[0].position3d);
    (void)branch;
}

TEST(R3D_02, ANodeAddedAfterRoutingShowsBesideItsPlacedNeighbour) {
    core::HarnessDocument doc(demoHarness());
    const core::Id branch = doc.harness().nodes[2].id;
    route3d::placeFromLayout(doc);
    std::vector<std::pair<core::Id, core::Point3>> up;  // the routed harness 50 mm above the layout plane
    for (const core::Node& n : doc.harness().nodes) up.emplace_back(n.id, core::Point3{n.position3d->x, n.position3d->y, 50.0});
    route3d::moveNodes3d(doc, up);
    // A connector added in the netlist, its node and a 120 mm segment to the branch point drawn in the layout.
    core::Connector c;
    c.refdes = "P9";
    const core::Id p9 = core::ops::addConnector(doc, c);
    ASSERT_EQ(layout::ensureTerminationNodes(doc), 2u);  // with SP1, which has none in the sample
    const auto it = std::find_if(doc.harness().nodes.begin(), doc.harness().nodes.end(), [&](const core::Node& n) { return n.ref == p9; });
    ASSERT_NE(it, doc.harness().nodes.end());
    const core::Id node = it->id;
    ASSERT_TRUE(layout::addSegment(doc, branch, node, 120));
    const route3d::Placement p = route3d::place(doc.harness());
    const layout::Flat flat = layout::flatten(doc.harness());
    EXPECT_FALSE(p.placed.at(node));
    EXPECT_EQ(p.node.at(node).z, 50.0);
    EXPECT_NEAR(p.node.at(node).x - p.node.at(branch).x, flat.pos.at(node).x - flat.pos.at(branch).x, 1e-9);
    EXPECT_NEAR(p.node.at(node).y - p.node.at(branch).y, -(flat.pos.at(node).y - flat.pos.at(branch).y), 1e-9);
    // Placing stores it there, not back on the layout plane.
    EXPECT_EQ(route3d::placeFromLayout(doc), 2u);
    EXPECT_EQ(core::findById(doc.harness().nodes, node)->position3d->z, 50.0);
}

TEST(R3D_08, FreeSegmentsTakeTheLengthFrom3dFixedOnesAreReported) {
    core::HarnessDocument doc(demoHarness());
    route3d::placeFromLayout(doc);
    const core::Id p1 = doc.harness().nodes[0].id;
    const core::Id b1 = doc.harness().segments[0].id, b2 = doc.harness().segments[1].id;
    ASSERT_TRUE(layout::setSegmentsFixed(doc, {b1}, false));
    layout::setAllWireLengthMode(doc, core::LengthMode::Auto);
    const double wire = doc.harness().wires[0].length;
    // Lift P1 by 100 mm: free B1 (300 mm) becomes the slanted distance; the wire follows, one undo step.
    core::Point3 at = *doc.harness().nodes[0].position3d;
    at.z += 100;
    route3d::moveNodes3d(doc, {{p1, at}});
    const double expected = std::round(std::hypot(300.0, 100.0));
    EXPECT_EQ(doc.harness().segments[0].length, expected);
    EXPECT_NEAR(doc.harness().wires[0].length, wire + expected - 300.0, 1e-6);
    doc.undo();
    EXPECT_EQ(doc.harness().segments[0].length, 300.0);
    EXPECT_EQ(doc.harness().wires[0].length, wire);
    // A detour on fixed B2 (150 mm): the length stays, the path is reported as too long.
    const route3d::Placement p = route3d::place(doc.harness());
    const core::Point3 a = p.path.at(b2).front(), b = p.path.at(b2).back();
    ASSERT_TRUE(route3d::setSegmentPath3d(doc, b2, {{a.x, a.y, a.z + 80}, {b.x, b.y, b.z + 80}}));
    EXPECT_EQ(doc.harness().segments[1].length, 150.0);
    const auto notes = route3d::fixedLengthNotes(doc.harness());
    ASSERT_EQ(notes.size(), 1u);
    EXPECT_EQ(notes[0].segment, b2);
    // Two right-angle bends at the minimum radius: the path is shorter than its 310 mm polyline.
    const route3d::BentPath bent = route3d::place(doc.harness()).bent.at(b2);
    EXPECT_LT(notes[0].length3d, 150.0 + 160.0);
    EXPECT_NEAR(notes[0].length3d, bent.length, 1e-9);
    EXPECT_GT(notes[0].length3d, 150.0);
    EXPECT_FALSE(route3d::setSegmentPath3d(doc, b2, {{1e9, 0, 0}}));
}

TEST(R3D_06, HarnessDrawnAsTubesBallsAndNodes) {
    const core::Harness h = demoHarness();
    render::Scene scene;
    route3d::HarnessLayer layer;
    const route3d::Placement p = route3d::place(h);
    layer.build(scene, h, p, layout::analyze(h), {h.segments[0].id});
    // 2 straight segments + 3 nodes (P1, P2, branch point; SP1 has no node in the demo file) + the key mark of each
    // connector body (R3D-02)
    const std::size_t instances = h.segments.size() + h.nodes.size() + p.bodies.size();
    EXPECT_EQ(p.bodies.size(), 2u);
    EXPECT_EQ(scene.liveInstanceCount(), instances);
    bool sawSelected = false;
    for (render::InstanceId id : layer.instances()) {
        const auto pick = layer.pick(scene.instance(id).userId);
        ASSERT_TRUE(pick);
        if (scene.instance(id).selected) {
            sawSelected = true;
            EXPECT_EQ(pick->id, h.segments[0].id);
        }
    }
    EXPECT_TRUE(sawSelected);
    EXPECT_FALSE(layer.pick(3));  // context parts use small user ids
    // Rebuilding replaces the instances without adding meshes.
    const std::size_t meshes = scene.meshCount();
    layer.build(scene, h, p, layout::analyze(h));
    EXPECT_EQ(scene.meshCount(), meshes);
    EXPECT_EQ(scene.liveInstanceCount(), instances);
}

TEST(R3D_05, CornersBecomeArcsOfTheBendRadius) {
    // An L: 100 mm along X, 100 mm along Y, radius 20.
    const std::vector<core::Point3> l{{0, 0, 0}, {100, 0, 0}, {100, 100, 0}};
    route3d::BentPath b = route3d::bendPath(l, 20);
    ASSERT_EQ(b.pieces.size(), 3u);
    EXPECT_FALSE(b.pieces[0].arc);
    ASSERT_TRUE(b.pieces[1].arc);
    EXPECT_NEAR(b.pieces[1].radius, 20, 1e-9);
    EXPECT_NEAR(b.pieces[1].angle, std::numbers::pi / 2, 1e-9);
    EXPECT_NEAR(b.pieces[1].centre.x, 80, 1e-9);
    EXPECT_NEAR(b.pieces[1].centre.y, 20, 1e-9);
    EXPECT_NEAR(b.length, 80 + 80 + 20 * std::numbers::pi / 2, 1e-9);
    EXPECT_TRUE(b.tight.empty());
    for (const core::Point3& s : b.samples)  // every sample of the arc is on the circle
        if (s.x > 80 + 1e-9 && s.y < 20 - 1e-9) EXPECT_NEAR(std::hypot(s.x - 80, s.y - 20), 20, 1e-6);
    // Radius 200 does not fit in 100 mm runs: the largest arc that fits, listed as tight.
    b = route3d::bendPath(l, 200);
    ASSERT_EQ(b.tight.size(), 1u);
    EXPECT_EQ(b.tight[0].point, 0);
    EXPECT_NEAR(b.tight[0].radius, 100, 1e-9);
    // Straight on: no arc.
    b = route3d::bendPath({{0, 0, 0}, {50, 0, 0}, {100, 0, 0}}, 20);
    EXPECT_NEAR(b.length, 100, 1e-9);
    for (const auto& piece : b.pieces) EXPECT_FALSE(piece.arc);
}

TEST(CHK_07, BendsTighterThanTheMinimumRadiusAreReported) {
    core::HarnessDocument doc(demoHarness());
    route3d::placeFromLayout(doc);
    const lib::Library library;
    auto bendIssues = [&](const std::string& text = " bends at a radius ") {
        int n = 0;
        for (const core::Issue& i : checks::run(doc.harness(), library))
            n += i.code == "CHK-07" && i.message.find(text) != std::string::npos ? 1 : 0;
        return n;
    };
    EXPECT_EQ(bendIssues(), 0);
    const core::Id b2 = doc.harness().segments[1].id;
    const layout::BendRadius need = layout::minBendRadius(doc.harness(), b2, layout::analyze(doc.harness()), nullptr);
    EXPECT_GT(need.radius, 0.0);
    EXPECT_FALSE(need.governing.empty());
    // A zigzag with 4 mm runs between the bends cannot reach the minimum radius.
    const route3d::Placement p = route3d::place(doc.harness());
    const core::Point3 a = p.path.at(b2).front();
    ASSERT_TRUE(route3d::setSegmentPath3d(doc, b2, {{a.x, a.y, a.z + 40}, {a.x + 4, a.y, a.z + 40}, {a.x + 4, a.y, a.z}}));
    const route3d::Placement q = route3d::place(doc.harness());
    EXPECT_FALSE(q.bent.at(b2).tight.empty());
    EXPECT_EQ(bendIssues(), static_cast<int>(q.bent.at(b2).tight.size()));
}

TEST(R3D_12, TightBendsAreDrawnInRed) {
    core::HarnessDocument doc(demoHarness());
    route3d::placeFromLayout(doc);
    const core::Id b2 = doc.harness().segments[1].id;
    auto redInstances = [&] {
        render::Scene scene;
        route3d::HarnessLayer layer;
        const route3d::Placement p = route3d::place(doc.harness());
        layer.build(scene, doc.harness(), p, layout::analyze(doc.harness()));
        int n = 0;
        for (render::InstanceId id : layer.instances()) n += scene.instance(id).rgba == 0xFF1A1AFFu ? 1 : 0;
        return std::pair{n, p};
    };
    EXPECT_EQ(redInstances().first, 0);
    const core::Point3 a = route3d::place(doc.harness()).path.at(b2).front();
    // A wide corner (400 mm runs): its arc fits, not red.
    ASSERT_TRUE(route3d::setSegmentPath3d(doc, b2, {{a.x, a.y, a.z + 400}}));
    EXPECT_EQ(redInstances().first, 0);
    // The zigzag of 4 mm runs: its arcs are below the minimum and drawn red, marked on their pieces.
    ASSERT_TRUE(route3d::setSegmentPath3d(doc, b2, {{a.x, a.y, a.z + 40}, {a.x + 4, a.y, a.z + 40}, {a.x + 4, a.y, a.z}}));
    const auto [red, p] = redInstances();
    EXPECT_GT(red, 0);
    int tightPieces = 0;
    for (const route3d::PathPiece& piece : p.bent.at(b2).pieces) tightPieces += piece.arc && piece.tight ? 1 : 0;
    EXPECT_EQ(tightPieces, static_cast<int>(p.bent.at(b2).tight.size()));
}

TEST(R3D_11, TheBundleLeavesAConnectorStraightAlongItsRearAxis) {
    core::HarnessDocument doc(demoHarness());
    route3d::placeFromLayout(doc);
    const core::Node* connector = nullptr;
    for (const core::Node& n : doc.harness().nodes)
        if (n.kind == core::NodeKind::Connector) connector = &n;
    ASSERT_TRUE(connector);
    const core::Id cid = connector->id;
    const double straight = route3d::straightExit(doc.harness(), *connector, nullptr);
    EXPECT_DOUBLE_EQ(straight, 15.0);  // the body drawn without library solids
    const core::Segment* seg = nullptr;
    for (const core::Segment& s : doc.harness().segments)
        if (s.a == cid || s.b == cid) seg = &s;
    ASSERT_TRUE(seg);
    const core::Id sid = seg->id;
    const route3d::Placement p0 = route3d::place(doc.harness());
    const double before = p0.bent.at(sid).length;
    // Rear axis set across the run: the path leaves along the axis, straight for the body, then bends at the
    // minimum radius towards the other end; longer than the straight line.
    const core::Point3 axis = p0.axis.at(cid);
    const core::Point3 across = std::fabs(axis.z) < 0.9 ? core::Point3{0, 0, 1} : core::Point3{1, 0, 0};
    ASSERT_TRUE(route3d::setNodeAxis3d(doc, cid, across));
    const route3d::Placement p = route3d::place(doc.harness());
    const route3d::BentPath& bent = p.bent.at(sid);
    ASSERT_GE(bent.pieces.size(), 2u);
    const bool fromA = seg->a == cid;
    const route3d::PathPiece& first = fromA ? bent.pieces.front() : bent.pieces.back();
    ASSERT_FALSE(first.arc);
    const core::Point3 node = p.node.at(cid);
    const core::Point3 far = fromA ? first.b : first.a;
    const core::Point3 run{far.x - node.x, far.y - node.y, far.z - node.z};
    const double len = std::sqrt(run.x * run.x + run.y * run.y + run.z * run.z);
    EXPECT_GE(len, straight - 1e-6);
    EXPECT_NEAR((run.x * across.x + run.y * across.y + run.z * across.z) / len, 1.0, 1e-9);  // along the axis
    const route3d::PathPiece& bend = fromA ? bent.pieces[1] : bent.pieces[bent.pieces.size() - 2];
    EXPECT_TRUE(bend.arc);
    EXPECT_GT(bent.length, before);
    for (const route3d::TightBend& t : bent.tight) EXPECT_EQ(t.node, cid);  // a tight bend here is the one behind it
    // A file saved by an earlier version (another length for the same path) is brought in line on opening: one
    // undo step, the segment named.
    core::Harness old = doc.harness();
    for (core::Segment& s : old.segments)
        if (s.id == sid) {
            s.fixed = false;  // a free segment takes its length from 3D
            s.length = 1.0;
        }
    core::HarnessDocument saved(std::move(old));
    const std::vector<std::string> names = route3d::updateLengthsFrom3d(saved);
    ASSERT_EQ(names.size(), 1u);
    EXPECT_EQ(names[0], seg->name);
    EXPECT_NEAR(core::findById(saved.harness().segments, sid)->length, std::round(bent.length), 1e-9);
    EXPECT_TRUE(route3d::updateLengthsFrom3d(saved).empty());  // nothing more to do
    saved.undo();
    EXPECT_EQ(core::findById(saved.harness().segments, sid)->length, 1.0);
}

TEST(CHK_07, CornersWithNoRoomForABendAreReported) {
    core::HarnessDocument doc(demoHarness());
    route3d::placeFromLayout(doc);
    const lib::Library library;
    auto issues = [&](const std::string& text) {
        int n = 0;
        for (const core::Issue& i : checks::run(doc.harness(), library))
            n += i.code == "CHK-07" && i.message.find(text) != std::string::npos ? 1 : 0;
        return n;
    };
    EXPECT_EQ(issues("degrees"), 0);
    // A node joining two segments, lifted out of their line: a corner with no bend.
    for (const core::Node& n : doc.harness().nodes) {
        int at = 0;
        for (const core::Segment& s : doc.harness().segments) at += (s.a == n.id || s.b == n.id) ? 1 : 0;
        if (n.kind == core::NodeKind::Connector || at != 2) continue;
        const core::Point3 q = route3d::place(doc.harness()).node.at(n.id);
        // A gentle corner with long runs either side: the bundle bends through it, nothing to report.
        route3d::moveNodes3d(doc, {{n.id, {q.x, q.y, q.z + 80}}});
        EXPECT_EQ(issues("too short to bend through it"), 0);
        // A right angle 3 mm from the node on both sides: too tight.
        const core::Point3 o = route3d::place(doc.harness()).node.at(n.id);
        std::vector<const core::Segment*> two;
        for (const core::Segment& s : doc.harness().segments)
            if (s.a == n.id || s.b == n.id) two.push_back(&s);
        const core::Id s0 = two[0]->id, s1 = two[1]->id;
        ASSERT_TRUE(route3d::setSegmentPath3d(doc, s0, {{o.x, o.y, o.z + 3}}));
        ASSERT_TRUE(route3d::setSegmentPath3d(doc, s1, {{o.x, o.y + 3, o.z}}));
        EXPECT_EQ(issues("too short to bend through it"), 1);
        return;
    }
    GTEST_SKIP() << "the demo has no node joining just two segments";
}

namespace {
void collect(const io::step_iges::ImportedNode& n, std::vector<const io::step_iges::ImportedNode*>& leaves, std::vector<std::string>& names) {
    names.push_back(n.name);
    if (n.shape) leaves.push_back(&n);
    for (const auto& c : n.children) collect(c, leaves, names);
}
}  // namespace

TEST(STP_01, HarnessExportsAsAStepAssemblyThatReadsBack) {
    TempDir tmp;
    core::HarnessDocument doc(demoHarness());
    route3d::placeFromLayout(doc);
    // A bend on B1, so that the bundle has a torus section.
    const route3d::Placement p = route3d::place(doc.harness());
    const core::Id b1 = doc.harness().segments[0].id;
    const core::Point3 a = p.path.at(b1).front(), b = p.path.at(b1).back();
    ASSERT_TRUE(route3d::setSegmentPath3d(doc, b1, {{(a.x + b.x) / 2, (a.y + b.y) / 2, 80}}));
    const fs::path out = tmp.dir / "w1.step";
    auto r = route3d::exportHarnessStep(doc.harness(), nullptr, out);
    ASSERT_TRUE(r) << r.error().message;
    EXPECT_EQ(r->bundles, doc.harness().segments.size());
    EXPECT_EQ(r->coverings, doc.harness().coverings.size());
    EXPECT_EQ(r->bodies, 2u);  // P1 and P2 (the branch point has no body)
    auto back = io::step_iges::importFile(out);
    ASSERT_TRUE(back) << back.error().message;
    std::vector<const io::step_iges::ImportedNode*> leaves;
    std::vector<std::string> names;
    collect(back->root, leaves, names);
    EXPECT_EQ(leaves.size(), r->bundles + r->coverings + r->bodies);
    for (const char* n : {"P1", "P2", "B1", "B2"})
        EXPECT_NE(std::find(names.begin(), names.end(), n), names.end()) << n << " in " << ::testing::PrintToString(names);
    // The file is in the 3D coordinates: P1's envelope box (no library: 20 x 20 x 15 mm) starts at its node and goes
    // back along its axis, towards B1.
    const core::Point3 p1 = *doc.harness().nodes[0].position3d;
    const core::Point3 axis = route3d::place(doc.harness()).axis.at(doc.harness().nodes[0].id);
    bool found = false;
    for (const auto* leaf : leaves) {
        if (leaf->name != "P1") continue;
        auto box = geom::bounds(*leaf->shape);
        ASSERT_TRUE(box);
        EXPECT_NEAR((box->min[0] + box->max[0]) / 2 + leaf->transform.m[3], p1.x + axis.x * 7.5, 0.5);
        EXPECT_NEAR((box->min[1] + box->max[1]) / 2 + leaf->transform.m[7], p1.y + axis.y * 7.5, 0.5);
        EXPECT_NEAR((box->min[2] + box->max[2]) / 2 + leaf->transform.m[11], p1.z + axis.z * 7.5, 0.5);
        found = true;
    }
    EXPECT_TRUE(found);

    // STP-03: with the mechanical context as a second branch of the assembly.
    const fs::path chassis = writeChassis(tmp.dir);
    route3d::StepExportOptions opt;
    opt.context = chassis;
    r = route3d::exportHarnessStep(doc.harness(), nullptr, tmp.dir / "w1_ctx.step", opt);
    ASSERT_TRUE(r) << r.error().message;
    EXPECT_TRUE(r->withContext);
    back = io::step_iges::importFile(tmp.dir / "w1_ctx.step");
    ASSERT_TRUE(back) << back.error().message;
    leaves.clear();
    names.clear();
    collect(back->root, leaves, names);
    EXPECT_EQ(leaves.size(), r->bundles + r->coverings + r->bodies + 3);  // + Bracket, Bracket, Cover
    EXPECT_NE(std::find(names.begin(), names.end(), "Cover"), names.end());
    // A missing context fails with a message.
    opt.context = tmp.dir / "missing.step";
    EXPECT_FALSE(route3d::exportHarnessStep(doc.harness(), nullptr, tmp.dir / "x.step", opt));
}
TEST(R3D_08, DraggingANodeKeepsTheFixedLengthAndCarriesItsSide) {
    core::HarnessDocument doc(demoHarness());
    route3d::placeFromLayout(doc);
    const core::Harness& h = doc.harness();
    const core::Id p1 = h.nodes[0].id, p2 = h.nodes[1].id, branch = h.nodes[2].id;
    const layout::Analysis an = layout::analyze(h, nullptr);
    const route3d::Placement before = route3d::place(h);
    auto dist = [](const core::Point3& a, const core::Point3& b) { return std::hypot(a.x - b.x, a.y - b.y, a.z - b.z); };
    // P1 pulled 500 mm up: fixed B1 (300 mm) keeps its length, P1 turns about the branch point towards the target.
    core::Point3 target = before.node.at(p1);
    target.z += 500;
    route3d::NodeMove3d m = route3d::planNodeMove3d(h, an, nullptr, p1, target);
    EXPECT_TRUE(m.fixed);
    EXPECT_TRUE(m.held);
    EXPECT_EQ(m.segment, h.segments[0].id);
    EXPECT_NEAR(m.length, 300.0, 0.01);
    EXPECT_NEAR(dist(m.nodes.at(p1), before.node.at(branch)), 300.0, 0.01);
    EXPECT_GT(m.nodes.at(p1).z, 100.0);
    EXPECT_EQ(m.nodes.size(), 1u);  // an end connector moves alone
    const std::size_t steps = doc.undoCount();
    route3d::applyNodeMove3d(doc, m);
    EXPECT_EQ(doc.undoCount(), steps + 1);
    EXPECT_TRUE(route3d::fixedLengthNotes(doc.harness()).empty());
    EXPECT_EQ(doc.harness().segments[0].length, 300.0);
    doc.undo();
    // Typed or placed on the context (keepFixed false): exactly at the target, the length is then reported.
    m = route3d::planNodeMove3d(h, an, nullptr, p1, target, false);
    EXPECT_FALSE(m.held);
    EXPECT_NEAR(dist(m.nodes.at(p1), target), 0.0, 1e-9);
    // A free B1 stretches to the target.
    ASSERT_TRUE(layout::setSegmentsFixed(doc, {h.segments[0].id}, false));
    m = route3d::planNodeMove3d(doc.harness(), an, nullptr, p1, target);
    EXPECT_FALSE(m.fixed);
    EXPECT_NEAR(dist(m.nodes.at(p1), target), 0.0, 1e-9);
    doc.undo();
    // The branch point carries P2 (its side) by the same offset; B1 to P1 keeps 300 mm.
    target = before.node.at(branch);
    target.y += 400;
    m = route3d::planNodeMove3d(doc.harness(), an, nullptr, branch, target);
    ASSERT_TRUE(m.nodes.contains(p2));
    const core::Point3 db{m.nodes.at(branch).x - before.node.at(branch).x, m.nodes.at(branch).y - before.node.at(branch).y,
                          m.nodes.at(branch).z - before.node.at(branch).z};
    EXPECT_NEAR(m.nodes.at(p2).x - before.node.at(p2).x, db.x, 1e-9);
    EXPECT_NEAR(m.nodes.at(p2).y - before.node.at(p2).y, db.y, 1e-9);
    EXPECT_NEAR(dist(m.nodes.at(branch), before.node.at(p1)), 300.0, 0.01);
}

TEST(R3D_08, AControlPointCannotPullAFixedSegmentLonger) {
    core::HarnessDocument doc(demoHarness());
    route3d::placeFromLayout(doc);
    core::Segment b2 = doc.harness().segments[1];  // 150 mm between its nodes
    b2.length = 200.0;  // 50 mm of slack
    ASSERT_TRUE(layout::updateSegment(doc, b2));
    const route3d::Placement p = route3d::place(doc.harness());
    const core::Point3 a = p.path.at(b2.id).front(), b = p.path.at(b2.id).back();
    const core::Point3 mid{(a.x + b.x) / 2, (a.y + b.y) / 2, (a.z + b.z) / 2};
    ASSERT_TRUE(route3d::setSegmentPath3d(doc, b2.id, {mid}));
    const layout::Analysis an = layout::analyze(doc.harness(), nullptr);
    const core::Point3 up{mid.x, mid.y, mid.z + 500};
    const core::Point3 q = route3d::limitControlPoint(doc.harness(), an, nullptr, b2.id, 0, mid, up);
    EXPECT_GT(q.z - mid.z, 50.0);
    EXPECT_LT(q.z - mid.z, 120.0);
    ASSERT_TRUE(route3d::setSegmentPath3d(doc, b2.id, {q}));
    const double l = route3d::place(doc.harness()).length3d.at(b2.id);
    EXPECT_LE(l, 200.0 + 1e-6);
    EXPECT_GT(l, 199.0);
    // A free segment is not limited.
    ASSERT_TRUE(layout::setSegmentsFixed(doc, {b2.id}, false));
    const core::Point3 f = route3d::limitControlPoint(doc.harness(), an, nullptr, b2.id, 0, q, up);
    EXPECT_EQ(f.z, up.z);
}

namespace {

const lib::Library& builtinLibrary() {
    static const lib::Library* l = [] {
        auto* x = new lib::Library;
        const lib::LibraryRoot roots[] = {{lib::Layer::Builtin, LVD_BUILTIN_LIBRARY_DIR}};
        x->load(roots);
        return x;
    }();
    return *l;
}

double norm(const core::Point3& a) {
    return std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z);
}

}  // namespace

TEST(R3D_02, ConnectorBodiesComeFromTheLibraryAndFollowTheAxis) {
    core::HarnessDocument doc(demoHarness());
    route3d::placeFromLayout(doc);
    const lib::Library& lib = builtinLibrary();
    const core::Id p1 = doc.harness().nodes[0].id, branch = doc.harness().nodes[2].id;
    route3d::Placement p = route3d::place(doc.harness(), &lib);
    ASSERT_TRUE(p.bodies.contains(p1));
    EXPECT_TRUE(p.bodies.at(p1).fromLibrary);  // DE-9S from the D-Sub generator
    EXPECT_EQ(p.bodies.at(p1).solids.size(), 3u);
    EXPECT_FALSE(p.bodies.contains(branch));
    // Automatic: towards its segment (B1 runs straight to the branch point).
    const core::Point3 to{p.node.at(branch).x - p.node.at(p1).x, p.node.at(branch).y - p.node.at(p1).y, p.node.at(branch).z - p.node.at(p1).z};
    const core::Point3 uz = p.axis.at(p1);
    EXPECT_NEAR((uz.x * to.x + uz.y * to.y + uz.z * to.z) / norm(to), 1.0, 1e-9);
    // Set by hand: normalised, one undo step; zero is refused.
    ASSERT_TRUE(route3d::setNodeAxis3d(doc, p1, core::Point3{0, 0, 5}));
    EXPECT_EQ(*doc.harness().nodes[0].axis3d, (core::Point3{0, 0, 1}));
    p = route3d::place(doc.harness(), &lib);
    EXPECT_NEAR(p.axis.at(p1).z, 1.0, 1e-12);
    EXPECT_NEAR(p.bodies.at(p1).solids[0].uz.z, 1.0, 1e-12);
    EXPECT_FALSE(route3d::setNodeAxis3d(doc, p1, core::Point3{0, 0, 0}));
    doc.undo();
    EXPECT_FALSE(doc.harness().nodes[0].axis3d);
}

TEST(R3D_02, ConnectorRollTurnsTheKeyAboutTheAxis) {
    core::HarnessDocument doc(demoHarness());
    route3d::placeFromLayout(doc);
    const core::Id p1 = doc.harness().nodes[0].id;
    ASSERT_TRUE(route3d::setNodeAxis3d(doc, p1, core::Point3{1, 0, 0}));  // cable leaves along +X
    auto frame = [&] { return route3d::place(doc.harness()).bodies.at(p1); };
    // Reference: key up (+Z), the frame right-handed.
    route3d::NodeBody b = frame();
    EXPECT_NEAR(b.uy.z, 1.0, 1e-12);
    EXPECT_NEAR(b.ux.y, 1.0, 1e-12);
    // A quarter turn about +X (right-hand rule) puts the key on -Y; normalised, one undo step each.
    const std::size_t undo = doc.undoCount();
    ASSERT_TRUE(route3d::setNodeRoll3d(doc, p1, 450));
    EXPECT_EQ(doc.harness().nodes[0].roll3d, 90.0);
    b = frame();
    EXPECT_NEAR(b.uy.y, -1.0, 1e-12);
    EXPECT_NEAR(b.uz.x, 1.0, 1e-12);
    EXPECT_NEAR(b.solids[0].uy.y, -1.0, 1e-12);  // the body solids follow (and so does the STEP export)
    ASSERT_TRUE(route3d::setNodeRoll3d(doc, p1, -90));
    EXPECT_EQ(doc.harness().nodes[0].roll3d, 270.0);
    ASSERT_TRUE(route3d::setNodeRoll3d(doc, p1, 720));  // 0 is the default: cleared
    EXPECT_FALSE(doc.harness().nodes[0].roll3d);
    EXPECT_EQ(doc.undoCount(), undo + 3);
    EXPECT_FALSE(route3d::setNodeRoll3d(doc, p1, std::nan("")));
    // The roll that points the key at a direction, back.
    EXPECT_NEAR(route3d::rollToward({1, 0, 0}, {0, -1, 0}), 90.0, 1e-9);
    EXPECT_NEAR(route3d::rollToward({1, 0, 0}, {0, 0, -1}), 180.0, 1e-9);
    // Close to vertical the reference moves smoothly (no quarter-turn jump), and a vertical axis has the key on +Y.
    route3d::NodeBody a1, a2;
    for (auto [axis, out] : {std::pair{core::Point3{0, 0.1, 0.995}, &a1}, std::pair{core::Point3{0, 0.08, 0.997}, &a2}}) {
        ASSERT_TRUE(route3d::setNodeAxis3d(doc, p1, axis));
        *out = frame();
    }
    EXPECT_GT(a1.uy.x * a2.uy.x + a1.uy.y * a2.uy.y + a1.uy.z * a2.uy.z, 0.99);
    ASSERT_TRUE(route3d::setNodeAxis3d(doc, p1, core::Point3{0, 0, 1}));
    EXPECT_NEAR(frame().uy.y, 1.0, 1e-12);
}

TEST(R3D_07, RoutingAidsSitOnAControlPointFollowItAndAreChecked) {
    core::HarnessDocument doc(demoHarness());
    route3d::placeFromLayout(doc);
    const lib::Library& lib = builtinLibrary();
    const core::Id b1 = doc.harness().segments[0].id;
    route3d::Placement p = route3d::place(doc.harness(), &lib);
    const core::Point3 a = p.path.at(b1).front(), b = p.path.at(b1).back();
    const core::Point3 mid{(a.x + b.x) / 2, (a.y + b.y) / 2, (a.z + b.z) / 2};
    // A clamp too large for the 3.6 mm bundle, put 5 mm off the path: it lands on it, with a new control point.
    auto id = route3d::addRoutingAid(doc, b1, {mid.x, mid.y, mid.z + 5}, {"", "MS21919WDG24"}, &lib);
    ASSERT_TRUE(id) << id.error().message;
    ASSERT_EQ(doc.harness().segments[0].path3d.size(), 1u);
    const core::RoutingAid aid = doc.harness().aids.at(0);
    EXPECT_EQ(aid.position, doc.harness().segments[0].path3d[0]);
    EXPECT_NEAR(aid.position.z, mid.z, 0.1);
    EXPECT_NEAR(route3d::aidOffPath(doc.harness(), route3d::place(doc.harness(), &lib), aid), 0.0, 1e-9);
    auto aidIssues = [&](const std::string& text) {
        int n = 0;
        for (const core::Issue& i : checks::run(doc.harness(), lib))
            if (i.code == "CHK-06" && i.object == *id && i.message.find(text) != std::string::npos) ++n;
        return n;
    };
    EXPECT_EQ(aidIssues("will not be held"), 1);
    // Moving its control point moves it.
    const core::Point3 up{mid.x, mid.y, mid.z + 60};
    ASSERT_TRUE(route3d::setSegmentPath3d(doc, b1, {up}, &lib));
    EXPECT_EQ(doc.harness().aids.at(0).position, up);
    // The point is now a corner: the bundle passes through the clamp (R3D-07), so nothing to report.
    EXPECT_EQ(aidIssues("away from the path"), 0);
    // Removing the point leaves the aid off the path: reported.
    ASSERT_TRUE(route3d::setSegmentPath3d(doc, b1, {}, &lib));
    EXPECT_EQ(aidIssues("away from the path"), 1);
    // Deleted like any topology object; its segment stays.
    ASSERT_TRUE(layout::removeTopologyObjects(doc, {*id}));
    EXPECT_TRUE(doc.harness().aids.empty());
    EXPECT_EQ(doc.harness().segments.size(), 2u);
    // On an end node: refused.
    EXPECT_FALSE(route3d::addRoutingAid(doc, b1, a, {}, &lib));
}

TEST(R3D_07, TheBundlePassesThroughAClampAlongItsDirection) {
    core::HarnessDocument doc(demoHarness());
    route3d::placeFromLayout(doc);
    const lib::Library& lib = builtinLibrary();
    const core::Id b1 = doc.harness().segments[0].id;
    route3d::Placement p = route3d::place(doc.harness(), &lib);
    const core::Point3 a = p.path.at(b1).front(), b = p.path.at(b1).back();
    const core::Point3 mid{(a.x + b.x) / 2, (a.y + b.y) / 2, (a.z + b.z) / 2};
    auto id = route3d::addRoutingAid(doc, b1, mid, {"", "MS21919WDG24"}, &lib);
    ASSERT_TRUE(id) << id.error().message;
    // Lift the clamp point: a corner. Without the clamp the arc would cut inside it; with it the bundle passes
    // through the clamp, along the mean direction of the two runs, and bends before and after.
    const core::Point3 up{mid.x, mid.y, mid.z + 60};
    ASSERT_TRUE(route3d::setSegmentPath3d(doc, b1, {up}, &lib));
    p = route3d::place(doc.harness(), &lib);
    EXPECT_NEAR(route3d::aidOffPath(doc.harness(), p, doc.harness().aids.at(0)), 0.0, 0.05);
    int arcs = 0;
    for (const route3d::PathPiece& piece : p.bent.at(b1).pieces) arcs += piece.arc ? 1 : 0;
    EXPECT_EQ(arcs, 2);
    // The same corner without the clamp: one arc, off the point.
    core::Harness bare = doc.harness();
    bare.aids.clear();
    const route3d::Placement q = route3d::place(bare, &lib);
    int bareArcs = 0;
    for (const route3d::PathPiece& piece : q.bent.at(b1).pieces) bareArcs += piece.arc ? 1 : 0;
    EXPECT_EQ(bareArcs, 1);
    double nearest = 1e300;
    for (const core::Point3& s : q.bent.at(b1).samples)
        nearest = std::min(nearest, std::sqrt((s.x - up.x) * (s.x - up.x) + (s.y - up.y) * (s.y - up.y) + (s.z - up.z) * (s.z - up.z)));
    EXPECT_GT(nearest, 1.0);
}

TEST(R3D_11, ABackshellSetsWhereAndAlongWhatTheBundleLeaves) {
    core::HarnessDocument doc(demoHarness());
    route3d::placeFromLayout(doc);
    const lib::Library& lib = builtinLibrary();
    core::Connector c = doc.harness().connectors.at(0);
    auto cp = lib.resolve(c.part);
    ASSERT_TRUE(cp && cp->connector) << c.part.mpn;
    c.accessories = {{"", "GEN-DHOOD-" + cp->connector->shell + "-90T-M-JS"}};
    ASSERT_TRUE(core::ops::updateConnector(doc, c));
    const core::Node* node = nullptr;
    for (const core::Node& n : doc.harness().nodes)
        if (n.ref == c.id) node = &n;
    ASSERT_TRUE(node);
    const route3d::Placement p = route3d::place(doc.harness(), &lib);
    // LIB-06: the hood's solids follow the connector's, the exit sleeve turned along the key side (frame y).
    const route3d::NodeBody& body = p.bodies.at(node->id);
    ASSERT_LT(body.accessoryFrom, body.solids.size());
    const route3d::Solid3d& sleeve = body.solids.back();
    EXPECT_TRUE(sleeve.cylinder);
    EXPECT_NEAR(sleeve.uz.x * body.uy.x + sleeve.uz.y * body.uy.y + sleeve.uz.z * body.uy.z, 1.0, 1e-9);
    // R3D-11: the bundle leaves at the hood's exit point, along the key side.
    const route3d::ConnectorExit e = route3d::connectorExit(doc.harness(), *node, &lib);
    ASSERT_TRUE(e.backshell);
    const core::Point3 at = p.node.at(node->id);
    const core::Point3 start{at.x + body.ux.x * e.point.x + body.uy.x * e.point.y + body.uz.x * e.point.z,
                             at.y + body.ux.y * e.point.x + body.uy.y * e.point.y + body.uz.y * e.point.z,
                             at.z + body.ux.z * e.point.x + body.uy.z * e.point.y + body.uz.z * e.point.z};
    const core::Segment* seg = nullptr;
    for (const core::Segment& s : doc.harness().segments)
        if (s.a == node->id || s.b == node->id) seg = &s;
    ASSERT_TRUE(seg);
    std::vector<core::Point3> pts = p.bent.at(seg->id).samples;
    if (seg->b == node->id) std::reverse(pts.begin(), pts.end());
    std::size_t k = 0;
    while (k < pts.size() && std::hypot(pts[k].x - start.x, pts[k].y - start.y, pts[k].z - start.z) > 1e-6) ++k;
    ASSERT_LT(k + 1, pts.size()) << "the path does not pass the hood's exit";
    const core::Point3 d{pts[k + 1].x - start.x, pts[k + 1].y - start.y, pts[k + 1].z - start.z};
    const double l = std::hypot(d.x, d.y, d.z);
    EXPECT_GT((d.x * body.uy.x + d.y * body.uy.y + d.z * body.uy.z) / l, 0.99);  // the arc starts there, tangent to it
}

TEST(R3D_11, AnAngledConnectorLetsTheBundleOutSideways) {
    core::HarnessDocument doc(demoHarness());
    route3d::placeFromLayout(doc);
    const lib::Library& lib = builtinLibrary();
    core::Connector c = doc.harness().connectors.at(0);
    c.part = {"", "GEN-M12-A5-P-A"};
    c.cavities.clear();
    ASSERT_TRUE(core::ops::updateConnector(doc, c));
    const core::Node* node = nullptr;
    for (const core::Node& n : doc.harness().nodes)
        if (n.ref == c.id) node = &n;
    ASSERT_TRUE(node);
    const route3d::ConnectorExit e = route3d::connectorExit(doc.harness(), *node, &lib);
    EXPECT_TRUE(e.backshell);  // an explicit cable exit
    EXPECT_DOUBLE_EQ(e.dir.y, 1.0);
    // A backshell with its own exit wins.
    c.accessories = {{"", "GEN-DHOOD-E-S-P-JS"}};
    ASSERT_TRUE(core::ops::updateConnector(doc, c));
    EXPECT_DOUBLE_EQ(route3d::connectorExit(doc.harness(), *node, &lib).dir.z, 1.0);
}

TEST(NET_22, AFlatCableAloneOnASegmentIsAFlatBand) {
    // The flat band geometry: flat to world Z, carried round a bend without twist.
    const auto boxes = route3d::bandBoxes({{0, 0, 0}, {100, 0, 0}, {100, 0, 80}});
    ASSERT_EQ(boxes.size(), 2u);
    EXPECT_NEAR(boxes[0].ux.z, 0.0, 1e-12);  // across the band horizontal
    EXPECT_NEAR(std::fabs(boxes[0].uy.z), 1.0, 1e-12);
    EXPECT_NEAR(boxes[1].ux.x * boxes[0].ux.x + boxes[1].ux.y * boxes[0].ux.y + boxes[1].ux.z * boxes[0].ux.z, 1.0, 1e-12);
    EXPECT_NEAR(boxes[1].length, 80.0, 1e-12);

    // The demo with its wires replaced by a flat cable between its two connectors (IDC sockets).
    core::Harness start = demoHarness();
    start.wires.clear();
    start.cables.clear();
    for (core::Connector& c : start.connectors) {
        c.part = {"", "GEN-IDC-2X5-2.54-S"};
        c.cavities.clear();
        c.mate = {};
    }
    core::HarnessDocument doc(std::move(start));
    route3d::placeFromLayout(doc);
    const lib::Library& lib = builtinLibrary();
    auto spec = lib::flatCableSpec(doc.harness(), lib, {"", "GEN-FC-1.27-10"},
                                   {doc.harness().connectors[0].id, doc.harness().connectors[1].id});
    ASSERT_TRUE(spec) << spec.error().message;
    ASSERT_TRUE(core::ops::setFlatCable(doc, *spec));
    const route3d::Placement p = route3d::place(doc.harness(), &lib);
    ASSERT_FALSE(p.bands.empty());
    const route3d::FlatBand band = p.bands.begin()->second;
    EXPECT_DOUBLE_EQ(band.width, 12.7);
    EXPECT_DOUBLE_EQ(band.thickness, 0.9);
    // Drawn as grey boxes, not as a tube; in the STEP model as a band.
    render::Scene scene;
    route3d::HarnessLayer layer;
    layer.build(scene, doc.harness(), p, layout::analyze(doc.harness(), &lib));
    int grey = 0;
    for (render::InstanceId id : layer.instances()) grey += scene.instance(id).rgba == 0x9CA3AFFFu ? 1 : 0;
    EXPECT_GT(grey, 0);
    // Building again (the band mesh is replaced, which moves the scene epoch) and then with another harness (the user
    // picks the next harness of the project) leaves only the instances of the last build in the scene.
    layer.build(scene, doc.harness(), p, layout::analyze(doc.harness(), &lib));
    EXPECT_EQ(scene.liveInstanceCount(), layer.instances().size());
    const core::Harness other = demoHarness();
    layer.build(scene, other, route3d::place(other, &lib), layout::analyze(other, &lib));
    EXPECT_EQ(scene.liveInstanceCount(), layer.instances().size());
    for (render::InstanceId id : layer.instances()) EXPECT_NE(scene.instance(id).rgba, 0x9CA3AFFFu);
    const route3d::StepModel m = route3d::harnessStepModel(doc.harness(), &lib);
    EXPECT_TRUE(std::any_of(m.tubes.begin(), m.tubes.end(), [](const route3d::StepModel::Tube& t) { return t.bandWidth > 0; }));
    const std::filesystem::path out = std::filesystem::temp_directory_path() / ("lvdh_band_" + core::newUuid() + ".step");
    auto written = route3d::exportStepModel(m, out, {});
    ASSERT_TRUE(written) << written.error().message;
    EXPECT_GT(std::filesystem::file_size(out), 1000u);
    std::error_code ec;
    std::filesystem::remove(out, ec);
    // On the formboard: laid flat, as wide as the cable.
    const formboard::Board board = formboard::build(doc.harness(), &lib);
    EXPECT_TRUE(std::any_of(board.runs.begin(), board.runs.end(), [](const formboard::Run& r) { return r.flat && std::fabs(r.diameter - 12.7) < 1e-9; }));
    // Without the library (no part data) the segment is a round bundle again.
    EXPECT_TRUE(route3d::place(doc.harness(), nullptr).bands.empty());
}

TEST(NET_22, FlatCableFoldsAndInterference) {
    // A turn in the band's own plane is a fold; a turn across its flat side a bend.
    const route3d::FlatBand inPlane = route3d::bandCourse({{0, 0, 0}, {100, 0, 0}, {100, 100, 0}}, {0, 1, 0}, 12.7, 0.9);
    ASSERT_EQ(inPlane.folds.size(), 1u);
    EXPECT_EQ(inPlane.folds[0].point, 0);
    EXPECT_NEAR(inPlane.folds[0].angle, 90.0, 1e-9);
    EXPECT_TRUE(route3d::bandCourse({{0, 0, 0}, {100, 0, 0}, {100, 0, 100}}, {0, 1, 0}, 12.7, 0.9).folds.empty());
    // Without a wish at the start the first turn is made a bend.
    EXPECT_TRUE(route3d::bandCourse({{0, 0, 0}, {100, 0, 0}, {100, 100, 0}}, {}, 12.7, 0.9).folds.empty());

    // The demo with a flat cable between its two connectors.
    core::Harness start = demoHarness();
    start.wires.clear();
    start.cables.clear();
    for (core::Connector& c : start.connectors) {
        c.part = {"", "GEN-IDC-2X5-2.54-S"};
        c.cavities.clear();
        c.mate = {};
    }
    core::HarnessDocument doc(std::move(start));
    route3d::placeFromLayout(doc);
    const lib::Library& lib = builtinLibrary();
    auto spec = lib::flatCableSpec(doc.harness(), lib, {"", "GEN-FC-1.27-10"},
                                   {doc.harness().connectors[0].id, doc.harness().connectors[1].id});
    ASSERT_TRUE(spec) << spec.error().message;
    ASSERT_TRUE(core::ops::setFlatCable(doc, *spec));
    route3d::Placement p = route3d::place(doc.harness(), &lib);
    ASSERT_FALSE(p.bands.empty());
    const core::Id sid = p.bands.begin()->first;
    // Where the band runs (from the IDC exits): the middle of its longest straight run.
    const route3d::PathPiece* run = nullptr;
    for (const route3d::PathPiece& x : p.bent.at(sid).pieces)
        if (!x.arc && (!run || x.length() > run->length())) run = &x;
    ASSERT_TRUE(run);
    const core::Point3 a = run->a, b = run->b;
    const core::Point3 mid{(a.x + b.x) / 2, (a.y + b.y) / 2, (a.z + b.z) / 2};
    const core::Point3 across = p.bands.at(sid).across;
    const core::Point3 t{(b.x - a.x), (b.y - a.y), (b.z - a.z)};
    const double tl = std::sqrt(t.x * t.x + t.y * t.y + t.z * t.z);
    const core::Point3 normal{(t.y * across.z - t.z * across.y) / tl, (t.z * across.x - t.x * across.z) / tl, (t.x * across.y - t.y * across.x) / tl};

    // Interference: a 2 mm block beside the centre line, inside the band's width but outside the round bundle.
    {
        const layout::Analysis an = layout::analyze(doc.harness(), &lib);
        render::Scene scene;
        const render::MeshHandle cube = scene.addMesh(route3d::unitCube());
        const render::Vec3 at{static_cast<float>(mid.x + across.x * 4.5), static_cast<float>(mid.y + across.y * 4.5), static_cast<float>(mid.z + across.z * 4.5)};
        const render::InstanceId block = scene.addInstance(cube, render::Mat4::translation(at) * render::Mat4::scale({2, 2, 2}), 0, 9);
        const auto hit = route3d::findInterference(route3d::contextBodies(scene), doc.harness(), p, an);
        ASSERT_EQ(hit.size(), 1u);
        EXPECT_EQ(hit[0].part, 9);
        // The same block 2.5 mm above the band's face: clear.
        const render::Vec3 above{static_cast<float>(at.x + normal.x * 2.5), static_cast<float>(at.y + normal.y * 2.5), static_cast<float>(at.z + normal.z * 2.5)};
        scene.setTransform(block, render::Mat4::translation(above) * render::Mat4::scale({2, 2, 2}));
        EXPECT_TRUE(route3d::findInterference(route3d::contextBodies(scene), doc.harness(), p, an).empty());
        // A round bundle of the same area would not reach the first block.
        route3d::Placement round = p;
        round.bands.clear();
        scene.setTransform(block, render::Mat4::translation(at) * render::Mat4::scale({2, 2, 2}));
        EXPECT_TRUE(route3d::findInterference(route3d::contextBodies(scene), doc.harness(), round, an).empty());
    }

    // Lifted across its flat side: a bend (arc). Pushed sideways in its own plane: a fold, a sharp corner.
    ASSERT_TRUE(route3d::setSegmentPath3d(doc, sid, {{mid.x + normal.x * 60, mid.y + normal.y * 60, mid.z + normal.z * 60}}, &lib));
    p = route3d::place(doc.harness(), &lib);
    EXPECT_TRUE(p.bands.at(sid).folds.empty());
    EXPECT_TRUE(std::any_of(p.bent.at(sid).pieces.begin(), p.bent.at(sid).pieces.end(), [](const route3d::PathPiece& x) { return x.arc; }));
    ASSERT_TRUE(route3d::setSegmentPath3d(doc, sid, {{mid.x + across.x * 60, mid.y + across.y * 60, mid.z + across.z * 60}}, &lib));
    p = route3d::place(doc.harness(), &lib);
    ASSERT_EQ(p.bands.at(sid).folds.size(), 1u);
    const route3d::BandFold fold = p.bands.at(sid).folds[0];
    EXPECT_EQ(fold.point, 0);
    EXPECT_GT(fold.distance, 0.0);
    // No arc at the fold point (a sharp crease), and no tight bend reported for it.
    EXPECT_FALSE(std::any_of(p.bent.at(sid).pieces.begin(), p.bent.at(sid).pieces.end(),
                             [&](const route3d::PathPiece& x) { return x.arc && x.point == fold.point; }));
    for (const route3d::TightBend& tb : p.bent.at(sid).tight) EXPECT_NE(tb.point, fold.point);
    // The band turns over at the fold: the runs just before and after it have opposite normals.
    std::vector<core::Point3> creases{fold.at};
    const auto boxes = route3d::bandBoxes(p.bent.at(sid).samples, p.bands.at(sid).across, creases);
    const route3d::BandBox* before = nullptr;
    const route3d::BandBox* after = nullptr;
    for (const route3d::BandBox& x : boxes) {
        const core::Point3 s0{x.centre.x - x.uz.x * x.length / 2, x.centre.y - x.uz.y * x.length / 2, x.centre.z - x.uz.z * x.length / 2};
        const core::Point3 s1{x.centre.x + x.uz.x * x.length / 2, x.centre.y + x.uz.y * x.length / 2, x.centre.z + x.uz.z * x.length / 2};
        if (std::hypot(s1.x - fold.at.x, s1.y - fold.at.y, s1.z - fold.at.z) < 1e-6) before = &x;
        if (std::hypot(s0.x - fold.at.x, s0.y - fold.at.y, s0.z - fold.at.z) < 1e-6) after = &x;
    }
    ASSERT_TRUE(before && after);
    EXPECT_LT(before->uy.x * after->uy.x + before->uy.y * after->uy.y + before->uy.z * after->uy.z, -0.99);
}

TEST(NET_24, AFlatCablePassesStraightThroughAnIdcConnectorAndFoldsAsAStrip) {
    // Example 04: J1 - J2 - J3 on a 40-way flat cable, a hump on B1, a 90 degree fold on B2 after J2.
    const fs::path file = fs::path(LVD_TEST_DATA_DIR) / ".." / ".." / "examples" / "04-flat-cable-and-sensors" / "harnesses" / "W4.lvdhw";
    auto loaded = core::loadHarnessFile(file);
    ASSERT_TRUE(loaded) << loaded.error().message;
    core::HarnessDocument doc(std::move(*loaded));
    const core::Harness& h = doc.harness();
    const lib::Library& lib = builtinLibrary();
    const route3d::Placement p = route3d::place(h, &lib);
    auto node = [&](const char* name) {
        for (const core::Node& n : h.nodes)
            if (n.name == name) return n.id;
        return core::Id{};
    };
    auto segment = [&](const char* name) {
        for (const core::Segment& s : h.segments)
            if (s.name == name) return s.id;
        return core::Id{};
    };
    const core::Id j2 = node("NJ2"), b1 = segment("B1"), b2 = segment("B2");
    ASSERT_FALSE(j2.empty() || b1.empty() || b2.empty());
    // The IDC connector along the cable: mating face down (rear up), the cable through it in a straight line.
    EXPECT_NEAR(p.bodies.at(j2).uz.z, 1.0, 1e-9);
    auto direction = [](const route3d::PathPiece& x) {
        const core::Point3 d{x.b.x - x.a.x, x.b.y - x.a.y, x.b.z - x.a.z};
        const double l = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
        return core::Point3{d.x / l, d.y / l, d.z / l};
    };
    // The cable runs over the body (the last and first pieces are inside the connector, from its centre to the side
    // exits); seen from above the runs either side are one straight line.
    const auto& in1 = p.bent.at(b1).pieces;
    const auto& out2 = p.bent.at(b2).pieces;
    ASSERT_GE(in1.size(), 2u);
    ASSERT_GE(out2.size(), 2u);
    const core::Point3 di = direction(in1[in1.size() - 2]), dout = direction(out2[1]);
    const double ih = std::hypot(di.x, di.y), oh = std::hypot(dout.x, dout.y);
    EXPECT_NEAR((di.x * dout.x + di.y * dout.y) / (ih * oh), 1.0, 1e-6);
    // B1 bends across the flat side (arcs, no fold); B2 folds once, 90 degrees.
    EXPECT_TRUE(p.bands.at(b1).folds.empty());
    EXPECT_TRUE(std::any_of(p.bent.at(b1).pieces.begin(), p.bent.at(b1).pieces.end(), [](const route3d::PathPiece& x) { return x.arc; }));
    ASSERT_EQ(p.bands.at(b2).folds.size(), 1u);
    EXPECT_NEAR(p.bands.at(b2).folds[0].angle, 90.0, 1e-6);
    // The strip: at the fold two sections on the crease, the second one thickness up; the edges end on the crease
    // (for 90 degrees half the width times the square root of 2 from the corner).
    const route3d::FlatBand& band = p.bands.at(b2);
    std::vector<core::Point3> creases{band.folds[0].at};
    const auto sections = route3d::bandSections(p.bent.at(b2).samples, band.across, creases, band.width, band.thickness);
    int folds = 0;
    for (std::size_t i = 1; i < sections.size(); ++i) {
        const core::Point3 d{sections[i].left.x - sections[i - 1].left.x, sections[i].left.y - sections[i - 1].left.y,
                             sections[i].left.z - sections[i - 1].left.z};
        if (std::fabs(std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z) - band.thickness) < 1e-6) {
            ++folds;
            const core::Point3 c = band.folds[0].at, l = sections[i - 1].left;
            const double reach = std::sqrt((l.x - c.x) * (l.x - c.x) + (l.y - c.y) * (l.y - c.y) + (l.z - c.z) * (l.z - c.z));
            EXPECT_NEAR(reach, band.width / 2 * std::sqrt(2.0), 0.05);
        }
    }
    EXPECT_EQ(folds, 1);
    EXPECT_GT(route3d::bandMesh(sections, band.thickness)->triangleCount(), 8u);
    // The file's free segment lengths are those of the 3D path (written by resave --lengths-from-3d).
    EXPECT_TRUE(route3d::updateLengthsFrom3d(doc, &lib).empty());
}

TEST(R3D_09, BundlesThroughAContextBodyAreReported) {
    core::HarnessDocument doc(demoHarness());
    route3d::placeFromLayout(doc);
    const core::Harness& h = doc.harness();
    const layout::Analysis an = layout::analyze(h, nullptr);
    const route3d::Placement p = route3d::place(h, an, nullptr);
    const core::Id b1 = h.segments[0].id;
    const core::Point3 a = p.path.at(b1).front(), b = p.path.at(b1).back();
    const core::Point3 mid{(a.x + b.x) / 2, (a.y + b.y) / 2, (a.z + b.z) / 2};
    const render::Vec3 c{static_cast<float>(mid.x), static_cast<float>(mid.y), static_cast<float>(mid.z)};
    render::Scene scene;
    const render::MeshHandle cube = scene.addMesh(route3d::unitCube());
    // A 40 mm block across the middle of B1 (part 7 of the context).
    const render::InstanceId block = scene.addInstance(cube, render::Mat4::translation(c) * render::Mat4::scale({40, 40, 40}), 0, 7);
    auto found = route3d::findInterference(route3d::contextBodies(scene), h, p, an);
    ASSERT_EQ(found.size(), 1u);
    EXPECT_EQ(found[0].segment, b1);
    EXPECT_EQ(found[0].part, 7);
    EXPECT_GT(found[0].depth, 0.0);
    // Hidden, or 100 mm above the bundle: nothing.
    scene.setVisible(block, false);
    EXPECT_TRUE(route3d::findInterference(route3d::contextBodies(scene), h, p, an).empty());
    scene.setVisible(block, true);
    scene.setTransform(block, render::Mat4::translation({c.x, c.y, c.z + 100}) * render::Mat4::scale({40, 40, 40}));
    EXPECT_TRUE(route3d::findInterference(route3d::contextBodies(scene), h, p, an).empty());
    // A plate 1 mm clear of the bundle surface (bundle radius 1.8 mm): nothing.
    const double r = std::max(3.0, an.segments.at(b1).diameter) / 2;
    scene.setTransform(block, render::Mat4::translation({c.x, c.y, static_cast<float>(c.z + r + 1.0 + 0.5)}) * render::Mat4::scale({40, 40, 1}));
    EXPECT_TRUE(route3d::findInterference(route3d::contextBodies(scene), h, p, an).empty());
}

TEST(STP_03, BundlesAsIndividualWiresAndLibraryBodies) {
    TempDir tmp;
    core::HarnessDocument doc(demoHarness());
    route3d::placeFromLayout(doc);
    const lib::Library& lib = builtinLibrary();
    const core::Id b1 = doc.harness().segments[0].id;
    const route3d::Placement p = route3d::place(doc.harness(), &lib);
    const core::Point3 a = p.path.at(b1).front(), b = p.path.at(b1).back();
    ASSERT_TRUE(route3d::setSegmentPath3d(doc, b1, {{(a.x + b.x) / 2, (a.y + b.y) / 2, 80}}, &lib));  // a bend
    route3d::StepExportOptions opt;
    opt.individualWires = true;
    auto r = route3d::exportHarnessStep(doc.harness(), &lib, tmp.dir / "wires.step", opt);
    ASSERT_TRUE(r) << r.error().message;
    const layout::Analysis an = layout::analyze(doc.harness(), &lib);
    std::size_t strands = 0;
    for (const core::Segment& s : doc.harness().segments) {
        std::set<core::Id> cables;
        for (const core::Id& w : an.segments.at(s.id).wires) {
            const core::Wire* wire = core::findById(doc.harness().wires, w);
            if (wire->cable.empty()) ++strands;
            else cables.insert(core::outermostCable(doc.harness(), *core::findById(doc.harness().cables, wire->cable)).id);
        }
        strands += cables.size();
    }
    EXPECT_EQ(r->wires, strands);
    EXPECT_GT(r->wires, doc.harness().segments.size());
    auto back = io::step_iges::importFile(tmp.dir / "wires.step");
    ASSERT_TRUE(back) << back.error().message;
    std::vector<const io::step_iges::ImportedNode*> leaves;
    std::vector<std::string> names;
    collect(back->root, leaves, names);
    EXPECT_EQ(leaves.size(), r->wires + r->coverings + r->bodies);
    for (const char* n : {"W1", "P1"}) EXPECT_NE(std::find(names.begin(), names.end(), n), names.end()) << n;
    // The D-Sub body from the generator: the flange is as wide as the face (30.81 mm).
    bool found = false;
    for (const auto* leaf : leaves)
        if (leaf->name == "P1") {
            auto box = geom::bounds(*leaf->shape);
            ASSERT_TRUE(box);
            const double span = std::max({box->max[0] - box->min[0], box->max[1] - box->min[1], box->max[2] - box->min[2]});
            EXPECT_NEAR(span, 30.81, 0.5);
            found = true;
        }
    EXPECT_TRUE(found);
}
