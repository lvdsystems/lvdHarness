// SPDX-License-Identifier: Apache-2.0
#include "core/validate.h"

#include <cmath>
#include <map>
#include <set>

namespace lvd::core {

namespace {

class Collector {
public:
    explicit Collector(std::vector<Issue>& out) : m_out(out) {}
    void error(const Id& id, std::string msg) { m_out.push_back({Severity::Error, id, std::move(msg)}); }
    void warning(const Id& id, std::string msg) { m_out.push_back({Severity::Warning, id, std::move(msg)}); }

    // Every id must be unique in the whole document (PRJ-02).
    void id(const Id& id, const std::string& what) {
        if (id.empty()) {
            error(id, what + " has no id");
            return;
        }
        if (!m_ids.insert(id).second) error(id, what + " reuses id " + id);
    }

    // Names such as refdes and wire names should be unique inside their kind.
    void uniqueName(std::set<std::string>& seen, const Id& id, const std::string& name, const std::string& what) {
        if (name.empty()) {
            warning(id, what + " has no name");
            return;
        }
        if (!seen.insert(name).second) error(id, "duplicate " + what + " name " + name);
    }

private:
    std::vector<Issue>& m_out;
    std::set<Id> m_ids;
};

bool finiteNonNegative(double v) {
    return std::isfinite(v) && v >= 0;
}

}  // namespace

std::vector<Issue> validate(const Harness& h) {
    std::vector<Issue> out;
    Collector c(out);

    if (h.id.empty()) c.error({}, "harness has no id");
    else c.id(h.id, "harness");

    std::set<std::string> refdes, spliceNames, terminalNames, cableNames, wireNames, segmentNames;
    std::set<Id> connectorIds, spliceIds, terminalIds, componentIds, cableIds, wireIds, nodeIds, segmentIds;

    for (const Connector& x : h.connectors) {
        c.id(x.id, "connector " + x.refdes);
        connectorIds.insert(x.id);
        c.uniqueName(refdes, x.id, x.refdes, "connector");
        if (x.part.empty()) c.warning(x.id, "connector " + x.refdes + " has no part");
        std::set<std::string> cav;
        for (const CavityUse& u : x.cavities) {
            if (u.cavity.empty()) c.error(x.id, "connector " + x.refdes + " has a cavity setting without a cavity name");
            else if (!cav.insert(u.cavity).second)
                c.error(x.id, "connector " + x.refdes + " lists cavity " + u.cavity + " twice");
        }
    }
    for (const Splice& x : h.splices) {
        c.id(x.id, "splice " + x.name);
        spliceIds.insert(x.id);
        c.uniqueName(spliceNames, x.id, x.name, "splice");
    }
    for (const Terminal& x : h.terminals) {
        c.id(x.id, "terminal " + x.name);
        terminalIds.insert(x.id);
        c.uniqueName(terminalNames, x.id, x.name, "terminal");
    }
    std::set<std::string> componentNames;
    for (const Component& x : h.components) {
        c.id(x.id, "component " + x.name);
        componentIds.insert(x.id);
        c.uniqueName(componentNames, x.id, x.name, "component");
        if (refdes.contains(x.name)) c.error(x.id, "component " + x.name + " has the name of a connector");
    }
    for (const Wire& x : h.wires) {
        c.id(x.id, "wire " + x.name);
        wireIds.insert(x.id);
    }
    for (const Cable& x : h.cables) {
        c.id(x.id, "cable " + x.name);
        cableIds.insert(x.id);
        c.uniqueName(cableNames, x.id, x.name, "cable");
    }
    for (const Node& x : h.nodes) {
        c.id(x.id, "node " + x.name);
        nodeIds.insert(x.id);
    }
    for (const Segment& x : h.segments) {
        c.id(x.id, "segment " + x.name);
        segmentIds.insert(x.id);
        if (!x.name.empty()) c.uniqueName(segmentNames, x.id, x.name, "segment");
    }
    for (const Covering& x : h.coverings) c.id(x.id, "covering");
    for (const Tie& x : h.ties) c.id(x.id, "tie");
    for (const RoutingAid& x : h.aids) c.id(x.id, "routing aid");
    for (const Label& x : h.labels) c.id(x.id, "label");
    for (const Item& x : h.items) c.id(x.id, "item");

    auto checkEndpoint = [&](const Id& owner, const std::string& what, const Endpoint& e) {
        switch (e.kind) {
            case Endpoint::Kind::Open: return;
            case Endpoint::Kind::Cavity:
                if (!connectorIds.contains(e.target)) c.error(owner, what + " refers to a missing connector");
                else if (e.cavity.empty()) c.error(owner, what + " has no cavity name");
                return;
            case Endpoint::Kind::Splice:
                if (!spliceIds.contains(e.target)) c.error(owner, what + " refers to a missing splice");
                return;
            case Endpoint::Kind::Terminal:
                if (!terminalIds.contains(e.target)) c.error(owner, what + " refers to a missing terminal");
                return;
            case Endpoint::Kind::Component:
                if (const Component* k = findById(h.components, e.target); !k) {
                    c.error(owner, what + " refers to a missing component");
                } else if (e.cavity != componentPin(k->kind, 0) && e.cavity != componentPin(k->kind, 1)) {
                    c.error(owner, what + " is on pin \"" + e.cavity + "\" of " + k->name + ", which has pins " +
                                       componentPin(k->kind, 0) + " and " + componentPin(k->kind, 1));
                }
                return;
        }
    };

    // Cable membership must agree in both directions.
    std::map<Id, Id> coreOwner;
    for (const Cable& x : h.cables) {
        for (const Id& core : x.cores) {
            if (!wireIds.contains(core)) {
                c.error(x.id, "cable " + x.name + " lists a missing core wire");
                continue;
            }
            if (!coreOwner.emplace(core, x.id).second)
                c.error(x.id, "a core wire of cable " + x.name + " belongs to another cable too");
        }
        const bool holdsCables = std::any_of(h.cables.begin(), h.cables.end(), [&](const Cable& o) { return o.in == x.id; });
        if (x.cores.empty() && !holdsCables) c.warning(x.id, "cable " + x.name + " has no cores");
        if (!x.in.empty()) {  // NET-06 nested cables
            if (!cableIds.contains(x.in)) c.error(x.id, "cable " + x.name + " is inside a missing cable");
            else if (x.in == x.id) c.error(x.id, "cable " + x.name + " is inside itself");
            else {
                const auto chain = outerCables(h, x);
                const Cable* last = chain.empty() ? nullptr : chain.back();
                if (last && !last->in.empty() && cableIds.contains(last->in))
                    c.error(x.id, "cable " + x.name + " is in a loop of cables inside each other");
            }
        }
        if (x.shield.present) {
            checkEndpoint(x.id, "shield end A of cable " + x.name, x.shield.a.to);
            checkEndpoint(x.id, "shield end B of cable " + x.name, x.shield.b.to);
        }
        if (!finiteNonNegative(x.impedance)) c.error(x.id, "cable " + x.name + " has an invalid impedance");
        // NET-22..24: a flat cable spans its stops hop by hop, the same conductors in every hop.
        if (x.kind == CableKind::Flat) {
            if (x.stops.size() < 2) {
                c.error(x.id, "flat cable " + x.name + " needs at least two connectors (stops)");
                continue;
            }
            bool stopsOk = true;
            for (const Id& s : x.stops)
                if (!findById(h.connectors, s)) {
                    c.error(x.id, "flat cable " + x.name + " stops at a missing connector");
                    stopsOk = false;
                }
            const std::size_t hops = x.stops.size() - 1;
            if (x.cores.empty() || x.cores.size() % hops != 0) {
                c.error(x.id, "flat cable " + x.name + " has " + std::to_string(x.cores.size()) + " cores, not the same number in each of its " +
                                  std::to_string(hops) + " spans");
                continue;
            }
            const std::size_t n = x.cores.size() / hops;
            for (std::size_t i = 0; stopsOk && i < x.cores.size(); ++i) {
                const Wire* w = findById(h.wires, x.cores[i]);
                if (!w) continue;
                const Id& from = x.stops[i / n];
                const Id& to = x.stops[i / n + 1];
                if (w->from.kind != Endpoint::Kind::Cavity || w->to.kind != Endpoint::Kind::Cavity || w->from.target != from || w->to.target != to) {
                    c.error(x.id, "flat cable " + x.name + ": conductor " + std::to_string(i % n + 1) + " does not run between its stops " +
                                      std::to_string(i / n + 1) + " and " + std::to_string(i / n + 2));
                    break;
                }
            }
        } else if (!x.stops.empty()) {
            c.error(x.id, "cable " + x.name + " has stops but is not a flat cable");
        }
    }

    for (const Wire& x : h.wires) {
        const std::string w = "wire " + x.name;
        c.uniqueName(wireNames, x.id, x.name, "wire");
        checkEndpoint(x.id, w + " (from)", x.from);
        checkEndpoint(x.id, w + " (to)", x.to);
        if (x.from.isOpen() && x.to.isOpen()) c.warning(x.id, w + " is not connected at either end");
        if (!x.from.isOpen() && x.from == x.to) c.error(x.id, w + " starts and ends at the same point");
        if (!finiteNonNegative(x.length)) c.error(x.id, w + " has an invalid length");
        if (!x.cable.empty()) {
            auto it = coreOwner.find(x.id);
            if (!cableIds.contains(x.cable)) c.error(x.id, w + " refers to a missing cable");
            else if (it == coreOwner.end() || it->second != x.cable)
                c.error(x.id, w + " names a cable that does not list it as a core");
        } else if (coreOwner.contains(x.id)) {
            c.error(x.id, w + " is listed as a cable core but does not name the cable");
        }
        for (const Id& s : x.path)
            if (!segmentIds.contains(s)) c.error(x.id, w + " has a path through a missing segment");
    }

    for (const Node& x : h.nodes) {
        const bool needsRef = x.kind != NodeKind::Branch;
        if (needsRef && x.ref.empty()) c.error(x.id, "node " + x.name + " has no referenced object");
        if (x.kind == NodeKind::Connector && !x.ref.empty() && !connectorIds.contains(x.ref))
            c.error(x.id, "node " + x.name + " refers to a missing connector");
        if (x.kind == NodeKind::Splice && !x.ref.empty() && !spliceIds.contains(x.ref))
            c.error(x.id, "node " + x.name + " refers to a missing splice");
        if (x.kind == NodeKind::Terminal && !x.ref.empty() && !terminalIds.contains(x.ref))
            c.error(x.id, "node " + x.name + " refers to a missing terminal");
        if (x.kind == NodeKind::Component && !x.ref.empty() && !componentIds.contains(x.ref))
            c.error(x.id, "node " + x.name + " refers to a missing component");
    }
    for (const Segment& x : h.segments) {
        if (!nodeIds.contains(x.a) || !nodeIds.contains(x.b))
            c.error(x.id, "segment " + x.name + " refers to a missing node");
        if (x.a == x.b) c.error(x.id, "segment " + x.name + " starts and ends at the same node");
        if (!finiteNonNegative(x.length)) c.error(x.id, "segment " + x.name + " has an invalid length");
    }
    for (const Covering& x : h.coverings) {
        const Segment* s = findById(h.segments, x.segment);
        if (!s) {
            c.error(x.id, "covering refers to a missing segment");
            continue;
        }
        if (!finiteNonNegative(x.start) || !finiteNonNegative(x.end) || x.end < x.start)
            c.error(x.id, "covering on segment " + s->name + " has an invalid extent");
        else if (x.end > s->length && s->length > 0)
            c.warning(x.id, "covering on segment " + s->name + " is longer than the segment");
    }
    for (const Tie& x : h.ties) {
        const Segment* s = findById(h.segments, x.segment);
        if (!s) {
            c.error(x.id, "tie refers to a missing segment");
            continue;
        }
        if (!finiteNonNegative(x.position)) c.error(x.id, "tie on segment " + s->name + " has an invalid position");
        else if (x.position > s->length && s->length > 0)
            c.warning(x.id, "tie on segment " + s->name + " is beyond the end of the segment");
    }
    for (const RoutingAid& x : h.aids)
        if (!findById(h.segments, x.segment)) c.error(x.id, "routing aid " + x.part.mpn + " refers to a missing segment");
    for (const Label& x : h.labels) {
        const Segment* s = findById(h.segments, x.segment);
        if (!s) {
            c.error(x.id, "label \"" + x.text + "\" refers to a missing segment");
            continue;
        }
        if (!finiteNonNegative(x.position)) c.error(x.id, "label on segment " + s->name + " has an invalid position");
        else if (x.position > s->length && s->length > 0)
            c.warning(x.id, "label on segment " + s->name + " is beyond the end of the segment");
        if (x.text.empty()) c.warning(x.id, "label on segment " + s->name + " has no text");
    }
    auto rule = [&](const LabelRule& r, const char* what) {
        if (!finiteNonNegative(r.offset)) c.error({}, std::string(what) + " rule has an invalid offset");
        if (r.enabled && r.text.empty()) c.warning({}, std::string(what) + " rule is enabled but has no text");
    };
    rule(h.labelRules.wireMarker, "wire marker");
    rule(h.labelRules.connectorFlag, "connector flag");
    for (const Waiver& x : h.waivers) {
        c.id(x.id, "waiver");
        if (x.reason.empty()) c.error(x.id, "the waiver of " + x.check + " has no reason");
        if (x.check.empty()) c.error(x.id, "a waiver has no check code");
        bool known = false;
        auto look = [&](const auto& list) {
            for (const auto& o : list) known = known || o.id == x.object;
        };
        look(h.connectors), look(h.splices), look(h.terminals), look(h.components), look(h.cables), look(h.wires);
        look(h.nodes), look(h.segments), look(h.coverings), look(h.ties), look(h.aids), look(h.labels), look(h.items);
        if (!known) c.warning(x.id, "the waiver of " + x.check + " refers to an object that is not in the harness");
    }
    for (const Item& x : h.items) {
        if (x.part.empty()) c.error(x.id, "BOM item has no part");
        if (!std::isfinite(x.quantity) || x.quantity <= 0) c.error(x.id, "BOM item has an invalid quantity");
    }
    return out;
}

std::vector<Issue> validate(const Project& p) {
    std::vector<Issue> out;
    Collector c(out);
    if (p.id.empty()) c.error({}, "project has no id");
    else c.id(p.id, "project");
    std::set<std::string> unitNames, files;
    for (const Unit& u : p.units) {
        c.id(u.id, "unit " + u.refdes);
        c.uniqueName(unitNames, u.id, u.refdes, "unit");
        std::set<std::string> conn;
        for (const UnitConnector& x : u.connectors) {
            c.id(x.id, "connector " + u.refdes + "." + x.refdes);
            c.uniqueName(conn, x.id, x.refdes, "connector of unit " + u.refdes);
            std::set<std::string> pins;
            for (const UnitPin& pin : x.pins) {
                if (pin.cavity.empty()) c.error(x.id, u.refdes + "." + x.refdes + " has a pin signal without a cavity");
                else if (!pins.insert(pin.cavity).second) c.error(x.id, u.refdes + "." + x.refdes + " lists pin " + pin.cavity + " twice");
            }
        }
    }
    for (const std::string& f : p.harnesses)
        if (!files.insert(f).second) c.error(p.id, "harness file " + f + " is listed twice");
    return out;
}

}  // namespace lvd::core
