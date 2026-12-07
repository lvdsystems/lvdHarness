// SPDX-License-Identifier: Apache-2.0
// Terminations and inline components (NET-10..12), several wires per contact (NET-13), naming rules (NET-20).
#include <gtest/gtest.h>

#include <filesystem>

#include "bom/bom.h"
#include "checks/checks.h"
#include "core/harness_io.h"
#include "core/naming.h"
#include "core/ops.h"
#include "core/validate.h"
#include "exchange/production.h"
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

bool hasIssue(const std::vector<core::Issue>& issues, const std::string& text) {
    for (const core::Issue& i : issues)
        if (i.message.find(text) != std::string::npos) return true;
    return false;
}

// Demo with a diode D1 in W1: P1.1 -> D1.A, and a new wire D1.K -> P2.1.
core::HarnessDocument withDiode(core::Id& diode) {
    core::HarnessDocument doc(demo());
    core::Component d;
    d.kind = core::ComponentKind::Diode;
    d.part = {"", "1N5819"};
    d.value = "1N5819";
    diode = core::ops::addComponent(doc, d);
    const core::Wire& w1 = doc.harness().wires[0];
    EXPECT_TRUE(core::ops::connect(doc, w1.id, false, core::Endpoint::atComponent(diode, "A")));
    core::Wire out;
    out.from = core::Endpoint::atComponent(diode, "K");
    out.to = demo().wires[0].to;  // P2.1, where W1 used to end
    out.length = 100;
    core::ops::addWire(doc, out);
    return doc;
}

}  // namespace

TEST(NET_12, ComponentsAreNamedConnectedAndSaved) {
    core::Id d1;
    core::HarnessDocument doc = withDiode(d1);
    const core::Harness& h = doc.harness();
    ASSERT_EQ(h.components.size(), 1u);
    EXPECT_EQ(h.components[0].name, "D1");
    EXPECT_EQ(core::endpointText(h, h.wires[0].to), "D1.A");
    EXPECT_EQ(core::endpointText(h, h.wires.back().from), "D1.K");
    // Other kinds get their own prefix.
    core::Component r;
    r.kind = core::ComponentKind::Resistor;
    EXPECT_EQ(core::findById(doc.harness().components, core::ops::addComponent(doc, r))->name, "R1");
    // Round trip and canonical form.
    const std::string text = core::writeHarness(doc.harness());
    auto back = core::readHarness(text);
    ASSERT_TRUE(back) << back.error().message;
    EXPECT_EQ(*back, doc.harness());
    EXPECT_EQ(core::writeHarness(*back), text);
    EXPECT_NE(text.find("\"component\": \"" + d1 + "\", \"pin\": \"A\""), std::string::npos);
    // A file without components has no "components" key.
    EXPECT_EQ(core::writeHarness(demo()).find("\"components\""), std::string::npos);
    EXPECT_TRUE(core::validate(doc.harness()).empty() || !hasIssue(core::validate(doc.harness()), "component"));
}

TEST(NET_12, PinsAreChecked) {
    core::Id d1;
    core::HarnessDocument doc = withDiode(d1);
    const core::Harness& h = doc.harness();
    // Text form.
    auto a = core::parseEndpoint(h, "D1.K");
    ASSERT_TRUE(a);
    EXPECT_EQ(*a, core::Endpoint::atComponent(d1, "K"));
    EXPECT_FALSE(core::parseEndpoint(h, "D1.1"));
    EXPECT_NE(core::parseEndpoint(h, "D1").error().message.find("D1.A"), std::string::npos);
    // Edit operation.
    EXPECT_FALSE(core::ops::connect(doc, h.wires[1].id, true, core::Endpoint::atComponent(d1, "B")));
    // Validation and file reading.
    core::Harness bad = h;
    bad.wires[0].to.cavity = "2";
    EXPECT_TRUE(hasIssue(core::validate(bad), "pin \"2\" of D1"));
    std::string text = core::writeHarness(h);
    std::string withCavity = text;
    withCavity.replace(withCavity.find("\"pin\": \"A\""), 10, "\"cavity\": \"A\"");
    EXPECT_FALSE(core::readHarness(withCavity));
    std::string badKind = text;
    badKind.replace(badKind.find("\"kind\": \"diode\""), 15, "\"kind\": \"triac\"");
    EXPECT_FALSE(core::readHarness(badKind));
}

