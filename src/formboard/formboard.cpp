// SPDX-License-Identifier: Apache-2.0
#include "formboard/formboard.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <map>
#include <set>
#include <tuple>

#include "core/naming.h"
#include "draw/dxf_writer.h"
#include "label/label.h"
#include "layout/layout.h"

namespace lvd::formboard {

namespace {

using core::Point2;

constexpr double kHolderOffset = 40.0;  // peg distance from a connector along its run (mm)
constexpr double kHolderLength = 60.0;  // holder footprint, for the fit check (mm)
constexpr double kFaceBox = 36.0;       // face view box beyond the holder (FRM-05), mm
constexpr double kFaceGap = 4.0;        // between the holder and the face view box, mm
constexpr double kFaceReach = 40.0 + kFaceGap + kFaceBox + 2.0;  // node to the far side of the face box (fit check)
constexpr double kExitOffset = 25.0;    // branch exit label and tie distance from the node (mm)
constexpr double kPegMatch = 3.0;       // a removed peg matches a proposed one this close (mm, FRM-04)
constexpr double kPegGrab = 6.0;        // a click this close to a peg takes it (mm)

std::string num(double v) {
    char buf[32];
    const double r = std::round(v * 100.0) / 100.0;
    const auto res = std::to_chars(buf, buf + sizeof buf, r == 0 ? 0.0 : r, std::chars_format::fixed, 2);
    return std::string(buf, res.ptr);
}

Point2 lerp(Point2 a, Point2 b, double t) {
    return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t};
}

}  // namespace

FaceGeometry faceGeometry(const Holder& h) {
    FaceGeometry g;
    if (!h.face || h.face->cavities.empty() || h.faceSize <= 0) return g;
    const lib::ConnectorDef& d = *h.face;
    double minX = 1e18, maxX = -1e18, minY = 1e18, maxY = -1e18;
    for (const lib::Cavity& c : d.cavities) {
        minX = std::min(minX, c.x), maxX = std::max(maxX, c.x);
        minY = std::min(minY, c.y), maxY = std::max(maxY, c.y);
    }
    double w = std::max(d.face.width, maxX - minX + 4), ht = std::max(d.face.height > 0 ? d.face.height : d.face.width, maxY - minY + 4);
    if (d.face.shape == "circular") w = ht = std::max(w, ht);
    const double room = h.faceSize - 8.0;  // the key mark above, the caption below
    const double s = std::min(room / w, room / ht);
    g.centre = h.faceAt;
    // Face mm (y up) to board mm (y down), centred.
    auto B = [&](double x, double y) { return Point2{h.faceAt.x + x * s, h.faceAt.y - y * s}; };
    double top = ht / 2;
    if (d.face.shape == "circular") {
        g.outline = "circular";
        g.radius = w / 2 * s;
    } else if (d.face.shape == "dsub") {
        // The D: wide side up (key up), as paintFace draws it.
        g.outline = "dsub";
        const double wide = (maxX - minX) / 2 + 3.2, narrow = wide - (maxY - minY) * 0.55 - 1.0, half = (maxY - minY) / 2 + 2.6;
        g.polygon = {B(-wide, half), B(wide, half), B(narrow, -half), B(-narrow, -half)};
        top = half;
    } else {
        g.outline = "rectangular";
        g.polygon = {B(-w / 2, ht / 2), B(w / 2, ht / 2), B(w / 2, -ht / 2), B(-w / 2, -ht / 2)};
    }
    double minDist = 1e18;
    for (std::size_t i = 0; i < d.cavities.size(); ++i)
        for (std::size_t j = i + 1; j < d.cavities.size() && j < i + 40; ++j)
            minDist = std::min(minDist, std::hypot(d.cavities[i].x - d.cavities[j].x, d.cavities[i].y - d.cavities[j].y));
    g.cavityRadius = std::clamp(minDist * 0.35, 0.3, 3.0) * s;
    for (const lib::Cavity& c : d.cavities) g.cavities.push_back({B(c.x, c.y), c.name});
    // Key mark: a triangle above the outline, pointing at it.
    const Point2 apex = B(0, top);
    g.key = {apex, {apex.x - 2.0, apex.y - 3.0}, {apex.x + 2.0, apex.y - 3.0}};
    return g;
}

