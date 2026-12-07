// SPDX-License-Identifier: Apache-2.0
// Formboard geometry, pegs, peg list and DXF (FRM-01..07).
#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>

#include "core/harness_io.h"
#include "formboard/formboard.h"
#include "layout/layout.h"
#include "table/table.h"

namespace fs = std::filesystem;
using namespace lvd;

namespace {

core::Harness demoWithSplice() {
    auto h = core::loadHarnessFile(fs::path(LVD_TEST_DATA_DIR) / "demo" / "harnesses" / "W1.lvdhw");
    EXPECT_TRUE(h);
    core::HarnessDocument doc(*h);
    layout::ensureTerminationNodes(doc);
    EXPECT_TRUE(layout::addSegment(doc, doc.harness().nodes[2].id, doc.harness().nodes.back().id, 80.0));
    return doc.harness();
}

double dist(core::Point2 a, core::Point2 b) {
    return std::hypot(a.x - b.x, a.y - b.y);
}

}  // namespace

TEST(FRM_05, HoldersShowTheFaceFromTheWireSideKeyUp) {
    lib::Library library;
    const lib::LibraryRoot roots[] = {{lib::Layer::Builtin, LVD_BUILTIN_LIBRARY_DIR}};
    library.load(roots);
    const core::Harness h = demoWithSplice();
    const formboard::Board b = formboard::build(h, &library);
    ASSERT_EQ(b.holders.size(), 2u);
    const formboard::Holder& p1 = b.holders[0];  // DE-9S
    ASSERT_TRUE(p1.face);
    auto mating = library.find("DE-9S");
    ASSERT_TRUE(mating);
    // Mirrored left to right: the wire side.
    EXPECT_DOUBLE_EQ(p1.face->cavity("1")->x, -mating->connector->cavity("1")->x);
    EXPECT_DOUBLE_EQ(p1.face->cavity("1")->y, mating->connector->cavity("1")->y);
    // Beyond the holder, away from the harness, inside the extent used for the fit check.
    EXPECT_NEAR(dist(p1.faceAt, p1.at), 40.0 + 4.0 + 18.0, 1e-9);
    EXPECT_GE(p1.faceAt.x - p1.faceSize / 2, b.min.x - 1e-9);
    const formboard::FaceGeometry g = formboard::faceGeometry(p1);
    EXPECT_EQ(g.outline, "dsub");
    ASSERT_EQ(g.cavities.size(), 9u);
    ASSERT_EQ(g.key.size(), 3u);
    for (const auto& c : g.cavities) EXPECT_LT(g.key[0].y, c.at.y);  // the key mark is above (board y down)
    // Cavity 1 of a socket insert is on the right of the mating face, so on the left from the wire side.
    const auto one = std::find_if(g.cavities.begin(), g.cavities.end(), [](const auto& c) { return c.name == "1"; });
    ASSERT_NE(one, g.cavities.end());
    EXPECT_LT(one->at.x, g.centre.x);
    EXPECT_NE(formboard::dxf(b, "W1").find("P1 wire side, key up"), std::string::npos);
    // Without the library: no face view, as before.
    EXPECT_FALSE(formboard::build(h).holders[0].face);
}

TEST(PRJ_10, BoardTextsInTheProjectUnitsPegListInMillimetres) {
    const core::Harness h = demoWithSplice();
    const formboard::Board b = formboard::build(h, nullptr, core::Units{true, false});
    const std::string dxf = formboard::dxf(b, "W1");
    EXPECT_NE(dxf.find("B1 11.81 in"), std::string::npos);  // 300 mm
    EXPECT_EQ(formboard::lengthText(core::Units{}, 300), "300");
    EXPECT_EQ(formboard::lengthText(core::Units{}, 80.25), "80.3");
    // The drilling list stays in millimetres (machine data).
    EXPECT_EQ(formboard::pegCsv(b), formboard::pegCsv(formboard::build(h)));
}