TEST(NET_12, KindChangeMovesPinsAndRemovalOpensEnds) {
    core::Id d1;
    core::HarnessDocument doc = withDiode(d1);
    core::Component c = *core::findById(doc.harness().components, d1);
    c.kind = core::ComponentKind::Fuse;
    ASSERT_TRUE(core::ops::updateComponent(doc, c));
    EXPECT_EQ(core::endpointText(doc.harness(), doc.harness().wires[0].to), "D1.1");
    EXPECT_EQ(core::endpointText(doc.harness(), doc.harness().wires.back().from), "D1.2");
    EXPECT_TRUE(core::validate(doc.harness()).empty() || !hasIssue(core::validate(doc.harness()), "pin"));
    doc.undo();
    EXPECT_EQ(core::endpointText(doc.harness(), doc.harness().wires[0].to), "D1.A");
    const core::Harness before = doc.harness();
    EXPECT_EQ(core::ops::removeObjects(doc, {d1}), 1u);
    EXPECT_TRUE(doc.harness().wires[0].to.isOpen());
    EXPECT_TRUE(doc.harness().components.empty());
    doc.undo();
    EXPECT_EQ(doc.harness(), before);
}

TEST(NET_12, ComponentsInLayoutBomAndCutList) {
    core::Id d1;
    core::HarnessDocument doc = withDiode(d1);
    layout::ensureTerminationNodes(doc);
    const auto node = std::find_if(doc.harness().nodes.begin(), doc.harness().nodes.end(), [&](const core::Node& n) { return n.ref == d1; });
    ASSERT_NE(node, doc.harness().nodes.end());
    EXPECT_EQ(node->kind, core::NodeKind::Component);
    const bom::Bom b = bom::derive(doc.harness(), library());
    const auto line = std::find_if(b.lines.begin(), b.lines.end(), [](const bom::Line& l) { return l.mpn == "1N5819"; });
    ASSERT_NE(line, b.lines.end());
    EXPECT_EQ(line->category, bom::Category::Component);
    EXPECT_EQ(line->refs, std::vector<std::string>{"D1"});
    EXPECT_EQ(exchange::endPrep(doc.harness(), doc.harness().wires[0].to, &library()).contact, "1N5819");
    EXPECT_TRUE(hasIssue(checks::run(doc.harness(), library()), "component D1"));  // 1N5819 is not in the library
}

TEST(NET_11, SplicesAndTerminalsAreEditable) {
    core::HarnessDocument doc(demo());
    core::Splice s = doc.harness().splices[0];
    s.kind = core::SpliceKind::End;
    s.name = "SP9";
    ASSERT_TRUE(core::ops::updateSplice(doc, s));
    EXPECT_EQ(core::endpointText(doc.harness(), doc.harness().wires[1].to), "SP9");
    core::Terminal t;
    t.kind = core::TerminalKind::Lug;
    const core::Id tid = core::ops::addTerminal(doc, t);
    core::Terminal e = *core::findById(doc.harness().terminals, tid);
    e.kind = core::TerminalKind::FlyingLead;
    e.notes = "tinned";
    ASSERT_TRUE(core::ops::updateTerminal(doc, e));
    EXPECT_EQ(core::findById(doc.harness().terminals, tid)->kind, core::TerminalKind::FlyingLead);
    EXPECT_FALSE(core::ops::updateTerminal(doc, core::Terminal{}));
}

TEST(NET_13, SeveralWiresInOneContactFollowTheContactPart) {
    core::Harness h = demo();
    // Two wires in P1.1 with the default contact: warning; the contact record does not allow two.
    core::Wire extra = h.wires[0];
    extra.id = "e0000000-0000-4000-8000-0000000000ff";
    extra.name = "W9";
    h.wires.push_back(extra);
    EXPECT_TRUE(hasIssue(checks::run(h, library()), "P1.1 has 2 conductors"));
}