std::string lengthText(const core::Units& u, double mm) {
    if (u.inches) {
        char buf[32];
        const auto res = std::to_chars(buf, buf + sizeof buf, u.length(mm), std::chars_format::fixed, 2);
        return std::string(buf, res.ptr);
    }
    char buf[32];
    const double r = std::round(mm * 10.0) / 10.0;
    const auto res = std::to_chars(buf, buf + sizeof buf, r == 0 ? 0.0 : r, std::chars_format::fixed, r == std::round(r) ? 0 : 1);
    return std::string(buf, res.ptr);
}

Board build(const core::Harness& h, const lib::Library* library, const core::Units& units) {
    Board b;
    b.settings = h.board;
    b.units = units;
    if (h.segments.empty()) {
        b.problem = "the harness has no topology: draw it in the Layout stage";
        b.fits = false;
        return b;
    }
    const layout::Flat flat = layout::flatten(h);
    const layout::Analysis an = layout::analyze(h, library);
    std::set<core::Id> cut(flat.cut.begin(), flat.cut.end());

    // Extent of the flattened harness, holders included, then centre it on the board.
    double minX = 1e18, minY = 1e18, maxX = -1e18, maxY = -1e18;
    auto grow = [&](Point2 p, double r) {
        minX = std::min(minX, p.x - r);
        minY = std::min(minY, p.y - r);
        maxX = std::max(maxX, p.x + r);
        maxY = std::max(maxY, p.y + r);
    };
    // FRM-05: the face of each connector from the library, seen from the wire side (where the operator inserts the
    // contacts): the mating face mirrored left to right, key up.
    std::map<core::Id, lib::ConnectorDef> faces;
    if (library)
        for (const core::Connector& c : h.connectors)
            if (!c.part.empty())
                if (auto p = library->resolve(c.part); p && p->connector && !p->connector->cavities.empty()) {
                    lib::ConnectorDef d = *p->connector;
                    for (lib::Cavity& k : d.cavities) k.x = -k.x;
                    faces.emplace(c.id, std::move(d));
                }
    for (const auto& [id, p] : flat.pos) grow(p, 0);
    for (const core::Node& n : h.nodes)
        if (n.kind == core::NodeKind::Connector && flat.pos.contains(n.id))
            grow(flat.pos.at(n.id), faces.contains(n.ref) ? kFaceReach : kHolderLength);
    const double dx = h.board.width / 2 - (minX + maxX) / 2, dy = h.board.height / 2 - (minY + maxY) / 2;
    auto P = [&](const core::Id& node) {
        const Point2 p = flat.pos.at(node);
        return Point2{p.x + dx, p.y + dy};
    };
    b.offset = {dx, dy};
    b.min = {minX + dx, minY + dy};
    b.max = {maxX + dx, maxY + dy};
    b.fits = b.min.x >= 0 && b.min.y >= 0 && b.max.x <= h.board.width && b.max.y <= h.board.height;
    if (!b.fits)
        b.problem = "the harness (" + num(maxX - minX) + " x " + num(maxY - minY) + " mm with holders) does not fit the board";

    // Runs and their pegs.
    std::map<core::Id, std::vector<std::string>> wiresOf;
    for (const auto& [sid, load] : an.segments) {
        for (const core::Id& w : load.wires)
            if (const core::Wire* wire = core::findById(h.wires, w)) wiresOf[sid].push_back(wire->name);
        std::sort(wiresOf[sid].begin(), wiresOf[sid].end(), [](const std::string& x, const std::string& y) { return core::naturalLess(x, y); });
    }
    std::set<std::pair<long long, long long>> pegKeys;  // no two pegs within 1 mm
    auto addPeg = [&](Point2 p, const char* why) {
        const auto key = std::make_pair(std::llround(p.x), std::llround(p.y));
        if (!pegKeys.insert(key).second) return;
        b.pegs.push_back({p, why});
    };
    for (const core::Segment& s : h.segments) {
        if (!flat.pos.contains(s.a) || !flat.pos.contains(s.b)) continue;
        Run r;
        r.segment = s.id;
        r.name = s.name;
        r.a = P(s.a);
        r.b = P(s.b);
        r.length = s.length;
        r.loopCut = cut.contains(s.id);
        if (auto it = an.segments.find(s.id); it != an.segments.end()) {
            r.diameter = it->second.diameter;
            if (const auto band = layout::flatBand(h, it->second, library)) {  // NET-22: laid flat
                r.diameter = band->first;
                r.flat = true;
            }
        }
        r.wires = wiresOf[s.id];
        const double drawn = std::hypot(r.b.x - r.a.x, r.b.y - r.a.y);
        // Supports at the ends: the peg on a node, or the peg kHolderOffset from a connector. Run pegs are spaced
        // evenly between them so that no gap exceeds pegSpacing.
        auto endSupport = [&](const core::Id& node) {
            const core::Node* n = core::findById(h.nodes, node);
            return n && n->kind == core::NodeKind::Connector && drawn > kHolderOffset * 1.5 ? kHolderOffset : 0.0;
        };
        const double s0 = endSupport(s.a), s1 = drawn - endSupport(s.b);
        if (!r.loopCut && s1 - s0 > h.board.pegSpacing) {
            const int n = static_cast<int>(std::ceil((s1 - s0) / h.board.pegSpacing));
            const double ang = std::atan2(r.b.y - r.a.y, r.b.x - r.a.x);
            for (int i = 1; i < n; ++i) {
                const Point2 at = lerp(r.a, r.b, (s0 + (s1 - s0) * i / n) / drawn);
                addPeg(at, "run");
                b.ties.push_back({at, ang});
            }
        }
        b.runs.push_back(std::move(r));
    }
    for (const core::Node& n : h.nodes) {
        if (!flat.pos.contains(n.id)) continue;
        const Point2 p = P(n.id);
        if (n.kind == core::NodeKind::Connector) {
            const core::Connector* c = core::findById(h.connectors, n.ref);
            Holder hd;
            hd.connector = n.ref;
            hd.refdes = c ? c->refdes : n.name;
            hd.part = c ? c->part.mpn : std::string{};
            hd.at = p;
            for (const core::Segment& s : h.segments) {  // direction of its (first) run, into the harness
                if (s.a != n.id && s.b != n.id) continue;
                const Point2 o = P(s.a == n.id ? s.b : s.a);
                hd.angle = std::atan2(o.y - p.y, o.x - p.x);
                const double len = std::hypot(o.x - p.x, o.y - p.y);
                if (len > kHolderOffset * 1.5) addPeg(lerp(p, o, kHolderOffset / len), "connector");
                break;
            }
            if (const auto f = faces.find(n.ref); f != faces.end()) {  // beyond the holder, away from the harness
                hd.face = f->second;
                const double u = -(40.0 + kFaceGap + kFaceBox / 2);
                hd.faceAt = {p.x + u * std::cos(hd.angle), p.y + u * std::sin(hd.angle)};
                hd.faceSize = kFaceBox;
            }
            b.holders.push_back(hd);
        } else {
            addPeg(p, "branch");  // branch points, splices and terminals are all held on the board
            std::string label = n.name;
            if (const core::Splice* s = core::findById(h.splices, n.ref)) label = s->name;
            else if (const core::Terminal* t = core::findById(h.terminals, n.ref)) label = t->name;
            else if (const core::Component* k = core::findById(h.components, n.ref)) label = k->name;
            b.nodeLabels.push_back({p, label});
            // Branch exits: at a node where the bundle splits (three or more runs, or any splice), each run gets the
            // list of wires that leave along it, and a tie that holds the breakout.
            std::vector<const Run*> incident;
            for (const Run& r : b.runs) {
                const core::Segment* s = core::findById(h.segments, r.segment);
                if (s && !r.loopCut && (s->a == n.id || s->b == n.id)) incident.push_back(&r);
            }
            if (incident.size() >= 3 || (n.kind == core::NodeKind::Splice && incident.size() >= 2)) {
                for (const Run* r : incident) {
                    const core::Segment* s = core::findById(h.segments, r->segment);
                    const Point2 o = s->a == n.id ? r->b : r->a;
                    const double len = std::hypot(o.x - p.x, o.y - p.y);
                    if (len < 1e-6) continue;
                    const double off = std::min(kExitOffset, len / 3);
                    BranchExit e;
                    e.at = lerp(p, o, off / len);
                    e.angle = std::atan2(o.y - p.y, o.x - p.x);
                    e.node = label;
                    e.run = r->name;
                    e.diameter = std::max(1.5, r->diameter);
                    e.wires = r->wires;
                    b.ties.push_back({e.at, e.angle});
                    b.exits.push_back(std::move(e));
                }
            }
        }
    }
    // Coverings: start/end measured from node a of their segment.
    for (const core::Covering& c : h.coverings) {
        const core::Segment* s = core::findById(h.segments, c.segment);
        if (!s || !flat.pos.contains(s->a) || !flat.pos.contains(s->b) || s->length <= 0) continue;
        const Point2 a = P(s->a), e = P(s->b);
        const double t0 = std::clamp(c.start / s->length, 0.0, 1.0), t1 = std::clamp(c.end / s->length, 0.0, 1.0);
        CoverMark m{lerp(a, e, t0), lerp(a, e, t1), c.part.mpn.empty() ? c.notes : c.part.mpn, s->name};
        m.start = c.start;
        m.end = c.end;
        m.angle = std::atan2(e.y - a.y, e.x - a.x);
        double dia = 0;
        if (auto it = an.segments.find(s->id); it != an.segments.end()) dia = it->second.diameter;
        m.width = std::max(1.5, dia) + 4.0;
        b.coverings.push_back(std::move(m));
    }
    // Ties placed by hand (core::Tie), with the automatic ones.
    for (const core::Tie& t : h.ties) {
        const core::Segment* s = core::findById(h.segments, t.segment);
        if (!s || !flat.pos.contains(s->a) || !flat.pos.contains(s->b) || s->length <= 0) continue;
        const Point2 a = P(s->a), e = P(s->b);
        b.ties.push_back({lerp(a, e, std::clamp(t.position / s->length, 0.0, 1.0)), std::atan2(e.y - a.y, e.x - a.x)});
    }
    // Labels (LBL-05), grouped by place.
    std::map<std::tuple<core::Id, long long, std::string>, std::size_t> markAt;
    for (const label::Instance& in : label::derive(h, library)) {
        const core::Segment* s = core::findById(h.segments, in.segment);
        if (!s || !flat.pos.contains(s->a) || !flat.pos.contains(s->b) || s->length <= 0) continue;
        const std::string kind(label::toString(in.kind));
        const auto key = std::make_tuple(s->id, std::llround(in.position), kind);
        auto it = markAt.find(key);
        if (it == markAt.end()) {
            const Point2 a = P(s->a), e = P(s->b);
            LabelMark m;
            m.at = lerp(a, e, std::clamp(in.position / s->length, 0.0, 1.0));
            m.angle = std::atan2(e.y - a.y, e.x - a.x);
            m.kind = kind;
            m.distance = in.position;
            it = markAt.emplace(key, b.labels.size()).first;
            b.labels.push_back(std::move(m));
        }
        b.labels[it->second].texts.push_back(in.text);
    }
    // FRM-04: the user's changes to the proposed pegs (layout coordinates + the centring offset).
    for (const Point2& r : h.board.removedPegs) {
        const Point2 at{r.x + b.offset.x, r.y + b.offset.y};
        std::erase_if(b.pegs, [&](const Peg& p) { return p.reason != "manual" && std::hypot(p.at.x - at.x, p.at.y - at.y) <= kPegMatch; });
    }
    for (const Point2& e : h.board.extraPegs) b.pegs.push_back({{e.x + b.offset.x, e.y + b.offset.y}, "manual"});
    return b;
}