TEST(FRM_03, AHarnessThatDoesNotFitIsTurnedOrFolded) {
    core::HarnessDocument doc(demoWithSplice());  // about 560 x 180 mm with its holders
    auto setBoard = [&](double w, double h) {
        core::BoardSettings s = doc.harness().board;
        s.width = w;
        s.height = h;
        core::CommandList cmds;
        cmds.push_back(std::make_unique<core::SetBoardCommand>(s));
        doc.execute("Board", std::move(cmds));
    };
    auto lengthsKept = [&] {
        const layout::Flat f = layout::flatten(doc.harness());
        for (const core::Segment& s : doc.harness().segments) EXPECT_NEAR(dist(f.pos.at(s.a), f.pos.at(s.b)), s.length, 0.5) << s.name;
    };
    // Tall and narrow: a quarter turn is enough.
    setBoard(300, 700);
    ASSERT_FALSE(formboard::build(doc.harness()).fits);
    auto turn = formboard::fitToBoard(doc.harness());
    ASSERT_TRUE(turn);
    EXPECT_NE(turn->description.find("turned"), std::string::npos) << turn->description;
    EXPECT_EQ(turn->description.find("folded"), std::string::npos) << turn->description;
    const std::size_t undo = doc.undoCount();
    formboard::applyFit(doc, *turn);
    EXPECT_EQ(doc.undoCount(), undo + 1);
    EXPECT_TRUE(formboard::build(doc.harness()).fits);
    lengthsKept();
    doc.undo();
    // Small and square: it has to be folded.
    setBoard(420, 420);
    ASSERT_FALSE(formboard::build(doc.harness()).fits);
    auto fold = formboard::fitToBoard(doc.harness());
    ASSERT_TRUE(fold);
    EXPECT_NE(fold->description.find("folded"), std::string::npos) << fold->description;
    formboard::applyFit(doc, *fold);
    EXPECT_TRUE(formboard::build(doc.harness()).fits);
    lengthsKept();
    // Too small for anything.
    setBoard(150, 150);
    EXPECT_FALSE(formboard::fitToBoard(doc.harness()));
}

TEST(FRM_04, PegsAreAddedMovedAndRemovedByHand) {
    core::HarnessDocument doc(demoWithSplice());
    auto board = [&] { return formboard::build(doc.harness()); };
    formboard::Board b = board();
    const std::size_t proposed = b.pegs.size();
    ASSERT_GE(proposed, 3u);
    const formboard::Peg first = b.pegs[0];
    // Remove a proposed peg: remembered as removed (layout coordinates), one undo step.
    const std::size_t undo = doc.undoCount();
    ASSERT_TRUE(formboard::removePeg(doc, b, {first.at.x + 2, first.at.y - 2}));  // within 6 mm
    EXPECT_EQ(doc.undoCount(), undo + 1);
    ASSERT_EQ(doc.harness().board.removedPegs.size(), 1u);
    b = board();
    EXPECT_EQ(b.pegs.size(), proposed - 1);
    EXPECT_FALSE(formboard::removePeg(doc, b, {first.at.x, first.at.y}));  // nothing there now
    // Add one by hand; it is "manual" and in the drilling list.
    const core::Point2 spot{b.min.x + 30, b.min.y + 30};
    ASSERT_TRUE(formboard::addPeg(doc, b, spot));
    b = board();
    ASSERT_EQ(b.pegs.size(), proposed);
    const auto manual = std::find_if(b.pegs.begin(), b.pegs.end(), [](const formboard::Peg& p) { return p.reason == "manual"; });
    ASSERT_NE(manual, b.pegs.end());
    EXPECT_NEAR(dist(manual->at, spot), 0.0, 0.1);
    EXPECT_NE(formboard::pegCsv(b).find("manual"), std::string::npos);
    // Moved: the manual peg goes, no new one.
    ASSERT_TRUE(formboard::movePeg(doc, b, spot, {spot.x + 50, spot.y}));
    b = board();
    EXPECT_EQ(b.pegs.size(), proposed);
    EXPECT_EQ(doc.harness().board.extraPegs.size(), 1u);
    EXPECT_NEAR(doc.harness().board.extraPegs[0].x + b.offset.x, spot.x + 50, 0.1);
    EXPECT_FALSE(formboard::addPeg(doc, b, {-10, 10}));  // off the board
    // The changes follow the harness when the board is resized (it is centred again).
    core::BoardSettings bigger = doc.harness().board;
    bigger.width += 400;
    core::CommandList cmds;
    cmds.push_back(std::make_unique<core::SetBoardCommand>(bigger));
    doc.execute("Board", std::move(cmds));
    const formboard::Board moved = board();
    EXPECT_EQ(moved.pegs.size(), proposed);
    EXPECT_NEAR(moved.offset.x - b.offset.x, 200, 1e-9);
    // Back to the proposed pegs.
    formboard::resetPegs(doc);
    EXPECT_TRUE(doc.harness().board.extraPegs.empty());
    EXPECT_TRUE(doc.harness().board.removedPegs.empty());
    EXPECT_EQ(board().pegs.size(), proposed);
    // Saved and read back.
    ASSERT_TRUE(formboard::addPeg(doc, board(), spot));
    auto back = core::readHarness(core::writeHarness(doc.harness()));
    ASSERT_TRUE(back) << back.error().message;
    EXPECT_EQ(back->board, doc.harness().board);
}

