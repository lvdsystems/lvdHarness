// SPDX-License-Identifier: Apache-2.0
#include "core/ops.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <map>
#include <set>
#include <type_traits>

#include "core/harness_io.h"
#include "core/naming.h"
#include "core/uuid.h"

namespace lvd::core::ops {

namespace {

// Number after `prefix` when `name` is exactly prefix + digits; 0 otherwise.
long long suffixNumber(std::string_view name, std::string_view prefix) {
    if (name.size() <= prefix.size() || name.substr(0, prefix.size()) != prefix) return 0;
    long long v = 0;
    const char* b = name.data() + prefix.size();
    const char* e = name.data() + name.size();
    const auto r = std::from_chars(b, e, v);
    return (r.ec == std::errc() && r.ptr == e && v > 0) ? v : 0;
}

template <typename T, typename F>
long long maxSuffix(const std::vector<T>& items, std::string_view prefix, F&& nameOf) {
    long long m = 0;
    for (const T& t : items) m = std::max(m, suffixNumber(nameOf(t), prefix));
    return m;
}

void fillId(Id& id) {
    if (id.empty()) id = newUuid();
}

Error notFound(std::string_view what) {
    return Error{ErrorCode::NotFound, std::string(what) + " not found"};
}

// Commands that open every wire end and shield drain pointing at `target`, and clear node references.
void detachTermination(const Harness& h, const Id& target, CommandList& cmds) {
    for (const Wire& w : h.wires) {
        if (w.from.target != target && w.to.target != target) continue;
        Wire n = w;
        if (n.from.target == target) n.from = Endpoint::open();
        if (n.to.target == target) n.to = Endpoint::open();
        cmds.push_back(makeUpdate(std::move(n)));
    }
    for (const Cable& c : h.cables) {
        if (!c.shield.present || (c.shield.a.to.target != target && c.shield.b.to.target != target)) continue;
        Cable n = c;
        if (n.shield.a.to.target == target) n.shield.a = ShieldEnd{n.shield.a.termination, Endpoint::open()};
        if (n.shield.b.to.target == target) n.shield.b = ShieldEnd{n.shield.b.termination, Endpoint::open()};
        cmds.push_back(makeUpdate(std::move(n)));
    }
    for (const Node& node : h.nodes) {
        if (node.ref != target) continue;
        Node n = node;
        n.ref.clear();
        n.kind = NodeKind::Branch;
        cmds.push_back(makeUpdate(std::move(n)));
    }
}

}  // namespace

std::string nextName(const Harness& h, EntityKind kind, std::string_view prefix) {
    long long m = 0;
    switch (kind) {
        case EntityKind::Connector:
            m = maxSuffix(h.connectors, prefix, [](const Connector& c) -> std::string_view { return c.refdes; });
            break;
        case EntityKind::Splice:
            m = maxSuffix(h.splices, prefix, [](const Splice& s) -> std::string_view { return s.name; });
            break;
        case EntityKind::Terminal:
            m = maxSuffix(h.terminals, prefix, [](const Terminal& t) -> std::string_view { return t.name; });
            break;
        case EntityKind::Component:
            m = maxSuffix(h.components, prefix, [](const Component& c) -> std::string_view { return c.name; });
            break;
        case EntityKind::Cable:
            m = maxSuffix(h.cables, prefix, [](const Cable& c) -> std::string_view { return c.name; });
            break;
        case EntityKind::Wire:
            m = maxSuffix(h.wires, prefix, [](const Wire& w) -> std::string_view { return w.name; });
            break;
        case EntityKind::Node:
            m = maxSuffix(h.nodes, prefix, [](const Node& n) -> std::string_view { return n.name; });
            break;
        case EntityKind::Segment:
            m = maxSuffix(h.segments, prefix, [](const Segment& s) -> std::string_view { return s.name; });
            break;
        default: break;
    }
    return std::string(prefix) + std::to_string(m + 1);
}

Id addConnector(HarnessDocument& doc, Connector c) {
    fillId(c.id);
    if (c.refdes.empty()) c.refdes = nextName(doc.harness(), EntityKind::Connector, "P");
    const Id id = c.id;
    CommandList cmds;
    cmds.push_back(makeAdd(std::move(c)));
    doc.execute("Add connector", std::move(cmds));
    return id;
}

Id addSplice(HarnessDocument& doc, Splice s) {
    fillId(s.id);
    if (s.name.empty()) s.name = nextName(doc.harness(), EntityKind::Splice, "SP");
    const Id id = s.id;
    CommandList cmds;
    cmds.push_back(makeAdd(std::move(s)));
    doc.execute("Add splice", std::move(cmds));
    return id;
}

Id addTerminal(HarnessDocument& doc, Terminal t) {
    fillId(t.id);
    if (t.name.empty()) t.name = nextName(doc.harness(), EntityKind::Terminal, "T");
    const Id id = t.id;
    CommandList cmds;
    cmds.push_back(makeAdd(std::move(t)));
    doc.execute("Add terminal", std::move(cmds));
    return id;
}

Id addComponent(HarnessDocument& doc, Component c) {
    fillId(c.id);
    if (c.name.empty()) {
        const char* prefix = c.kind == ComponentKind::Diode ? "D" : c.kind == ComponentKind::Resistor ? "R" : c.kind == ComponentKind::Fuse ? "F" : "U";
        c.name = nextName(doc.harness(), EntityKind::Component, prefix);
    }
    const Id id = c.id;
    CommandList cmds;
    cmds.push_back(makeAdd(std::move(c)));
    doc.execute("Add component", std::move(cmds));
    return id;
}

Id addWire(HarnessDocument& doc, Wire w) {
    fillId(w.id);
    if (w.name.empty()) w.name = nextName(doc.harness(), EntityKind::Wire, "W");
    const Id id = w.id;
    CommandList cmds;
    cmds.push_back(makeAdd(std::move(w)));
    doc.execute("Add wire", std::move(cmds));
    return id;
}

Id addCable(HarnessDocument& doc, Cable c, std::vector<Wire> cores) {
    fillId(c.id);
    if (c.name.empty()) c.name = nextName(doc.harness(), EntityKind::Cable, "C");
    c.cores.clear();
    CommandList cmds;
    for (std::size_t i = 0; i < cores.size(); ++i) {
        Wire& w = cores[i];
        fillId(w.id);
        if (w.name.empty()) w.name = c.name + "." + std::to_string(i + 1);
        w.cable = c.id;
        c.cores.push_back(w.id);
    }
    const Id id = c.id;
    cmds.push_back(makeAdd(std::move(c)));
    for (Wire& w : cores) cmds.push_back(makeAdd(std::move(w)));
    doc.execute("Add cable", std::move(cmds));
    return id;
}

Result<Id> setFlatCable(HarnessDocument& doc, const FlatCableSpec& spec) {
    const Harness& h = doc.harness();
    if (spec.stops.size() < 2) return fail(ErrorCode::InvalidFormat, "a flat cable needs at least two connectors");
    if (spec.stops.size() > 64) return fail(ErrorCode::InvalidFormat, "a flat cable has at most 64 connectors");
    if (spec.cavities.size() != spec.stops.size()) return fail(ErrorCode::InvalidFormat, "one cavity list per connector is needed");
    const std::size_t n = spec.cavities.front().size();
    if (n == 0 || n > 200) return fail(ErrorCode::InvalidFormat, "a flat cable has 1 to 200 conductors");
    std::set<Id> seen;
    for (std::size_t s = 0; s < spec.stops.size(); ++s) {
        const Connector* c = findById(h.connectors, spec.stops[s]);
        if (!c) return std::unexpected(notFound("connector"));
        if (!seen.insert(c->id).second) return fail(ErrorCode::InvalidFormat, "connector " + c->refdes + " is on the flat cable twice");
        if (spec.cavities[s].size() != n)
            return fail(ErrorCode::InvalidFormat, "connector " + c->refdes + " gets " + std::to_string(spec.cavities[s].size()) +
                                                       " conductors, the cable has " + std::to_string(n));
        std::set<std::string> cav;
        for (const std::string& k : spec.cavities[s])
            if (k.empty() || !cav.insert(k).second)
                return fail(ErrorCode::InvalidFormat, "connector " + c->refdes + ": a conductor without a cavity, or two on one cavity");
    }
    if (spec.gauge && !(std::isfinite(*spec.gauge) && *spec.gauge >= kGaugeMin && *spec.gauge <= kGaugeMax))
        return fail(ErrorCode::InvalidFormat, "gauge out of range");
    const Cable* old = spec.cable.empty() ? nullptr : findById(h.cables, spec.cable);
    if (!spec.cable.empty() && (!old || old->kind != CableKind::Flat)) return std::unexpected(notFound("flat cable"));
    Cable c = old ? *old : Cable{};
    if (!old) fillId(c.id);
    c.kind = CableKind::Flat;
    if (!spec.name.empty()) c.name = spec.name;
    if (c.name.empty()) c.name = nextName(h, EntityKind::Cable, "FC");
    c.part = spec.part;
    c.stops = spec.stops;
    // The cores of the old termination by (span, conductor), to keep their ids.
    std::map<std::pair<std::size_t, std::size_t>, const Wire*> before;
    if (old && old->stops.size() >= 2 && !old->cores.empty() && old->cores.size() % (old->stops.size() - 1) == 0) {
        const std::size_t on = old->cores.size() / (old->stops.size() - 1);
        for (std::size_t i = 0; i < old->cores.size(); ++i)
            if (const Wire* w = findById(h.wires, old->cores[i])) before[{i / on, i % on}] = w;
    }
    CommandList cmds;
    std::set<Id> kept;
    c.cores.clear();
    for (std::size_t hop = 0; hop + 1 < spec.stops.size(); ++hop)
        for (std::size_t k = 0; k < n; ++k) {
            Wire w;
            const auto it = before.find({hop, k});
            if (it != before.end()) w = *it->second;
            else fillId(w.id);
            w.name = c.name + "." + std::to_string(k + 1) + (hop == 0 ? std::string() : "-" + std::to_string(hop + 1));
            w.from = Endpoint::atCavity(spec.stops[hop], spec.cavities[hop][k]);
            w.to = Endpoint::atCavity(spec.stops[hop + 1], spec.cavities[hop + 1][k]);
            w.cable = c.id;
            w.part = {};
            w.gauge = spec.gauge;
            if (k < spec.colors.size()) w.color = spec.colors[k];
            w.lengthMode = LengthMode::Auto;
            w.path.clear();
            c.cores.push_back(w.id);
            if (it != before.end()) {
                kept.insert(w.id);
                if (!(w == *it->second)) cmds.push_back(makeUpdate(std::move(w)));
            } else {
                cmds.push_back(makeAdd(std::move(w)));
            }
        }
    if (old)
        for (const Id& id : old->cores)
            if (!kept.contains(id) && findById(h.wires, id)) cmds.push_back(makeRemove<Wire>(id));
    const Id id = c.id;
    // The cable first (new) or last (update): its cores must exist when it lists them.
    if (old) cmds.push_back(makeUpdate(std::move(c)));
    else cmds.insert(cmds.begin(), makeAdd(std::move(c)));
    doc.execute(old ? "Terminate flat cable" : "Add flat cable", std::move(cmds));
    return id;
}

Result<Id> groupIntoCable(HarnessDocument& doc, Cable c, const std::vector<Id>& wireIds, const std::vector<std::string>& colors) {
    if (wireIds.empty()) return fail(ErrorCode::InvalidFormat, "no wires to group");
    const Harness& h = doc.harness();
    fillId(c.id);
    if (c.name.empty()) c.name = nextName(h, EntityKind::Cable, "C");
    c.cores = wireIds;
    CommandList cmds;
    cmds.push_back(makeAdd(c));
    for (std::size_t i = 0; i < wireIds.size(); ++i) {
        const Wire* w = findById(h.wires, wireIds[i]);
        if (!w) return std::unexpected(notFound("wire"));
        if (!w->cable.empty()) return fail(ErrorCode::Unsupported, "wire " + w->name + " already belongs to a cable");
        Wire n = *w;
        n.cable = c.id;
        if (!c.part.empty()) n.part = {};  // the cable's part covers its cores in the BOM
        if (i < colors.size() && !colors[i].empty()) n.color = colors[i];
        cmds.push_back(makeUpdate(std::move(n)));
    }
    doc.execute("Make cable", std::move(cmds));
    return c.id;
}

Result<void> updateConnector(HarnessDocument& doc, const Connector& c) {
    if (!findById(doc.harness().connectors, c.id)) return std::unexpected(notFound("connector"));
    CommandList cmds;
    cmds.push_back(makeUpdate(c));
    doc.execute("Edit connector", std::move(cmds));
    return {};
}

namespace {

// Update for splices, terminals and components. Changing the kind of a component renames the pins, so wire ends on
// a pin that no longer exists are moved to the pin with the same index.
template <typename T>
Result<void> updateSimple(HarnessDocument& doc, const T& t, const char* what, const char* text) {
    const T* cur = findById(Entity<T>::list(doc.harness()), t.id);
    if (!cur) return std::unexpected(notFound(what));
    if (*cur == t) return {};
    CommandList cmds;
    cmds.push_back(makeUpdate(t));
    if constexpr (std::is_same_v<T, Component>) {
        if (cur->kind != t.kind)
            for (const Wire& w : doc.harness().wires) {
                Wire n = w;
                for (Endpoint* e : {&n.from, &n.to})
                    if (e->kind == Endpoint::Kind::Component && e->target == t.id)
                        e->cavity = componentPin(t.kind, e->cavity == componentPin(cur->kind, 0) ? 0 : 1);
                if (!(n == w)) cmds.push_back(makeUpdate(std::move(n)));
            }
    }
    doc.execute(text, std::move(cmds));
    return {};
}

}  // namespace

Result<void> updateSplice(HarnessDocument& doc, const Splice& s) {
    return updateSimple(doc, s, "splice", "Edit splice");
}
Result<void> updateTerminal(HarnessDocument& doc, const Terminal& t) {
    return updateSimple(doc, t, "terminal", "Edit terminal");
}
Result<void> updateComponent(HarnessDocument& doc, const Component& c) {
    return updateSimple(doc, c, "component", "Edit component");
}

Result<void> updateWire(HarnessDocument& doc, const Wire& w) {
    const Wire* cur = findById(doc.harness().wires, w.id);
    if (!cur) return std::unexpected(notFound("wire"));
    if (cur->cable != w.cable) return fail(ErrorCode::Unsupported, "use the cable operations to move a core");
    CommandList cmds;
    cmds.push_back(makeUpdate(w));
    doc.execute("Edit wire", std::move(cmds));
    return {};
}

Result<void> updateCable(HarnessDocument& doc, const Cable& c) {
    const Cable* cur = findById(doc.harness().cables, c.id);
    if (!cur) return std::unexpected(notFound("cable"));
    if (cur->cores != c.cores) return fail(ErrorCode::Unsupported, "the core list is changed by add/remove wire");
    if (!c.in.empty()) {  // NET-06 nested cables: an existing outer cable, never itself or a cable inside it
        if (!findById(doc.harness().cables, c.in)) return std::unexpected(notFound("outer cable"));
        std::size_t steps = doc.harness().cables.size() + 1;  // bounded even over a loop already in the file
        for (const Id* at = &c.in; !at->empty() && steps-- > 0;) {
            if (*at == c.id) return fail(ErrorCode::Unsupported, "cable " + c.name + " cannot be inside itself or a cable inside it");
            const Cable* next = findById(doc.harness().cables, *at);
            if (!next) break;
            at = &next->in;
        }
    }
    CommandList cmds;
    cmds.push_back(makeUpdate(c));
    doc.execute("Edit cable", std::move(cmds));
    return {};
}

Result<void> setInfo(HarnessDocument& doc, const HarnessInfo& info) {
    CommandList cmds;
    cmds.push_back(std::make_unique<SetInfoCommand>(info));
    doc.execute("Edit harness properties", std::move(cmds));
    return {};
}

Result<void> setContext(HarnessDocument& doc, const std::optional<MechanicalContext>& context) {
    if (context) {
        if (const std::string problem = contextProblem(*context); !problem.empty()) return fail(ErrorCode::InvalidFormat, problem);
    }
    if (doc.harness().context == context) return {};
    CommandList cmds;
    cmds.push_back(std::make_unique<SetContextCommand>(context));
    doc.execute(context ? "Edit mechanical context" : "Remove mechanical context", std::move(cmds));
    return {};
}

Result<void> removeConnector(HarnessDocument& doc, const Id& id) {
    if (!findById(doc.harness().connectors, id)) return std::unexpected(notFound("connector"));
    // NET-24: a flat cable through this connector is terminated again on the others (the same cavities there), or
    // removed with its cores when only one connector would be left. Same undo step.
    doc.beginGroup("Delete connector");
    std::vector<Id> flats;
    for (const Cable& c : doc.harness().cables)
        if (c.kind == CableKind::Flat && std::find(c.stops.begin(), c.stops.end(), id) != c.stops.end()) flats.push_back(c.id);
    for (const Id& cid : flats) {
        const Harness& h = doc.harness();
        const Cable* c = findById(h.cables, cid);
        if (!c) continue;
        const std::size_t hops = c->stops.size() >= 2 ? c->stops.size() - 1 : 0;
        if (c->stops.size() <= 2 || hops == 0 || c->cores.empty() || c->cores.size() % hops != 0) {
            (void)removeCable(doc, cid, false);
            continue;
        }
        const std::size_t n = c->cores.size() / hops;
        FlatCableSpec spec;
        spec.cable = cid;
        spec.part = c->part;
        bool ok = true;
        for (std::size_t s = 0; s < c->stops.size() && ok; ++s) {
            if (c->stops[s] == id) continue;
            std::vector<std::string> cav;
            for (std::size_t k = 0; k < n; ++k) {
                const Wire* w = findById(h.wires, s == 0 ? c->cores[k] : c->cores[(s - 1) * n + k]);
                if (!w) {
                    ok = false;
                    break;
                }
                cav.push_back(s == 0 ? w->from.cavity : w->to.cavity);
            }
            spec.stops.push_back(c->stops[s]);
            spec.cavities.push_back(std::move(cav));
        }
        if (const Wire* w0 = findById(h.wires, c->cores.front())) spec.gauge = w0->gauge;
        for (std::size_t k = 0; k < n; ++k)
            if (const Wire* w = findById(h.wires, c->cores[k])) spec.colors.push_back(w->color);
        if (!ok || !setFlatCable(doc, spec)) (void)removeCable(doc, cid, false);
    }
    CommandList cmds;
    detachTermination(doc.harness(), id, cmds);
    cmds.push_back(makeRemove<Connector>(id));
    doc.execute("Delete connector", std::move(cmds));
    doc.endGroup();
    return {};
}

Result<void> removeSplice(HarnessDocument& doc, const Id& id) {
    if (!findById(doc.harness().splices, id)) return std::unexpected(notFound("splice"));
    CommandList cmds;
    detachTermination(doc.harness(), id, cmds);
    cmds.push_back(makeRemove<Splice>(id));
    doc.execute("Delete splice", std::move(cmds));
    return {};
}

Result<void> removeTerminal(HarnessDocument& doc, const Id& id) {
    if (!findById(doc.harness().terminals, id)) return std::unexpected(notFound("terminal"));
    CommandList cmds;
    detachTermination(doc.harness(), id, cmds);
    cmds.push_back(makeRemove<Terminal>(id));
    doc.execute("Delete terminal", std::move(cmds));
    return {};
}

Result<void> removeComponent(HarnessDocument& doc, const Id& id) {
    if (!findById(doc.harness().components, id)) return std::unexpected(notFound("component"));
    CommandList cmds;
    detachTermination(doc.harness(), id, cmds);
    cmds.push_back(makeRemove<Component>(id));
    doc.execute("Delete component", std::move(cmds));
    return {};
}

Result<void> removeWire(HarnessDocument& doc, const Id& id) {
    const Wire* w = findById(doc.harness().wires, id);
    if (!w) return std::unexpected(notFound("wire"));
    CommandList cmds;
    if (!w->cable.empty())
        if (const Cable* c = findById(doc.harness().cables, w->cable)) {
            Cable n = *c;
            std::erase(n.cores, id);
            cmds.push_back(makeUpdate(std::move(n)));
        }
    cmds.push_back(makeRemove<Wire>(id));
    doc.execute("Delete wire", std::move(cmds));
    return {};
}

Result<void> removeCable(HarnessDocument& doc, const Id& id, bool keepCores) {
    const Cable* c = findById(doc.harness().cables, id);
    if (!c) return std::unexpected(notFound("cable"));
    CommandList cmds;
    for (const Wire& w : doc.harness().wires) {
        if (w.cable != id) continue;
        if (keepCores) {
            Wire n = w;
            n.cable.clear();
            if (n.part.empty()) n.part = c->part;  // the core keeps a part reference to stay in the BOM
            cmds.push_back(makeUpdate(std::move(n)));
        } else {
            cmds.push_back(makeRemove<Wire>(w.id));
        }
    }
    for (const Cable& inner : doc.harness().cables)  // NET-06: cables inside it stay, on their own
        if (inner.in == id) {
            Cable n = inner;
            n.in.clear();
            cmds.push_back(makeUpdate(std::move(n)));
        }
    cmds.push_back(makeRemove<Cable>(id));
    doc.execute("Delete cable", std::move(cmds));
    return {};
}

Result<void> connect(HarnessDocument& doc, const Id& wireId, bool fromEnd, const Endpoint& to) {
    const Wire* w = findById(doc.harness().wires, wireId);
    if (!w) return std::unexpected(notFound("wire"));
    const Harness& h = doc.harness();
    switch (to.kind) {
        case Endpoint::Kind::Open: break;
        case Endpoint::Kind::Cavity:
            if (!findById(h.connectors, to.target)) return std::unexpected(notFound("connector"));
            if (to.cavity.empty()) return fail(ErrorCode::InvalidFormat, "cavity name is empty");
            break;
        case Endpoint::Kind::Splice:
            if (!findById(h.splices, to.target)) return std::unexpected(notFound("splice"));
            break;
        case Endpoint::Kind::Terminal:
            if (!findById(h.terminals, to.target)) return std::unexpected(notFound("terminal"));
            break;
        case Endpoint::Kind::Component: {
            const Component* c = findById(h.components, to.target);
            if (!c) return std::unexpected(notFound("component"));
            if (to.cavity != componentPin(c->kind, 0) && to.cavity != componentPin(c->kind, 1))
                return fail(ErrorCode::InvalidFormat, c->name + " has no pin \"" + to.cavity + "\"");
            break;
        }
    }
    Wire n = *w;
    (fromEnd ? n.from : n.to) = to;
    CommandList cmds;
    cmds.push_back(makeUpdate(std::move(n)));
    doc.execute("Connect wire", std::move(cmds));
    return {};
}

namespace {

bool wireNameTaken(const Harness& h, const std::string& name, const Id& except1 = {}, const Id& except2 = {}) {
    return std::any_of(h.wires.begin(), h.wires.end(),
                       [&](const Wire& w) { return w.name == name && w.id != except1 && w.id != except2; });
}

}  // namespace

Result<SpliceSplit> spliceWire(HarnessDocument& doc, const Id& wireId, std::optional<Point2> at, bool keepFromSide) {
    const Harness& h = doc.harness();
    const Wire* w = findById(h.wires, wireId);
    if (!w) return std::unexpected(notFound("wire"));

    Splice s;
    s.id = newUuid();
    s.name = nextName(h, EntityKind::Splice, "SP");
    s.kind = SpliceKind::Inline;
    s.diagram = at;

    Wire a = *w;  // from side
    Wire b = *w;  // to side
    (keepFromSide ? b : a).id = newUuid();
    (keepFromSide ? b : a).cable.clear();  // only the piece that keeps the id stays a core
    a.to = Endpoint::atSplice(s.id);
    b.from = Endpoint::atSplice(s.id);
    a.path.clear();
    b.path.clear();
    a.diagramPath.clear();  // the bends belonged to the whole wire
    b.diagramPath.clear();
    if (w->lengthMode == LengthMode::Fixed && w->length > 0) a.length = b.length = w->length / 2;
    std::string an = w->name + ".1", bn = w->name + ".2";
    if (wireNameTaken(h, an, w->id)) an = nextName(h, EntityKind::Wire, "W");
    if (wireNameTaken(h, bn, w->id) || bn == an) {
        Harness tmp;  // a second free number after `an`
        tmp.wires = h.wires;
        tmp.wires.push_back(Wire{.name = an});
        bn = nextName(tmp, EntityKind::Wire, "W");
    }
    a.name = an;
    b.name = bn;

    const SpliceSplit out{s.id, a.id, b.id};
    CommandList cmds;
    cmds.push_back(makeAdd(std::move(s)));
    cmds.push_back(makeUpdate(keepFromSide ? a : b));
    cmds.push_back(makeAdd(keepFromSide ? std::move(b) : std::move(a)));
    doc.execute("Splice wire", std::move(cmds));
    return out;
}

Result<Id> mergeAtSplice(HarnessDocument& doc, const Id& spliceId) {
    const Harness& h = doc.harness();
    if (!findById(h.splices, spliceId)) return std::unexpected(notFound("splice"));
    std::vector<const Wire*> ends;
    for (const Wire& w : h.wires) {
        if (w.from.kind == Endpoint::Kind::Splice && w.from.target == spliceId) ends.push_back(&w);
        if (w.to.kind == Endpoint::Kind::Splice && w.to.target == spliceId) ends.push_back(&w);
    }
    if (ends.size() != 2 || ends[0] == ends[1])
        return fail(ErrorCode::Unsupported, "only a splice that joins exactly two wires can be merged");
    for (const Cable& c : h.cables)
        if (c.shield.present && (c.shield.a.to.target == spliceId || c.shield.b.to.target == spliceId))
            return fail(ErrorCode::Unsupported, "a shield drain ends at the splice");

    // The keeper: a core over a single wire, otherwise the wire that ends ("to") at the splice.
    const Wire* first = ends[0]->to.target == spliceId ? ends[0] : ends[1];
    const Wire* second = first == ends[0] ? ends[1] : ends[0];
    const Wire* keeper = (second->cable.empty() || !first->cable.empty()) ? first : second;
    const Wire* other = keeper == first ? second : first;

    Wire m = *keeper;
    const Endpoint far = other->from.target == spliceId ? other->to : other->from;
    (m.to.kind == Endpoint::Kind::Splice && m.to.target == spliceId ? m.to : m.from) = far;
    if (m.lengthMode == LengthMode::Fixed && other->lengthMode == LengthMode::Fixed) m.length += other->length;
    m.path.clear();
    m.diagramPath.clear();
    if (m.part.empty() && m.cable.empty()) m.part = other->part;
    if (m.color.empty()) m.color = other->color;
    if (m.signal.empty()) m.signal = other->signal;
    // W1.1 + W1.2 -> W1
    auto base = [](const std::string& n, char last) -> std::string {
        return n.size() > 2 && n[n.size() - 2] == '.' && n.back() == last ? n.substr(0, n.size() - 2) : std::string{};
    };
    const std::string b1 = base(first->name, '1'), b2 = base(second->name, '2');
    if (!b1.empty() && b1 == b2 && !wireNameTaken(h, b1, first->id, second->id)) m.name = b1;

    doc.beginGroup("Merge wires");
    CommandList cmds;
    if (!other->cable.empty())
        if (const Cable* c = findById(h.cables, other->cable)) {
            Cable n = *c;
            std::erase(n.cores, other->id);
            cmds.push_back(makeUpdate(std::move(n)));
        }
    const Id keepId = m.id, otherId = other->id;
    cmds.push_back(makeUpdate(std::move(m)));
    cmds.push_back(makeRemove<Wire>(otherId));
    for (const Node& node : h.nodes)  // the splice's topology node becomes a branch point
        if (node.ref == spliceId) {
            Node n = node;
            n.ref.clear();
            n.kind = NodeKind::Branch;
            cmds.push_back(makeUpdate(std::move(n)));
        }
    cmds.push_back(makeRemove<Splice>(spliceId));
    doc.execute("Merge wires", std::move(cmds));
    dropOrphanWaivers(doc);
    doc.endGroup();
    return keepId;
}

void moveOnDiagram(HarnessDocument& doc, const std::vector<std::pair<Id, Point2>>& moves) {
    const Harness& h = doc.harness();
    CommandList cmds;
    for (const auto& [id, pos] : moves) {
        if (const Connector* c = findById(h.connectors, id)) {
            Connector n = *c;
            n.diagram = pos;
            cmds.push_back(makeUpdate(std::move(n)));
        } else if (const Splice* s = findById(h.splices, id)) {
            Splice n = *s;
            n.diagram = pos;
            cmds.push_back(makeUpdate(std::move(n)));
        } else if (const Terminal* t = findById(h.terminals, id)) {
            Terminal n = *t;
            n.diagram = pos;
            cmds.push_back(makeUpdate(std::move(n)));
        } else if (const Component* k = findById(h.components, id)) {
            Component n = *k;
            n.diagram = pos;
            cmds.push_back(makeUpdate(std::move(n)));
        }
    }
    doc.execute("Move", std::move(cmds));
}

std::size_t removeObjects(HarnessDocument& doc, const std::vector<Id>& ids) {
    std::size_t n = 0;
    doc.beginGroup("Delete");
    for (const Id& id : ids) {
        const Harness& h = doc.harness();  // re-read: earlier deletions change the lists
        bool ok = false;
        if (findById(h.connectors, id)) ok = removeConnector(doc, id).has_value();
        else if (findById(h.splices, id)) ok = removeSplice(doc, id).has_value();
        else if (findById(h.terminals, id)) ok = removeTerminal(doc, id).has_value();
        else if (findById(h.components, id)) ok = removeComponent(doc, id).has_value();
        else if (findById(h.cables, id)) ok = removeCable(doc, id, false).has_value();
        else if (findById(h.wires, id)) ok = removeWire(doc, id).has_value();
        if (ok) ++n;
    }
    dropOrphanWaivers(doc);
    doc.endGroup();
    return n;
}

Result<void> placeView(HarnessDocument& doc, const ViewPlacement& v) {
    if (v.sheet.empty() || v.view.empty()) return fail(ErrorCode::InvalidFormat, "a view placement needs a sheet and a view");
    for (double d : {v.x, v.y, v.w, v.h})
        if (!std::isfinite(d) || d < 0 || d > 5000) return fail(ErrorCode::InvalidFormat, "view position or size out of range");
    std::vector<ViewPlacement> layout = doc.harness().sheetLayout;
    auto it = std::find_if(layout.begin(), layout.end(), [&](const ViewPlacement& p) { return p.sheet == v.sheet && p.view == v.view; });
    if (it != layout.end()) {
        if (*it == v) return {};
        *it = v;
    } else {
        layout.push_back(v);
    }
    CommandList cmds;
    cmds.push_back(std::make_unique<SetSheetLayoutCommand>(std::move(layout)));
    doc.execute("Move view", std::move(cmds));
    return {};
}

void resetSheetLayout(HarnessDocument& doc, const std::string& sheet) {
    std::vector<ViewPlacement> layout = doc.harness().sheetLayout;
    std::erase_if(layout, [&](const ViewPlacement& p) { return sheet.empty() || p.sheet == sheet; });
    if (layout.size() == doc.harness().sheetLayout.size()) return;
    CommandList cmds;
    cmds.push_back(std::make_unique<SetSheetLayoutCommand>(std::move(layout)));
    doc.execute("Reset sheet layout", std::move(cmds));
}

Result<Id> addWaiver(HarnessDocument& doc, const Id& object, const std::string& check, const std::string& reason,
                     const std::string& author, const std::string& date) {
    std::string why = reason;
    while (!why.empty() && std::isspace(static_cast<unsigned char>(why.back()))) why.pop_back();
    if (why.empty()) return fail(ErrorCode::InvalidFormat, "a waiver needs a reason");
    if (why.size() > 1000) return fail(ErrorCode::InvalidFormat, "the reason is longer than 1000 characters");
    if (object.empty() || check.empty()) return fail(ErrorCode::InvalidFormat, "only checks on an object can be waived");
    Waiver w;
    w.id = newUuid();
    w.object = object;
    w.check = check;
    w.reason = why;
    w.author = author;
    w.date = date;
    CommandList cmds;
    for (const Waiver& old : doc.harness().waivers)
        if (old.object == object && old.check == check) cmds.push_back(makeRemove<Waiver>(old.id));
    const Id id = w.id;
    cmds.push_back(makeAdd(std::move(w)));
    doc.execute("Waive " + check, std::move(cmds));
    return id;
}

void dropOrphanWaivers(HarnessDocument& doc) {
    const Harness& h = doc.harness();
    std::set<Id> ids;
    auto collect = [&](const auto& list) {
        for (const auto& o : list) ids.insert(o.id);
    };
    collect(h.connectors), collect(h.splices), collect(h.terminals), collect(h.components), collect(h.cables), collect(h.wires);
    collect(h.nodes), collect(h.segments), collect(h.coverings), collect(h.ties), collect(h.aids), collect(h.labels), collect(h.items);
    CommandList cmds;
    for (const Waiver& w : h.waivers)
        if (!ids.contains(w.object)) cmds.push_back(makeRemove<Waiver>(w.id));
    if (!cmds.empty()) doc.execute("Remove waivers", std::move(cmds));
}

Result<void> removeWaiver(HarnessDocument& doc, const Id& object, const std::string& check) {
    CommandList cmds;
    for (const Waiver& w : doc.harness().waivers)
        if (w.object == object && w.check == check) cmds.push_back(makeRemove<Waiver>(w.id));
    if (cmds.empty()) return fail(ErrorCode::NotFound, "no waiver of " + check + " on this object");
    doc.execute("Remove waiver", std::move(cmds));
    return {};
}

bool globMatch(std::string_view p, std::string_view t) {
    auto lower = [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); };
    std::size_t pi = 0, ti = 0, star = std::string_view::npos, mark = 0;
    while (ti < t.size()) {
        if (pi < p.size() && (p[pi] == '?' || lower(p[pi]) == lower(t[ti]))) {
            ++pi;
            ++ti;
        } else if (pi < p.size() && p[pi] == '*') {
            star = pi++;
            mark = ti;
        } else if (star != std::string_view::npos) {
            pi = star + 1;
            ti = ++mark;
        } else {
            return false;
        }
    }
    while (pi < p.size() && p[pi] == '*') ++pi;
    return pi == p.size();
}