namespace {

// The peg of the board nearest to `at` within kPegGrab mm, or nullptr.
const Peg* pegNear(const Board& b, Point2 at) {
    const Peg* best = nullptr;
    double d = kPegGrab;
    for (const Peg& p : b.pegs)
        if (const double x = std::hypot(p.at.x - at.x, p.at.y - at.y); x <= d) {
            d = x;
            best = &p;
        }
    return best;
}

core::Result<void> setBoard(core::HarnessDocument& doc, core::BoardSettings s, const char* what) {
    if (s == doc.harness().board) return {};
    core::CommandList cmds;
    cmds.push_back(std::make_unique<core::SetBoardCommand>(std::move(s)));
    doc.execute(what, std::move(cmds));
    return {};
}

bool onBoard(const Board& b, Point2 at) {
    return at.x >= 0 && at.y >= 0 && at.x <= b.settings.width && at.y <= b.settings.height;
}

// Takes the peg at board position `at` away from `s`: a manual peg is deleted, a proposed one is listed as removed.
void takeAway(core::BoardSettings& s, const Board& b, const Peg& p) {
    const Point2 flat{p.at.x - b.offset.x, p.at.y - b.offset.y};
    if (p.reason == "manual") {
        const auto it = std::min_element(s.extraPegs.begin(), s.extraPegs.end(), [&](const Point2& x, const Point2& y) {
            return std::hypot(x.x - flat.x, x.y - flat.y) < std::hypot(y.x - flat.x, y.y - flat.y);
        });
        if (it != s.extraPegs.end()) s.extraPegs.erase(it);
    } else {
        s.removedPegs.push_back({std::round(flat.x * 10) / 10, std::round(flat.y * 10) / 10});
    }
}

}  // namespace

