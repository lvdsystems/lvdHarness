// SPDX-License-Identifier: Apache-2.0
#include "checks/checks.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <map>
#include <numbers>
#include <optional>
#include <set>
#include <string>
#include <string_view>

#include "core/harness_io.h"
#include "core/naming.h"
#include "layout/layout.h"
#include "lib/flat_cable.h"
#include "route3d/harness3d.h"

namespace lvd::checks {

namespace {

using core::Issue;
using core::Severity;

std::string fmtAwg(double v) {
    const double r = std::round(v);
    return std::fabs(v - r) < 1e-9 ? std::to_string(static_cast<long long>(r)) : std::to_string(v);
}

// Accepted AWG range from a part's attributes.awg = [a, b].
std::optional<std::pair<double, double>> awgRange(const core::Json& attributes) {
    const core::Json* a = attributes.find("awg");
    if (!a || !a->isArray() || a->items().size() != 2 || !a->items()[0].isNumber() || !a->items()[1].isNumber())
        return std::nullopt;
    const double x = a->items()[0].num(), y = a->items()[1].num();
    return std::make_pair(std::min(x, y), std::max(x, y));
}

class Runner {
public:
    Runner(const core::Harness& h, const lib::Library& l, std::vector<Issue>& out) : m_h(h), m_lib(l), m_out(out) {}

    void add(Severity s, const core::Id& id, std::string msg, std::string code) {
        m_out.push_back({s, id, std::move(msg), std::move(code)});
    }

    // Cached resolution; reports each unresolved part number once.
    const lib::Part* part(const core::PartRef& ref, const core::Id& owner, const std::string& what) {
        if (ref.empty()) return nullptr;
        const std::string key = ref.library + "\n" + ref.mpn;
        auto it = m_parts.find(key);
        if (it == m_parts.end()) {
            auto r = m_lib.resolve(ref);
            it = m_parts.emplace(key, r ? std::optional<lib::Part>(std::move(*r)) : std::nullopt).first;
            if (!r)
                add(r.error().code == core::ErrorCode::NotFound ? Severity::Warning : Severity::Error, owner,
                    what + ": " + r.error().message, "LIB-02");
        }
        if (!it->second) return nullptr;
        // CHK-10: part status from the company library, once per part and object.
        const std::string status = it->second->attributes.str("status");
        const bool generic = it->second->attributes.boolean("generic", false);  // LIB-09: a placeholder part
        if ((!status.empty() || generic) && m_statusSeen.insert(key + "\n" + owner).second) {
            if (generic)
                add(Severity::Warning, owner, what + ": " + ref.mpn + " is a generic part; choose the real part before release",
                    "CHK-10");
            if (status == "obsolete")
                add(Severity::Error, owner, what + ": part " + ref.mpn + " is obsolete", "CHK-10");
            else if (status == "nfnd" || status == "not_approved" || status == "restricted")
                add(Severity::Warning, owner, what + ": part " + ref.mpn + " has status " + status, "CHK-10");
        }
        return &*it->second;
    }