TEST(NET_20, NumberingPatternOrderAndPadding) {
    core::HarnessDocument doc(demo());
    core::ops::NamingRules r;
    r.renumber = true;
    r.pattern = "X{n}-{to}";
    r.start = 10;
    r.step = 10;
    r.digits = 3;
    auto res = core::ops::applyNamingRules(doc, r);
    ASSERT_TRUE(res) << res.error().message;
    EXPECT_EQ(res->renamed, 3);  // W1..W3; the cores C1.1 and C1.2 keep their names
    std::vector<std::string> names;
    for (const core::Wire& w : doc.harness().wires) names.push_back(w.name);
    // From ends: W1 P1.1, W2 P1.6, W3 SP1 -> natural order P1.1, P1.6, SP1.
    EXPECT_EQ(names, (std::vector<std::string>{"X010-P2.1", "X020-SP1", "X030-P2.9", "C1.1", "C1.2"}));
    doc.undo();
    EXPECT_EQ(doc.harness(), demo());
    // A pattern without {n} that repeats a name is refused, nothing changes.
    r.pattern = "{to}";
    r.skipCableCores = false;
    core::Harness h = demo();
    h.wires[2].to = h.wires[0].to;  // W3 also to P2.1
    core::HarnessDocument doc3(h);
    auto bad = core::ops::applyNamingRules(doc3, r);
    ASSERT_FALSE(bad);
    EXPECT_NE(bad.error().message.find("P2.1"), std::string::npos);
    EXPECT_FALSE(doc3.canUndo());
}

TEST(NET_20, ColoursBySignal) {
    EXPECT_TRUE(core::ops::globMatch("*rtn*", "28V_RTN"));
    EXPECT_TRUE(core::ops::globMatch("RS422_??+", "RS422_TX+"));
    EXPECT_FALSE(core::ops::globMatch("28V", "28V_RTN"));
    core::Harness h = demo();
    for (core::Wire& w : h.wires) w.color.clear();
    h.wires[3].color = "WH";  // C1.1 keeps its colour unless overwriting
    core::HarnessDocument doc(h);
    core::ops::NamingRules r;
    r.colourBySignal = {{"*RTN*", "BK"}, {"28V*", "RD"}, {"RS422*", "VT"}};
    auto res = core::ops::applyNamingRules(doc, r);
    ASSERT_TRUE(res);
    EXPECT_EQ(res->recoloured, 4);
    EXPECT_EQ(doc.harness().wires[0].color, "RD");  // 28V
    EXPECT_EQ(doc.harness().wires[1].color, "BK");  // 28V_RTN: first match wins
    EXPECT_EQ(doc.harness().wires[3].color, "WH");
    EXPECT_EQ(doc.harness().wires[4].color, "VT");
    r.overwriteColours = true;
    ASSERT_TRUE(core::ops::applyNamingRules(doc, r));
    EXPECT_EQ(doc.harness().wires[3].color, "VT");
}

TEST(NET_06, SpliceWireAndMergeBack) {
    const core::Harness h0 = demo();
    core::HarnessDocument doc(h0);
    const core::Wire w1 = h0.wires[0];  // P1.1 -> P2.1, 450 mm
    auto s = core::ops::spliceWire(doc, w1.id, core::Point2{100, 200});
    ASSERT_TRUE(s) << s.error().message;
    EXPECT_EQ(s->fromPiece, w1.id);
    const core::Harness& h = doc.harness();
    const core::Splice* sp = core::findById(h.splices, s->splice);
    ASSERT_TRUE(sp);
    EXPECT_EQ(sp->name, "SP2");
    EXPECT_EQ(sp->diagram->x, 100);
    const core::Wire* a = core::findById(h.wires, s->fromPiece);
    const core::Wire* b = core::findById(h.wires, s->toPiece);
    ASSERT_TRUE(a && b);
    EXPECT_EQ(a->name, "W1.1");
    EXPECT_EQ(b->name, "W1.2");
    EXPECT_EQ(a->from, w1.from);
    EXPECT_EQ(a->to, core::Endpoint::atSplice(s->splice));
    EXPECT_EQ(b->from, core::Endpoint::atSplice(s->splice));
    EXPECT_EQ(b->to, w1.to);
    EXPECT_EQ(a->length + b->length, 450);
    EXPECT_EQ(b->part, w1.part);
    EXPECT_EQ(b->color, w1.color);
    for (const core::Issue& i : core::validate(h)) EXPECT_NE(i.severity, core::Severity::Error) << i.message;
    doc.undo();  // one step
    EXPECT_EQ(doc.harness(), h0);
    doc.redo();

    auto m = core::ops::mergeAtSplice(doc, s->splice);
    ASSERT_TRUE(m) << m.error().message;
    EXPECT_EQ(*m, w1.id);
    EXPECT_EQ(doc.harness(), h0);  // W1.1 + W1.2 -> W1, 450 mm, splice gone
    doc.undo();
    EXPECT_EQ(doc.harness().splices.size(), 2u);

    // The demo splice SP1 joins W2 and W3 too: W2 (ending at SP1) keeps its id and name.
    core::HarnessDocument d2(h0);
    auto m2 = core::ops::mergeAtSplice(d2, h0.splices[0].id);
    ASSERT_TRUE(m2) << m2.error().message;
    EXPECT_EQ(*m2, h0.wires[1].id);
    const core::Wire* w2 = core::findById(d2.harness().wires, *m2);
    EXPECT_EQ(w2->name, "W2");
    EXPECT_EQ(w2->to, h0.wires[2].to);
    EXPECT_DOUBLE_EQ(w2->length, 450.5);
    EXPECT_EQ(d2.harness().wires.size(), 4u);
}