core::Result<void> addPeg(core::HarnessDocument& doc, const Board& b, core::Point2 at) {
    if (!onBoard(b, at)) return core::fail(core::ErrorCode::InvalidFormat, "the peg must be on the board");
    core::BoardSettings s = doc.harness().board;
    if (s.extraPegs.size() >= 1000) return core::fail(core::ErrorCode::InvalidFormat, "too many pegs placed by hand");
    s.extraPegs.push_back({std::round((at.x - b.offset.x) * 10) / 10, std::round((at.y - b.offset.y) * 10) / 10});
    return setBoard(doc, std::move(s), "Add peg");
}

core::Result<void> removePeg(core::HarnessDocument& doc, const Board& b, core::Point2 at) {
    const Peg* p = pegNear(b, at);
    if (!p) return core::fail(core::ErrorCode::NotFound, "no peg there");
    core::BoardSettings s = doc.harness().board;
    takeAway(s, b, *p);
    return setBoard(doc, std::move(s), "Remove peg");
}

core::Result<void> movePeg(core::HarnessDocument& doc, const Board& b, core::Point2 from, core::Point2 to) {
    const Peg* p = pegNear(b, from);
    if (!p) return core::fail(core::ErrorCode::NotFound, "no peg there");
    if (!onBoard(b, to)) return core::fail(core::ErrorCode::InvalidFormat, "the peg must be on the board");
    core::BoardSettings s = doc.harness().board;
    takeAway(s, b, *p);
    s.extraPegs.push_back({std::round((to.x - b.offset.x) * 10) / 10, std::round((to.y - b.offset.y) * 10) / 10});
    return setBoard(doc, std::move(s), "Move peg");
}