TEST(FRM_01, RunsHaveTheirTrueLengthAndFitTheBoard) {
    const core::Harness h = demoWithSplice();
    const formboard::Board b = formboard::build(h);
    EXPECT_TRUE(b.problem.empty()) << b.problem;
    EXPECT_TRUE(b.fits);
    ASSERT_EQ(b.runs.size(), 3u);
    for (const formboard::Run& r : b.runs) EXPECT_NEAR(dist(r.a, r.b), r.length, 1e-6) << r.name;
    EXPECT_EQ(b.holders.size(), 2u);
    // Centred: the extent is symmetric on the board.
    EXPECT_NEAR(b.min.x + b.max.x, h.board.width, 1e-6);
    EXPECT_NEAR(b.min.y + b.max.y, h.board.height, 1e-6);
}

TEST(FRM_03, TooSmallABoardIsReported) {
    core::Harness h = demoWithSplice();
    h.board.width = 200;
    const formboard::Board b = formboard::build(h);
    EXPECT_FALSE(b.fits);
    EXPECT_NE(b.problem.find("does not fit"), std::string::npos);
    core::Harness none;
    EXPECT_FALSE(formboard::build(none).problem.empty());
}

TEST(FRM_04, PegsAtBranchesConnectorsAndAlongRuns) {
    core::Harness h = demoWithSplice();
    h.board.pegSpacing = 100;
    const formboard::Board b = formboard::build(h);
    int branch = 0, connector = 0, run = 0;
    for (const formboard::Peg& p : b.pegs) {
        branch += p.reason == "branch";
        connector += p.reason == "connector";
        run += p.reason == "run";
    }
    EXPECT_EQ(branch, 2);     // the branch point and the splice SP1
    EXPECT_EQ(connector, 2);  // 40 mm from each connector
    // B1 is 300 mm: supports at 40 and 300, 260 mm in 3 gaps of 86.7 mm, 2 pegs inside.
    EXPECT_GE(run, 2);
    // No gap between supports along a run is longer than the spacing.
    for (const formboard::Run& r : b.runs) {
        std::vector<double> at;  // supports along the run: pegs on it, including those at its end nodes
        for (const formboard::Peg& p : b.pegs) {
            const double t = ((p.at.x - r.a.x) * (r.b.x - r.a.x) + (p.at.y - r.a.y) * (r.b.y - r.a.y)) / (r.length * r.length);
            const double off = std::fabs((p.at.x - r.a.x) * (r.b.y - r.a.y) - (p.at.y - r.a.y) * (r.b.x - r.a.x)) / r.length;
            if (t > -1e-9 && t < 1 + 1e-9 && off < 0.5) at.push_back(t * r.length);
        }
        ASSERT_GE(at.size(), 2u) << r.name;
        std::sort(at.begin(), at.end());
        for (std::size_t i = 1; i < at.size(); ++i) EXPECT_LE(at[i] - at[i - 1], 100.0 + 1e-6) << r.name;
    }
}