    // CHK-07: a bend of a 3D path tighter than the minimum bend radius of the segment (R3D-05). Bends only exist
    // where a segment has control points, so a harness without 3D routing gives nothing here.
    void checkBends() {
        bool any = false;
        for (const core::Segment& s : m_h.segments) any = any || !s.path3d.empty();
        for (const core::Node& n : m_h.nodes) any = any || n.axis3d.has_value() || n.position3d.has_value();
        if (!any) return;
        const layout::Analysis an = layout::analyze(m_h, &m_lib);
        const route3d::Placement p = route3d::place(m_h, an, &m_lib);
        auto mm = [](double v) {
            char buf[32];
            std::snprintf(buf, sizeof buf, "%.0f", v);
            return std::string(buf);
        };
        for (const core::Segment& s : m_h.segments) {
            const auto bent = p.bent.find(s.id);
            if (bent == p.bent.end() || bent->second.tight.empty()) continue;
            const layout::BendRadius need = layout::minBendRadius(m_h, s.id, an, &m_lib);
            for (const route3d::TightBend& t : bent->second.tight) {
                const core::Node* behind = t.node.empty() ? nullptr : core::findById(m_h.nodes, t.node);
                const std::string where = behind ? "behind connector node " + behind->name : "at point " + std::to_string(t.point + 1);
                const std::string advice = behind ? "move the first control point further from the connector, or turn its rear axis towards it"
                                                  : "move the point or the runs next to it further away";
                add(need.estimated ? Severity::Warning : Severity::Error, s.id,
                    "segment " + s.name + " bends at a radius of " + mm(t.radius) + " mm " + where + "; the minimum is " +
                        mm(bent->second.radius) + " mm" +
                        (need.governing.empty() ? std::string() : " (" + need.governing + (need.estimated ? ", estimated" : "") + ")") +
                        ": " + advice,
                    "CHK-07");
            }
        }
        // Corners with no room for a bend at all: at a node joining just two segments (the bundle goes straight
        // through it). Behind a connector the bundle leaves along the rear axis and bends there (R3D-11, above).
        auto direction = [&](const core::Segment& s, const core::Id& node) -> std::optional<core::Point3> {
            if (!p.placed.at(s.a) || !p.placed.at(s.b)) return std::nullopt;
            const auto& pts = p.path.at(s.id);
            const core::Point3 at = s.a == node ? pts.front() : pts.back(), next = s.a == node ? pts[1] : pts[pts.size() - 2];
            const core::Point3 d{next.x - at.x, next.y - at.y, next.z - at.z};
            const double l = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
            if (l < 1e-6) return std::nullopt;
            return core::Point3{d.x / l, d.y / l, d.z / l};
        };
        auto firstRun = [&](const core::Segment& s, const core::Id& node) {
            const auto& pts = p.path.at(s.id);
            const core::Point3 at = s.a == node ? pts.front() : pts.back(), next = s.a == node ? pts[1] : pts[pts.size() - 2];
            return std::sqrt((next.x - at.x) * (next.x - at.x) + (next.y - at.y) * (next.y - at.y) + (next.z - at.z) * (next.z - at.z));
        };
        auto degrees = [](const core::Point3& u, const core::Point3& v) {
            return std::acos(std::clamp(u.x * v.x + u.y * v.y + u.z * v.z, -1.0, 1.0)) * 180.0 / std::numbers::pi;
        };
        constexpr double kCornerDeg = 2.0;
        for (const core::Node& n : m_h.nodes) {
            if (!p.placed.contains(n.id) || !p.placed.at(n.id)) continue;
            std::vector<const core::Segment*> at;
            for (const core::Segment& s : m_h.segments)
                if (s.a == n.id || s.b == n.id) at.push_back(&s);
            if (n.kind != core::NodeKind::Connector && at.size() == 2) {
                const auto d1 = direction(*at[0], n.id), d2 = direction(*at[1], n.id);
                if (!d1 || !d2) continue;
                // The bundle can bend through the node over the runs either side when they are at least
                // R tan(turn / 2) long (a polyline approximating a curve); otherwise the corner is too tight.
                if (const double turn = 180.0 - degrees(*d1, *d2); turn > kCornerDeg) {
                    const layout::BendRadius need = layout::minBendRadius(m_h, at[0]->id, an, &m_lib);
                    const double radius = std::max(need.radius, layout::minBendRadius(m_h, at[1]->id, an, &m_lib).radius);
                    const double room = std::min(firstRun(*at[0], n.id), firstRun(*at[1], n.id)) / 2;
                    if (room >= radius * std::tan(turn / 2 * std::numbers::pi / 180.0)) continue;
                    add(need.estimated ? Severity::Warning : Severity::Error, n.id,
                        "segments " + at[0]->name + " and " + at[1]->name + " meet at node " + n.name + " with a corner of " + mm(turn) +
                            " degrees and runs too short to bend through it: turn the bundle with control points on the segments instead",
                        "CHK-07");
                }
            }
        }
    }

    // CHK-06 in 3D (R3D-07): the bundle at a routing aid against the range of its part; an aid the path no longer
    // goes through.
    void checkAids() {
        if (m_h.aids.empty()) return;
        const layout::Analysis an = layout::analyze(m_h, &m_lib);
        const route3d::Placement p = route3d::place(m_h, an, &m_lib);
        auto mm = [](double v) {
            char buf[32];
            std::snprintf(buf, sizeof buf, "%.1f", v);
            return std::string(buf);
        };
        for (const core::RoutingAid& a : m_h.aids) {
            const core::Segment* s = core::findById(m_h.segments, a.segment);
            if (!s) continue;
            const std::string name = (a.part.mpn.empty() ? std::string("routing aid") : a.part.mpn) + " on segment " + s->name;
            if (const double off = route3d::aidOffPath(m_h, p, a); off > 1.0)
                add(Severity::Warning, a.id, name + " is " + mm(off) + " mm away from the path: move a control point onto it", "CHK-06");
            const auto load = an.segments.find(s->id);
            if (load == an.segments.end() || load->second.diameter <= 0 || a.part.empty()) continue;
            auto part = m_lib.resolve(a.part);
            if (!part) continue;
            const double d = load->second.diameter, hi = part->attributes.num("bundle_max_mm", 0.0), lo = part->attributes.num("bundle_min_mm", 0.0);
            const Severity sev = load->second.estimated ? Severity::Warning : Severity::Error;
            if (hi > 0 && d > hi)
                add(sev, a.id, name + ": the bundle (" + mm(d) + " mm" + (load->second.estimated ? ", estimated" : "") + ") is larger than " + mm(hi) + " mm", "CHK-06");
            else if (lo > 0 && d < lo)
                add(Severity::Warning, a.id, name + ": the bundle (" + mm(d) + " mm) is smaller than " + mm(lo) + " mm: it will not be held", "CHK-06");
        }
    }