void resetPegs(core::HarnessDocument& doc) {
    core::BoardSettings s = doc.harness().board;
    s.extraPegs.clear();
    s.removedPegs.clear();
    (void)setBoard(doc, std::move(s), "Reset pegs");
}

// ---- FRM-03: fit the board ---------------------------------------------------------------------------------------

namespace {

Point2 turned(Point2 p, Point2 about, double rad) {
    const double c = std::cos(rad), s = std::sin(rad), x = p.x - about.x, y = p.y - about.y;
    return {about.x + x * c - y * s, about.y + x * s + y * c};
}

// The nodes of the longest path of the flattened tree (by drawn length), end to end.
std::vector<core::Id> longestPath(const core::Harness& h, const layout::Flat& f) {
    std::map<core::Id, std::vector<std::pair<core::Id, double>>> adj;
    for (const core::Segment& s : h.segments)
        if (f.pos.contains(s.a) && f.pos.contains(s.b) && std::find(f.cut.begin(), f.cut.end(), s.id) == f.cut.end()) {
            adj[s.a].push_back({s.b, s.length});
            adj[s.b].push_back({s.a, s.length});
        }
    auto farthest = [&](const core::Id& from, std::map<core::Id, core::Id>& prev) {
        std::map<core::Id, double> dist{{from, 0.0}};
        std::vector<core::Id> stack{from};
        core::Id best = from;
        while (!stack.empty()) {
            const core::Id n = stack.back();
            stack.pop_back();
            if (dist[n] > dist[best]) best = n;
            for (const auto& [o, len] : adj[n])
                if (!dist.contains(o)) {
                    dist[o] = dist[n] + len;
                    prev[o] = n;
                    stack.push_back(o);
                }
        }
        return best;
    };
    if (adj.empty()) return {};
    std::map<core::Id, core::Id> prev;
    const core::Id a = farthest(adj.begin()->first, prev);
    prev.clear();
    const core::Id b = farthest(a, prev);
    std::vector<core::Id> path{b};
    for (core::Id n = b; prev.contains(n);) path.push_back(n = prev.at(n));
    return path;
}

}  // namespace

