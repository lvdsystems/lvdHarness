// SPDX-License-Identifier: Apache-2.0
#include "mcp/design_tools.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <map>
#include <memory>
#include <set>

#include "checks/checks.h"
#include "checks/explain.h"
#include "core/compare.h"
#include "core/harness_io.h"
#include "core/ops.h"
#include "core/uuid.h"
#include "core/validate.h"
#include "label/label.h"
#include "layout/layout.h"
#include "mcp/tool_support.h"

namespace lvd::mcp {

namespace fs = std::filesystem;
using core::Json;
using core::Result;
using namespace detail;

namespace {

std::string num(double v) {
    return Json(std::round(v * 100.0) / 100.0).dump();
}

std::string today() {
    const auto d = std::chrono::year_month_day{std::chrono::floor<std::chrono::days>(std::chrono::system_clock::now())};
    return std::format("{:04}-{:02}-{:02}", static_cast<int>(d.year()), static_cast<unsigned>(d.month()), static_cast<unsigned>(d.day()));
}

// A string argument that, when given, must not be empty.
Result<std::optional<std::string>> optName(const Json& a, std::string_view key) {
    auto s = optString(a, key);
    if (!s) return std::unexpected(s.error());
    if (*s && (*s)->empty()) return std::unexpected(err("argument \"" + std::string(key) + "\" must not be empty"));
    return *s;
}

Result<std::optional<double>> optRange(const Json& a, std::string_view key, double lo, double hi) {
    auto v = optNumber(a, key);
    if (!v) return std::unexpected(v.error());
    if (*v && (**v < lo || **v > hi))
        return std::unexpected(err("argument \"" + std::string(key) + "\" must be between " + num(lo) + " and " + num(hi)));
    return *v;
}

// ---- topology names ------------------------------------------------------------------------------------------------

// A node by its name ("N3") or by the object it stands for ("P1", "SP1").
const core::Node* findNode(const core::Harness& h, std::string_view text) {
    for (const core::Node& n : h.nodes)
        if (n.name == text || n.id == text) return &n;
    if (const auto obj = findObject(h, text))
        for (const core::Node& n : h.nodes)
            if (!n.ref.empty() && n.ref == *obj) return &n;
    return nullptr;
}

const core::Segment* findSegment(const core::Harness& h, std::string_view text) {
    for (const core::Segment& s : h.segments)
        if (s.name == text || s.id == text) return &s;
    return nullptr;
}

std::string nodeName(const core::Harness& h, const core::Id& id) {
    const core::Node* n = core::findById(h.nodes, id);
    if (!n) return id;
    return n->ref.empty() ? n->name : objectName(h, n->ref);
}

std::string segmentList(const core::Harness& h) {
    std::string out;
    for (const core::Segment& s : h.segments) out += (out.empty() ? "" : ", ") + s.name;
    return out.empty() ? "none" : out;
}

Result<const core::Segment*> segmentArg(const core::Harness& h, const Json& a, std::string_view key = "segment") {
    auto name = reqString(a, key);
    if (!name) return std::unexpected(name.error());
    const core::Segment* s = findSegment(h, *name);
    if (!s) return std::unexpected(err("no segment \"" + *name + "\"; the segments are " + segmentList(h)));
    return s;
}

Result<core::PartRef> optPart(const lib::Library& library, const Json& a, std::optional<lib::PartKind> kind = {}) {
    auto pn = optString(a, "part_number");
    if (!pn) return std::unexpected(pn.error());
    if (!*pn || (*pn)->empty()) return core::PartRef{};
    auto p = kind ? partOfKind(library, **pn, *kind) : library.find(**pn);
    if (!p) return std::unexpected(p.error());
    return lib::refOf(*p);
}

const char* nodeKindName(core::NodeKind k) {
    switch (k) {
        case core::NodeKind::Connector: return "connector";
        case core::NodeKind::Splice: return "splice";
        case core::NodeKind::Terminal: return "terminal";
        case core::NodeKind::Branch: return "branch";
        case core::NodeKind::Component: return "component";
    }
    return "branch";
}

// ---- read-only ---------------------------------------------------------------------------------------------------

Result<std::string> getTopology(Workspace& ws, const Json& args) {
    auto d = docOf(ws, args);
    if (!d) return std::unexpected(d.error());
    const core::Harness& h = (*d)->harness();
    const layout::Analysis a = layout::analyze(h, &ws.library());
    Json out = Json::object();
    Json nodes = Json::array();
    for (const core::Node& n : h.nodes) {
        Json j = Json::object();
        j.set("name", n.name);
        j.set("kind", nodeKindName(n.kind));
        if (!n.ref.empty()) j.set("object", objectName(h, n.ref));
        nodes.push(std::move(j));
    }
    out.set("nodes", std::move(nodes));
    Json segments = Json::array();
    for (const core::Segment& s : h.segments) {
        Json j = Json::object();
        j.set("name", s.name);
        j.set("from", nodeName(h, s.a));
        j.set("to", nodeName(h, s.b));
        j.set("length_mm", s.length);
        j.set("fixed", s.fixed);
        if (auto it = a.segments.find(s.id); it != a.segments.end()) {
            Json wires = Json::array();
            for (const core::Id& w : it->second.wires) wires.push(objectName(h, w));
            j.set("wires", std::move(wires));
            j.set("conductors", it->second.conductors);
            j.set("diameter_mm", std::round(it->second.diameter * 100.0) / 100.0);
            if (it->second.estimated) j.set("diameter_estimated", true);
            const layout::BendRadius br = layout::minBendRadius(h, s.id, a, &ws.library());
            if (br.radius > 0) j.set("min_bend_radius_mm", std::round(br.radius * 10.0) / 10.0);
        }
        Json covers = Json::array();
        for (const core::Covering& c : h.coverings)
            if (c.segment == s.id) {
                Json cj = Json::object();
                cj.set("id", c.id);
                if (!c.part.empty()) cj.set("part", c.part.mpn);
                cj.set("start_mm", c.start);
                cj.set("end_mm", c.end);
                if (!c.notes.empty()) cj.set("notes", c.notes);
                covers.push(std::move(cj));
            }
        if (!covers.items().empty()) j.set("coverings", std::move(covers));
        Json ties = Json::array();
        for (const core::Tie& t : h.ties)
            if (t.segment == s.id) {
                Json tj = Json::object();
                tj.set("id", t.id);
                tj.set("position_mm", t.position);
                if (!t.part.empty()) tj.set("part", t.part.mpn);
                ties.push(std::move(tj));
            }
        if (!ties.items().empty()) j.set("ties", std::move(ties));
        Json labels = Json::array();
        for (const core::Label& l : h.labels)
            if (l.segment == s.id) {
                Json lj = Json::object();
                lj.set("id", l.id);
                lj.set("kind", l.kind == core::LabelKind::Identification ? "identification" : "custom");
                lj.set("position_mm", l.position);
                lj.set("text", l.text);
                labels.push(std::move(lj));
            }
        if (!labels.items().empty()) j.set("labels", std::move(labels));
        segments.push(std::move(j));
    }
    out.set("segments", std::move(segments));
    Json routes = Json::array();
    for (const core::Wire& w : h.wires) {
        const auto it = a.routes.find(w.id);
        if (it == a.routes.end()) continue;
        Json j = Json::object();
        j.set("wire", w.name);
        if (it->second.routed) {
            Json segs = Json::array();
            for (const core::Id& s : it->second.segments) segs.push(objectName(h, s));
            j.set("segments", std::move(segs));
            j.set("route_length_mm", std::round(it->second.routeLength * 10.0) / 10.0);
            if (!w.path.empty()) j.set("own_path", true);
        } else {
            j.set("not_routed", it->second.problem);
        }
        routes.push(std::move(j));
    }
    out.set("wire_routes", std::move(routes));
    Json issues = Json::array();
    for (const core::Issue& i : a.issues) issues.push(i.message + " [" + i.code + "]");
    if (!issues.items().empty()) out.set("issues", std::move(issues));
    return out.dumpPretty(160);
}

Result<std::string> explainCheck(const Json& args) {
    auto code = optString(args, "check");
    if (!code) return std::unexpected(code.error());
    if (!*code || (*code)->empty()) {
        std::string out = "Checks (give one to explain_check for the rule, the reason and the fixes):\n";
        for (const checks::CheckInfo& c : checks::checkCatalog()) out += c.code + "  " + c.title + "\n";
        return out;
    }
    const checks::CheckInfo* c = checks::findCheck(**code);
    if (!c) {
        std::string known;
        for (const checks::CheckInfo& k : checks::checkCatalog()) known += (known.empty() ? "" : ", ") + k.code;
        return std::unexpected(err("no check \"" + **code + "\"; the checks are " + known));
    }
    return c->code + " " + c->title + "\nRule: " + c->rule + "\nWhy: " + c->why + "\nFixes: " + c->fixes +
           (c->waivable ? "\nCan be waived per object with a reason (add_waivers)." : "\nCannot be waived.");
}

// ---- harness and project -----------------------------------------------------------------------------------------

Result<std::string> setHarnessProperties(Workspace& ws, const Json& args) {
    auto d = docOf(ws, args);
    if (!d) return std::unexpected(d.error());
    core::HarnessDocument& doc = **d;
    core::HarnessInfo info = doc.harness().info;
    for (auto [key, field] : {std::pair<const char*, std::string*>{"part_number", &info.partNumber}, {"revision", &info.revision},
                              {"title", &info.title}, {"author", &info.author}, {"notes", &info.notes}}) {
        auto v = optString(args, key);
        if (!v) return std::unexpected(v.error());
        if (*v) *field = **v;
    }
    auto status = optString(args, "status");
    if (!status) return std::unexpected(status.error());
    if (*status) {
        if (**status == "draft") info.status = core::HarnessStatus::Draft;
        else if (**status == "released") info.status = core::HarnessStatus::Released;
        else return std::unexpected(err("status must be draft or released"));
    }
    return step(ws, doc, "Harness properties", [&]() -> Result<std::string> {
        if (auto r = core::ops::setInfo(doc, info); !r) return std::unexpected(r.error());
        return "Harness " + info.partNumber + " rev " + info.revision + " \"" + info.title + "\".";
    });
}

Result<std::string> createHarness(Workspace& ws, const Json& args) {
    auto name = reqString(args, "name");
    if (!name) return std::unexpected(name.error());
    auto made = ws.createHarness(*name);
    if (!made) return std::unexpected(made.error());
    // The properties given with it, as one more step on the new harness.
    bool any = false;
    for (const char* k : {"part_number", "revision", "title", "author", "notes", "status"}) any = any || args.find(k);
    std::string out = "Created harness " + *made + " (harnesses/" + *name + ".lvdhw).";
    if (any) {
        Json p = Json::object();
        for (const auto& [k, v] : args.members())
            if (k != "name") p.set(k, v);
        p.set("harness", *made);
        auto r = setHarnessProperties(ws, p);
        if (!r) return std::unexpected(err(out + " Its properties were not set: " + r.error().message));
        out += "\n" + *r;
    }
    return out;
}

Result<std::string> getUnits(Workspace& ws) {
    const core::Project* p = ws.project();
    if (!p) return std::unexpected(err("units belong to a project; this is a single harness file"));
    Json out = Json::array();
    for (const core::Unit& u : p->units) {
        Json j = Json::object();
        j.set("unit", u.refdes);
        if (!u.name.empty()) j.set("name", u.name);
        Json cons = Json::array();
        for (const core::UnitConnector& c : u.connectors) {
            Json cj = Json::object();
            cj.set("refdes", c.refdes);
            if (!c.part.empty()) cj.set("part", c.part.mpn);
            Json pins = Json::array();
            for (const core::UnitPin& pin : c.pins) {
                Json pj = Json::object();
                pj.set("cavity", pin.cavity);
                pj.set("signal", pin.signal);
                pins.push(std::move(pj));
            }
            cj.set("pins", std::move(pins));
            cons.push(std::move(cj));
        }
        j.set("connectors", std::move(cons));
        if (!u.notes.empty()) j.set("notes", u.notes);
        out.push(std::move(j));
    }
    return out.dumpPretty(160);
}

Result<std::string> setUnit(Workspace& ws, const Json& args) {
    const core::Project* p = ws.project();
    if (!p) return std::unexpected(err("units belong to a project; this is a single harness file"));
    auto refdes = reqString(args, "unit");
    auto name = optString(args, "name");
    auto notes = optString(args, "notes");
    auto cons = optArray(args, "connectors", 200);
    if (!refdes) return std::unexpected(refdes.error());
    if (!name) return std::unexpected(name.error());
    if (!notes) return std::unexpected(notes.error());
    if (!cons) return std::unexpected(cons.error());
    std::vector<core::Unit> units = p->units;
    auto it = std::find_if(units.begin(), units.end(), [&](const core::Unit& u) { return u.refdes == *refdes; });
    const bool created = it == units.end();
    if (created) {
        core::Unit u;
        u.id = core::newUuid();
        u.refdes = *refdes;
        units.push_back(std::move(u));
        it = std::prev(units.end());
    }
    if (*name) it->name = **name;
    if (*notes) it->notes = **notes;
    for (std::size_t i = 0; i < cons->size(); ++i) {
        const Json& cj = (*cons)[i];
        const std::string where = "connectors[" + std::to_string(i) + "]: ";
        if (!cj.isObject()) return std::unexpected(err(where + "each connector must be an object {refdes, part_number, pins}"));
        auto cref = reqString(cj, "refdes");
        if (!cref) return std::unexpected(err(where + cref.error().message));
        auto c = std::find_if(it->connectors.begin(), it->connectors.end(), [&](const core::UnitConnector& x) { return x.refdes == *cref; });
        if (c == it->connectors.end()) {
            core::UnitConnector nc;
            nc.id = core::newUuid();
            nc.refdes = *cref;
            it->connectors.push_back(std::move(nc));
            c = std::prev(it->connectors.end());
        }
        auto part = optPart(ws.library(), cj, lib::PartKind::Connector);
        if (!part) return std::unexpected(err(where + part.error().message));
        if (!part->empty()) c->part = *part;
        const auto def = c->part.empty() ? Result<lib::Part>(std::unexpected(err(""))) : ws.library().resolve(c->part);
        auto pins = optArray(cj, "pins", 2000);
        if (!pins) return std::unexpected(err(where + pins.error().message));
        for (const Json& pj : *pins) {
            if (!pj.isObject()) return std::unexpected(err(where + "each pin must be an object {cavity, signal}"));
            auto cav = reqString(pj, "cavity");
            auto sig = optString(pj, "signal");
            if (!cav) return std::unexpected(err(where + cav.error().message));
            if (!sig) return std::unexpected(err(where + sig.error().message));
            if (def && def->connector && !def->connector->cavity(*cav))
                return std::unexpected(err(where + c->refdes + " (" + c->part.mpn + ") has no cavity \"" + *cav + "\""));
            std::erase_if(c->pins, [&](const core::UnitPin& x) { return x.cavity == *cav; });
            if (*sig && !(*sig)->empty()) c->pins.push_back({*cav, **sig});
        }
    }
    auto saved = ws.setUnits(std::move(units));
    if (!saved) return std::unexpected(saved.error());
    return (created ? "Added unit " : "Changed unit ") + *refdes + ". " + *saved;
}

Result<std::string> removeUnit(Workspace& ws, const Json& args) {
    const core::Project* p = ws.project();
    if (!p) return std::unexpected(err("units belong to a project; this is a single harness file"));
    auto refdes = reqString(args, "unit");
    if (!refdes) return std::unexpected(refdes.error());
    std::vector<core::Unit> units = p->units;
    if (std::erase_if(units, [&](const core::Unit& u) { return u.refdes == *refdes; }) == 0) return std::unexpected(err("no unit \"" + *refdes + "\""));
    auto saved = ws.setUnits(std::move(units));
    if (!saved) return std::unexpected(saved.error());
    return "Removed unit " + *refdes + ". " + *saved;
}

Result<std::string> setMate(Workspace& ws, const Json& args) {
    auto d = docOf(ws, args);
    if (!d) return std::unexpected(d.error());
    core::HarnessDocument& doc = **d;
    auto cref = reqString(args, "connector");
    auto unit = optString(args, "unit");
    auto ucon = optString(args, "unit_connector");
    if (!cref) return std::unexpected(cref.error());
    if (!unit) return std::unexpected(unit.error());
    if (!ucon) return std::unexpected(ucon.error());
    const core::Connector* cur = findConnector(doc.harness(), *cref);
    if (!cur) return std::unexpected(err("no connector \"" + *cref + "\""));
    core::Connector c = *cur;
    std::string text;
    if (!*unit || (*unit)->empty()) {
        c.mate = {};
        text = c.refdes + " mates with nothing.";
    } else {
        const core::Project* p = ws.project();
        if (!p) return std::unexpected(err("units belong to a project; this is a single harness file"));
        const core::Unit* u = nullptr;
        for (const core::Unit& x : p->units)
            if (x.refdes == **unit) u = &x;
        if (!u) return std::unexpected(err("no unit \"" + **unit + "\" (set_unit adds one)"));
        const core::UnitConnector* uc = nullptr;
        for (const core::UnitConnector& x : u->connectors)
            if (x.refdes == ucon->value_or("")) uc = &x;
        if (!uc) {
            std::string names;
            for (const core::UnitConnector& x : u->connectors) names += (names.empty() ? "" : ", ") + x.refdes;
            return std::unexpected(err("unit " + u->refdes + " has no connector \"" + ucon->value_or("") + "\"; it has " + (names.empty() ? "none" : names)));
        }
        c.mate = {u->id, uc->id};
        text = c.refdes + " mates with " + u->refdes + "." + uc->refdes + ".";
    }
    return step(ws, doc, "Mate", [&]() -> Result<std::string> {
        if (auto r = core::ops::updateConnector(doc, c); !r) return std::unexpected(r.error());
        return text;
    });
}

Result<std::string> addPartRecord(Workspace& ws, const Json& args) {
    const Json* rec = args.find("record");
    if (!rec || !rec->isObject())
        return std::unexpected(err("argument \"record\" must be a part record object as in the library files (kind, mpn, manufacturer, "
                                   "description, attributes; a connector also its cavities); see get_part for examples"));
    auto part = lib::partFromJson(*rec, "record");
    if (!part) return std::unexpected(err("the record is not valid: " + part.error().message));
    part->layer = lib::Layer::Project;
    auto dir = ws.projectLibraryDir();
    if (!dir) return std::unexpected(dir.error());
    auto file = lib::savePart(*dir, *part);
    if (!file) return std::unexpected(file.error());
    if (auto r = ws.reloadLibrary(); !r) return std::unexpected(r.error());
    auto found = ws.library().find(part->key());
    if (!found) return std::unexpected(err("saved in " + file->filename().string() + " but the library does not resolve it: " + found.error().message));
    return "Saved " + std::string(lib::toString(part->kind)) + " " + part->key() + " in the project library (" + file->filename().string() + ").";
}

// ---- topology ----------------------------------------------------------------------------------------------------

Result<std::string> addBranchPoint(Workspace& ws, const Json& args) {
    auto d = docOf(ws, args);
    if (!d) return std::unexpected(d.error());
    core::HarnessDocument& doc = **d;
    auto x = optRange(args, "x", -1e6, 1e6);
    auto y = optRange(args, "y", -1e6, 1e6);
    if (!x) return std::unexpected(x.error());
    if (!y) return std::unexpected(y.error());
    return step(ws, doc, "Add branch point", [&]() -> Result<std::string> {
        const core::Id id = layout::addBranchPoint(doc, {x->value_or(0.0), y->value_or(0.0)});
        return "Added branch point " + core::findById(doc.harness().nodes, id)->name + ".";
    });
}

Result<std::string> addSegment(Workspace& ws, const Json& args) {
    auto d = docOf(ws, args);
    if (!d) return std::unexpected(d.error());
    core::HarnessDocument& doc = **d;
    auto from = reqString(args, "from");
    auto to = reqString(args, "to");
    auto length = optRange(args, "length_mm", 0.0, 1e6);
    auto name = optName(args, "name");
    auto fixed = optBool(args, "fixed");
    if (!from) return std::unexpected(from.error());
    if (!to) return std::unexpected(to.error());
    if (!length) return std::unexpected(length.error());
    if (!*length) return std::unexpected(err("argument \"length_mm\" is required"));
    if (!name) return std::unexpected(name.error());
    if (!fixed) return std::unexpected(fixed.error());
    if (*name && (findSegment(doc.harness(), **name) || findObject(doc.harness(), **name))) return std::unexpected(err(**name + " is already used"));
    // Ends: a node, or an object (connector, splice, terminal, component) that gets its node now.
    for (const std::string* end : {&*from, &*to})
        if (!findNode(doc.harness(), *end) && !findObject(doc.harness(), *end))
            return std::unexpected(err("no node or object \"" + *end + "\"; ends are nodes (N1, from add_branch_point) or P1, SP1, T1..."));
    return step(ws, doc, "Add segment", [&]() -> Result<std::string> {
        layout::ensureTerminationNodes(doc);
        const core::Node* a = findNode(doc.harness(), *from);
        const core::Node* b = findNode(doc.harness(), *to);
        if (!a || !b) return std::unexpected(err("an end has no node in the topology"));
        if (a->id == b->id) return std::unexpected(err("a segment needs two different ends"));
        auto id = layout::addSegment(doc, a->id, b->id, **length, fixed->value_or(true));
        if (!id) return std::unexpected(id.error());
        core::Segment s = *core::findById(doc.harness().segments, *id);
        if (*name) {
            s.name = **name;
            if (auto r = layout::updateSegment(doc, s); !r) return std::unexpected(r.error());
        }
        return "Added segment " + s.name + " (" + nodeName(doc.harness(), s.a) + " - " + nodeName(doc.harness(), s.b) + ", " + num(s.length) + " mm).";
    });
}

Result<std::string> updateSegments(Workspace& ws, const Json& args) {
    auto d = docOf(ws, args);
    if (!d) return std::unexpected(d.error());
    core::HarnessDocument& doc = **d;
    auto list = optArray(args, "segments", 2000);
    if (!list) return std::unexpected(list.error());
    if (list->empty()) return std::unexpected(err("argument \"segments\" is required"));
    std::vector<core::Segment> changed;
    for (std::size_t i = 0; i < list->size(); ++i) {
        const Json& j = (*list)[i];
        const std::string where = "segments[" + std::to_string(i) + "]: ";
        if (!j.isObject()) return std::unexpected(err(where + "each item must be an object {segment, name, length_mm, fixed}"));
        auto s = segmentArg(doc.harness(), j);
        if (!s) return std::unexpected(err(where + s.error().message));
        core::Segment seg = **s;
        auto name = optName(j, "name");
        auto length = optRange(j, "length_mm", 0.0, 1e6);
        auto fixed = optBool(j, "fixed");
        if (!name) return std::unexpected(err(where + name.error().message));
        if (!length) return std::unexpected(err(where + length.error().message));
        if (!fixed) return std::unexpected(err(where + fixed.error().message));
        if (*name) {
            if (const core::Segment* other = findSegment(doc.harness(), **name); other && other->id != seg.id)
                return std::unexpected(err(where + **name + " is already used"));
            seg.name = **name;
        }
        if (*length) seg.length = **length;
        if (*fixed) seg.fixed = **fixed;
        changed.push_back(std::move(seg));
    }
    return step(ws, doc, "Edit segments", [&]() -> Result<std::string> {
        std::string out = "Changed";
        for (const core::Segment& s : changed) {
            if (auto r = layout::updateSegment(doc, s); !r) return std::unexpected(r.error());
            out += " " + s.name + " (" + num(s.length) + " mm" + (s.fixed ? "" : ", free") + ")";
        }
        return out + ".";
    });
}

Result<std::string> routeWires(Workspace& ws, const Json& args) {
    auto d = docOf(ws, args);
    if (!d) return std::unexpected(d.error());
    core::HarnessDocument& doc = **d;
    auto list = optArray(args, "wires", 2000);
    if (!list) return std::unexpected(list.error());
    if (list->empty()) return std::unexpected(err("argument \"wires\" is required"));
    std::vector<core::Wire> changed;
    for (std::size_t i = 0; i < list->size(); ++i) {
        const Json& j = (*list)[i];
        const std::string where = "wires[" + std::to_string(i) + "]: ";
        if (!j.isObject()) return std::unexpected(err(where + "each item must be an object {wire, path}"));
        auto wname = reqString(j, "wire");
        if (!wname) return std::unexpected(err(where + wname.error().message));
        const core::Wire* w = findWire(doc.harness(), *wname);
        if (!w) return std::unexpected(err(where + "no wire \"" + *wname + "\""));
        auto path = optArray(j, "path", 500);
        if (!path) return std::unexpected(err(where + path.error().message));
        core::Wire nw = *w;
        nw.path.clear();
        for (const Json& p : *path) {
            if (!p.isString()) return std::unexpected(err(where + "\"path\" lists segment names"));
            const core::Segment* s = findSegment(doc.harness(), p.str());
            if (!s) return std::unexpected(err(where + "no segment \"" + p.str() + "\"; the segments are " + segmentList(doc.harness())));
            nw.path.push_back(s->id);
        }
        changed.push_back(std::move(nw));
    }
    return step(ws, doc, "Route wires", [&]() -> Result<std::string> {
        for (const core::Wire& w : changed)
            if (auto r = core::ops::updateWire(doc, w); !r) return std::unexpected(r.error());
        // Report the routes as the topology sees them now; a path that is not continuous is refused.
        const layout::Analysis a = layout::analyze(doc.harness(), &ws.library());
        std::string out;
        for (const core::Wire& w : changed) {
            const layout::WireRoute& r = a.routes.at(w.id);
            if (!w.path.empty() && !r.routed) return std::unexpected(err("wire " + w.name + ": " + r.problem));
            out += w.name + ": " + (w.path.empty() ? "automatic route" : "own path") +
                   (r.routed ? ", " + num(r.routeLength) + " mm along the segments" : ", not routed (" + r.problem + ")") + "\n";
        }
        return out.substr(0, out.size() - 1);
    });
}

Result<std::string> addCovering(Workspace& ws, const Json& args) {
    auto d = docOf(ws, args);
    if (!d) return std::unexpected(d.error());
    core::HarnessDocument& doc = **d;
    auto seg = segmentArg(doc.harness(), args);
    if (!seg) return std::unexpected(seg.error());
    const double len = (*seg)->length;
    auto start = optRange(args, "start_mm", 0.0, len);
    auto end = optRange(args, "end_mm", 0.0, len);
    auto notes = optString(args, "notes");
    auto part = optPart(ws.library(), args);
    if (!start) return std::unexpected(start.error());
    if (!end) return std::unexpected(end.error());
    if (!notes) return std::unexpected(notes.error());
    if (!part) return std::unexpected(part.error());
    if (!part->empty())
        if (auto p = ws.library().resolve(*part); p && !layout::bundlePartOf(*p))
            return std::unexpected(err(part->mpn + " is not a covering (no covering_type); search_library with kind covering"));
    const core::Id segId = (*seg)->id;
    return step(ws, doc, "Add covering", [&]() -> Result<std::string> {
        auto id = layout::addCovering(doc, segId, *part, *start, *end);
        if (!id) return std::unexpected(id.error());
        core::Covering c = *core::findById(doc.harness().coverings, *id);
        if (*notes) {
            c.notes = **notes;
            if (auto r = layout::updateCovering(doc, c); !r) return std::unexpected(r.error());
        }
        return "Added covering " + c.id + (c.part.empty() ? "" : " " + c.part.mpn) + " on " + objectName(doc.harness(), segId) + " from " +
               num(c.start) + " to " + num(c.end) + " mm.";
    });
}

Result<std::string> addTie(Workspace& ws, const Json& args) {
    auto d = docOf(ws, args);
    if (!d) return std::unexpected(d.error());
    core::HarnessDocument& doc = **d;
    auto seg = segmentArg(doc.harness(), args);
    if (!seg) return std::unexpected(seg.error());
    auto pos = optRange(args, "position_mm", 0.0, (*seg)->length);
    auto part = optPart(ws.library(), args);
    if (!pos) return std::unexpected(pos.error());
    if (!*pos) return std::unexpected(err("argument \"position_mm\" is required (from the first node of the segment)"));
    if (!part) return std::unexpected(part.error());
    const core::Id segId = (*seg)->id;
    return step(ws, doc, "Add tie", [&]() -> Result<std::string> {
        auto id = layout::addTie(doc, segId, **pos, *part);
        if (!id) return std::unexpected(id.error());
        return "Added tie " + *id + " on " + objectName(doc.harness(), segId) + " at " + num(**pos) + " mm.";
    });
}

Result<std::string> addLabel(Workspace& ws, const Json& args) {
    auto d = docOf(ws, args);
    if (!d) return std::unexpected(d.error());
    core::HarnessDocument& doc = **d;
    auto seg = segmentArg(doc.harness(), args);
    if (!seg) return std::unexpected(seg.error());
    auto pos = optRange(args, "position_mm", 0.0, (*seg)->length);
    auto kind = optString(args, "kind");
    auto text = optString(args, "text");
    auto stock = optPart(ws.library(), args, lib::PartKind::Label);
    if (!pos) return std::unexpected(pos.error());
    if (!kind) return std::unexpected(kind.error());
    if (!text) return std::unexpected(text.error());
    if (!stock) return std::unexpected(stock.error());
    core::LabelKind k = core::LabelKind::Custom;
    if (*kind && **kind == "identification") k = core::LabelKind::Identification;
    else if (*kind && **kind != "custom") return std::unexpected(err("kind must be identification or custom"));
    if (*text && (*text)->size() > 500) return std::unexpected(err("the text is longer than 500 characters"));
    const core::Id segId = (*seg)->id;
    return step(ws, doc, "Add label", [&]() -> Result<std::string> {
        auto id = label::addLabel(doc, k, segId, pos->value_or(0.0));
        if (!id) return std::unexpected(id.error());
        core::Label l = *core::findById(doc.harness().labels, *id);
        if (*text || !stock->empty()) {
            if (*text) l.text = **text;
            if (!stock->empty()) l.stock = *stock;
            if (auto r = label::updateLabel(doc, l); !r) return std::unexpected(r.error());
        }
        return "Added label " + l.id + " \"" + l.text + "\" on " + objectName(doc.harness(), segId) + " at " + num(l.position) + " mm.";
    });
}

// ---- waivers -----------------------------------------------------------------------------------------------------

// Objects whose name (or id) matches one of `patterns` (* and ?), among everything a check can name.
std::vector<core::Id> matching(const core::Harness& h, const std::vector<std::string>& patterns) {
    std::vector<core::Id> out;
    auto consider = [&](const core::Id& id, const std::string& name) {
        for (const std::string& p : patterns)
            if (core::ops::globMatch(p, name) || p == id) {
                out.push_back(id);
                return;
            }
    };
    for (const auto& x : h.connectors) consider(x.id, x.refdes);
    for (const auto& x : h.splices) consider(x.id, x.name);
    for (const auto& x : h.terminals) consider(x.id, x.name);
    for (const auto& x : h.components) consider(x.id, x.name);
    for (const auto& x : h.cables) consider(x.id, x.name);
    for (const auto& x : h.wires) consider(x.id, x.name);
    for (const auto& x : h.segments) consider(x.id, x.name);
    for (const auto& x : h.nodes) consider(x.id, x.name);
    return out;
}

Result<std::vector<std::string>> patternsArg(const Json& args) {
    auto list = optArray(args, "objects", 5000);
    if (!list) return std::unexpected(list.error());
    std::vector<std::string> out;
    for (const Json& j : *list) {
        if (!j.isString() || j.str().empty()) return std::unexpected(err("argument \"objects\" lists names or patterns such as \"W1\", \"W1*\""));
        out.push_back(j.str());
    }
    return out;
}

Result<std::string> addWaivers(Workspace& ws, const Json& args) {
    auto d = docOf(ws, args);
    if (!d) return std::unexpected(d.error());
    core::HarnessDocument& doc = **d;
    auto check = reqString(args, "check");
    auto reason = reqString(args, "reason");
    auto patterns = patternsArg(args);
    auto reported = optBool(args, "only_reported");
    if (!check) return std::unexpected(check.error());
    if (!reason) return std::unexpected(reason.error());
    if (!patterns) return std::unexpected(patterns.error());
    if (!reported) return std::unexpected(reported.error());
    const checks::CheckInfo* info = checks::findCheck(*check);
    if (info && !info->waivable) return std::unexpected(err(info->code + " cannot be waived"));
    const std::string code = info ? info->code : *check;
    const core::Harness& h = doc.harness();
    // Objects with an issue of this check now (waived or not).
    std::set<core::Id> withIssue;
    for (const core::Issue& i : checks::run(h, ws.library(), ws.project()))
        if (i.code == code && !i.object.empty()) withIssue.insert(i.object);
    std::vector<core::Id> targets;
    if (patterns->empty()) {
        targets.assign(withIssue.begin(), withIssue.end());
    } else {
        targets = matching(h, *patterns);
        if (reported->value_or(true)) std::erase_if(targets, [&](const core::Id& id) { return !withIssue.contains(id); });
    }
    if (targets.empty())
        return std::unexpected(err("no object " + std::string(patterns->empty() ? "" : "matching the patterns ") + "has a " + code +
                                   " issue now (run_checks lists them; only_reported: false waives objects without one)"));
    return step(ws, doc, "Waive " + code, [&]() -> Result<std::string> {
        std::string names;
        for (const core::Id& id : targets) {
            auto r = core::ops::addWaiver(doc, id, code, *reason, "AI agent", today());
            if (!r) return std::unexpected(r.error());
            names += (names.empty() ? "" : ", ") + objectName(doc.harness(), id);
        }
        return "Waived " + code + " on " + std::to_string(targets.size()) + " object(s): " + names + ".";
    });
}

Result<std::string> removeWaivers(Workspace& ws, const Json& args) {
    auto d = docOf(ws, args);
    if (!d) return std::unexpected(d.error());
    core::HarnessDocument& doc = **d;
    auto check = optString(args, "check");
    auto patterns = patternsArg(args);
    if (!check) return std::unexpected(check.error());
    if (!patterns) return std::unexpected(patterns.error());
    if ((!*check || (*check)->empty()) && patterns->empty()) return std::unexpected(err("give \"check\", \"objects\" or both"));
    const core::Harness& h = doc.harness();
    const std::vector<core::Id> objs = patterns->empty() ? std::vector<core::Id>{} : matching(h, *patterns);
    std::vector<std::pair<core::Id, std::string>> gone;
    for (const core::Waiver& w : h.waivers) {
        if (*check && !(*check)->empty() && lower(w.check) != lower(**check)) continue;
        if (!patterns->empty() && std::find(objs.begin(), objs.end(), w.object) == objs.end()) continue;
        gone.emplace_back(w.object, w.check);
    }
    if (gone.empty()) return std::unexpected(err("no waiver matches"));
    return step(ws, doc, "Remove waivers", [&]() -> Result<std::string> {
        for (const auto& [obj, chk] : gone)
            if (auto r = core::ops::removeWaiver(doc, obj, chk); !r) return std::unexpected(r.error());
        return "Removed " + std::to_string(gone.size()) + " waiver(s).";
    });
}

// ---- revisions ---------------------------------------------------------------------------------------------------

using Checkpoints = std::map<std::pair<const core::HarnessDocument*, std::string>, core::Harness>;

std::string diffText(const std::vector<core::Difference>& diffs) {
    if (diffs.empty()) return "No differences.";
    std::string out;
    for (const core::Difference& d : diffs) {
        out += std::string(core::toString(d.kind)) + " " + d.object + " " + d.name;
        if (!d.detail.empty()) out += ": " + d.detail;
        out += "\n";
    }
    return out + std::to_string(diffs.size()) + " difference(s).";
}

Result<std::string> checkpoint(Workspace& ws, Checkpoints& store, const Json& args) {
    auto d = docOf(ws, args);
    if (!d) return std::unexpected(d.error());
    auto name = optString(args, "name");
    if (!name) return std::unexpected(name.error());
    const std::string key = name->value_or("default");
    store[{*d, key}] = (*d)->harness();
    return "Checkpoint \"" + key + "\" kept (in memory, until the server stops); diff with since: \"" + key + "\" lists the changes after it.";
}

Result<std::string> diff(Workspace& ws, Checkpoints& store, const Json& args) {
    auto d = docOf(ws, args);
    if (!d) return std::unexpected(d.error());
    auto since = optString(args, "since");
    auto file = optString(args, "file");
    if (!since) return std::unexpected(since.error());
    if (!file) return std::unexpected(file.error());
    if (*since && *file) return std::unexpected(err("give \"since\" or \"file\", not both"));
    if (*since) {
        const auto it = store.find({*d, **since});
        if (it == store.end()) return std::unexpected(err("no checkpoint \"" + **since + "\" (checkpoint makes one)"));
        return diffText(core::compare(it->second, (*d)->harness()));
    }
    if (!*file || (*file)->empty()) return std::unexpected(err("give \"since\" (a checkpoint) or \"file\" (an older .lvdhw, relative to the project folder)"));
    const fs::path rel = fs::path(**file).lexically_normal();
    if (rel.is_absolute() || rel.has_root_name() || rel.has_root_directory() || (rel.begin() != rel.end() && *rel.begin() == ".."))
        return std::unexpected(err("argument \"file\" must be relative to the project folder; got " + **file));
    auto older = core::loadHarnessFile(ws.folder() / rel);
    if (!older) return std::unexpected(err(**file + ": " + older.error().message));
    return diffText(core::compare(*older, (*d)->harness()));
}

}  // namespace

void addDesignTools(Server& server, Workspace& workspace) {
    Workspace* w = &workspace;
    auto store = std::make_shared<Checkpoints>();
    const Json h = harnessArg();
    const Json patterns = schemaArray("Object names or patterns with * and ? (W1, W1*, P?); waivers apply to the objects that match.",
                                      schemaString("Name or pattern."));

    server.addTool({"get_topology",
                    "The harness topology: nodes, segments with length, wires carried, bundle diameter and minimum bend radius, "
                    "coverings, ties and labels (with ids for delete_objects), and the route of every wire (segments, length, or why "
                    "it is not routed).",
                    schemaObject({{"harness", h}}), true, [w](const Json& a) { return getTopology(*w, a); }});
    server.addTool({"explain_check", "Explains a design check: the rule, why it matters, the usual fixes and whether it can be waived. "
                    "Without a check, lists them all.",
                    schemaObject({{"check", schemaString("Check code from run_checks, e.g. CHK-06.")}}), true,
                    [](const Json& a) { return explainCheck(a); }});
    server.addTool({"set_harness_properties", "Sets the harness part number, revision, title, author, status and notes.",
                    schemaObject({{"harness", h},
                                  {"part_number", schemaString("Harness part number.")},
                                  {"revision", schemaString("Revision, e.g. A.")},
                                  {"title", schemaString("Title.")},
                                  {"author", schemaString("Author.")},
                                  {"status", schemaString("Status.", {"draft", "released"})},
                                  {"notes", schemaString("Harness notes (drawing notes).")}}),
                    false, [w](const Json& a) { return setHarnessProperties(*w, a); }});
    server.addTool({"create_harness", "Adds a new empty harness to the project (file harnesses/<name>.lvdhw), with its properties.",
                    schemaObject({{"name", schemaString("File name without extension, e.g. W5.")},
                                  {"part_number", schemaString("Harness part number.")},
                                  {"revision", schemaString("Revision.")},
                                  {"title", schemaString("Title.")},
                                  {"author", schemaString("Author.")}},
                                 {"name"}),
                    false, [w](const Json& a) { return createHarness(*w, a); }});
    server.addTool({"get_units", "The units of the project (boxes, boards) with their connectors and the signal on each pin.",
                    schemaObject({}), true, [w](const Json&) { return getUnits(*w); }});
    server.addTool({"set_unit",
                    "Adds or changes a project unit and its connectors; pins give the signal the board has on each cavity (an empty "
                    "signal removes the pin). Harness connectors mate with unit connectors (set_mate) for the mating check CHK-05.",
                    schemaObject({{"unit", schemaString("Unit reference designator, e.g. A1.")},
                                  {"name", schemaString("Unit name, e.g. Breakout board.")},
                                  {"notes", schemaString("Notes.")},
                                  {"connectors", schemaArray("Connectors to add or change.",
                                                             schemaObject({{"refdes", schemaString("Connector on the unit, e.g. J1.")},
                                                                           {"part_number", schemaString("Its part number, e.g. DC-37S.")},
                                                                           {"pins", schemaArray("Pin signals.", schemaObject({{"cavity", schemaString("Cavity.")},
                                                                                                                              {"signal", schemaString("Signal name.")}},
                                                                                                                             {"cavity"}))}},
                                                                          {"refdes"}))}},
                                 {"unit"}),
                    false, [w](const Json& a) { return setUnit(*w, a); }});
    server.addTool({"remove_unit", "Removes a unit from the project.", schemaObject({{"unit", schemaString("Unit reference designator.")}}, {"unit"}),
                    false, [w](const Json& a) { return removeUnit(*w, a); }});
    server.addTool({"set_mate", "Sets the unit connector a harness connector plugs into (or none, with no unit).",
                    schemaObject({{"harness", h},
                                  {"connector", schemaString("Harness connector, e.g. P1.")},
                                  {"unit", schemaString("Unit, e.g. A1; empty for none.")},
                                  {"unit_connector", schemaString("Connector of the unit, e.g. J1.")}},
                                 {"connector"}),
                    false, [w](const Json& a) { return setMate(*w, a); }});
    server.addTool({"add_part_record",
                    "Saves a part record in the project library (validated as a library record) and reloads the library, so the part "
                    "number can be used at once. For parts the built-in library lacks: cable assemblies, special connectors, company "
                    "part numbers.",
                    schemaObject({{"record", schemaObject({{"kind", schemaString("Part kind.")},
                                                           {"mpn", schemaString("Manufacturer part number.")},
                                                           {"manufacturer", schemaString("Manufacturer.")},
                                                           {"description", schemaString("Description.")}},
                                                          {"kind", "mpn"})}},
                                 {"record"}),
                    false, [w](const Json& a) { return addPartRecord(*w, a); }});
    server.addTool({"add_branch_point", "Adds a branch point node to the topology (where a bundle splits).",
                    schemaObject({{"harness", h}, {"x", schemaNumber("Layout position x (mm), optional.")}, {"y", schemaNumber("Layout position y (mm), optional.")}}),
                    false, [w](const Json& a) { return addBranchPoint(*w, a); }});
    server.addTool({"add_segment",
                    "Adds a bundle segment between two nodes. An end is a node name (N3) or a connector, splice, terminal or component "
                    "(P1, SP1), which gets its node. Wires follow the shortest route unless they have their own path (route_wires).",
                    schemaObject({{"harness", h},
                                  {"from", schemaString("First end: node or object name.")},
                                  {"to", schemaString("Second end.")},
                                  {"length_mm", schemaNumber("Length in mm.")},
                                  {"name", schemaString("Segment name; default the next free B<n>.")},
                                  {"fixed", schemaBool("Fixed length (default true); false lets it follow the drawing or 3D.")}},
                                 {"from", "to", "length_mm"}),
                    false, [w](const Json& a) { return addSegment(*w, a); }});
    server.addTool({"update_segments", "Changes segments: name, length, fixed or free (one undo step).",
                    schemaObject({{"harness", h},
                                  {"segments", schemaArray("Changes.", schemaObject({{"segment", schemaString("Segment name.")},
                                                                                       {"name", schemaString("New name.")},
                                                                                       {"length_mm", schemaNumber("Length in mm.")},
                                                                                       {"fixed", schemaBool("Fixed length.")}},
                                                                                      {"segment"}))}},
                                 {"segments"}),
                    false, [w](const Json& a) { return updateSegments(*w, a); }});
    server.addTool({"route_wires",
                    "Gives wires their own path along the segments, in order from either end; an empty path goes back to the automatic "
                    "shortest route. A wire with an open end needs a path to count in the bundles.",
                    schemaObject({{"harness", h},
                                  {"wires", schemaArray("Wires and paths.", schemaObject({{"wire", schemaString("Wire name.")},
                                                                                           {"path", schemaArray("Segment names.", schemaString("Segment."))}},
                                                                                          {"wire"}))}},
                                 {"wires"}),
                    false, [w](const Json& a) { return routeWires(*w, a); }});
    server.addTool({"add_covering",
                    "Adds a covering (braided sleeve, heat-shrink, tube, tape) on a segment, from start_mm to end_mm measured from the "
                    "segment's first node; the whole segment by default.",
                    schemaObject({{"harness", h},
                                  {"segment", schemaString("Segment name.")},
                                  {"part_number", schemaString("Covering part number (search_library kind covering); optional.")},
                                  {"start_mm", schemaNumber("Start (mm).")},
                                  {"end_mm", schemaNumber("End (mm).")},
                                  {"notes", schemaString("Notes, e.g. PET braid.")}},
                                 {"segment"}),
                    false, [w](const Json& a) { return addCovering(*w, a); }});
    server.addTool({"add_tie", "Adds a cable tie on a segment at position_mm from its first node.",
                    schemaObject({{"harness", h},
                                  {"segment", schemaString("Segment name.")},
                                  {"position_mm", schemaNumber("Position (mm).")},
                                  {"part_number", schemaString("Tie part number; optional.")}},
                                 {"segment", "position_mm"}),
                    false, [w](const Json& a) { return addTie(*w, a); }});
    server.addTool({"add_label",
                    "Adds a label on a segment: the harness identification label or a custom one; text may use fields such as {pn} "
                    "and {rev}.",
                    schemaObject({{"harness", h},
                                  {"segment", schemaString("Segment name.")},
                                  {"position_mm", schemaNumber("Position from the segment's first node (mm); default 0.")},
                                  {"kind", schemaString("Label kind; default custom.", {"identification", "custom"})},
                                  {"text", schemaString("Text.")},
                                  {"part_number", schemaString("Label stock part number; optional.")}},
                                 {"segment"}),
                    false, [w](const Json& a) { return addLabel(*w, a); }});
    server.addTool({"add_waivers",
                    "Waives a check on objects with a reason (CHK-11), in one step. Without objects: every object that has an issue of "
                    "that check now. With patterns: the matching objects that have one (only_reported false: all matching objects).",
                    schemaObject({{"harness", h},
                                  {"check", schemaString("Check code, e.g. CHK-08.")},
                                  {"reason", schemaString("Why it is accepted, e.g. spare wire insulated and folded back.")},
                                  {"objects", patterns},
                                  {"only_reported", schemaBool("Only objects with an issue of the check now (default true).")}},
                                 {"check", "reason"}),
                    false, [w](const Json& a) { return addWaivers(*w, a); }});
    server.addTool({"remove_waivers", "Removes waivers by check, by objects (names or patterns), or both.",
                    schemaObject({{"harness", h}, {"check", schemaString("Check code.")}, {"objects", patterns}}), false,
                    [w](const Json& a) { return removeWaivers(*w, a); }});
    server.addTool({"checkpoint", "Remembers the harness as it is now under a name, so diff can list what changed after it.",
                    schemaObject({{"harness", h}, {"name", schemaString("Checkpoint name; default \"default\".")}}), true,
                    [w, store](const Json& a) { return checkpoint(*w, *store, a); }});
    server.addTool({"diff",
                    "Lists what changed in a harness (added, removed, changed wires, connectors, segments, lengths...) since a "
                    "checkpoint, or against an older harness file in the project folder (revision compare).",
                    schemaObject({{"harness", h},
                                  {"since", schemaString("Checkpoint name.")},
                                  {"file", schemaString("Older .lvdhw file, relative to the project folder.")}}),
                    true, [w, store](const Json& a) { return diff(*w, *store, a); }});
}

}  // namespace lvd::mcp