    // CHK-12: a backshell against the connector it is on: the family and shell size it is made for (attributes
    // `for_family`, `shell`), and one backshell per connector.
    void checkBackshells() {
        for (const core::Connector& c : m_h.connectors) {
            std::vector<const lib::Part*> hoods;
            for (const core::PartRef& a : c.accessories)
                if (const lib::Part* p = part(a, c.id, "connector " + c.refdes + " accessory"); p && p->kind == lib::PartKind::Backshell)
                    hoods.push_back(p);
            if (hoods.empty()) continue;
            if (hoods.size() > 1)
                add(Severity::Warning, c.id, "connector " + c.refdes + " has " + std::to_string(hoods.size()) + " backshells", "CHK-12");
            const lib::Part* cp = part(c.part, c.id, "connector " + c.refdes);
            if (!cp) continue;
            const std::string shell = cp->connector ? cp->connector->shell : std::string();
            for (const lib::Part* hood : hoods) {
                const std::string family = hood->attributes.str("for_family"), size = hood->attributes.str("shell");
                if (!family.empty() && !cp->family.empty() && family != cp->family)
                    add(Severity::Error, c.id,
                        "backshell " + hood->mpn + " is for " + family + " connectors; " + c.refdes + " (" + cp->mpn + ") is " + cp->family,
                        "CHK-12");
                else if (!size.empty() && !shell.empty() && size != shell)
                    add(Severity::Error, c.id,
                        "backshell " + hood->mpn + " is for shell " + size + "; " + c.refdes + " (" + cp->mpn + ") has shell " + shell,
                        "CHK-12");
            }
        }
    }

    // CHK-13: a flat cable against its connectors: the cable pitch the connector takes, the conductor count against
    // its positions, the conductor map (each conductor on the cavity the map gives, so that conductor 1 is on the
    // marked side at every connector), and a part that is a flat cable.
    void checkFlatCables() {
        auto mm = [](double v) {
            char buf[32];
            std::snprintf(buf, sizeof buf, "%.3g", v);
            return std::string(buf);
        };
        for (const core::Cable& c : m_h.cables) {
            if (c.kind != core::CableKind::Flat || c.stops.size() < 2 || c.cores.empty() || c.cores.size() % (c.stops.size() - 1) != 0) continue;
            const lib::Part* cp = part(c.part, c.id, "cable " + c.name);
            if (cp && !lib::isFlatCable(*cp))
                add(Severity::Error, c.id, "flat cable " + c.name + ": part " + cp->mpn + " is not a flat cable", "CHK-13");
            const double pitch = cp ? cp->attributes.num("pitch_mm", 0.0) : 0.0;
            const std::size_t n = c.cores.size() / (c.stops.size() - 1);
            for (std::size_t s = 0; s < c.stops.size(); ++s) {
                const core::Connector* k = core::findById(m_h.connectors, c.stops[s]);
                if (!k) continue;
                const lib::Part* kp = part(k->part, k->id, "connector " + k->refdes);
                if (!kp) continue;
                const double takes = kp->attributes.num("cable_pitch_mm", 0.0);
                if (pitch > 0 && takes > 0 && std::fabs(pitch - takes) > 0.01)
                    add(Severity::Error, c.id, "flat cable " + c.name + " has a " + mm(pitch) + " mm pitch; " + k->refdes + " (" + kp->mpn +
                                                   ") takes " + mm(takes) + " mm", "CHK-13");
                const std::vector<std::string> map = lib::conductorMap(*kp);
                if (map.empty()) {
                    add(Severity::Error, c.id, "flat cable " + c.name + " is on " + k->refdes + " (" + kp->mpn + "), which is not a flat cable connector",
                        "CHK-13");
                    continue;
                }
                if (map.size() > n)
                    add(Severity::Warning, c.id, "flat cable " + c.name + " (" + std::to_string(n) + " conductors) uses " + std::to_string(n) + " of the " +
                                                     std::to_string(map.size()) + " positions of " + k->refdes, "CHK-13");
                // The conductor on each cavity, from the spans that end or start at this stop.
                for (std::size_t i = 0; i < n && i < map.size(); ++i) {
                    const core::Wire* w = nullptr;
                    if (s > 0) w = core::findById(m_h.wires, c.cores[(s - 1) * n + i]);
                    const bool atTo = w != nullptr;
                    if (!w) w = core::findById(m_h.wires, c.cores[s * n + i]);
                    if (!w) continue;
                    const core::Endpoint& e = atTo ? w->to : w->from;
                    if (e.cavity != map[i]) {
                        add(Severity::Error, c.id, "flat cable " + c.name + ": conductor " + std::to_string(i + 1) + " is on " + k->refdes + "." + e.cavity +
                                                       "; the connector puts it on " + map[i] + " (pin 1 side reversed?)", "CHK-13");
                        break;
                    }
                }
            }
        }
    }