std::optional<FitProposal> fitToBoard(const core::Harness& h, const lib::Library* library) {
    if (h.segments.empty()) return std::nullopt;
    const layout::Flat flat = layout::flatten(h);
    // A candidate layout: node positions -> does the board fit, and how large is the harness.
    auto evaluate = [&](const std::map<core::Id, Point2>& pos, FitProposal& out) {
        core::Harness scratch = h;
        for (core::Node& n : scratch.nodes)
            if (const auto it = pos.find(n.id); it != pos.end()) n.position = it->second;
        scratch.board.extraPegs.clear();
        scratch.board.removedPegs.clear();
        const Board b = build(scratch, library);
        out.width = b.max.x - b.min.x;
        out.height = b.max.y - b.min.y;
        out.positions.assign(pos.begin(), pos.end());
        return b.fits;
    };
    // Subtree of `root` away from `towards` (the side of the tree beyond a fold node).
    auto beyond = [&](const core::Id& foldNode, const core::Id& next) {
        std::set<core::Id> out{next};
        bool grew = true;
        while (grew) {
            grew = false;
            for (const core::Segment& s : h.segments)
                for (const auto& [x, y] : {std::pair{s.a, s.b}, std::pair{s.b, s.a}})
                    if (out.contains(x) && y != foldNode && !out.contains(y)) {
                        out.insert(y);
                        grew = true;
                    }
        }
        return out;
    };
    Point2 centre{0, 0};
    for (const auto& [id, p] : flat.pos) centre = {centre.x + p.x, centre.y + p.y};
    centre = {centre.x / static_cast<double>(flat.pos.size()), centre.y / static_cast<double>(flat.pos.size())};
    constexpr double kPi = 3.14159265358979323846;
    auto tryTurns = [&](const std::map<core::Id, Point2>& base, const std::string& what) -> std::optional<FitProposal> {
        for (int k = 0; k < 24; ++k) {  // 0, 15, -15, 30, -30 ... 180 degrees: the smallest turn first
            const int deg = (k % 2 ? 1 : -1) * ((k + 1) / 2) * 15;
            std::map<core::Id, Point2> pos;
            for (const auto& [id, p] : base) pos[id] = turned(p, centre, deg * kPi / 180.0);
            FitProposal fp;
            if (evaluate(pos, fp)) {
                fp.description = what + (deg == 0 ? std::string() : (what.empty() ? "" : ", ") + std::string("turned by ") + std::to_string(deg) + " degrees");
                if (fp.description.empty()) fp.description = "fits as it is";
                return fp;
            }
        }
        return std::nullopt;
    };
    if (auto fp = tryTurns(flat.pos, {})) return fp;
    // Folds along the longest path, from its middle outwards; gentle folds first.
    const std::vector<core::Id> path = longestPath(h, flat);
    std::vector<std::size_t> order;
    for (std::size_t i = 1; i + 1 < path.size(); ++i) order.push_back(i);
    std::sort(order.begin(), order.end(), [&](std::size_t x, std::size_t y) {
        const double m = (static_cast<double>(path.size()) - 1) / 2;
        return std::fabs(static_cast<double>(x) - m) < std::fabs(static_cast<double>(y) - m);
    });
    for (double foldDeg : {90.0, 135.0, 160.0})
        for (std::size_t i : order)
            for (double sign : {1.0, -1.0}) {
                const core::Id& node = path[i];
                const std::set<core::Id> side = beyond(node, path[i + 1]);
                std::map<core::Id, Point2> pos = flat.pos;
                for (const core::Id& id : side) pos[id] = turned(pos[id], flat.pos.at(node), sign * foldDeg * kPi / 180.0);
                std::string name = node;
                for (const core::Node& n : h.nodes)
                    if (n.id == node) name = n.name;
                if (auto fp = tryTurns(pos, "folded at " + name + " by " + std::to_string(static_cast<int>(foldDeg)) + " degrees")) return fp;
            }
    return std::nullopt;
}

