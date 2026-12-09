// SPDX-License-Identifier: Apache-2.0
#include "mcp/harness_tools.h"

#include "mcp/design_tools.h"
#include "mcp/tool_support.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <functional>
#include <map>
#include <set>
#include <system_error>

#include "bom/bom.h"
#include "checks/checks.h"
#include "core/harness_io.h"
#include "lib/flat_cable.h"
#include "core/naming.h"
#include "core/ops.h"
#include "core/units.h"
#include "core/uuid.h"
#include "core/validate.h"
#include "exchange/connection_list.h"
#include "exchange/production.h"
#include "layout/layout.h"
#include "exchange/wirelist.h"
#include "table/table.h"

namespace lvd::mcp {

namespace fs = std::filesystem;
using core::Json;
using core::Result;

namespace detail {

core::Error err(std::string message) {
    return core::Error{core::ErrorCode::InvalidFormat, std::move(message)};
}

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// ---- names of things ---------------------------------------------------------------------------------------------

const char* treatmentName(core::CavityTreatment t) {
    switch (t) {
        case core::CavityTreatment::Wired: return "wired";
        case core::CavityTreatment::Empty: return "empty";
        case core::CavityTreatment::Plug: return "plug";
        case core::CavityTreatment::UnwiredContact: return "unwired_contact";
    }
    return "wired";
}

std::optional<core::CavityTreatment> treatmentFrom(std::string_view s) {
    for (auto t : {core::CavityTreatment::Wired, core::CavityTreatment::Empty, core::CavityTreatment::Plug, core::CavityTreatment::UnwiredContact})
        if (s == treatmentName(t)) return t;
    return std::nullopt;
}

const char* cableKindName(core::CableKind k) {
    switch (k) {
        case core::CableKind::Multicore: return "multicore";
        case core::CableKind::TwistedPair: return "twisted_pair";
        case core::CableKind::TwistedTriple: return "twisted_triple";
        case core::CableKind::TwistedQuad: return "twisted_quad";
        case core::CableKind::Coax: return "coax";
        case core::CableKind::Twinax: return "twinax";
        case core::CableKind::Quadrax: return "quadrax";
        case core::CableKind::Fibre: return "fibre";
    }
    return "multicore";
}

const std::vector<std::string> kCableKinds = {"multicore", "twisted_pair", "twisted_triple", "twisted_quad", "coax", "twinax", "quadrax", "fibre"};

std::optional<core::CableKind> cableKindFrom(std::string_view s) {
    for (int i = 0; i <= static_cast<int>(core::CableKind::Fibre); ++i)
        if (s == cableKindName(static_cast<core::CableKind>(i))) return static_cast<core::CableKind>(i);
    return std::nullopt;
}

const char* terminalKindName(core::TerminalKind k) {
    switch (k) {
        case core::TerminalKind::Ring: return "ring";
        case core::TerminalKind::Spade: return "spade";
        case core::TerminalKind::Ferrule: return "ferrule";
        case core::TerminalKind::Lug: return "lug";
        case core::TerminalKind::FlyingLead: return "flying_lead";
        case core::TerminalKind::Other: return "other";
    }
    return "other";
}

const char* componentKindName(core::ComponentKind k) {
    switch (k) {
        case core::ComponentKind::Diode: return "diode";
        case core::ComponentKind::Resistor: return "resistor";
        case core::ComponentKind::Fuse: return "fuse";
        case core::ComponentKind::Other: return "other";
    }
    return "other";
}

std::string gaugeText(double awg) {
    if (awg <= 0) return std::to_string(static_cast<int>(1 - awg)) + "/0";
    return core::Json(awg).dump();
}

// The name a user reads for the object `id`, or the id.
std::string objectName(const core::Harness& h, const core::Id& id) {
    if (const auto* c = core::findById(h.connectors, id)) return c->refdes;
    if (const auto* s = core::findById(h.splices, id)) return s->name;
    if (const auto* t = core::findById(h.terminals, id)) return t->name;
    if (const auto* c = core::findById(h.components, id)) return c->name;
    if (const auto* c = core::findById(h.cables, id)) return c->name;
    if (const auto* w = core::findById(h.wires, id)) return w->name;
    if (const auto* s = core::findById(h.segments, id)) return s->name;
    if (const auto* n = core::findById(h.nodes, id)) return n->name;
    return id;
}

// A connector, splice, terminal, component, cable or wire by name (or id).
std::optional<core::Id> findObject(const core::Harness& h, std::string_view text) {
    for (const auto& c : h.connectors) if (c.refdes == text || c.id == text) return c.id;
    for (const auto& s : h.splices) if (s.name == text || s.id == text) return s.id;
    for (const auto& t : h.terminals) if (t.name == text || t.id == text) return t.id;
    for (const auto& c : h.components) if (c.name == text || c.id == text) return c.id;
    for (const auto& c : h.cables) if (c.name == text || c.id == text) return c.id;
    for (const auto& w : h.wires) if (w.name == text || w.id == text) return w.id;
    return std::nullopt;
}

const core::Wire* findWire(const core::Harness& h, std::string_view text) {
    for (const auto& w : h.wires) if (w.name == text || w.id == text) return &w;
    return nullptr;
}

const core::Connector* findConnector(const core::Harness& h, std::string_view text) {
    for (const auto& c : h.connectors) if (c.refdes == text || c.id == text) return &c;
    return nullptr;
}

std::string partText(const core::PartRef& p) {
    return p.mpn;
}

// ---- running a change as one undo step (AI-04) -------------------------------------------------------------------

// Runs `fn` as one undo step; when it fails, what it did is taken back. Then the workspace saves.
Result<std::string> step(Workspace& ws, core::HarnessDocument& doc, const std::string& text, const std::function<Result<std::string>()>& fn) {
    const std::size_t before = doc.undoCount();
    doc.beginGroup(text);
    Result<std::string> r = fn();
    // Wires with LengthMode::Auto follow the topology after every change, as in the Layout stage.
    if (r) doc.execute("Update lengths", layout::syncLengthCommands(doc.harness()));
    doc.endGroup();
    if (!r) {
        if (doc.undoCount() > before) doc.undo();
        return r;
    }
    if (doc.undoCount() == before) return *r + "\nNothing changed.";
    auto saved = ws.changed(doc);
    if (!saved) return std::unexpected(saved.error());
    // The design checks after the change, so the model sees what it caused.
    int errors = 0, warnings = 0;
    for (const core::Issue& i : checks::run(doc.harness(), ws.library(), ws.project()))
        if (i.waived.empty()) (i.severity == core::Severity::Error ? errors : warnings)++;
    std::string out = *r;
    if (!saved->empty()) out += "\n" + *saved;
    out += "\nChecks: " + std::to_string(errors) + " error(s), " + std::to_string(warnings) + " warning(s) (run_checks lists them).";
    return out;
}

Result<core::HarnessDocument*> docOf(Workspace& ws, const Json& args) {
    auto name = optString(args, "harness");
    if (!name) return std::unexpected(name.error());
    return ws.document(name->value_or(""));
}

core::Json harnessArg() {
    return schemaString("Harness title, part number or file name; may be left out when the project has one harness.");
}

// Resolves a part number to a library part of kind `kind`.
Result<lib::Part> partOfKind(const lib::Library& library, const std::string& pn, lib::PartKind kind) {
    auto p = library.find(pn);
    if (!p) return std::unexpected(p.error());
    if (p->kind != kind)
        return std::unexpected(err(pn + " is a " + std::string(lib::toString(p->kind)) + ", not a " + std::string(lib::toString(kind))));
    return p;
}

}  // namespace detail

namespace {

using namespace detail;

// ---- read-only tools ---------------------------------------------------------------------------------------------

Result<std::string> listHarnesses(Workspace& ws) {
    Json out = Json::object();
    if (const core::Project* p = ws.project()) {
        out.set("project", p->name);
        if (!p->description.empty()) out.set("description", p->description);
    }
    Json list = Json::array();
    for (const std::string& name : ws.harnessNames()) {
        auto d = ws.document(name);
        if (!d) continue;
        const core::Harness& h = (*d)->harness();
        Json j = Json::object();
        j.set("harness", name);
        j.set("part_number", h.info.partNumber);
        j.set("revision", h.info.revision);
        j.set("title", h.info.title);
        j.set("connectors", h.connectors.size());
        j.set("wires", h.wires.size());
        j.set("cables", h.cables.size());
        j.set("splices", h.splices.size());
        list.push(std::move(j));
    }
    out.set("harnesses", std::move(list));
    return out.dumpPretty();
}

Result<std::string> getHarness(Workspace& ws, const Json& args) {
    auto d = docOf(ws, args);
    if (!d) return std::unexpected(d.error());
    const core::Harness& h = (*d)->harness();
    Json out = Json::object();
    out.set("part_number", h.info.partNumber);
    out.set("revision", h.info.revision);
    out.set("title", h.info.title);
    std::map<std::string, std::string> wireAt;  // "P1.3" -> wire names
    for (const core::Wire& w : h.wires)
        for (const core::Endpoint* e : {&w.from, &w.to})
            if (e->kind == core::Endpoint::Kind::Cavity) {
                std::string& s = wireAt[core::endpointText(h, *e)];
                s += (s.empty() ? "" : ", ") + w.name;
            }
    Json connectors = Json::array();
    for (const core::Connector& c : h.connectors) {
        Json j = Json::object();
        j.set("refdes", c.refdes);
        j.set("part", partText(c.part));
        std::vector<std::string> cavities;
        if (auto p = ws.library().resolve(c.part); p && p->connector) {
            j.set("description", p->description);
            for (const lib::Cavity& cav : p->connector->cavities) cavities.push_back(cav.name);
            j.set("cavity_count", cavities.size());
        }
        for (const core::CavityUse& u : c.cavities)
            if (std::find(cavities.begin(), cavities.end(), u.cavity) == cavities.end()) cavities.push_back(u.cavity);
        // Pins worth listing: named, not plainly wired, or with a wire.
        Json pins = Json::array();
        for (const std::string& cav : cavities) {
            const core::CavityUse* use = nullptr;
            for (const core::CavityUse& u : c.cavities) if (u.cavity == cav) use = &u;
            const auto wired = wireAt.find(c.refdes + "." + cav);
            if (!use && wired == wireAt.end()) continue;
            Json pin = Json::object();
            pin.set("cavity", cav);
            if (use && !use->name.empty()) pin.set("name", use->name);
            if (use && use->treatment != core::CavityTreatment::Wired) pin.set("treatment", treatmentName(use->treatment));
            if (use && !use->contact.empty()) pin.set("contact", use->contact.mpn);
            if (wired != wireAt.end()) pin.set("wires", wired->second);
            pins.push(std::move(pin));
        }
        j.set("pins", std::move(pins));
        if (!c.notes.empty()) j.set("notes", c.notes);
        connectors.push(std::move(j));
    }
    out.set("connectors", std::move(connectors));
    Json splices = Json::array();
    for (const core::Splice& s : h.splices) {
        Json j = Json::object();
        j.set("name", s.name);
        if (!s.part.empty()) j.set("part", partText(s.part));
        splices.push(std::move(j));
    }
    out.set("splices", std::move(splices));
    Json terminals = Json::array();
    for (const core::Terminal& t : h.terminals) {
        Json j = Json::object();
        j.set("name", t.name);
        j.set("kind", terminalKindName(t.kind));
        if (!t.part.empty()) j.set("part", partText(t.part));
        terminals.push(std::move(j));
    }
    out.set("terminals", std::move(terminals));
    Json components = Json::array();
    for (const core::Component& c : h.components) {
        Json j = Json::object();
        j.set("name", c.name);
        j.set("kind", componentKindName(c.kind));
        j.set("pins", std::string(core::componentPin(c.kind, 0)) + "," + core::componentPin(c.kind, 1));
        if (!c.value.empty()) j.set("value", c.value);
        if (!c.part.empty()) j.set("part", partText(c.part));
        components.push(std::move(j));
    }
    out.set("components", std::move(components));
    Json cables = Json::array();
    for (const core::Cable& c : h.cables) {
        Json j = Json::object();
        j.set("name", c.name);
        j.set("kind", cableKindName(c.kind));
        if (!c.part.empty()) j.set("part", partText(c.part));
        j.set("shielded", c.shield.present);
        Json cores = Json::array();
        for (const core::Id& id : c.cores) cores.push(objectName(h, id));
        j.set("cores", std::move(cores));
        if (!c.in.empty()) j.set("inside", objectName(h, c.in));
        cables.push(std::move(j));
    }
    out.set("cables", std::move(cables));
    Json wires = Json::array();
    for (const core::Wire& w : h.wires) {
        Json j = Json::object();
        j.set("name", w.name);
        j.set("from", core::endpointText(h, w.from));
        j.set("to", core::endpointText(h, w.to));
        if (w.gauge) j.set("gauge_awg", gaugeText(*w.gauge));
        if (!w.color.empty()) j.set("color", w.color);
        if (!w.signal.empty()) j.set("signal", w.signal);
        if (!w.part.empty()) j.set("part", partText(w.part));
        if (w.length > 0) j.set("length_mm", w.length);
        if (w.lengthMode == core::LengthMode::Auto) j.set("length_mode", "auto");
        if (!w.cable.empty()) j.set("cable", objectName(h, w.cable));
        if (!w.notes.empty()) j.set("notes", w.notes);
        wires.push(std::move(j));
    }
    out.set("wires", std::move(wires));
    return out.dumpPretty(160);
}

Result<std::string> runChecks(Workspace& ws, const Json& args) {
    auto d = docOf(ws, args);
    if (!d) return std::unexpected(d.error());
    const core::Harness& h = (*d)->harness();
    std::string out;
    int errors = 0, warnings = 0;
    for (const core::Issue& i : checks::run(h, ws.library(), ws.project())) {
        const bool error = i.severity == core::Severity::Error;
        if (i.waived.empty()) (error ? errors : warnings)++;
        out += i.waived.empty() ? (error ? "error: " : "warning: ") : "waived: ";
        out += i.message;
        if (!i.code.empty()) out += " [" + i.code + "]";
        if (!i.object.empty()) out += " (" + objectName(h, i.object) + ")";
        if (!i.waived.empty()) out += " - " + i.waived;
        out += "\n";
    }
    out += std::to_string(errors) + " error(s), " + std::to_string(warnings) + " warning(s)";
    return out;
}

Result<std::string> getTable(Workspace& ws, const Json& args) {
    auto d = docOf(ws, args);
    if (!d) return std::unexpected(d.error());
    auto which = reqString(args, "table");
    if (!which) return std::unexpected(which.error());
    const core::Harness& h = (*d)->harness();
    const core::Units units = ws.project() ? core::Units::of(ws.project()->settings) : core::Units{};
    if (*which == "bom") {
        bom::Options o;
        o.feet = units.inches;
        return table::toCsv(bom::toSheet(bom::derive(h, ws.library(), o)));
    }
    if (*which == "wirelist") return table::toCsv(exchange::wireListSheet(h, &ws.library(), units));
    if (*which == "cutlist") return table::toCsv(exchange::cutListSheet(h, &ws.library(), units));
    if (*which == "pinout") {
        std::string out;
        for (const table::Sheet& s : exchange::pinoutSheets(h, &ws.library(), units)) out += s.name + "\n" + table::toCsv(s) + "\n";
        return out;
    }
    if (*which == "connlist") {
        exchange::ConnectionListInfo info;
        if (ws.project()) info.project = ws.project()->name;
        return table::toCsv(exchange::connectionListSheets(h, &ws.library(), units, info).back());
    }
    return std::unexpected(err("argument \"table\" must be bom, wirelist, cutlist, pinout or connlist"));
}

Result<std::string> searchLibrary(Workspace& ws, const Json& args) {
    auto query = reqString(args, "query");
    if (!query) return std::unexpected(query.error());
    auto kindText = optString(args, "kind");
    if (!kindText) return std::unexpected(kindText.error());
    std::optional<lib::PartKind> kind;
    if (*kindText && !(*kindText)->empty()) {
        kind = lib::partKindFromString(**kindText);
        if (!kind) return std::unexpected(err("unknown part kind \"" + **kindText + "\""));
    }
    const lib::Library& library = ws.library();
    std::string out;
    // A complete part number first: generators decode it.
    if (auto p = library.find(*query); p && (!kind || p->kind == *kind))
        out += "part number " + p->key() + " resolves: " + std::string(lib::toString(p->kind)) + " - " + p->description + "\n";
    const std::string q = lower(*query);
    int shown = 0;
    for (const lib::GeneratorInfo& g : library.generators()) {
        if (kind && g.kind != *kind) continue;
        const std::string text = lower(g.id + " " + g.family + " " + g.description + " " + g.manufacturer);
        if (text.find(q) == std::string::npos) continue;
        out += "generator " + g.id + " (" + std::string(lib::toString(g.kind)) + "): " + g.family + " - " + g.description;
        if (!g.examples.empty()) {
            out += "; example part numbers:";
            for (std::size_t i = 0; i < g.examples.size() && i < 4; ++i) out += " " + g.examples[i];
        }
        out += "\n";
        ++shown;
    }
    for (const lib::Part& p : library.records()) {
        if (kind && p.kind != *kind) continue;
        const std::string text = lower(p.key() + " " + p.mpn + " " + p.family + " " + p.description + " " + p.manufacturer);
        if (text.find(q) == std::string::npos) continue;
        if (++shown > 60) {
            out += "... more: refine the query\n";
            break;
        }
        out += "part " + p.key() + " (" + std::string(lib::toString(p.kind)) + "): " + p.description + "\n";
    }
    if (out.empty()) return std::string("nothing matches \"" + *query + "\"");
    return out;
}

Result<std::string> getPart(Workspace& ws, const Json& args) {
    auto pn = reqString(args, "part_number");
    if (!pn) return std::unexpected(pn.error());
    auto p = ws.library().find(*pn);
    if (!p) return std::unexpected(p.error());
    Json j = lib::toJson(*p);
    if (!p->generator.empty()) j.set("generator", p->generator);
    return j.dumpPretty(160);
}

// ---- editing tools -----------------------------------------------------------------------------------------------

Result<std::string> addConnector(Workspace& ws, const Json& args) {
    auto d = docOf(ws, args);
    if (!d) return std::unexpected(d.error());
    core::HarnessDocument& doc = **d;
    auto pn = reqString(args, "part_number");
    auto refdes = optString(args, "refdes");
    auto pins = optArray(args, "pins");
    if (!pn) return std::unexpected(pn.error());
    if (!refdes) return std::unexpected(refdes.error());
    if (!pins) return std::unexpected(pins.error());
    auto part = partOfKind(ws.library(), *pn, lib::PartKind::Connector);
    if (!part) return std::unexpected(part.error());
    core::Connector c;
    c.part = lib::refOf(*part);
    if (*refdes && !(*refdes)->empty()) {
        if (findObject(doc.harness(), **refdes)) return std::unexpected(err(**refdes + " is already used"));
        c.refdes = **refdes;
    }
    for (const Json& pin : *pins) {
        if (!pin.isObject()) return std::unexpected(err("each pin must be an object {cavity, name}"));
        auto cav = reqString(pin, "cavity");
        auto name = optString(pin, "name");
        if (!cav) return std::unexpected(cav.error());
        if (!name) return std::unexpected(name.error());
        if (part->connector && !part->connector->cavity(*cav)) return std::unexpected(err(*pn + " has no cavity \"" + *cav + "\""));
        core::CavityUse u;
        u.cavity = *cav;
        u.name = name->value_or("");
        c.cavities.push_back(std::move(u));
    }
    return step(ws, doc, "Add connector", [&]() -> Result<std::string> {
        const core::Id id = core::ops::addConnector(doc, c);
        const core::Connector* made = core::findById(doc.harness().connectors, id);
        return "Added " + made->refdes + " (" + part->key() + ", " + part->description + ").";
    });
}

Result<std::string> addNode(Workspace& ws, const Json& args, const std::string& what) {
    auto d = docOf(ws, args);
    if (!d) return std::unexpected(d.error());
    core::HarnessDocument& doc = **d;
    auto name = optString(args, "name");
    auto pn = optString(args, "part_number");
    if (!name) return std::unexpected(name.error());
    if (!pn) return std::unexpected(pn.error());
    if (*name && !(*name)->empty() && findObject(doc.harness(), **name)) return std::unexpected(err(**name + " is already used"));
    core::PartRef part;
    if (*pn && !(*pn)->empty()) {
        auto p = ws.library().find(**pn);
        if (!p) return std::unexpected(p.error());
        part = lib::refOf(*p);
    }
    if (what == "splice") {
        core::Splice s;
        s.name = name->value_or("");
        s.part = part;
        return step(ws, doc, "Add splice", [&]() -> Result<std::string> {
            const core::Id id = core::ops::addSplice(doc, s);
            return "Added splice " + core::findById(doc.harness().splices, id)->name + ".";
        });
    }
    if (what == "terminal") {
        auto kindText = optString(args, "kind");
        if (!kindText) return std::unexpected(kindText.error());
        core::Terminal t;
        t.name = name->value_or("");
        t.part = part;
        if (*kindText) {
            bool found = false;
            for (int i = 0; i <= static_cast<int>(core::TerminalKind::Other); ++i)
                if (**kindText == terminalKindName(static_cast<core::TerminalKind>(i))) t.kind = static_cast<core::TerminalKind>(i), found = true;
            if (!found) return std::unexpected(err("unknown terminal kind \"" + **kindText + "\""));
        }
        return step(ws, doc, "Add terminal", [&]() -> Result<std::string> {
            const core::Id id = core::ops::addTerminal(doc, t);
            return "Added terminal " + core::findById(doc.harness().terminals, id)->name + ".";
        });
    }
    auto kindText = reqString(args, "kind");
    auto value = optString(args, "value");
    if (!kindText) return std::unexpected(kindText.error());
    if (!value) return std::unexpected(value.error());
    core::Component c;
    c.name = name->value_or("");
    c.part = part;
    c.value = value->value_or("");
    bool found = false;
    for (int i = 0; i <= static_cast<int>(core::ComponentKind::Other); ++i)
        if (*kindText == componentKindName(static_cast<core::ComponentKind>(i))) c.kind = static_cast<core::ComponentKind>(i), found = true;
    if (!found) return std::unexpected(err("unknown component kind \"" + *kindText + "\""));
    return step(ws, doc, "Add component", [&]() -> Result<std::string> {
        const core::Id id = core::ops::addComponent(doc, c);
        const core::Component* made = core::findById(doc.harness().components, id);
        return "Added " + made->name + " with pins " + made->name + "." + core::componentPin(made->kind, 0) + " and " + made->name + "." +
               core::componentPin(made->kind, 1) + ".";
    });
}

// Applies the optional wire fields of `j` to `w` (endpoints parsed against `h`). `adding`: from and to required.
Result<void> wireFields(const lib::Library& library, const core::Harness& h, const Json& j, core::Wire& w, bool adding) {
    if (!j.isObject()) return std::unexpected(err("each wire must be an object"));
    for (const char* end : {"from", "to"}) {
        auto text = optString(j, end);
        if (!text) return std::unexpected(text.error());
        if (!*text) {
            if (adding) return std::unexpected(err(std::string("argument \"") + end + "\" is required (\"P1.3\", \"SP1\", \"D1.A\" or \"\" for an open end)"));
            continue;
        }
        auto e = core::parseEndpoint(h, **text);
        if (!e) return std::unexpected(e.error());
        if (e->kind == core::Endpoint::Kind::Cavity) {
            const core::Connector* c = core::findById(h.connectors, e->target);
            if (auto p = library.resolve(c->part); p && p->connector && !p->connector->cavity(e->cavity))
                return std::unexpected(err(c->refdes + " (" + c->part.mpn + ") has no cavity \"" + e->cavity + "\""));
        }
        (std::string_view(end) == "from" ? w.from : w.to) = *e;
    }
    auto name = optString(j, "name");
    auto color = optString(j, "color");
    auto signal = optString(j, "signal");
    auto notes = optString(j, "notes");
    auto pn = optString(j, "part_number");
    auto gauge = optNumber(j, "gauge_awg");
    auto length = optNumber(j, "length_mm");
    auto mode = optString(j, "length_mode");
    for (const auto* r : {&name, &color, &signal, &notes, &pn, &mode})
        if (!*r) return std::unexpected(r->error());
    if (!gauge) return std::unexpected(gauge.error());
    if (!length) return std::unexpected(length.error());
    if (*name && !(*name)->empty()) {
        if (const auto other = findObject(h, **name); other && *other != w.id) return std::unexpected(err(**name + " is already used"));
        w.name = **name;
    }
    if (*signal) w.signal = **signal;
    if (*notes) w.notes = **notes;
    if (*pn) {
        if ((*pn)->empty()) {
            w.part = {};
        } else {
            auto p = partOfKind(library, **pn, lib::PartKind::Wire);
            if (!p) return std::unexpected(p.error());
            w.part = lib::refOf(*p);
            if (const std::string c = p->attributes.str("color"); !c.empty() && !*color) w.color = c;
        }
    }
    if (*color) w.color = **color;
    if (*gauge) {
        if (**gauge < core::kGaugeMin || **gauge > core::kGaugeMax)
            return std::unexpected(err("gauge_awg must be between -3 (4/0) and 40"));
        w.gauge = **gauge;
    }
    if (*length) {
        if (**length < 0 || **length > 1e6) return std::unexpected(err("length_mm must be between 0 and 1000000"));
        w.length = **length;
        w.lengthMode = core::LengthMode::Fixed;
    }
    if (*mode) {
        if (**mode == "auto") w.lengthMode = core::LengthMode::Auto;
        else if (**mode == "fixed") w.lengthMode = core::LengthMode::Fixed;
        else return std::unexpected(err("length_mode must be \"auto\" or \"fixed\""));
        if (*length && w.lengthMode == core::LengthMode::Auto) return std::unexpected(err("length_mm is a fixed length: give it or length_mode \"auto\", not both"));
    }
    return {};
}

Result<std::string> addWires(Workspace& ws, const Json& args) {
    auto d = docOf(ws, args);
    if (!d) return std::unexpected(d.error());
    core::HarnessDocument& doc = **d;
    auto list = optArray(args, "wires");
    if (!list) return std::unexpected(list.error());
    if (list->empty()) return std::unexpected(err("argument \"wires\" is required"));
    std::vector<core::Wire> wires;
    std::set<std::string> names;
    for (std::size_t i = 0; i < list->size(); ++i) {
        core::Wire w;
        if (auto r = wireFields(ws.library(), doc.harness(), (*list)[i], w, true); !r)
            return std::unexpected(err("wires[" + std::to_string(i) + "]: " + r.error().message));
        if (!w.name.empty() && !names.insert(w.name).second) return std::unexpected(err("the name " + w.name + " is given twice"));
        wires.push_back(std::move(w));
    }
    return step(ws, doc, wires.size() == 1 ? "Add wire" : "Add wires", [&]() -> Result<std::string> {
        std::string out = "Added";
        for (core::Wire& w : wires) {
            const core::Id id = core::ops::addWire(doc, w);
            const core::Wire* made = core::findById(doc.harness().wires, id);
            out += " " + made->name + " (" + core::endpointText(doc.harness(), made->from) + " - " + core::endpointText(doc.harness(), made->to) + ")";
        }
        return out + ".";
    });
}

Result<std::string> updateWires(Workspace& ws, const Json& args) {
    auto d = docOf(ws, args);
    if (!d) return std::unexpected(d.error());
    core::HarnessDocument& doc = **d;
    auto list = optArray(args, "wires");
    if (!list) return std::unexpected(list.error());
    if (list->empty()) return std::unexpected(err("argument \"wires\" is required"));
    std::vector<core::Wire> changed;
    for (std::size_t i = 0; i < list->size(); ++i) {
        const Json& j = (*list)[i];
        auto which = j.isObject() ? reqString(j, "wire") : Result<std::string>(std::unexpected(err("each wire must be an object")));
        if (!which) return std::unexpected(err("wires[" + std::to_string(i) + "]: " + which.error().message));
        const core::Wire* cur = findWire(doc.harness(), *which);
        if (!cur) return std::unexpected(err("wires[" + std::to_string(i) + "]: no wire \"" + *which + "\""));
        core::Wire w = *cur;
        Json fields = Json::object();  // the members other than "wire"
        for (const auto& [k, v] : j.members())
            if (k != "wire") fields.set(k, v);
        if (auto r = wireFields(ws.library(), doc.harness(), fields, w, false); !r)
            return std::unexpected(err("wires[" + std::to_string(i) + "]: " + r.error().message));
        changed.push_back(std::move(w));
    }
    return step(ws, doc, changed.size() == 1 ? "Edit wire" : "Edit wires", [&]() -> Result<std::string> {
        std::string out = "Changed";
        for (const core::Wire& w : changed) {
            if (auto r = core::ops::updateWire(doc, w); !r) return std::unexpected(r.error());
            out += " " + w.name;
        }
        return out + ".";
    });
}

Result<std::string> setPins(Workspace& ws, const Json& args) {
    auto d = docOf(ws, args);
    if (!d) return std::unexpected(d.error());
    core::HarnessDocument& doc = **d;
    auto which = reqString(args, "connector");
    auto pins = optArray(args, "pins");
    if (!which) return std::unexpected(which.error());
    if (!pins) return std::unexpected(pins.error());
    const core::Connector* cur = findConnector(doc.harness(), *which);
    if (!cur) return std::unexpected(err("no connector \"" + *which + "\""));
    core::Connector c = *cur;
    const auto part = ws.library().resolve(c.part);
    for (const Json& pin : *pins) {
        if (!pin.isObject()) return std::unexpected(err("each pin must be an object {cavity, name, treatment}"));
        auto cav = reqString(pin, "cavity");
        auto name = optString(pin, "name");
        auto treatment = optString(pin, "treatment");
        if (!cav) return std::unexpected(cav.error());
        if (!name) return std::unexpected(name.error());
        if (!treatment) return std::unexpected(treatment.error());
        if (part && part->connector && !part->connector->cavity(*cav)) return std::unexpected(err(c.refdes + " has no cavity \"" + *cav + "\""));
        auto it = std::find_if(c.cavities.begin(), c.cavities.end(), [&](const core::CavityUse& u) { return u.cavity == *cav; });
        if (it == c.cavities.end()) {
            c.cavities.push_back({});
            it = std::prev(c.cavities.end());
            it->cavity = *cav;
        }
        if (*name) it->name = **name;
        if (*treatment) {
            const auto t = treatmentFrom(**treatment);
            if (!t) return std::unexpected(err("treatment must be wired, empty, plug or unwired_contact"));
            it->treatment = *t;
        }
    }
    return step(ws, doc, "Edit pins", [&]() -> Result<std::string> {
        if (auto r = core::ops::updateConnector(doc, c); !r) return std::unexpected(r.error());
        return "Changed " + std::to_string(pins->size()) + " pin(s) of " + c.refdes + ".";
    });
}

// NET-22..24: a flat cable on IDC connectors, in order from end A; or an existing flat cable terminated again.
Result<std::string> makeFlatCable(Workspace& ws, const Json& args) {
    auto d = docOf(ws, args);
    if (!d) return std::unexpected(d.error());
    core::HarnessDocument& doc = **d;
    auto list = optArray(args, "connectors", 64);
    auto pn = reqString(args, "part_number");
    auto cableName = optString(args, "cable");
    if (!list) return std::unexpected(list.error());
    if (!pn) return std::unexpected(pn.error());
    if (!cableName) return std::unexpected(cableName.error());
    std::vector<core::Id> stops;
    for (const Json& j : *list) {
        if (!j.isString()) return std::unexpected(err("argument \"connectors\" lists connector reference designators"));
        const core::Connector* c = findConnector(doc.harness(), j.str());
        if (!c) return std::unexpected(err("no connector \"" + j.str() + "\""));
        stops.push_back(c->id);
    }
    if (stops.size() < 2) return std::unexpected(err("a flat cable needs at least two connectors"));
    core::Id existing;
    if (*cableName && !(*cableName)->empty()) {
        const core::Cable* c = nullptr;
        for (const core::Cable& x : doc.harness().cables)
            if (x.name == **cableName) c = &x;
        if (!c || c->kind != core::CableKind::Flat) return std::unexpected(err("no flat cable \"" + **cableName + "\""));
        existing = c->id;
    }
    auto part = partOfKind(ws.library(), *pn, lib::PartKind::Cable);
    if (!part) return std::unexpected(part.error());
    auto spec = lib::flatCableSpec(doc.harness(), ws.library(), lib::refOf(*part), stops, existing);
    if (!spec) return std::unexpected(err(spec.error().message));
    return step(ws, doc, "Make flat cable", [&]() -> Result<std::string> {
        auto r = core::ops::setFlatCable(doc, *spec);
        if (!r) return std::unexpected(err(r.error().message));
        const core::Cable* c = core::findById(doc.harness().cables, *r);
        return "Flat cable " + (c ? c->name : std::string()) + " made: " + std::to_string(spec->cavities.front().size()) + " conductors on " +
               std::to_string(stops.size()) + " connectors.";
    });
}

Result<std::string> makeCable(Workspace& ws, const Json& args) {
    auto d = docOf(ws, args);
    if (!d) return std::unexpected(d.error());
    core::HarnessDocument& doc = **d;
    auto list = optArray(args, "wires", 64);
    auto kindText = optString(args, "kind");
    auto shielded = optBool(args, "shielded");
    auto pn = optString(args, "part_number");
    auto name = optString(args, "name");
    if (!list) return std::unexpected(list.error());
    if (!kindText) return std::unexpected(kindText.error());
    if (!shielded) return std::unexpected(shielded.error());
    if (!pn) return std::unexpected(pn.error());
    if (!name) return std::unexpected(name.error());
    std::vector<core::Id> ids;
    for (const Json& j : *list) {
        if (!j.isString()) return std::unexpected(err("argument \"wires\" lists wire names"));
        const core::Wire* w = findWire(doc.harness(), j.str());
        if (!w) return std::unexpected(err("no wire \"" + j.str() + "\""));
        if (std::find(ids.begin(), ids.end(), w->id) != ids.end()) return std::unexpected(err(w->name + " is listed twice"));
        ids.push_back(w->id);
    }
    if (ids.empty()) return std::unexpected(err("argument \"wires\" is required"));
    core::Cable c;
    std::vector<std::string> colors;
    const std::size_t n = ids.size();
    c.kind = n == 2 ? core::CableKind::TwistedPair : core::CableKind::Multicore;
    if (*pn && !(*pn)->empty()) {
        auto p = partOfKind(ws.library(), **pn, lib::PartKind::Cable);
        if (!p) return std::unexpected(p.error());
        if (lib::isFlatCable(*p)) return std::unexpected(err(p->key() + " is a flat cable: use make_flat_cable on its connectors"));
        const int conductors = static_cast<int>(p->attributes.num("conductors", 0));
        if (conductors > 0 && static_cast<std::size_t>(conductors) != n)
            return std::unexpected(err(p->key() + " has " + std::to_string(conductors) + " conductors, not " + std::to_string(n)));
        c.part = lib::refOf(*p);
        c.kind = conductors == 2 ? core::CableKind::TwistedPair : conductors == 3 ? core::CableKind::TwistedTriple
               : conductors == 4 ? core::CableKind::TwistedQuad : core::CableKind::Multicore;
        c.shield.present = p->attributes.boolean("shield", false);
        if (const Json* cc = p->attributes.find("core_colors"); cc && cc->isArray())
            for (const Json& col : cc->items()) colors.push_back(col.isString() ? col.str() : std::string{});
    }
    if (*kindText) {
        const auto k = cableKindFrom(**kindText);
        if (!k) return std::unexpected(err("unknown cable kind \"" + **kindText + "\""));
        c.kind = *k;
    }
    if (*shielded) c.shield.present = **shielded;
    if (*name && !(*name)->empty()) {
        if (findObject(doc.harness(), **name)) return std::unexpected(err(**name + " is already used"));
        c.name = **name;
    }
    return step(ws, doc, "Make cable", [&]() -> Result<std::string> {
        auto id = core::ops::groupIntoCable(doc, c, ids, colors);
        if (!id) return std::unexpected(id.error());
        const core::Cable* made = core::findById(doc.harness().cables, *id);
        return "Made cable " + made->name + " (" + cableKindName(made->kind) + (made->shield.present ? ", shielded" : "") + ") from " +
               std::to_string(n) + " wire(s).";
    });
}

Result<std::string> deleteObjects(Workspace& ws, const Json& args) {
    auto d = docOf(ws, args);
    if (!d) return std::unexpected(d.error());
    core::HarnessDocument& doc = **d;
    auto list = optArray(args, "objects");
    if (!list) return std::unexpected(list.error());
    std::vector<core::Id> ids, topology;
    std::string names;
    const core::Harness& h = doc.harness();
    for (const Json& j : *list) {
        if (!j.isString()) return std::unexpected(err("argument \"objects\" lists names"));
        if (const auto id = findObject(h, j.str())) {
            ids.push_back(*id);
        } else {
            // Topology: nodes and segments by name, coverings, ties and labels by id (NET-17, NET-19, LBL-05).
            core::Id t;
            for (const auto& n : h.nodes) if (n.name == j.str() || n.id == j.str()) t = n.id;
            for (const auto& s : h.segments) if (s.name == j.str() || s.id == j.str()) t = s.id;
            for (const auto& c : h.coverings) if (c.id == j.str()) t = c.id;
            for (const auto& x : h.ties) if (x.id == j.str()) t = x.id;
            for (const auto& l : h.labels) if (l.id == j.str()) t = l.id;
            if (t.empty()) return std::unexpected(err("nothing is called \"" + j.str() + "\" (get_harness and get_topology list the names and ids)"));
            topology.push_back(t);
        }
        names += " " + j.str();
    }
    if (ids.empty() && topology.empty()) return std::unexpected(err("argument \"objects\" is required"));
    return step(ws, doc, "Delete", [&]() -> Result<std::string> {
        if (!topology.empty())
            if (auto r = layout::removeTopologyObjects(doc, topology); !r) return std::unexpected(r.error());
        if (!ids.empty()) core::ops::removeObjects(doc, ids);
        return "Deleted" + names + ".";
    });
}

Result<std::string> undo(Workspace& ws, const Json& args) {
    auto d = docOf(ws, args);
    if (!d) return std::unexpected(d.error());
    core::HarnessDocument& doc = **d;
    if (!doc.canUndo()) return std::unexpected(err("there is nothing to undo"));
    const std::string text = doc.undoText();
    doc.undo();
    auto saved = ws.changed(doc);
    if (!saved) return std::unexpected(saved.error());
    return "Undone: " + text + "." + (saved->empty() ? "" : "\n" + *saved);
}

}  // namespace

// ---- FileWorkspace -------------------------------------------------------------------------------------------------

Result<std::unique_ptr<FileWorkspace>> FileWorkspace::open(const fs::path& file, const Options& options) {
    std::unique_ptr<FileWorkspace> ws(new FileWorkspace);
    ws->m_input = file;
    ws->m_companyLibrary = options.companyLibrary;
    ws->m_fixedRoots = options.libraryRoots;
    std::vector<fs::path> files;
    fs::path projectFile;
    if (core::hasExtension(file, core::kProjectExtension)) {
        auto p = core::loadProjectFile(file);
        if (!p) return std::unexpected(p.error());
        ws->m_project = std::move(*p);
        projectFile = file;
        for (const std::string& rel : ws->m_project->harnesses) files.push_back(file.parent_path() / fs::path(std::u8string(rel.begin(), rel.end())));
    } else if (core::hasExtension(file, core::kHarnessExtension)) {
        files.push_back(file);
    } else {
        return core::fail(core::ErrorCode::Unsupported, "give a project (.lvdhp) or a harness file (.lvdhw)");
    }
    std::vector<lib::LibraryRoot> roots = options.libraryRoots;
    if (roots.empty()) {
        const std::vector<std::string> libs = ws->m_project ? ws->m_project->libraries : std::vector<std::string>{};
        roots = lib::standardRoots(options.companyLibrary, projectFile, libs);
    }
    ws->m_library.load(roots);
    for (const fs::path& f : files) {
        Entry e;
        e.file = f;
        if (auto r = ws->load(e); !r) return std::unexpected(core::Error{r.error().code, f.filename().string() + ": " + r.error().message});
        const core::HarnessInfo& info = e.doc->harness().info;
        e.name = info.title.empty() ? f.stem().string() : info.title;
        for (const Entry& other : ws->m_entries)
            if (other.name == e.name) e.name = f.stem().string();
        ws->m_entries.push_back(std::move(e));
    }
    return ws;
}

Result<void> FileWorkspace::load(Entry& e) {
    auto h = core::loadHarnessFile(e.file);
    if (!h) return std::unexpected(h.error());
    e.doc = std::make_unique<core::HarnessDocument>(std::move(*h));
    std::error_code ec;
    e.stamp = fs::last_write_time(e.file, ec);
    return {};
}

fs::path FileWorkspace::fileOf(const core::HarnessDocument& doc) const {
    for (const Entry& e : m_entries)
        if (e.doc.get() == &doc) return e.file;
    return {};
}

std::vector<std::string> FileWorkspace::harnessNames() const {
    std::vector<std::string> out;
    for (const Entry& e : m_entries) out.push_back(e.name);
    return out;
}

Result<core::HarnessDocument*> FileWorkspace::document(const std::string& name) {
    Entry* found = nullptr;
    if (name.empty()) {
        if (m_entries.size() != 1) {
            std::string names;
            for (const Entry& e : m_entries) names += (names.empty() ? "" : ", ") + e.name;
            return core::fail(core::ErrorCode::InvalidFormat, "the project has several harnesses: give \"harness\" (" + names + ")");
        }
        found = &m_entries.front();
    }
    for (Entry& e : m_entries)
        if (!found && (e.name == name || e.doc->harness().info.partNumber == name || e.file.stem().string() == name || e.file.filename().string() == name))
            found = &e;
    if (!found) return core::fail(core::ErrorCode::NotFound, "no harness \"" + name + "\"");
    // Changed on disk (saved by the application, edited by hand): read it again (AI-02).
    std::error_code ec;
    const auto stamp = fs::last_write_time(found->file, ec);
    if (!ec && stamp != found->stamp)
        if (auto r = load(*found); !r) return std::unexpected(r.error());
    return found->doc.get();
}

Result<std::string> FileWorkspace::changed(core::HarnessDocument& doc) {
    for (Entry& e : m_entries) {
        if (e.doc.get() != &doc) continue;
        if (auto r = core::saveHarnessFile(e.file, doc.harness()); !r) return std::unexpected(r.error());
        doc.markSaved();
        std::error_code ec;
        e.stamp = fs::last_write_time(e.file, ec);
        return "Saved " + e.file.filename().string() + ".";
    }
    return core::fail(core::ErrorCode::Internal, "the document is not in this workspace");
}

fs::path FileWorkspace::folder() const {
    return fs::absolute(m_input).parent_path();
}

Result<void> FileWorkspace::saveProject() {
    if (!m_project) return core::fail(core::ErrorCode::Unsupported, "not a project");
    return core::saveProjectFile(m_input, *m_project);
}

Result<std::string> FileWorkspace::createHarness(const std::string& fileName) {
    if (!m_project) return core::fail(core::ErrorCode::Unsupported, "harnesses can only be added to a project: open the .lvdhp file");
    if (fileName.empty() || fileName.size() > 100 || fileName.find_first_of("/\\:*?\"<>|") != std::string::npos || fileName.front() == '.')
        return std::unexpected(err("\"" + fileName + "\" cannot be used as a file name: use letters, digits, '-' and '_'"));
    const std::string rel = "harnesses/" + fileName + std::string(core::kHarnessExtension);
    for (const std::string& existing : m_project->harnesses)
        if (existing == rel) return std::unexpected(err("the project already has a harness " + fileName));
    const fs::path file = (folder() / fs::path(std::u8string(rel.begin(), rel.end()))).lexically_normal();
    std::error_code ec;
    if (fs::exists(file, ec)) return core::fail(core::ErrorCode::Io, "the file " + rel + " already exists");
    fs::create_directories(file.parent_path(), ec);
    core::Harness h;
    h.id = core::newUuid();
    h.info.title = fileName;
    if (auto r = core::saveHarnessFile(file, h); !r) return std::unexpected(r.error());
    m_project->harnesses.push_back(rel);
    if (auto r = saveProject(); !r) return std::unexpected(r.error());
    Entry e;
    e.file = file;
    if (auto r = load(e); !r) return std::unexpected(r.error());
    e.name = fileName;
    for (const Entry& other : m_entries)
        if (other.name == e.name) e.name = fileName + " (" + rel + ")";
    m_entries.push_back(std::move(e));
    return m_entries.back().name;
}

Result<std::string> FileWorkspace::setUnits(std::vector<core::Unit> units) {
    if (!m_project) return core::fail(core::ErrorCode::Unsupported, "units belong to a project: open the .lvdhp file");
    core::Project p = *m_project;
    p.units = std::move(units);
    for (const core::Issue& i : core::validate(p))
        if (i.severity == core::Severity::Error) return std::unexpected(err(i.message));
    *m_project = std::move(p);
    if (auto r = saveProject(); !r) return std::unexpected(r.error());
    return "Saved " + m_input.filename().string() + ".";
}

Result<fs::path> FileWorkspace::projectLibraryDir() {
    if (!m_project) return core::fail(core::ErrorCode::Unsupported, "a project library needs a project: open the .lvdhp file");
    if (m_project->libraries.empty()) {
        m_project->libraries.push_back("library");
        if (auto r = saveProject(); !r) return std::unexpected(r.error());
    }
    const std::string& rel = m_project->libraries.front();
    const fs::path dir = (folder() / fs::path(std::u8string(rel.begin(), rel.end()))).lexically_normal();
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (ec) return core::fail(core::ErrorCode::Io, "cannot create " + dir.generic_string() + ": " + ec.message());
    return dir;
}

Result<void> FileWorkspace::reloadLibrary() {
    std::vector<lib::LibraryRoot> roots = m_fixedRoots;
    if (roots.empty()) roots = lib::standardRoots(m_companyLibrary, m_project ? m_input : fs::path{}, m_project ? m_project->libraries : std::vector<std::string>{});
    else if (m_project)
        for (const std::string& rel : m_project->libraries)
            roots.push_back({lib::Layer::Project, (folder() / fs::path(std::u8string(rel.begin(), rel.end()))).lexically_normal()});
    m_library.load(roots);
    return {};
}

// ---- Workspace defaults ----------------------------------------------------------------------------------------------

Result<std::string> Workspace::createHarness(const std::string&) {
    return core::fail(core::ErrorCode::Unsupported, "harnesses cannot be created here");
}
Result<std::string> Workspace::setUnits(std::vector<core::Unit>) {
    return core::fail(core::ErrorCode::Unsupported, "units cannot be changed here");
}
Result<fs::path> Workspace::projectLibraryDir() {
    return core::fail(core::ErrorCode::Unsupported, "there is no project library here");
}
Result<void> Workspace::reloadLibrary() {
    return {};
}

// ---- registration --------------------------------------------------------------------------------------------------

std::string harnessInstructions() {
    return "lvdHarness is a cable harness CAD. A harness has connectors (reference designators P1, J2...) with cavities, "
           "splices (SP1), terminals (T1), inline components (D1, R1, F1 with pins A/K or 1/2), wires (W1...) and cables "
           "(C1) whose cores are wires (C1.1). A wire end is written \"P1.3\" (cavity 3 of P1), \"SP1\", \"T1\", \"D1.A\" "
           "or \"\" (open). Objects are named by these names. Start with list_harnesses and get_harness; find parts with "
           "search_library and get_part (a generator decodes full part numbers such as D38999/26WB35SN or DE-9S). Every "
           "editing tool is one undo step and is saved at once; undo takes the last step back. Gauges are AWG numbers "
           "(1/0 = 0, 2/0 = -1), lengths millimetres, colours codes such as RD, BK, WH/BU. Run run_checks after a set of "
           "changes and fix what it reports (explain_check tells what a check means and how to fix it; add_waivers accepts "
           "an issue on purpose, with the reason). The topology (get_topology) holds the bundle segments between connectors "
           "and branch points: add_segment, route_wires, add_covering, add_tie, add_label. Project units (set_unit) describe "
           "the boards the harness plugs into. checkpoint and diff show the user what you changed. render_preview shows a drawing sheet as an image (sheet 1 is the wiring "
           "diagram), to check the result; export_drawing writes the sheets into the project folder.";
}

void addHarnessTools(Server& server, Workspace& ws) {
    Workspace* w = &ws;
    const Json wireItem = schemaObject({{"from", schemaString("End: \"P1.3\", \"SP1\", \"T1\", \"D1.A\" or \"\" for an open end.")},
                                        {"to", schemaString("Other end, same forms.")},
                                        {"name", schemaString("Wire name; default the next free W<n>.")},
                                        {"gauge_awg", schemaNumber("Gauge in AWG (1/0 = 0, 2/0 = -1).")},
                                        {"color", schemaString("Colour code, e.g. RD, BK, WH/BU.")},
                                        {"signal", schemaString("Signal name, e.g. 28V, CAN_H.")},
                                        {"part_number", schemaString("Wire part number from the library (\"\" removes it).")},
                                        {"length_mm", schemaNumber("Fixed length in mm.")},
                                        {"length_mode", schemaString("auto: the length follows the route along the segments (NET-17); fixed: length_mm.", {"auto", "fixed"})},
                                        {"notes", schemaString("Notes.")}},
                                       {"from", "to"});
    // The same fields, all optional, plus the wire to change.
    const Json wireChange = schemaObject({{"wire", schemaString("Name of the wire to change.")},
                               {"from", schemaString("New end: \"P1.3\", \"SP1\", \"T1\", \"D1.A\" or \"\".")},
                               {"to", schemaString("New other end.")},
                               {"name", schemaString("New name.")},
                               {"gauge_awg", schemaNumber("Gauge in AWG.")},
                               {"color", schemaString("Colour code.")},
                               {"signal", schemaString("Signal name.")},
                               {"part_number", schemaString("Wire part number (\"\" removes it).")},
                               {"length_mm", schemaNumber("Fixed length in mm.")},
                               {"length_mode", schemaString("auto: the length follows the route; fixed: keeps the length.", {"auto", "fixed"})},
                               {"notes", schemaString("Notes.")}},
                              {"wire"});
    const Json pinItem = schemaObject({{"cavity", schemaString("Cavity name as in the part, e.g. 1, A, 12a.")},
                                       {"name", schemaString("Pin name or function, e.g. CAN_H.")},
                                       {"treatment", schemaString("Cavity treatment.", {"wired", "empty", "plug", "unwired_contact"})}},
                                      {"cavity"});

    server.addTool({"list_harnesses", "The project and its harnesses, with counts of connectors, wires, cables and splices.",
                    schemaObject({}), true, [w](const Json&) { return listHarnesses(*w); }});
    server.addTool({"get_harness",
                    "The whole harness: connectors with their used and named pins, splices, terminals, components, cables and "
                    "wires with their ends, gauge, colour, signal, part and length.",
                    schemaObject({{"harness", harnessArg()}}), true, [w](const Json& a) { return getHarness(*w, a); }});
    server.addTool({"run_checks", "Runs the design checks (structure, part numbers, gauges, contacts, mating...) and lists the problems.",
                    schemaObject({{"harness", harnessArg()}}), true, [w](const Json& a) { return runChecks(*w, a); }});
    server.addTool({"get_table",
                    "A production table as CSV: bom, wirelist, cutlist (with strip lengths and tools), pinout or connlist (the "
                    "connection list, IO-08).",
                    schemaObject({{"harness", harnessArg()},
                                  {"table", schemaString("Which table.", {"bom", "wirelist", "cutlist", "pinout", "connlist"})}},
                                 {"table"}),
                    true, [w](const Json& a) { return getTable(*w, a); }});
    server.addTool({"search_library",
                    "Searches the part library (generators and records) by text, optionally by kind. A complete part number is "
                    "also tried as such.",
                    schemaObject({{"query", schemaString("Text or part number, e.g. d38999, DE-9S, M22759, splice.")},
                                  {"kind", schemaString("Part kind.", {"connector", "contact", "wire", "cable", "backshell", "accessory",
                                                                       "splice", "terminal", "covering", "label", "consumable", "other"})}},
                                 {"query"}),
                    true, [w](const Json& a) { return searchLibrary(*w, a); }});
    server.addTool({"get_part", "The library definition of a part number: kind, description, attributes and, for a connector, its cavities.",
                    schemaObject({{"part_number", schemaString("Part number.")}}, {"part_number"}), true,
                    [w](const Json& a) { return getPart(*w, a); }});
    server.addTool({"add_connector", "Adds a connector of a library part number, optionally with its reference designator and pin names.",
                    schemaObject({{"harness", harnessArg()},
                                  {"part_number", schemaString("Connector part number, e.g. DE-9S, D38999/26WB35SN.")},
                                  {"refdes", schemaString("Reference designator; default the next free P<n>.")},
                                  {"pins", schemaArray("Pin names to set.", pinItem)}},
                                 {"part_number"}),
                    false, [w](const Json& a) { return addConnector(*w, a); }});
    server.addTool({"add_splice", "Adds a splice.",
                    schemaObject({{"harness", harnessArg()}, {"name", schemaString("Name; default the next free SP<n>.")},
                                  {"part_number", schemaString("Splice part number.")}}),
                    false, [w](const Json& a) { return addNode(*w, a, "splice"); }});
    server.addTool({"add_terminal", "Adds a terminal (ring, spade, ferrule, lug, flying lead).",
                    schemaObject({{"harness", harnessArg()}, {"name", schemaString("Name; default the next free T<n>.")},
                                  {"kind", schemaString("Terminal kind.", {"ring", "spade", "ferrule", "lug", "flying_lead", "other"})},
                                  {"part_number", schemaString("Terminal part number.")}}),
                    false, [w](const Json& a) { return addNode(*w, a, "terminal"); }});
    server.addTool({"add_component", "Adds an inline component with two pins: diode (A, K), resistor, fuse or other (1, 2).",
                    schemaObject({{"harness", harnessArg()}, {"kind", schemaString("Component kind.", {"diode", "resistor", "fuse", "other"})},
                                  {"name", schemaString("Name; default D<n>, R<n>, F<n> or U<n>.")},
                                  {"value", schemaString("Value, e.g. 1N4148, 10k, 5 A.")},
                                  {"part_number", schemaString("Part number.")}},
                                 {"kind"}),
                    false, [w](const Json& a) { return addNode(*w, a, "component"); }});
    server.addTool({"add_wires", "Adds wires between connector cavities, splices, terminals and component pins (one undo step).",
                    schemaObject({{"harness", harnessArg()}, {"wires", schemaArray("The wires.", wireItem)}}, {"wires"}), false,
                    [w](const Json& a) { return addWires(*w, a); }});
    server.addTool({"update_wires", "Changes wires: ends, name, gauge, colour, signal, part, length, notes (one undo step).",
                    schemaObject({{"harness", harnessArg()}, {"wires", schemaArray("The changes.", wireChange)}}, {"wires"}), false,
                    [w](const Json& a) { return updateWires(*w, a); }});
    server.addTool({"set_pins", "Sets pin names and cavity treatments of a connector.",
                    schemaObject({{"harness", harnessArg()}, {"connector", schemaString("Reference designator.")},
                                  {"pins", schemaArray("The pins.", pinItem)}},
                                 {"connector", "pins"}),
                    false, [w](const Json& a) { return setPins(*w, a); }});
    server.addTool({"make_cable",
                    "Groups single wires into a cable (twisted pair, multicore, shielded...), in the order given. With a cable "
                    "part number its kind, shield and core colours come from the library.",
                    schemaObject({{"harness", harnessArg()}, {"wires", schemaArray("Wire names, in core order.", schemaString("Wire name."))},
                                  {"kind", schemaString("Cable kind; default twisted_pair for 2 wires, else multicore.", kCableKinds)},
                                  {"shielded", schemaBool("Overall shield.")},
                                  {"part_number", schemaString("Cable part number, e.g. M27500-22SB2T23.")},
                                  {"name", schemaString("Name; default the next free C<n>.")}},
                                 {"wires"}),
                    false, [w](const Json& a) { return makeCable(*w, a); }});
    server.addTool({"make_flat_cable",
                    "Terminates a flat (ribbon) cable on IDC connectors, in order from end A, possibly with connectors along it "
                    "(daisy chain). Each conductor goes to the cavity the connector's conductor map gives. With \"cable\", that "
                    "existing flat cable is terminated again (e.g. with a connector added).",
                    schemaObject({{"harness", harnessArg()},
                                  {"connectors", schemaArray("Connector reference designators, from end A.", schemaString("Reference designator."))},
                                  {"part_number", schemaString("Flat cable part number, e.g. GEN-FC-1.27-40.")},
                                  {"cable", schemaString("Name of an existing flat cable to terminate again.")}},
                                 {"connectors", "part_number"}),
                    false, [w](const Json& a) { return makeFlatCable(*w, a); }});
    server.addTool({"delete_objects",
                    "Deletes connectors, splices, terminals, components, cables (with their cores) and wires by name, and topology "
                    "objects: nodes and segments by name, coverings, ties and labels by the id get_topology gives.",
                    schemaObject({{"harness", harnessArg()}, {"objects", schemaArray("Names.", schemaString("Name."))}}, {"objects"}), false,
                    [w](const Json& a) { return deleteObjects(*w, a); }});
    server.addTool({"undo", "Takes back the last change of the harness.", schemaObject({{"harness", harnessArg()}}), false,
                    [w](const Json& a) { return undo(*w, a); }});
    addDesignTools(server, ws);  // AI-08
}

}  // namespace lvd::mcp
