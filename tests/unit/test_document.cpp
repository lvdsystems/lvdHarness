// SPDX-License-Identifier: Apache-2.0
// Undo/redo, change notification and reference-keeping edits (PRJ-08, NET-03).
#include <gtest/gtest.h>

#include "core/document.h"
#include "core/ops.h"
#include "core/validate.h"

using namespace lvd::core;

namespace {

bool hasErrors(const Harness& h) {
    for (const Issue& i : validate(h))
        if (i.severity == Severity::Error) return true;
    return false;
}

}  // namespace

TEST(PRJ_08, AddUndoRedo) {
    HarnessDocument doc(Harness{.id = "h"});
    EXPECT_FALSE(doc.canUndo());
    const Id p1 = ops::addConnector(doc, {});
    const Id p2 = ops::addConnector(doc, {});
    EXPECT_EQ(doc.harness().connectors[0].refdes, "P1");
    EXPECT_EQ(doc.harness().connectors[1].refdes, "P2");
    Wire w;
    w.from = Endpoint::atCavity(p1, "1");
    w.to = Endpoint::atCavity(p2, "1");
    const Id wid = ops::addWire(doc, w);
    EXPECT_EQ(doc.harness().wires[0].name, "W1");
    EXPECT_EQ(doc.undoText(), "Add wire");

    doc.undo();
    EXPECT_TRUE(doc.harness().wires.empty());
    doc.redo();
    ASSERT_EQ(doc.harness().wires.size(), 1u);
    EXPECT_EQ(doc.harness().wires[0].id, wid);
    EXPECT_FALSE(hasErrors(doc.harness()));
}

TEST(NET_03, ObserversSeeEveryChangeOfAStep) {
    HarnessDocument doc;
    std::vector<Change> seen;
    const int h = doc.addObserver([&](std::span<const Change> c) { seen.assign(c.begin(), c.end()); });
    const Id p1 = ops::addConnector(doc, {});
    ASSERT_EQ(seen.size(), 1u);
    EXPECT_EQ(seen[0], (Change{EntityKind::Connector, ChangeType::Added, p1}));

    Wire w;
    w.from = Endpoint::atCavity(p1, "1");
    const Id wid = ops::addWire(doc, w);
    ASSERT_TRUE(ops::removeConnector(doc, p1));
    // One step: the wire end is opened, then the connector removed.
    ASSERT_EQ(seen.size(), 2u);
    EXPECT_EQ(seen[0], (Change{EntityKind::Wire, ChangeType::Modified, wid}));
    EXPECT_EQ(seen[1], (Change{EntityKind::Connector, ChangeType::Removed, p1}));
    EXPECT_TRUE(doc.harness().wires[0].from.isOpen());

    doc.undo();
    EXPECT_EQ(doc.harness().wires[0].from, Endpoint::atCavity(p1, "1"));
    EXPECT_EQ(doc.harness().connectors.size(), 1u);
    doc.removeObserver(h);
    seen.clear();
    doc.redo();
    EXPECT_TRUE(seen.empty());
}

TEST(PRJ_08, UndoRestoresListOrder) {
    HarnessDocument doc;
    const Id a = ops::addConnector(doc, {});
    const Id b = ops::addConnector(doc, {});
    const Id c = ops::addConnector(doc, {});
    ASSERT_TRUE(ops::removeConnector(doc, b));
    doc.undo();
    ASSERT_EQ(doc.harness().connectors.size(), 3u);
    EXPECT_EQ(doc.harness().connectors[0].id, a);
    EXPECT_EQ(doc.harness().connectors[1].id, b);
    EXPECT_EQ(doc.harness().connectors[2].id, c);
}

TEST(PRJ_08, ModifiedFlagFollowsTheSavedState) {
    HarnessDocument doc;
    EXPECT_FALSE(doc.modified());
    ops::addConnector(doc, {});
    EXPECT_TRUE(doc.modified());
    doc.markSaved();
    EXPECT_FALSE(doc.modified());
    ops::addConnector(doc, {});
    EXPECT_TRUE(doc.modified());
    doc.undo();
    EXPECT_FALSE(doc.modified());
    doc.undo();
    EXPECT_TRUE(doc.modified());
    ops::addSplice(doc, {});  // the saved state was on the discarded redo branch
    doc.undo();
    EXPECT_TRUE(doc.modified());
}

TEST(NET_06, CablesOwnTheirCores) {
    HarnessDocument doc(Harness{.id = "h"});
    const Id p1 = ops::addConnector(doc, {});
    Cable c;
    c.kind = CableKind::TwistedPair;
    std::vector<Wire> cores(2);
    cores[0].from = Endpoint::atCavity(p1, "1");
    cores[1].from = Endpoint::atCavity(p1, "2");
    const Id cid = ops::addCable(doc, c, cores);
    const Harness& h = doc.harness();
    ASSERT_EQ(h.wires.size(), 2u);
    EXPECT_EQ(h.wires[0].name, "C1.1");
    EXPECT_EQ(h.wires[1].cable, cid);
    EXPECT_EQ(h.cables[0].cores.size(), 2u);
    EXPECT_FALSE(hasErrors(h));

    ASSERT_TRUE(ops::removeWire(doc, h.wires[0].id));
    EXPECT_EQ(doc.harness().cables[0].cores.size(), 1u);
    EXPECT_FALSE(hasErrors(doc.harness()));
    doc.undo();
    EXPECT_EQ(doc.harness().cables[0].cores.size(), 2u);

    ASSERT_TRUE(ops::removeCable(doc, cid, /*keepCores=*/true));
    EXPECT_TRUE(doc.harness().cables.empty());
    ASSERT_EQ(doc.harness().wires.size(), 2u);
    EXPECT_TRUE(doc.harness().wires[0].cable.empty());
    EXPECT_FALSE(hasErrors(doc.harness()));
    doc.undo();
    ASSERT_TRUE(ops::removeCable(doc, cid, /*keepCores=*/false));
    EXPECT_TRUE(doc.harness().wires.empty());
}

TEST(NET_02, ConnectChecksTheTarget) {
    HarnessDocument doc;
    const Id p1 = ops::addConnector(doc, {});
    const Id wid = ops::addWire(doc, {});
    EXPECT_FALSE(ops::connect(doc, wid, true, Endpoint::atCavity("missing", "1")));
    EXPECT_FALSE(ops::connect(doc, wid, true, Endpoint::atCavity(p1, "")));
    ASSERT_TRUE(ops::connect(doc, wid, false, Endpoint::atCavity(p1, "3")));
    EXPECT_EQ(doc.harness().wires[0].to.cavity, "3");
    EXPECT_FALSE(ops::updateWire(doc, Wire{.id = "nope"}));
}

TEST(NET_20, NextNameSkipsExistingNumbers) {
    Harness h;
    h.wires.push_back({.id = "a", .name = "W7"});
    h.wires.push_back({.id = "b", .name = "W12x"});
    h.wires.push_back({.id = "c", .name = "W3"});
    EXPECT_EQ(ops::nextName(h, EntityKind::Wire, "W"), "W8");
    EXPECT_EQ(ops::nextName(h, EntityKind::Connector, "P"), "P1");
}
