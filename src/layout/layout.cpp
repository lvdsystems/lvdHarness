// SPDX-License-Identifier: Apache-2.0
#include "layout/layout.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <queue>
#include <set>

#include "core/ops.h"
#include "core/uuid.h"

namespace lvd::layout {

namespace {

using core::Id;

constexpr double kBundleFactor = 1.2;  // packing of round wires in a bundle (estimate)

// MIL-DTL-27500H Table IV, factor A (cable core diameter / basic wire diameter) for 1..15 conductors.
constexpr double kCableFactorA[] = {1.00, 2.00, 2.16, 2.73, 3.00, 3.00, 3.00, 3.72, 4.05, 4.08, 4.16, 4.16, 4.75, 4.75, 5.00};

// Thin-wall aerospace wire: conductor diameter from the AWG definition plus 0.5 mm of insulation (estimate).
double estimateWireOd(double awg) {
    const double conductor = 0.127 * std::pow(92.0, (36.0 - awg) / 39.0);
    return conductor + 0.5;
}

std::optional<lib::Part> resolve(const core::PartRef& ref, const lib::Library* library) {
    if (!library || ref.empty()) return std::nullopt;
    auto p = library->resolve(ref);
    return p ? std::optional<lib::Part>(std::move(*p)) : std::nullopt;
}

struct Edge {
    Id segment;
    Id other;
    double length;
};

}  // namespace

Flat flatten(const core::Harness& h) {
    Flat f;
    constexpr double kPi = 3.14159265358979323846;
    std::map<Id, std::vector<Edge>> adj;
    for (const core::Segment& s : h.segments) {
        adj[s.a].push_back({s.id, s.b, s.length});
        adj[s.b].push_back({s.id, s.a, s.length});
    }
    std::map<Id, const core::Node*> byId;
    for (const core::Node& n : h.nodes) byId[n.id] = &n;
    std::set<Id> visited, usedSegments;
    double nextRootY = 0;
    bool firstRoot = true;
    // Roots: connector nodes first, then the rest, in file order. The choice must not depend on which nodes have a
    // stored position, or the tree would change orientation when positions are stored (dragNodes relies on it).
    std::vector<const core::Node*> order;
    for (const core::Node& n : h.nodes)
        if (n.kind == core::NodeKind::Connector) order.push_back(&n);
    for (const core::Node& n : h.nodes)
        if (n.kind != core::NodeKind::Connector) order.push_back(&n);
    for (const core::Node* root : order) {
        if (visited.contains(root->id)) continue;
        core::Point2 rp = root->position ? *root->position : core::Point2{0, firstRoot ? 0.0 : nextRootY};
        firstRoot = false;
        f.pos[root->id] = rp;
        visited.insert(root->id);
        std::map<Id, double> dirOf;  // direction (rad) of the segment that reached each node
        std::queue<Id> q;
        q.push(root->id);
        double maxY = rp.y;
        while (!q.empty()) {
            const Id n = q.front();
            q.pop();
            const core::Point2 p = f.pos[n];
            maxY = std::max(maxY, p.y);
            std::vector<const Edge*> fresh;
            for (const Edge& e : adj[n]) {
                if (usedSegments.contains(e.segment)) continue;
                if (visited.contains(e.other)) {
                    usedSegments.insert(e.segment);
                    f.cut.push_back(e.segment);  // closes a loop
                    continue;
                }
                fresh.push_back(&e);
            }
            // Default directions for children without a usable stored direction.
            const bool isRoot = !dirOf.contains(n);
            const double base = isRoot ? 0.0 : dirOf[n];
            std::size_t k = 0, unplaced = 0;
            const core::Node* self = byId[n];
            for (const Edge* e : fresh) {
                const core::Node* c = byId[e->other];
                if (!(c && c->position && self && self->position)) ++unplaced;
            }
            for (const Edge* e : fresh) {
                usedSegments.insert(e->segment);
                const core::Node* c = byId[e->other];
                double angle;
                if (c && c->position && self && self->position &&
                    (c->position->x != self->position->x || c->position->y != self->position->y)) {
                    angle = std::atan2(c->position->y - self->position->y, c->position->x - self->position->x);
                } else if (isRoot) {
                    angle = unplaced ? 2 * kPi * static_cast<double>(k++) / static_cast<double>(unplaced) : 0.0;
                } else {
                    const double spread = kPi / 4;  // 45 degrees between siblings, centred on the parent direction
                    angle = base + (static_cast<double>(k++) - (static_cast<double>(unplaced) - 1) / 2) * spread;
                }
                const double len = std::max(e->length, 1.0);
                f.pos[e->other] = {p.x + std::cos(angle) * len, p.y + std::sin(angle) * len};
                f.parent[e->other] = n;
                dirOf[e->other] = angle;
                visited.insert(e->other);
                q.push(e->other);
            }
        }
        nextRootY = maxY + 150;
    }
    return f;
}

Id nodeOf(const core::Harness& h, const core::Endpoint& e) {
    if (e.isOpen()) return {};
    for (const core::Node& n : h.nodes)
        if (n.ref == e.target) return n.id;
    return {};
}

double wireOd(const core::Harness& h, const core::Wire& w, const lib::Library* library, bool& estimated) {
    core::PartRef ref = w.part;
    const core::Cable* cab = w.cable.empty() ? nullptr : core::findById(h.cables, w.cable);
    if (ref.empty() && cab) ref = cab->part;
    if (auto p = resolve(ref, library)) {
        if (p->kind == lib::PartKind::Wire && p->attributes.num("od_mm", 0) > 0) return p->attributes.num("od_mm", 0);
        // AWG 1/0 to 4/0 are 0 to -3 (NET-05), so the attribute must be present rather than positive.
        if (const core::Json* a = p->attributes.find("awg"); a && a->isNumber() && a->num() >= -3 && a->num() <= 40) {
            estimated = true;
            return estimateWireOd(a->num());
        }
    }
    estimated = true;
    return estimateWireOd(w.gauge.value_or(22));  // gauge only (NET-05), or unknown: assume 22 AWG
}

namespace {

double cableOdAt(const core::Harness& h, const core::Cable& c, const lib::Library* library, bool& estimated, int depth) {
    const auto p = resolve(c.part, library);
    if (p && p->attributes.num("od_mm", 0) > 0) return p->attributes.num("od_mm", 0);
    estimated = true;
    // Elements laid up in the cable: its own cores and the cables inside it (NET-06), the largest sets the factor.
    double core = 0;
    std::size_t elements = 0;
    for (const Id& id : c.cores)
        if (const core::Wire* w = core::findById(h.wires, id)) {
            bool e = false;
            core = std::max(core, wireOd(h, *w, library, e));
            ++elements;
        }
    if (depth < 8)  // nesting deeper than any real cable: a loop in a hostile file
        for (const core::Cable& inner : h.cables)
            if (inner.in == c.id && inner.id != c.id) {
                core = std::max(core, cableOdAt(h, inner, library, estimated, depth + 1));
                ++elements;
            }
    if (core == 0) core = estimateWireOd(22);
    const std::size_t n = std::clamp<std::size_t>(std::max(elements, c.cores.size()), 1, 15);
    double od = kCableFactorA[n - 1] * core;
    const bool shielded = c.shield.present || (p && p->attributes.boolean("shield", false));
    if (shielded) od += 0.5;
    if (p && p->attributes.str("jacket") != "" && p->attributes.str("jacket") != "00") od += 0.5;
    return od;
}

}  // namespace

std::optional<std::pair<double, double>> flatBand(const core::Harness& h, const SegmentLoad& load, const lib::Library* library) {
    if (!library || load.wires.empty()) return std::nullopt;
    core::Id cable;
    for (const core::Id& wid : load.wires) {
        const core::Wire* w = core::findById(h.wires, wid);
        if (!w || w->cable.empty() || (!cable.empty() && w->cable != cable)) return std::nullopt;
        cable = w->cable;
    }
    const core::Cable* c = core::findById(h.cables, cable);
    if (!c || c->kind != core::CableKind::Flat || c->part.empty()) return std::nullopt;
    auto part = library->resolve(c->part);
    if (!part) return std::nullopt;
    const double wd = part->attributes.num("width_mm", 0.0), th = part->attributes.num("thickness_mm", 0.0);
    if (!(std::isfinite(wd) && std::isfinite(th) && wd > 0 && th > 0 && wd < 1000 && th < 100)) return std::nullopt;  // IO-07
    return std::make_pair(wd, th);
}

double cableOd(const core::Harness& h, const core::Cable& c, const lib::Library* library, bool& estimated) {
    return cableOdAt(h, c, library, estimated, 0);
}

BendRadius minBendRadius(const core::Harness& h, const Id& segment, const Analysis& a, const lib::Library* library) {
    BendRadius out;
    const auto load = a.segments.find(segment);
    if (load == a.segments.end()) return out;
    std::set<Id> cables;
    auto ratioOf = [&](const core::PartRef& ref) {
        if (auto p = resolve(ref, library)) {
            const double r = p->attributes.num("min_bend_ratio", 0.0);
            if (std::isfinite(r) && r > 0 && r < 1000) return r;
        }
        return kDefaultBendRatio;
    };
    for (const Id& wid : load->second.wires) {
        const core::Wire* w = core::findById(h.wires, wid);
        if (!w) continue;
        bool est = false;
        double radius = 0;
        std::string name;
        if (const core::Cable* c = w->cable.empty() ? nullptr : core::findById(h.cables, w->cable)) {
            const core::Cable& outer = core::outermostCable(h, *c);
            if (!cables.insert(outer.id).second) continue;  // a cable counts once
            radius = ratioOf(outer.part) * cableOd(h, outer, library, est);
            name = outer.name;
        } else {
            radius = ratioOf(w->part) * wireOd(h, *w, library, est);
            name = w->name;
        }
        if (radius > out.radius) {
            out.radius = radius;
            out.governing = name;
            out.estimated = est;
        }
    }
    return out;
}

Analysis analyze(const core::Harness& h, const lib::Library* library) {
    Analysis a;
    std::map<Id, std::vector<Edge>> adj;
    for (const core::Segment& s : h.segments) {
        adj[s.a].push_back({s.id, s.b, s.length});
        adj[s.b].push_back({s.id, s.a, s.length});
        a.segments[s.id];
    }
    // Loops: a tree has nodes - 1 segments per connected part. Detect with union-find.
    {
        std::map<Id, Id> parent;
        std::function<Id(const Id&)> find = [&](const Id& x) -> Id {
            auto it = parent.find(x);
            if (it == parent.end() || it->second == x) return x;
            return it->second = find(it->second);
        };
        for (const core::Segment& s : h.segments) {
            const Id ra = find(s.a), rb = find(s.b);
            if (ra == rb)
                a.issues.push_back({core::Severity::Warning, s.id, "segment " + s.name + " closes a loop in the topology", "NET-17"});
            else
                parent[ra] = rb;
        }
    }
    std::map<Id, double> allowance;
    for (const core::Connector& c : h.connectors) allowance[c.id] = c.allowance;

    // Walks `seq` from node `start`: the length when every segment continues from the node reached so far, and the
    // node where it ends.
    auto walk = [&](const Id& start, const std::vector<Id>& seq) -> std::optional<std::pair<double, Id>> {
        Id at = start;
        double length = 0;
        for (const Id& sid : seq) {
            const core::Segment* s = core::findById(h.segments, sid);
            if (!s || (s->a != at && s->b != at)) return std::nullopt;
            at = s->a == at ? s->b : s->a;
            length += s->length;
        }
        return std::make_pair(length, at);
    };

    for (const core::Wire& w : h.wires) {
        WireRoute r;
        const Id na = nodeOf(h, w.from), nb = nodeOf(h, w.to);
        if (w.from.isOpen() && w.to.isOpen()) {
            r.problem = "both ends are open";
        } else if (w.from.isOpen() || w.to.isOpen()) {
            // NET-17: a wire with one open end (cut back or left loose in the bundle) runs along its own path from
            // the node of its other end; the open end is where the path stops. Without a path it is in no segment.
            const bool openFrom = w.from.isOpen();
            const Id start = openFrom ? nb : na;
            std::vector<Id> reversed(w.path.rbegin(), w.path.rend());
            if (w.path.empty()) {
                r.problem = "open end and no path along the segments";
                if (!h.segments.empty() && !start.empty())
                    a.issues.push_back({core::Severity::Warning, w.id,
                                        "wire " + w.name + " has an open end and no path along the segments: it is not counted in "
                                        "the bundle diameters; give it the path it runs along",
                                        "NET-17"});
            } else if (start.empty()) {
                r.problem = "an end has no node in the topology";
            } else {
                // The path may be listed in either direction; the route keeps it in order from the "from" end. Walked
                // from the connected end, a path listed from the "from" end is read backwards when "from" is the open one.
                const std::vector<Id>& asListed = openFrom ? reversed : w.path;
                const std::vector<Id>& otherWay = openFrom ? w.path : reversed;
                if (auto ok = walk(start, asListed)) {
                    r.routeLength = ok->first;
                    r.segments = w.path;
                    r.routed = true;
                } else if (auto back = walk(start, otherWay)) {
                    r.routeLength = back->first;
                    r.segments = reversed;
                    r.routed = true;
                } else {
                    r.problem = "the wire's own path is not continuous from its connected end";
                }
            }
        } else if (na.empty() || nb.empty()) {
            r.problem = "an end has no node in the topology";
        } else if (!w.path.empty()) {  // user path: must be a continuous chain from na to nb
            Id at = na;
            bool ok = true;
            for (const Id& sid : w.path) {
                const core::Segment* s = core::findById(h.segments, sid);
                if (!s || (s->a != at && s->b != at)) {
                    ok = false;
                    break;
                }
                at = s->a == at ? s->b : s->a;
                r.routeLength += s->length;
            }
            if (ok && at == nb) {
                r.segments = w.path;
                r.routed = true;
            } else {
                r.routeLength = 0;
                r.problem = "the wire's own path is not continuous between its ends";
            }
        } else if (na == nb) {
            r.routed = true;  // both ends on the same node (e.g. a jumper in one connector)
        } else {  // Dijkstra
            std::map<Id, double> dist;
            std::map<Id, std::pair<Id, Id>> prev;  // node -> (previous node, segment)
            using Q = std::pair<double, Id>;
            std::priority_queue<Q, std::vector<Q>, std::greater<>> q;
            dist[na] = 0;
            q.push({0, na});
            while (!q.empty()) {
                auto [d, n] = q.top();
                q.pop();
                if (d > dist[n]) continue;
                if (n == nb) break;
                for (const Edge& e : adj[n]) {
                    const double nd = d + e.length;
                    auto it = dist.find(e.other);
                    if (it == dist.end() || nd < it->second) {
                        dist[e.other] = nd;
                        prev[e.other] = {n, e.segment};
                        q.push({nd, e.other});
                    }
                }
            }
            if (dist.contains(nb)) {
                for (Id n = nb; n != na; n = prev[n].first) r.segments.insert(r.segments.begin(), prev[n].second);
                r.routeLength = dist[nb];
                r.routed = true;
            } else {
                r.problem = "no path between the nodes of its ends";
            }
        }
        r.length = r.routeLength;
        if (r.routed) {
            if (w.from.kind == core::Endpoint::Kind::Cavity) r.length += allowance[w.from.target];
            if (w.to.kind == core::Endpoint::Kind::Cavity) r.length += allowance[w.to.target];
        }
        if (!r.routed && w.lengthMode == core::LengthMode::Auto && !h.segments.empty())
            a.issues.push_back({core::Severity::Warning, w.id, "wire " + w.name + " cannot be routed: " + r.problem, "NET-18"});
        for (const Id& s : r.segments) a.segments[s].wires.push_back(w.id);
        a.routes[w.id] = std::move(r);
    }

    // Bundle diameters: cables count once, single wires each.
    for (auto& [sid, load] : a.segments) {
        double sumSq = 0;
        int elements = 0;  // loose wires and outermost cables
        std::set<Id> cables;
        for (const Id& wid : load.wires) {
            const core::Wire* w = core::findById(h.wires, wid);
            if (!w) continue;
            ++load.conductors;
            bool est = false;
            if (!w->cable.empty()) {
                // A cable inside another (NET-06) is inside that cable's diameter: count the outermost once.
                const core::Cable* c = core::findById(h.cables, w->cable);
                if (c) c = &core::outermostCable(h, *c);
                if (!cables.insert(c ? c->id : w->cable).second) continue;
                if (c) {
                    const double od = cableOd(h, *c, library, est);
                    sumSq += od * od;
                    ++elements;
                }
            } else {
                const double od = wireOd(h, *w, library, est);
                sumSq += od * od;
                ++elements;
            }
            load.estimated = load.estimated || est;
        }
        // One element (a single wire, or a single cable with its own lay-up in its diameter) has no packing factor.
        load.diameter = sumSq > 0 ? (elements == 1 ? std::sqrt(sumSq) : kBundleFactor * std::sqrt(sumSq)) : 0.0;
    }
    return a;
}

// ---- edits -----------------------------------------------------------------------------------------------------

core::CommandList syncLengthCommands(const core::Harness& h) {
    core::CommandList cmds;
    const Analysis a = analyze(h);
    for (const core::Wire& w : h.wires) {
        if (w.lengthMode != core::LengthMode::Auto) continue;
        const WireRoute& r = a.routes.at(w.id);
        if (!r.routed) continue;
        const double len = std::round(r.length * 10.0) / 10.0;
        if (std::fabs(len - w.length) < 1e-9) continue;
        core::Wire n = w;
        n.length = len;
        cmds.push_back(core::makeUpdate(std::move(n)));
    }
    return cmds;
}

namespace {

// Runs `cmds` and the length update as one undo step.
void executeWithSync(core::HarnessDocument& doc, std::string text, core::CommandList cmds) {
    doc.beginGroup(text);
    doc.execute(text, std::move(cmds));
    doc.execute("Update lengths", syncLengthCommands(doc.harness()));
    doc.endGroup();
}

std::string nextNodeName(const core::Harness& h) {
    return core::ops::nextName(h, core::EntityKind::Node, "N");
}

}  // namespace

std::size_t ensureTerminationNodes(core::HarnessDocument& doc) {
    const core::Harness& h = doc.harness();
    std::set<Id> have;
    for (const core::Node& n : h.nodes) have.insert(n.ref);
    core::CommandList cmds;
    core::Harness scratch = h;  // for unique node names
    // Added to an existing layout: in a column to the right of it, where they are easy to find and connect.
    std::optional<core::Point2> column;
    if (!h.nodes.empty()) {
        const Flat f = flatten(h);
        double maxX = -1e300, minY = 1e300;
        for (const auto& [id, p] : f.pos) maxX = std::max(maxX, p.x), minY = std::min(minY, p.y);
        if (!f.pos.empty()) column = core::Point2{std::round(maxX) + 150.0, std::round(minY)};
    }
    auto add = [&](core::NodeKind kind, const Id& ref, const std::optional<core::Point2>& diagram) {
        if (have.contains(ref)) return;
        core::Node n;
        n.id = core::newUuid();
        n.name = nextNodeName(scratch);
        n.kind = kind;
        n.ref = ref;
        // The netlist diagram is in drawing units; it is a reasonable first sketch of the layout.
        if (column) {
            n.position = *column;
            column->y += 60.0;
        } else if (diagram) {
            n.position = core::Point2{diagram->x, diagram->y};
        } else {
            n.position = core::Point2{static_cast<double>(scratch.nodes.size()) * 100.0, 0.0};
        }
        scratch.nodes.push_back(n);
        cmds.push_back(core::makeAdd(std::move(n)));
    };
    for (const core::Connector& c : h.connectors) add(core::NodeKind::Connector, c.id, c.diagram);
    for (const core::Splice& s : h.splices) add(core::NodeKind::Splice, s.id, s.diagram);
    for (const core::Terminal& t : h.terminals) add(core::NodeKind::Terminal, t.id, t.diagram);
    for (const core::Component& c : h.components) add(core::NodeKind::Component, c.id, c.diagram);
    const std::size_t n = cmds.size();
    if (n) executeWithSync(doc, "Create topology nodes", std::move(cmds));
    return n;
}

core::Id addBranchPoint(core::HarnessDocument& doc, core::Point2 position) {
    core::Node n;
    n.id = core::newUuid();
    n.name = nextNodeName(doc.harness());
    n.kind = core::NodeKind::Branch;
    n.position = position;
    const Id id = n.id;
    core::CommandList cmds;
    cmds.push_back(core::makeAdd(std::move(n)));
    doc.execute("Add branch point", std::move(cmds));
    return id;
}

core::Result<core::Id> addSegment(core::HarnessDocument& doc, const Id& a, const Id& b, double length, bool fixed) {
    const core::Harness& h = doc.harness();
    if (a == b) return core::fail(core::ErrorCode::InvalidFormat, "a segment needs two different nodes");
    if (!core::findById(h.nodes, a) || !core::findById(h.nodes, b)) return core::fail(core::ErrorCode::NotFound, "node not found");
    for (const core::Segment& s : h.segments)
        if ((s.a == a && s.b == b) || (s.a == b && s.b == a))
            return core::fail(core::ErrorCode::InvalidFormat, "these nodes are already joined by segment " + s.name);
    if (!std::isfinite(length) || length < 0) return core::fail(core::ErrorCode::InvalidFormat, "invalid length");
    core::Segment s;
    s.id = core::newUuid();
    s.name = core::ops::nextName(h, core::EntityKind::Segment, "B");
    s.a = a;
    s.b = b;
    s.length = length;
    s.fixed = fixed;
    const Id id = s.id;
    core::CommandList cmds;
    cmds.push_back(core::makeAdd(std::move(s)));
    executeWithSync(doc, "Add segment", std::move(cmds));
    return id;
}

core::Result<void> updateSegment(core::HarnessDocument& doc, const core::Segment& s) {
    const core::Segment* cur = core::findById(doc.harness().segments, s.id);
    if (!cur) return core::fail(core::ErrorCode::NotFound, "segment not found");
    if (cur->a != s.a || cur->b != s.b) return core::fail(core::ErrorCode::Unsupported, "the ends of a segment cannot change");
    if (!std::isfinite(s.length) || s.length < 0) return core::fail(core::ErrorCode::InvalidFormat, "invalid length");
    if (*cur == s) return {};
    core::CommandList cmds;
    cmds.push_back(core::makeUpdate(s));
    executeWithSync(doc, "Edit segment", std::move(cmds));
    return {};
}

namespace {

core::Result<void> checkCovering(const core::Harness& h, const core::Covering& c) {
    const core::Segment* s = core::findById(h.segments, c.segment);
    if (!s) return core::fail(core::ErrorCode::NotFound, "segment not found");
    if (!std::isfinite(c.start) || !std::isfinite(c.end) || c.start < 0 || c.end <= c.start)
        return core::fail(core::ErrorCode::InvalidFormat, "a covering needs 0 <= start < end");
    if (c.end > s->length + 1e-6)
        return core::fail(core::ErrorCode::InvalidFormat, "the covering ends beyond segment " + s->name + " (" + std::to_string(std::lround(s->length)) + " mm)");
    return {};
}

double partMax(const lib::Part& p) {
    return p.attributes.num(p.kind == lib::PartKind::Covering ? "id_max_mm" : "bundle_max_mm", 0.0);
}
double partMin(const lib::Part& p) {
    return p.attributes.num(p.kind == lib::PartKind::Covering ? "id_min_mm" : "bundle_min_mm", 0.0);
}

core::Result<void> checkTie(const core::Harness& h, const core::Tie& t) {
    const core::Segment* s = core::findById(h.segments, t.segment);
    if (!s) return core::fail(core::ErrorCode::NotFound, "segment not found");
    if (!std::isfinite(t.position) || t.position < 0 || t.position > s->length + 1e-6)
        return core::fail(core::ErrorCode::InvalidFormat,
                          "a tie must be on segment " + s->name + ", between 0 and " + std::to_string(std::lround(s->length)) + " mm");
    return {};
}

}  // namespace

std::optional<BundlePart> bundlePartOf(const lib::Part& p) {
    if (p.kind == lib::PartKind::Consumable)
        return p.attributes.str("consumable_type") == "cable_tie" ? std::optional(BundlePart::Tie) : std::nullopt;
    if (p.kind == lib::PartKind::Accessory) {
        const std::string a = p.attributes.str("routing_aid");
        if (a == "clamp") return BundlePart::Clamp;
        if (a == "tie_base") return BundlePart::TieBase;
        if (a == "grommet") return BundlePart::Grommet;
        return std::nullopt;
    }
    if (p.kind != lib::PartKind::Covering) return std::nullopt;
    const std::string t = p.attributes.str("covering_type");
    if (t == "heat_shrink") return BundlePart::HeatShrink;
    if (t == "braid") return BundlePart::Braid;
    if (t == "tube") return BundlePart::Tube;
    if (t == "tape") return BundlePart::Tape;
    return BundlePart::OtherCovering;
}

std::vector<const lib::Part*> bundleParts(const lib::Library& library, BundlePart type) {
    std::vector<const lib::Part*> out;
    for (const lib::Part& p : library.records())
        if (bundlePartOf(p) == type) out.push_back(&p);
    std::stable_sort(out.begin(), out.end(), [](const lib::Part* a, const lib::Part* b) { return partMax(*a) < partMax(*b); });
    return out;
}

const lib::Part* suggestBundlePart(const lib::Library& library, BundlePart type, double diameter) {
    const std::vector<const lib::Part*> parts = bundleParts(library, type);
    if (parts.empty()) return nullptr;
    if (!(diameter > 0) || !std::isfinite(diameter)) return parts.size() == 1 ? parts.front() : nullptr;
    const lib::Part* over = nullptr;
    for (const lib::Part* p : parts) {
        const double mx = partMax(*p), mn = partMin(*p);
        if (mx > 0 && mx < diameter) continue;
        if (mn <= diameter) return p;  // fits over and closes on it: the smallest such
        if (!over) over = p;
    }
    return over;
}

core::Result<core::Id> addTie(core::HarnessDocument& doc, const Id& segment, double position, const core::PartRef& part) {
    core::Tie t;
    t.id = core::newUuid();
    t.segment = segment;
    t.position = position;
    t.part = part;
    if (auto r = checkTie(doc.harness(), t); !r) return std::unexpected(r.error());
    const Id id = t.id;
    core::CommandList cmds;
    cmds.push_back(core::makeAdd(std::move(t)));
    doc.execute("Add tie", std::move(cmds));
    return id;
}

core::Result<void> updateTie(core::HarnessDocument& doc, const core::Tie& t) {
    const core::Tie* cur = core::findById(doc.harness().ties, t.id);
    if (!cur) return core::fail(core::ErrorCode::NotFound, "tie not found");
    if (auto r = checkTie(doc.harness(), t); !r) return r;
    if (*cur == t) return {};
    core::CommandList cmds;
    cmds.push_back(core::makeUpdate(t));
    doc.execute("Edit tie", std::move(cmds));
    return {};
}

core::Result<core::Id> addCovering(core::HarnessDocument& doc, const Id& segment, const core::PartRef& part, std::optional<double> start,
                                   std::optional<double> end) {
    const core::Segment* s = core::findById(doc.harness().segments, segment);
    if (!s) return core::fail(core::ErrorCode::NotFound, "segment not found");
    core::Covering c;
    c.id = core::newUuid();
    c.segment = segment;
    c.part = part;
    c.start = start.value_or(0.0);
    c.end = end.value_or(s->length);
    if (auto r = checkCovering(doc.harness(), c); !r) return std::unexpected(r.error());
    const Id id = c.id;
    core::CommandList cmds;
    cmds.push_back(core::makeAdd(std::move(c)));
    doc.execute("Add covering", std::move(cmds));
    return id;
}

core::Result<void> updateCovering(core::HarnessDocument& doc, const core::Covering& c) {
    const core::Covering* cur = core::findById(doc.harness().coverings, c.id);
    if (!cur) return core::fail(core::ErrorCode::NotFound, "covering not found");
    if (auto r = checkCovering(doc.harness(), c); !r) return r;
    if (*cur == c) return {};
    core::CommandList cmds;
    cmds.push_back(core::makeUpdate(c));
    doc.execute("Edit covering", std::move(cmds));
    return {};
}

core::Result<void> removeTopologyObjects(core::HarnessDocument& doc, const std::vector<Id>& ids) {
    const core::Harness& h = doc.harness();
    std::set<Id> segs, nodes, covers, ties, aids, labels;
    for (const Id& id : ids) {
        if (core::findById(h.segments, id)) segs.insert(id);
        else if (core::findById(h.nodes, id)) nodes.insert(id);
        else if (core::findById(h.coverings, id)) covers.insert(id);
        else if (core::findById(h.ties, id)) ties.insert(id);
        else if (core::findById(h.aids, id)) aids.insert(id);
        else if (core::findById(h.labels, id)) labels.insert(id);
    }
    for (const core::Segment& s : h.segments)  // segments of removed nodes go too
        if (nodes.contains(s.a) || nodes.contains(s.b)) segs.insert(s.id);
    core::CommandList cmds;
    for (const core::Covering& c : h.coverings)
        if (segs.contains(c.segment) || covers.contains(c.id)) cmds.push_back(core::makeRemove<core::Covering>(c.id));
    for (const core::Tie& t : h.ties)
        if (segs.contains(t.segment) || ties.contains(t.id)) cmds.push_back(core::makeRemove<core::Tie>(t.id));
    for (const core::RoutingAid& a : h.aids)
        if (segs.contains(a.segment) || aids.contains(a.id)) cmds.push_back(core::makeRemove<core::RoutingAid>(a.id));
    for (const core::Label& l : h.labels)
        if (segs.contains(l.segment) || labels.contains(l.id)) cmds.push_back(core::makeRemove<core::Label>(l.id));
    for (const core::Wire& w : h.wires) {  // user paths through removed segments are dropped
        bool hit = false;
        for (const Id& s : w.path) hit = hit || segs.contains(s);
        if (!hit) continue;
        core::Wire n = w;
        n.path.clear();
        cmds.push_back(core::makeUpdate(std::move(n)));
    }
    for (const Id& s : segs) cmds.push_back(core::makeRemove<core::Segment>(s));
    for (const Id& n : nodes) cmds.push_back(core::makeRemove<core::Node>(n));
    if (cmds.empty()) return {};
    doc.beginGroup("Delete topology");
    executeWithSync(doc, "Delete topology", std::move(cmds));
    core::ops::dropOrphanWaivers(doc);
    doc.endGroup();
    return {};
}

void moveNodes(core::HarnessDocument& doc, const std::vector<std::pair<Id, core::Point2>>& moves) {
    core::CommandList cmds;
    for (const auto& [id, pos] : moves)
        if (const core::Node* n = core::findById(doc.harness().nodes, id)) {
            core::Node m = *n;
            m.position = pos;
            cmds.push_back(core::makeUpdate(std::move(m)));
        }
    doc.execute("Move nodes", std::move(cmds));  // positions do not change lengths
}

namespace {

// Tree edges of the flattened layout (the segments that close a loop are not part of it).
std::map<Id, std::vector<std::pair<Id, Id>>> treeEdges(const core::Harness& h, const Flat& f) {
    std::map<Id, std::vector<std::pair<Id, Id>>> adj;  // node -> (neighbour, segment)
    const std::set<Id> cut(f.cut.begin(), f.cut.end());
    std::set<std::pair<Id, Id>> seen;
    for (const core::Segment& s : h.segments) {
        if (cut.contains(s.id)) continue;
        const auto pa = f.parent.find(s.a), pb = f.parent.find(s.b);
        const bool tree = (pa != f.parent.end() && pa->second == s.b) || (pb != f.parent.end() && pb->second == s.a);
        if (!tree || !seen.insert(std::minmax(s.a, s.b)).second) continue;
        adj[s.a].push_back({s.b, s.id});
        adj[s.b].push_back({s.a, s.id});
    }
    return adj;
}

// Nodes reachable from `start` without stepping onto `blocked`.
std::vector<Id> sideOf(const std::map<Id, std::vector<std::pair<Id, Id>>>& adj, const Id& start, const Id& blocked) {
    std::vector<Id> out{start}, stack{start};
    std::set<Id> seen{start, blocked};
    while (!stack.empty()) {
        const Id n = stack.back();
        stack.pop_back();
        const auto it = adj.find(n);
        if (it == adj.end()) continue;
        for (const auto& [m, seg] : it->second)
            if (seen.insert(m).second) {
                out.push_back(m);
                stack.push_back(m);
            }
    }
    return out;
}

}  // namespace

DragSide dragSide(const core::Harness& h, const Flat& f, const Id& node, const std::set<Id>& moving) {
    const auto adj = treeEdges(h, f);
    DragSide r;
    r.nodes = {node};
    const auto it = adj.find(node);
    if (it == adj.end()) return r;
    const auto parent = f.parent.find(node);
    std::size_t best = 0;
    for (const auto& [nb, seg] : it->second) {
        if (moving.contains(nb)) continue;
        const std::size_t size = sideOf(adj, nb, node).size();
        const bool isParent = parent != f.parent.end() && parent->second == nb;
        if (size > best || (size == best && isParent)) {
            best = size;
            r.anchor = nb;
            r.segment = seg;
        }
    }
    if (!r.anchor.empty()) r.nodes = sideOf(adj, node, r.anchor);
    return r;
}

core::Point2 dragTarget(const core::Harness& h, const std::map<Id, core::Point2>& pos, const DragSide& side, const Id& node,
                        core::Point2 target, bool stretchFree, double* length) {
    const core::Segment* s = side.segment.empty() ? nullptr : core::findById(h.segments, side.segment);
    const auto pa = pos.find(side.anchor), pn = pos.find(node);
    if (!s || pa == pos.end() || pn == pos.end()) return target;
    const core::Point2 a = pa->second;
    double dx = target.x - a.x, dy = target.y - a.y;
    double d = std::hypot(dx, dy);
    double len = s->length;
    if (!s->fixed && stretchFree) len = std::max(1.0, std::round(d));  // a free length follows the drawing, to 1 mm
    if (d < 1e-9) {  // dropped on the anchor: keep the direction
        dx = pn->second.x - a.x;
        dy = pn->second.y - a.y;
        d = std::hypot(dx, dy);
        if (d < 1e-9) dx = d = 1;
    }
    if (length) *length = len;
    return {a.x + dx / d * len, a.y + dy / d * len};
}

void dragNodes(core::HarnessDocument& doc, const std::vector<std::pair<Id, core::Point2>>& moves, bool stretchFree) {
    const core::Harness& h = doc.harness();
    const Flat f = flatten(h);
    std::map<Id, core::Point2> pos = f.pos;  // store what is shown
    std::set<Id> moving, done;
    for (const auto& [id, p] : moves) moving.insert(id);
    std::map<Id, double> lengths;  // free segments stretched by the drag
    for (const auto& [id, target] : moves) {
        if (done.contains(id) || !f.pos.contains(id)) continue;
        // The side away from the anchor moves rigidly; the anchor segment turns (fixed length) or stretches (free).
        const DragSide side = dragSide(h, f, id, moving);
        core::Point2 np = target;
        if (const core::Segment* s = core::findById(h.segments, side.segment)) {
            double len = s->length;
            np = dragTarget(h, pos, side, id, target, stretchFree, &len);
            if (std::fabs(len - s->length) > 1e-9) lengths[s->id] = len;
        }
        const double dx = np.x - pos[id].x, dy = np.y - pos[id].y;
        for (const Id& n : side.nodes) {
            if (!done.insert(n).second) continue;
            pos[n].x += dx;
            pos[n].y += dy;
        }
    }
    core::CommandList cmds;
    for (const core::Node& n : h.nodes) {
        auto it = pos.find(n.id);
        if (it == pos.end()) continue;
        const core::Point2 p{std::round(it->second.x * 10) / 10, std::round(it->second.y * 10) / 10};
        if (n.position && n.position->x == p.x && n.position->y == p.y) continue;
        core::Node m = n;
        m.position = p;
        cmds.push_back(core::makeUpdate(std::move(m)));
    }
    for (const auto& [id, len] : lengths) {
        core::Segment s = *core::findById(h.segments, id);
        s.length = len;
        cmds.push_back(core::makeUpdate(std::move(s)));
    }
    if (lengths.empty()) doc.execute("Move nodes", std::move(cmds));  // positions alone do not change lengths
    else executeWithSync(doc, "Move nodes", std::move(cmds));
}

core::Result<void> setSegmentsFixed(core::HarnessDocument& doc, const std::vector<Id>& segments, bool fixed) {
    core::CommandList cmds;
    for (const Id& id : segments) {
        const core::Segment* s = core::findById(doc.harness().segments, id);
        if (!s) return core::fail(core::ErrorCode::NotFound, "segment not found");
        if (s->fixed == fixed) continue;
        core::Segment n = *s;
        n.fixed = fixed;
        cmds.push_back(core::makeUpdate(std::move(n)));
    }
    doc.execute(fixed ? "Fix segment lengths" : "Free segment lengths", std::move(cmds));
    return {};
}

core::Result<void> setAllowance(core::HarnessDocument& doc, const Id& connector, double mm) {
    const core::Connector* c = core::findById(doc.harness().connectors, connector);
    if (!c) return core::fail(core::ErrorCode::NotFound, "connector not found");
    if (!std::isfinite(mm) || mm < 0 || mm > 10000) return core::fail(core::ErrorCode::InvalidFormat, "invalid allowance");
    core::Connector n = *c;
    n.allowance = mm;
    core::CommandList cmds;
    cmds.push_back(core::makeUpdate(std::move(n)));
    executeWithSync(doc, "Edit allowance", std::move(cmds));
    return {};
}

void setAllWireLengthMode(core::HarnessDocument& doc, core::LengthMode mode) {
    core::CommandList cmds;
    for (const core::Wire& w : doc.harness().wires)
        if (w.lengthMode != mode) {
            core::Wire n = w;
            n.lengthMode = mode;
            cmds.push_back(core::makeUpdate(std::move(n)));
        }
    executeWithSync(doc, mode == core::LengthMode::Auto ? "Lengths from topology" : "Fixed lengths", std::move(cmds));
}

}  // namespace lvd::layout