TEST(NET_06, SpliceOnACableCore) {
    const core::Harness h0 = demo();
    core::HarnessDocument doc(h0);
    const core::Wire core1 = h0.wires[3];  // C1.1, core of C1
    auto s = core::ops::spliceWire(doc, core1.id, std::nullopt, false);  // splice near the "from" end
    ASSERT_TRUE(s);
    EXPECT_EQ(s->toPiece, core1.id);  // the long piece stays the core
    const core::Wire* loose = core::findById(doc.harness().wires, s->fromPiece);
    ASSERT_TRUE(loose);
    EXPECT_TRUE(loose->cable.empty());
    EXPECT_EQ(core::findById(doc.harness().wires, core1.id)->cable, core1.cable);
    EXPECT_EQ(doc.harness().cables[0].cores.size(), 2u);
    for (const core::Issue& i : core::validate(doc.harness())) EXPECT_NE(i.severity, core::Severity::Error) << i.message;
    ASSERT_TRUE(core::ops::mergeAtSplice(doc, s->splice));
    EXPECT_EQ(doc.harness(), h0);

    // Three wires at a splice cannot be merged.
    core::HarnessDocument d3(h0);
    core::Wire extra;
    extra.from = core::Endpoint::atSplice(h0.splices[0].id);
    core::ops::addWire(d3, extra);
    EXPECT_FALSE(core::ops::mergeAtSplice(d3, h0.splices[0].id));
}

TEST(NET_06, NestedCablesNeverLoop) {
    core::Harness h0 = demo();
    core::Cable outer;
    outer.id = "outer";
    outer.name = "C2";
    h0.cables.push_back(outer);
    core::HarnessDocument doc(h0);
    core::Cable pair = h0.cables[0];
    pair.in = outer.id;
    ASSERT_TRUE(core::ops::updateCable(doc, pair));
    EXPECT_EQ(&core::outermostCable(doc.harness(), doc.harness().cables[0]), &doc.harness().cables[1]);
    // An empty outer cable holding a cable is not "a cable without cores".
    EXPECT_FALSE(hasIssue(core::validate(doc.harness()), "has no cores"));

    // The outer cable cannot go inside the pair, nor a cable inside itself or a missing cable.
    core::Cable o = doc.harness().cables[1];
    o.in = pair.id;
    EXPECT_FALSE(core::ops::updateCable(doc, o));
    pair.in = pair.id;
    EXPECT_FALSE(core::ops::updateCable(doc, pair));
    pair.in = "missing";
    EXPECT_FALSE(core::ops::updateCable(doc, pair));

    // A loop read from a file is an error, not a hang.
    core::Harness looped = doc.harness();
    looped.cables[1].in = pair.id;
    EXPECT_TRUE(hasIssue(core::validate(looped), "loop of cables"));
    looped.cables[1].in = "missing";
    EXPECT_TRUE(hasIssue(core::validate(looped), "inside a missing cable"));

    // Deleting the outer cable leaves the pair on its own.
    ASSERT_TRUE(core::ops::removeCable(doc, outer.id, true));
    EXPECT_TRUE(doc.harness().cables[0].in.empty());
    for (const core::Issue& i : core::validate(doc.harness())) EXPECT_NE(i.severity, core::Severity::Error) << i.message;
}