Result<NamingResult> applyNamingRules(HarnessDocument& doc, const NamingRules& rules) {
    const Harness& h = doc.harness();
    if (rules.renumber) {
        if (rules.pattern.empty()) return fail(ErrorCode::InvalidFormat, "the numbering pattern is empty");
        if (rules.step == 0) return fail(ErrorCode::InvalidFormat, "the numbering step must not be 0");
        if (rules.digits < 0 || rules.digits > 9) return fail(ErrorCode::InvalidFormat, "digits must be 0 to 9");
    }
    std::vector<const Wire*> order;
    for (const Wire& w : h.wires)
        if (!(rules.skipCableCores && !w.cable.empty())) order.push_back(&w);
    if (rules.orderByFrom)
        std::stable_sort(order.begin(), order.end(), [&](const Wire* a, const Wire* b) {
            return naturalLess(endpointText(h, a->from), endpointText(h, b->from));
        });

    std::map<Id, std::string> names;
    if (rules.renumber) {
        long long n = rules.start;
        for (const Wire* w : order) {
            std::string num = std::to_string(n);
            if (static_cast<int>(num.size()) < rules.digits && n >= 0) num.insert(0, static_cast<std::size_t>(rules.digits) - num.size(), '0');
            std::string name;
            const std::string& pt = rules.pattern;
            for (std::size_t i = 0; i < pt.size(); ++i) {
                if (pt[i] == '{') {
                    const std::size_t close = pt.find('}', i);
                    if (close != std::string::npos) {
                        const std::string field = pt.substr(i + 1, close - i - 1);
                        bool known = true;
                        if (field == "n") name += num;
                        else if (field == "from") name += endpointText(h, w->from);
                        else if (field == "to") name += endpointText(h, w->to);
                        else if (field == "signal") name += w->signal;
                        else known = false;
                        if (known) {
                            i = close;
                            continue;
                        }
                    }
                }
                name += pt[i];
            }
            names[w->id] = name;
            n += rules.step;
        }
        // Every name must stay unique, including the wires that keep theirs.
        std::set<std::string> seen;
        for (const Wire& w : h.wires) {
            const auto it = names.find(w.id);
            const std::string& name = it != names.end() ? it->second : w.name;
            if (name.empty()) return fail(ErrorCode::InvalidFormat, "the pattern gives wire " + w.name + " an empty name");
            if (!seen.insert(name).second)
                return fail(ErrorCode::InvalidFormat, "the pattern gives two wires the name \"" + name + "\" (add {n})");
        }
    }

    NamingResult result;
    CommandList cmds;
    for (const Wire& w : h.wires) {
        Wire n = w;
        if (auto it = names.find(w.id); it != names.end() && it->second != w.name) {
            n.name = it->second;
            ++result.renamed;
        }
        if (!w.signal.empty() && (w.color.empty() || rules.overwriteColours))
            for (const auto& [pattern, colour] : rules.colourBySignal)
                if (!pattern.empty() && globMatch(pattern, w.signal)) {
                    if (n.color != colour) {
                        n.color = colour;
                        ++result.recoloured;
                    }
                    break;
                }
        if (!(n == w)) cmds.push_back(makeUpdate(std::move(n)));
    }
    if (!cmds.empty()) doc.execute("Apply naming rules", std::move(cmds));
    return result;
}

}  // namespace lvd::core::ops