    // CHK-06: bundle diameter against backshell entries and covering sizes.
    void checkDiameters() {
        if (m_h.segments.empty()) return;
        const layout::Analysis an = layout::analyze(m_h, &m_lib);
        auto mm = [](double v) {
            char buf[32];
            std::snprintf(buf, sizeof buf, "%.1f", v);
            return std::string(buf);
        };
        for (const core::Connector& c : m_h.connectors) {
            core::Id node;
            for (const core::Node& n : m_h.nodes)
                if (n.ref == c.id) node = n.id;
            if (node.empty()) continue;
            const layout::SegmentLoad* load = nullptr;
            for (const core::Segment& s : m_h.segments)
                if (s.a == node || s.b == node) {
                    if (auto it = an.segments.find(s.id); it != an.segments.end()) load = &it->second;
                    break;
                }
            if (!load || load->diameter <= 0) continue;
            for (const core::PartRef& a : c.accessories) {
                const lib::Part* p = part(a, c.id, "connector " + c.refdes + " accessory");
                if (!p) continue;
                const double entry = p->attributes.num("cable_entry_mm", 0.0);
                const double entryMin = p->attributes.num("cable_entry_min_mm", 0.0);
                if (entry > 0 && load->diameter > entry)
                    add(load->estimated ? Severity::Warning : Severity::Error, c.id,
                        "bundle at " + c.refdes + " (" + mm(load->diameter) + " mm" + (load->estimated ? ", estimated" : "") +
                            ") is larger than the cable entry of " + p->mpn + " (" + mm(entry) + " mm)",
                        "CHK-06");
                else if (entryMin > 0 && load->diameter < entryMin)
                    add(Severity::Warning, c.id,
                        "bundle at " + c.refdes + " (" + mm(load->diameter) + " mm" + (load->estimated ? ", estimated" : "") +
                            ") is smaller than the cable clamp of " + p->mpn + " (" + mm(entryMin) +
                            " mm): it will not be held; build it up with a sleeve or choose a smaller entry",
                        "CHK-06");
            }
        }
        // Coverings on one segment are applied in file order: an earlier covering that overlaps a later one lies under
        // it and adds twice its wall ("wall_mm") to the diameter the later one must take (NET-19 nesting).
        for (std::size_t ci = 0; ci < m_h.coverings.size(); ++ci) {
            const core::Covering& cv = m_h.coverings[ci];
            const lib::Part* p = part(cv.part, cv.id, "covering");
            const core::Segment* s = core::findById(m_h.segments, cv.segment);
            const auto it = s ? an.segments.find(s->id) : an.segments.end();
            if (!p || it == an.segments.end() || it->second.diameter <= 0) continue;
            double d = it->second.diameter;
            std::string under;
            for (std::size_t k = 0; k < ci; ++k) {
                const core::Covering& inner = m_h.coverings[k];
                if (inner.segment != cv.segment || inner.end <= cv.start || inner.start >= cv.end) continue;
                const lib::Part* ip = part(inner.part, inner.id, "covering");
                const double wall = ip ? ip->attributes.num("wall_mm", 0.0) : 0.0;
                if (wall <= 0) continue;
                d += 2 * wall;
                under += (under.empty() ? " over " : ", ") + ip->mpn;
            }
            const double idMax = p->attributes.num("id_max_mm", 0.0), idMin = p->attributes.num("id_min_mm", 0.0);
            const std::string what = "bundle on " + s->name + under + " (" + mm(d) + " mm" + (it->second.estimated ? ", estimated" : "") + ")";
            if (idMax > 0 && d > idMax)
                add(it->second.estimated ? Severity::Warning : Severity::Error, cv.id,
                    what + " does not fit in " + p->mpn + " (max " + mm(idMax) + " mm)", "CHK-06");
            else if (idMin > 0 && d < idMin)
                add(Severity::Warning, cv.id, what + " is thinner than " + p->mpn + " shrinks to (" + mm(idMin) + " mm): it will be loose",
                    "CHK-06");
        }
    }

    // CHK-05: a harness connector against the unit connector it mates with.
    void checkMate(const core::Connector& c, const core::UnitConnector& u, const core::Unit& unit) {
        const lib::Part* hp = part(c.part, c.id, "connector " + c.refdes);
        const lib::Part* up = part(u.part, c.id, "mate " + unit.refdes + "." + u.refdes + " of " + c.refdes);
        if (!hp || !up) return;
        const std::string pair = c.refdes + " (" + hp->mpn + ") and " + unit.refdes + "." + u.refdes + " (" + up->mpn + ")";
        for (const MateProblem& m : mateProblems(*hp, *up)) add(m.severity, c.id, pair + " " + m.text, "CHK-05");
    }