void applyFit(core::HarnessDocument& doc, const FitProposal& proposal) {
    std::vector<std::pair<core::Id, core::Point2>> moves;
    for (const auto& [id, p] : proposal.positions) moves.push_back({id, {std::round(p.x * 10) / 10, std::round(p.y * 10) / 10}});
    layout::moveNodes(doc, moves);
}

std::string pegCsv(const Board& b) {
    std::string out = "peg,x_mm,y_mm,reason\r\n";
    std::vector<Peg> pegs = b.pegs;
    std::sort(pegs.begin(), pegs.end(), [](const Peg& p, const Peg& q) {
        return p.at.x != q.at.x ? p.at.x < q.at.x : p.at.y > q.at.y;
    });
    int n = 0;
    for (const Peg& p : pegs) out += std::to_string(++n) + "," + num(p.at.x) + "," + num(b.settings.height - p.at.y) + "," + p.reason + "\r\n";
    return out;
}

std::string dxf(const Board& b, const std::string& title) {
    draw::DxfWriter w;
    const double H = b.settings.height;
    auto P = [&](Point2 p) { return draw::Pt{p.x, H - p.y}; };  // board y down -> DXF y up
    auto line = [&](const char* layer, Point2 p, Point2 q) { w.line(layer, P(p), P(q)); };
    auto circle = [&](const char* layer, Point2 c, double r) { w.circle(layer, P(c), r); };
    auto text = [&](Point2 p, double height, const std::string& t) { w.text("TEXT", P(p), height, t); };
    int colour = 1;
    for (const char* l : {"BOARD", "BUNDLE", "PEGS", "HOLDERS", "COVERINGS", "TIES", "LABELS", "TEXT"}) w.layer(l, colour++);
    const double W = b.settings.width;
    line("BOARD", {0, 0}, {W, 0});
    line("BOARD", {W, 0}, {W, H});
    line("BOARD", {W, H}, {0, H});
    line("BOARD", {0, H}, {0, 0});
    text({10, 15}, 6, title);
    for (const Run& r : b.runs) {
        line("BUNDLE", r.a, r.b);
        const Point2 m = lerp(r.a, r.b, 0.5);
        text({m.x + 3, m.y - 3}, 3.5, r.name + " " + lengthText(b.units, r.length) + " " + b.units.lengthUnit());
    }
    for (const Peg& p : b.pegs) circle("PEGS", p.at, 2.0);
    for (const Holder& hd : b.holders) {
        // Holder footprint: a 40 x 20 mm rectangle behind the connector, along the run direction.
        const double c = std::cos(hd.angle), sn = std::sin(hd.angle);
        auto at = [&](double u, double v) { return Point2{hd.at.x + u * c - v * sn, hd.at.y + u * sn + v * c}; };
        const Point2 q[4] = {at(0, -10), at(-40, -10), at(-40, 10), at(0, 10)};
        for (int i = 0; i < 4; ++i) line("HOLDERS", q[i], q[(i + 1) % 4]);
        text(at(-38, 16), 4, hd.refdes + (hd.part.empty() ? "" : "  " + hd.part));
        // FRM-05: face from the wire side, key up.
        const FaceGeometry g = faceGeometry(hd);
        if (g.outline.empty()) continue;
        if (g.outline == "circular") circle("HOLDERS", g.centre, g.radius);
        for (std::size_t i = 0; i < g.polygon.size(); ++i) line("HOLDERS", g.polygon[i], g.polygon[(i + 1) % g.polygon.size()]);
        for (const auto& hole : g.cavities) {
            circle("HOLDERS", hole.at, g.cavityRadius);
            if (g.cavityRadius > 0.8) text({hole.at.x - g.cavityRadius * 0.6, hole.at.y + g.cavityRadius * 0.4}, g.cavityRadius * 0.9, hole.name);
        }
        for (std::size_t i = 0; i < g.key.size(); ++i) line("HOLDERS", g.key[i], g.key[(i + 1) % g.key.size()]);
        text({hd.faceAt.x - hd.faceSize / 2, hd.faceAt.y + hd.faceSize / 2 + 1}, 2.5, hd.refdes + " wire side, key up");
    }
    auto across = [&](const char* layer, Point2 at, double angle, double half) {
        const double nx = -std::sin(angle) * half, ny = std::cos(angle) * half;
        line(layer, {at.x - nx, at.y - ny}, {at.x + nx, at.y + ny});
    };
    for (const CoverMark& cv : b.coverings) {
        line("COVERINGS", cv.a, cv.b);
        across("COVERINGS", cv.a, cv.angle, cv.width / 2 + 2);
        across("COVERINGS", cv.b, cv.angle, cv.width / 2 + 2);
        text({cv.a.x + 3, cv.a.y + 6}, 3, cv.part + " " + lengthText(b.units, cv.start) + "-" + lengthText(b.units, cv.end));
    }
    for (const Tie& t : b.ties) across("TIES", t.at, t.angle, 4);
    for (const LabelMark& m : b.labels) {
        across("LABELS", m.at, m.angle, 6);
        std::string list;
        for (const std::string& x : m.texts) list += (list.empty() ? "" : " ") + x;
        w.text("LABELS", P({m.at.x + 2, m.at.y + 9}), 2.5, "[" + list + "]");
    }
    for (const BranchExit& e : b.exits) {
        std::string list;
        for (const std::string& wire : e.wires) list += (list.empty() ? "" : " ") + wire;
        text({e.at.x + 3, e.at.y + 3}, 2.5, list);
    }
    for (const auto& [p, l] : b.nodeLabels) text({p.x + 4, p.y - 4}, 3.5, l);
    return w.finish();
}

}  // namespace lvd::formboard