TEST(FRM_06, BranchExitsTiesAndCoveringMarks) {
    core::Harness h = demoWithSplice();
    h.board.pegSpacing = 100;
    const formboard::Board b = formboard::build(h);
    // N3 joins B1, B2 and the run to SP1: one exit per run, 25 mm out, carrying that run's wires.
    ASSERT_EQ(b.exits.size(), 3u);
    const formboard::Peg* n3 = nullptr;
    for (const formboard::Peg& p : b.pegs)
        if (p.reason == "branch" && dist(p.at, b.exits[0].at) < 30) n3 = &p;
    ASSERT_NE(n3, nullptr);
    for (const formboard::BranchExit& e : b.exits) {
        EXPECT_EQ(e.node, "N3");
        EXPECT_NEAR(dist(e.at, n3->at), 25.0, 1e-6) << e.run;
        const auto run = std::find_if(b.runs.begin(), b.runs.end(), [&](const formboard::Run& r) { return r.name == e.run; });
        ASSERT_NE(run, b.runs.end());
        EXPECT_EQ(e.wires, run->wires);
        EXPECT_TRUE(std::any_of(b.ties.begin(), b.ties.end(), [&](const formboard::Tie& t) { return dist(t.at, e.at) < 1e-6; }));
    }
    // Every run peg has a tie.
    for (const formboard::Peg& p : b.pegs)
        if (p.reason == "run")
            EXPECT_TRUE(std::any_of(b.ties.begin(), b.ties.end(), [&](const formboard::Tie& t) { return dist(t.at, p.at) < 1e-6; }));
    // Coverings: the marks are at start and end along the run, with the distances kept for the labels.
    ASSERT_FALSE(h.coverings.empty());
    ASSERT_EQ(b.coverings.size(), h.coverings.size());
    const formboard::CoverMark& c = b.coverings[0];
    EXPECT_DOUBLE_EQ(c.start, h.coverings[0].start);
    EXPECT_DOUBLE_EQ(c.end, h.coverings[0].end);
    EXPECT_NEAR(dist(c.a, c.b), c.end - c.start, 1e-6);
    EXPECT_GT(c.width, 4.0);
    EXPECT_NE(formboard::dxf(b, "W1").find("TIES"), std::string::npos);
}

TEST(FRM_07, PegListAndDxf) {
    const core::Harness h = demoWithSplice();
    const formboard::Board b = formboard::build(h);
    auto rows = table::parseCsv(formboard::pegCsv(b));
    ASSERT_TRUE(rows);
    ASSERT_EQ(rows->size(), b.pegs.size() + 1);
    EXPECT_EQ((*rows)[0][1], "x_mm");
    for (std::size_t i = 1; i < rows->size(); ++i) {
        const double y = std::stod((*rows)[i][2]);
        EXPECT_GE(y, 0.0);
        EXPECT_LE(y, h.board.height);
    }
    const std::string d = formboard::dxf(b, "W1");
    EXPECT_EQ(d.rfind("0\r\nSECTION", 0), 0u);
    EXPECT_NE(d.find("AC1009"), std::string::npos);
    std::size_t circles = 0;
    for (std::size_t p = d.find("CIRCLE"); p != std::string::npos; p = d.find("CIRCLE", p + 1)) ++circles;
    EXPECT_EQ(circles, b.pegs.size());
    EXPECT_NE(d.find("\r\nEOF\r\n"), std::string::npos);
}

TEST(FRM_03, BoardSettingsAreSavedAndUndoable) {
    core::HarnessDocument doc(demoWithSplice());
    core::CommandList cmds;
    cmds.push_back(std::make_unique<core::SetBoardCommand>(core::BoardSettings{2000, 800, 120}));
    doc.execute("Board", std::move(cmds));
    auto back = core::readHarness(core::writeHarness(doc.harness()));
    ASSERT_TRUE(back);
    EXPECT_EQ(back->board, (core::BoardSettings{2000, 800, 120}));
    doc.undo();
    EXPECT_EQ(doc.harness().board, core::BoardSettings{});
}