    void checkSignals(const core::Connector& c, const core::UnitConnector& u, const core::Unit& unit) {
        for (const std::string& m : signalProblems(m_h, c, u, unit.refdes)) add(Severity::Warning, c.id, m, "CHK-05");
    }

    // CHK-11: issues covered by a waiver carry its reason.
    void applyWaivers() {
        for (Issue& i : m_out) {
            if (i.code.empty() || i.object.empty()) continue;
            for (const core::Waiver& w : m_h.waivers)
                if (w.object == i.object && w.check == i.code) i.waived = w.reason;
        }
    }

    void run(const core::Project* project) {
        for (Issue& i : core::validate(m_h)) m_out.push_back(std::move(i));

        // Which wires end in which cavity.
        std::map<std::pair<core::Id, std::string>, std::vector<const core::Wire*>> inCavity;
        for (const core::Wire& w : m_h.wires)
            for (const core::Endpoint* e : {&w.from, &w.to})
                if (e->kind == core::Endpoint::Kind::Cavity) inCavity[{e->target, e->cavity}].push_back(&w);
        for (const core::Cable& c : m_h.cables)
            if (c.kind == core::CableKind::Flat && c.stops.size() >= 2 && !c.cores.empty() && c.cores.size() % (c.stops.size() - 1) == 0) {
                const std::size_t n = c.cores.size() / (c.stops.size() - 1);
                for (std::size_t i = 0; i < c.cores.size(); ++i) m_flatConductor[c.cores[i]] = c.id + "\n" + std::to_string(i % n);
            }
        std::map<std::pair<core::Id, std::string>, int> drains;
        for (const core::Cable& c : m_h.cables)
            if (c.shield.present)
                for (const core::ShieldEnd* e : {&c.shield.a, &c.shield.b})
                    if (e->to.kind == core::Endpoint::Kind::Cavity) ++drains[{e->to.target, e->to.cavity}];

        for (const core::Wire& w : m_h.wires) {
            part(w.part, w.id, "wire " + w.name);
            if (w.from.isOpen() != w.to.isOpen())
                add(Severity::Warning, w.id, "wire " + w.name + " has an open end", "CHK-08");
            if (w.length <= 0 && !(w.from.isOpen() && w.to.isOpen()))
                add(Severity::Warning, w.id, "wire " + w.name + " has no length", "CHK-08");
            // CHK-02: a gauge chosen first (NET-05) that the part chosen later does not have.
            if (w.gauge)
                if (const auto pa = partAwg(m_h, w, m_lib); pa && std::fabs(*pa - *w.gauge) > 1e-9)
                    add(Severity::Warning, w.id, "wire " + w.name + " is set to " + fmtAwg(*w.gauge) + " AWG but its part is " +
                                                     fmtAwg(*pa) + " AWG", "CHK-02");
        }
        for (const core::Cable& c : m_h.cables) part(c.part, c.id, "cable " + c.name);
        for (const core::Splice& s : m_h.splices) part(s.part, s.id, "splice " + s.name);
        for (const core::Terminal& t : m_h.terminals) part(t.part, t.id, "terminal " + t.name);
        for (const core::Component& c : m_h.components) part(c.part, c.id, "component " + c.name);
        for (const core::Covering& c : m_h.coverings) part(c.part, c.id, "covering");
        for (const core::Item& i : m_h.items) part(i.part, i.id, "BOM item");

        for (const core::Connector& c : m_h.connectors) {
            const lib::Part* p = part(c.part, c.id, "connector " + c.refdes);
            for (const core::PartRef& a : c.accessories) part(a, c.id, "connector " + c.refdes + " accessory");
            const lib::ConnectorDef* def = p && p->connector ? &*p->connector : nullptr;
            if (p && !def)
                add(Severity::Error, c.id, "connector " + c.refdes + ": part " + p->mpn + " is not a connector", "LIB-02");

            std::map<std::string, const core::CavityUse*> uses;
            for (const core::CavityUse& u : c.cavities) {
                uses[u.cavity] = &u;
                if (def && !def->cavity(u.cavity))
                    add(Severity::Error, c.id, c.refdes + " has a setting for cavity " + u.cavity + ", which " +
                                                   p->mpn + " does not have", "CHK-04");
            }

            int wiredWithoutContact = 0, unusedWithoutTreatment = 0;
            bool anyContact = false;
            for (const core::CavityUse& u : c.cavities) anyContact = anyContact || !u.contact.empty();

            auto checkCavity = [&](const std::string& cav, const lib::Cavity* defCav) {
                const auto key = std::make_pair(c.id, cav);
                const auto wit = inCavity.find(key);
                const std::size_t nWires = wit == inCavity.end() ? 0 : wit->second.size();
                const int nDrains = drains.contains(key) ? drains[key] : 0;
                const core::CavityUse* use = uses.contains(cav) ? uses[cav] : nullptr;
                const std::string where = c.refdes + "." + cav;
                if (nWires + static_cast<std::size_t>(nDrains) == 0) {
                    if (!use || use->treatment == core::CavityTreatment::Wired) ++unusedWithoutTreatment;
                    return;
                }
                if (use && (use->treatment == core::CavityTreatment::Empty || use->treatment == core::CavityTreatment::Plug))
                    add(Severity::Error, c.id, where + " is declared " + std::string(core::toString(use->treatment)) +
                                                   " but has wires", "CHK-04");
                const lib::Part* contact = use ? part(use->contact, c.id, "contact of " + where) : nullptr;
                if (!use || use->contact.empty()) ++wiredWithoutContact;

                // CHK-03: several conductors in one contact. A flat cable conductor passing through a connector along
                // the cable (NET-24) is one conductor, though two of its spans end there.
                std::size_t distinct = 0;
                if (wit != inCavity.end()) {
                    std::set<std::string> seen;
                    for (const core::Wire* w : wit->second) {
                        const auto f = m_flatConductor.find(w->id);
                        seen.insert(f != m_flatConductor.end() ? f->second : w->id);
                    }
                    distinct = seen.size();
                }
                const std::size_t conductors = distinct + static_cast<std::size_t>(nDrains);
                if (conductors > 1) {
                    double maxWires = 1;
                    if (contact) maxWires = contact->attributes.num("max_wires", 1);
                    if (static_cast<double>(conductors) > maxWires)
                        add(Severity::Warning, c.id, where + " has " + std::to_string(conductors) +
                                                         " conductors; check that the contact accepts them", "CHK-03");
                }
                // CHK-02: gauge against the cavity and the contact.
                std::optional<std::pair<double, double>> range;
                if (defCav && (defCav->awgMin > 0 || defCav->awgMax > 0)) range = std::make_pair(defCav->awgMin, defCav->awgMax);
                if (contact)
                    if (auto r = awgRange(contact->attributes)) range = r;  // the contact is more specific
                if (!range || wit == inCavity.end()) return;
                for (const core::Wire* w : wit->second) {
                    const auto awg = wireAwg(m_h, *w, m_lib);
                    if (!awg) continue;
                    if (*awg < range->first - 1e-9 || *awg > range->second + 1e-9)
                        add(Severity::Error, w->id, "wire " + w->name + " (" + fmtAwg(*awg) + " AWG) does not fit " +
                                                        where + " (accepts " + fmtAwg(range->first) + " to " +
                                                        fmtAwg(range->second) + " AWG)", "CHK-02");
                }
            };

            if (def) {
                for (const lib::Cavity& k : def->cavities) checkCavity(k.name, &k);
                // Wires in cavities that the part does not have.
                for (const auto& [key, wires] : inCavity)
                    if (key.first == c.id && !def->cavity(key.second))
                        for (const core::Wire* w : wires)
                            add(Severity::Error, w->id, "wire " + w->name + " ends at " + c.refdes + "." + key.second +
                                                            ", which " + p->mpn + " does not have", "CHK-04");
            } else {
                for (const auto& [key, wires] : inCavity)
                    if (key.first == c.id) checkCavity(key.second, nullptr);
                unusedWithoutTreatment = 0;  // unknown without a part definition
            }
            if (wiredWithoutContact > 0 && anyContact)
                add(Severity::Warning, c.id, c.refdes + ": " + std::to_string(wiredWithoutContact) +
                                                 " wired cavities have no contact part", "CHK-04");
            if (unusedWithoutTreatment > 0)
                add(Severity::Warning, c.id, c.refdes + ": " + std::to_string(unusedWithoutTreatment) +
                                                 " unused cavities have no treatment (empty, plug or unwired contact)",
                    "CHK-04");
        }

        if (project)
            for (const core::Connector& c : m_h.connectors) {
                if (c.mate.empty()) continue;
                bool found = false;
                for (const core::Unit& u : project->units)
                    if (const core::UnitConnector* uc = core::findById(u.connectors, c.mate.connector)) {
                        found = true;
                        checkMate(c, *uc, u);
                        checkSignals(c, *uc, u);
                    }
                if (!found)
                    add(Severity::Error, c.id, "connector " + c.refdes + " mates with a unit connector that is not in the project",
                        "PRJ-04");
            }
        checkDiameters();
        checkBackshells();
        checkFlatCables();
        checkBends();
        checkAids();
        // NET-09: single wires that look like a differential pair; a waiver on the positive wire rejects it.
        for (const PairSuggestion& s : differentialPairs(m_h)) {
            const core::Wire* p = core::findById(m_h.wires, s.positive);
            const core::Wire* n = core::findById(m_h.wires, s.negative);
            if (!p || !n) continue;
            add(Severity::Warning, p->id,
                "wires " + p->name + " (" + p->signal + ") and " + n->name + " (" + n->signal +
                    ") look like a differential pair: twist them as a pair",
                "NET-09");
        }
        applyWaivers();
    }

private:
    const core::Harness& m_h;
    const lib::Library& m_lib;
    std::vector<Issue>& m_out;
    std::map<std::string, std::optional<lib::Part>> m_parts;
    std::map<core::Id, std::string> m_flatConductor;  // core wire of a flat cable -> "<cable>\n<conductor>"
    std::set<std::string> m_statusSeen;
};

}  // namespace

std::vector<MateProblem> mateProblems(const lib::Part& hp, const lib::Part& up) {
    std::vector<MateProblem> out;
    if (!hp.connector || !up.connector) return out;
    const lib::ConnectorDef& a = *hp.connector;
    const lib::ConnectorDef& b = *up.connector;
    if (!a.gender.empty() && a.gender == b.gender) out.push_back({core::Severity::Error, "both have " + a.gender + " contacts"});
    if (!a.shell.empty() && !b.shell.empty() && a.shell != b.shell)
        out.push_back({core::Severity::Error, "have different shells (" + a.shell + ", " + b.shell + ")"});
    std::vector<std::string> ca, cb;
    for (const lib::Cavity& k : a.cavities) ca.push_back(k.name);
    for (const lib::Cavity& k : b.cavities) cb.push_back(k.name);
    std::sort(ca.begin(), ca.end());
    std::sort(cb.begin(), cb.end());
    if (ca != cb)
        out.push_back({core::Severity::Error, "have different insert arrangements (" + std::to_string(ca.size()) + " and " +
                                            std::to_string(cb.size()) + " cavities)"});
    const std::string ka = hp.attributes.str("polarization"), kb = up.attributes.str("polarization");
    if (!ka.empty() && !kb.empty() && ka != kb) out.push_back({core::Severity::Error, "have different polarization keys (" + ka + ", " + kb + ")"});
    if (!hp.family.empty() && !up.family.empty() && hp.family != up.family)
        out.push_back({core::Severity::Warning, "are of different families (" + hp.family + ", " + up.family + ")"});
    return out;
}

std::vector<std::string> signalProblems(const core::Harness& h, const core::Connector& c, const core::UnitConnector& u,
                                        const std::string& unitRefdes) {
    std::vector<std::string> out;
    if (u.pins.empty()) return out;  // no signals defined on the unit: nothing to compare
    auto lower = [](std::string s) {
        for (char& ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        return s;
    };
    // Signals of the harness per cavity.
    std::map<std::string, std::set<std::string>> harness;
    for (const core::Wire& w : h.wires)
        for (const core::Endpoint* e : {&w.from, &w.to})
            if (e->kind == core::Endpoint::Kind::Cavity && e->target == c.id) harness[e->cavity].insert(w.signal);
    for (const core::Cable& cab : h.cables)  // a shield drain wires the cavity; it has no signal name to compare
        if (cab.shield.present)
            for (const core::ShieldEnd* se : {&cab.shield.a, &cab.shield.b})
                if (se->to.kind == core::Endpoint::Kind::Cavity && se->to.target == c.id) harness[se->to.cavity].insert(std::string{});
    const std::string where = unitRefdes + "." + u.refdes;
    for (const core::UnitPin& pin : u.pins) {
        if (pin.signal.empty()) continue;
        const auto it = harness.find(pin.cavity);
        if (it == harness.end()) {
            out.push_back(where + " pin " + pin.cavity + " carries " + pin.signal + ", but " + c.refdes + "." + pin.cavity + " is not wired");
            continue;
        }
        for (const std::string& s : it->second)
            if (!s.empty() && lower(s) != lower(pin.signal))
                out.push_back("signal at " + c.refdes + "." + pin.cavity + " is " + s + ", but " + where + " pin " + pin.cavity +
                              " carries " + pin.signal);
    }
    for (const auto& [cav, signals] : harness) {
        const bool defined = std::any_of(u.pins.begin(), u.pins.end(), [&](const core::UnitPin& p) { return p.cavity == cav && !p.signal.empty(); });
        if (defined) continue;
        for (const std::string& s : signals)
            if (!s.empty()) out.push_back(c.refdes + "." + cav + " carries " + s + ", but " + where + " has no signal on pin " + cav);
    }
    return out;
}

std::vector<Connection> systemConnections(const core::Project& p, const std::vector<std::pair<std::string, const core::Harness*>>& harnesses,
                                          const lib::Library& library) {
    std::vector<Connection> out;
    auto partOf = [&](const core::PartRef& ref) -> std::optional<lib::Part> {
        if (ref.empty()) return std::nullopt;
        auto r = library.resolve(ref);
        return r ? std::optional<lib::Part>(std::move(*r)) : std::nullopt;
    };
    std::set<core::Id> mated;
    for (const auto& [name, h] : harnesses)
        for (const core::Connector& c : h->connectors) {
            if (c.mate.empty()) continue;
            Connection x;
            x.harness = name;
            x.connector = c.refdes;
            x.connectorPart = c.part.mpn;
            for (const core::Unit& u : p.units)
                if (const core::UnitConnector* uc = core::findById(u.connectors, c.mate.connector)) {
                    x.unit = u.refdes;
                    x.unitConnector = uc->refdes;
                    x.unitPart = uc->part.mpn;
                    const auto hp = partOf(c.part), up = partOf(uc->part);
                    if (hp && up)
                        for (const MateProblem& m : mateProblems(*hp, *up)) x.problems.push_back(m.text);
                    for (std::string& m : signalProblems(*h, c, *uc, u.refdes)) x.problems.push_back(std::move(m));
                    if (!mated.insert(uc->id).second) x.problems.push_back("another harness connector mates with " + u.refdes + "." + uc->refdes);
                }
            if (x.unit.empty()) x.problems.push_back("the unit connector is not in the project");
            out.push_back(std::move(x));
        }
    for (const core::Unit& u : p.units)
        for (const core::UnitConnector& uc : u.connectors)
            if (!mated.contains(uc.id)) out.push_back({u.refdes, uc.refdes, uc.part.mpn, {}, {}, {}, {}});
    std::stable_sort(out.begin(), out.end(), [](const Connection& a, const Connection& b) {
        if (a.unit != b.unit) return core::naturalLess(a.unit, b.unit);
        return core::naturalLess(a.unitConnector, b.unitConnector);
    });
    return out;
}

std::optional<double> partAwg(const core::Harness& h, const core::Wire& w, const lib::Library& library) {
    core::PartRef ref = w.part;
    if (ref.empty() && !w.cable.empty())
        if (const core::Cable* c = core::findById(h.cables, w.cable)) ref = c->part;
    if (ref.empty()) return std::nullopt;
    auto p = library.resolve(ref);
    if (!p) return std::nullopt;
    const core::Json* a = p->attributes.find("awg");
    if (!a || !a->isNumber()) return std::nullopt;
    return a->num();
}

std::optional<double> wireAwg(const core::Harness& h, const core::Wire& w, const lib::Library& library) {
    if (auto a = partAwg(h, w, library)) return a;
    return w.gauge;
}

namespace {

// "CAN_H" -> {"CAN", +1}, "CAN_L" -> {"CAN", -1}; {"", 0} when the name has no pair suffix.
std::pair<std::string, int> pairStem(const std::string& signal) {
    std::string s;
    for (char ch : signal) s += static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    struct Suffix {
        const char* text;
        int sign;
    };
    static constexpr Suffix kSuffixes[] = {{"_H", 1}, {"_L", -1}, {"_P", 1}, {"_N", -1}, {"+", 1}, {"-", -1}, {"\xE2\x88\x92", -1}};
    for (const Suffix& x : kSuffixes) {
        const std::string_view suf(x.text);
        if (s.size() > suf.size() && std::string_view(s).substr(s.size() - suf.size()) == suf)
            return {s.substr(0, s.size() - suf.size()), x.sign};
    }
    return {{}, 0};
}

// The suffix family, so that CAN_H pairs with CAN_L and not with CAN-.
int suffixFamily(const std::string& signal) {
    if (signal.empty()) return 0;
    const char last = static_cast<char>(std::toupper(static_cast<unsigned char>(signal.back())));
    if (last == 'H' || last == 'L') return 1;
    if (last == 'P' || last == 'N') return 2;
    return 3;  // + - −
}

}  // namespace

std::vector<PairSuggestion> differentialPairs(const core::Harness& h) {
    std::vector<PairSuggestion> out;
    std::set<core::Id> used;
    auto ends = [](const core::Wire& w) {
        std::array<core::Id, 2> e{w.from.target, w.to.target};
        std::sort(e.begin(), e.end());
        return e;
    };
    for (const core::Wire& p : h.wires) {
        if (!p.cable.empty() || used.contains(p.id) || p.from.isOpen() || p.to.isOpen()) continue;
        const auto [stem, sign] = pairStem(p.signal);
        if (sign != 1 || stem.empty()) continue;
        for (const core::Wire& n : h.wires) {
            if (&n == &p || !n.cable.empty() || used.contains(n.id) || n.from.isOpen() || n.to.isOpen()) continue;
            const auto [nstem, nsign] = pairStem(n.signal);
            if (nsign != -1 || nstem != stem || suffixFamily(n.signal) != suffixFamily(p.signal) || ends(n) != ends(p)) continue;
            out.push_back({p.id, n.id});
            used.insert(p.id);
            used.insert(n.id);
            break;
        }
    }
    return out;
}

std::vector<core::Issue> run(const core::Harness& h, const lib::Library& library, const core::Project* project) {
    std::vector<Issue> out;
    Runner(h, library, out).run(project);
    return out;
}

}  // namespace lvd::checks
