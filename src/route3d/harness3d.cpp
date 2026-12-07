// SPDX-License-Identifier: Apache-2.0
#include "route3d/harness3d.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <numbers>
#include <set>

#include "core/uuid.h"

namespace lvd::route3d {

namespace {

using core::Id;
using core::Point3;

constexpr std::uint32_t kTubeColor = 0xC2410CFFu;
constexpr std::uint32_t kConnectorColor = 0x2F6FE0FFu;
constexpr std::uint32_t kNodeColor = 0x334155FFu;
constexpr std::uint32_t kPointColor = 0x16A34AFFu;
constexpr std::uint32_t kAidColor = 0x4D7C0FFFu;
constexpr std::uint32_t kTightColor = 0xFF1A1AFFu;  // R3D-12: a bend below the minimum bend radius
constexpr std::uint32_t kFlatColor = 0x9CA3AFFFu;   // NET-22: a flat cable band (grey ribbon)
constexpr std::uint32_t kKeyColor = 0xF59E0BFFu;  // amber: the key side of a connector
constexpr std::uint32_t kUnplacedAlpha = 0x70u;  // translucent: 1..254 is drawn as a ghost
constexpr double kMinTube = 3.0;                 // mm: segments without wires are still visible
constexpr double kPi = 3.14159265358979323846;

double dist(const Point3& a, const Point3& b) {
    return std::sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) + (a.z - b.z) * (a.z - b.z));
}

Point3 round01(Point3 p) {
    return {std::round(p.x * 10) / 10, std::round(p.y * 10) / 10, std::round(p.z * 10) / 10};
}

double segmentDiameter(const layout::Analysis& a, const Id& segment) {
    const auto load = a.segments.find(segment);
    return std::max(kMinTube, load != a.segments.end() ? load->second.diameter : 0.0);
}

double roundLength(double v) {
    return std::max(1.0, std::round(v));  // whole millimetres, as a drag in the layout
}

void finish(core::Mesh& m) {
    core::Aabb b;
    for (std::size_t i = 0; i + 2 < m.positions.size(); i += 3)
        for (std::size_t k = 0; k < 3; ++k) {
            const float v = m.positions[i + k];
            if (!b.valid || v < b.min[k]) b.min[k] = v;
            if (!b.valid || v > b.max[k]) b.max[k] = v;
            if (k == 2) b.valid = true;
        }
    m.bounds = b;
    m.faces = {{0, static_cast<std::uint32_t>(m.indices.size()), 0, 0xB0B0B0FFu}};
}

void vertex(core::Mesh& m, double x, double y, double z, double nx, double ny, double nz) {
    m.positions.insert(m.positions.end(), {static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)});
    m.normals.insert(m.normals.end(), {static_cast<float>(nx), static_cast<float>(ny), static_cast<float>(nz)});
}

// Instance transform: unit z axis from `a` to `b`, x and y scaled to `d`.
render::Mat4 alongSegment(const Point3& a, const Point3& b, double d) {
    render::Vec3 w{static_cast<float>(b.x - a.x), static_cast<float>(b.y - a.y), static_cast<float>(b.z - a.z)};
    const float len = render::length(w);
    w = len > 1e-6f ? w / len : render::Vec3{0, 0, 1};
    const render::Vec3 helper = std::fabs(w.z) < 0.9f ? render::Vec3{0, 0, 1} : render::Vec3{1, 0, 0};
    const render::Vec3 u = render::normalized(render::cross(helper, w));
    const render::Vec3 v = render::cross(w, u);
    render::Mat4 m;
    const float s = static_cast<float>(d);
    m.m = {u.x * s, u.y * s, u.z * s, 0, v.x * s, v.y * s, v.z * s, 0, w.x * len, w.y * len, w.z * len, 0,
           static_cast<float>(a.x), static_cast<float>(a.y), static_cast<float>(a.z), 1};
    return m;
}

render::Mat4 ballAt(const Point3& p, double d) {
    return render::Mat4::translation({static_cast<float>(p.x), static_cast<float>(p.y), static_cast<float>(p.z)}) *
           render::Mat4::scale({static_cast<float>(d), static_cast<float>(d), static_cast<float>(d)});
}

// Runs the edit and the length updates as one undo step.
void executeWithLengths(core::HarnessDocument& doc, const std::string& text, core::CommandList cmds, const lib::Library* library) {
    doc.beginGroup(text);
    doc.execute(text, std::move(cmds));
    doc.execute("Lengths from 3D", lengthCommands(doc.harness(), library));
    doc.execute("Update lengths", layout::syncLengthCommands(doc.harness()));
    doc.endGroup();
}

}  // namespace

double pathLength(const std::vector<Point3>& pts) {
    double l = 0;
    for (std::size_t i = 1; i < pts.size(); ++i) l += dist(pts[i - 1], pts[i]);
    return l;
}

namespace {

Point3 add(const Point3& a, const Point3& b) {
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}
Point3 sub(const Point3& a, const Point3& b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}
Point3 mul(const Point3& a, double s) {
    return {a.x * s, a.y * s, a.z * s};
}
double dot3(const Point3& a, const Point3& b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
Point3 cross3(const Point3& a, const Point3& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
double norm3(const Point3& a) {
    return std::sqrt(dot3(a, a));
}
Point3 unit(const Point3& a) {
    const double n = norm3(a);
    return n > 1e-12 ? mul(a, 1.0 / n) : Point3{};
}

// A right-handed frame with uz along `axis` (R3D-02). uy (the key, "up" in the face view) is world +Z projected
// across the axis, or world +Y for an axis within 0.06 degrees of vertical; then turned by `rollDeg` about uz
// (right-hand rule). ux = uy x uz, horizontal when the axis is not vertical and the roll is 0.
void frameOf(const Point3& axis, Point3& ux, Point3& uy, Point3& uz, double rollDeg = 0.0) {
    uz = unit(axis);
    if (norm3(uz) < 0.5) uz = {0, 0, 1};
    const Point3 world = std::fabs(uz.z) < 0.999999 ? Point3{0, 0, 1} : Point3{0, 1, 0};
    uy = unit(sub(world, mul(uz, uz.x * world.x + uz.y * world.y + uz.z * world.z)));
    ux = cross3(uy, uz);
    if (rollDeg != 0.0) {
        const double a = rollDeg * kPi / 180.0, c = std::cos(a), s = std::sin(a);
        const Point3 x = ux, y = uy;
        ux = add(mul(x, c), mul(y, s));
        uy = add(mul(y, c), mul(x, -s));
    }
}

// Column-major instance transform from a frame scaled along its axes, translated to `o`.
render::Mat4 frameMatrix(const Point3& o, const Point3& ux, const Point3& uy, const Point3& uz, double sx, double sy, double sz) {
    render::Mat4 m;
    m.m = {static_cast<float>(ux.x * sx), static_cast<float>(ux.y * sx), static_cast<float>(ux.z * sx), 0,
           static_cast<float>(uy.x * sy), static_cast<float>(uy.y * sy), static_cast<float>(uy.z * sy), 0,
           static_cast<float>(uz.x * sz), static_cast<float>(uz.y * sz), static_cast<float>(uz.z * sz), 0,
           static_cast<float>(o.x),       static_cast<float>(o.y),       static_cast<float>(o.z),       1};
    return m;
}

// Nearest point to `q` on the polyline `pts`; `piece` receives the index of its run, `distance` the distance.
Point3 nearestOnPolyline(const std::vector<Point3>& pts, const Point3& q, std::size_t& piece, double& distance) {
    distance = 1e300;
    Point3 best = pts.empty() ? q : pts.front();
    piece = 0;
    for (std::size_t i = 1; i < pts.size(); ++i) {
        const Point3 d = sub(pts[i], pts[i - 1]);
        const double l2 = dot3(d, d);
        const double t = l2 > 1e-12 ? std::clamp(dot3(sub(q, pts[i - 1]), d) / l2, 0.0, 1.0) : 0.0;
        const Point3 c = add(pts[i - 1], mul(d, t));
        const double e = norm3(sub(q, c));
        if (e < distance) {
            distance = e;
            best = c;
            piece = i - 1;
        }
    }
    if (pts.size() == 1) distance = norm3(sub(q, best));
    return best;
}

}  // namespace

double PathPiece::length() const {
    return arc ? radius * angle : dist(a, b);
}

Point3 PathPiece::arcPoint(double phi) const {
    const Point3 r0 = sub(a, centre);
    return add(centre, add(mul(r0, std::cos(phi)), mul(cross3(normal, r0), std::sin(phi))));
}

Point3 PathPiece::at(double t) const {
    return arc ? arcPoint(angle * t) : add(a, mul(sub(b, a), t));
}

BentPath bendVertices(const std::vector<BendVertex>& v, double radius) {
    BentPath out;
    out.radius = radius;
    const std::size_t n = v.size();
    if (n < 2) {
        for (const BendVertex& x : v) out.samples.push_back(x.at);
        return out;
    }
    std::vector<double> leg(n - 1), t(n, 0.0), r(n, 0.0);
    std::vector<char> tight(n, 0);
    for (std::size_t i = 0; i + 1 < n; ++i) leg[i] = dist(v[i].at, v[i + 1].at);
    auto bends = [&](std::size_t i) { return i >= 1 && i + 1 < n && v[i].bend; };
    for (std::size_t i = 1; i + 1 < n; ++i) {
        if (!v[i].bend || leg[i - 1] < 1e-9 || leg[i] < 1e-9) continue;
        const Point3 u = unit(sub(v[i - 1].at, v[i].at)), w = unit(sub(v[i + 1].at, v[i].at));
        const double theta = std::acos(std::clamp(dot3(u, w), -1.0, 1.0));  // angle between the two runs
        if (theta > std::numbers::pi - 1e-4 || theta < 1e-6) continue;          // straight on (or folded back)
        const double half = theta / 2;
        const double need = radius / std::tan(half);  // distance of the arc ends from the corner
        // What each run leaves for this bend: its length less the part that must stay straight, shared with the
        // bend at its other end, if there is one.
        const double prevFree = std::max(0.0, leg[i - 1] - v[i - 1].straightNext);
        const double nextFree = std::max(0.0, leg[i] - v[i].straightNext);
        const double prev = bends(i - 1) ? prevFree / 2 : prevFree, next = bends(i + 1) ? nextFree / 2 : nextFree;
        t[i] = std::min(need, std::min(prev, next));
        r[i] = t[i] * std::tan(half);
        if (t[i] < need - 1e-6) {
            tight[i] = 1;
            out.tight.push_back({v[i].point, r[i], v[i].node});
        }
    }
    Point3 cur = v[0].at;
    auto line = [&](const Point3& to) {
        if (dist(cur, to) > 1e-9) {
            PathPiece p;
            p.a = cur;
            p.b = to;
            out.pieces.push_back(p);
        }
        cur = to;
    };
    for (std::size_t i = 1; i < n; ++i) {
        if (i + 1 == n || t[i] < 1e-6) {
            line(v[i].at);
            continue;
        }
        const Point3 u = unit(sub(v[i - 1].at, v[i].at)), w = unit(sub(v[i + 1].at, v[i].at));
        const double theta = std::acos(std::clamp(dot3(u, w), -1.0, 1.0));
        const Point3 s = add(v[i].at, mul(u, t[i])), e = add(v[i].at, mul(w, t[i]));
        line(s);
        PathPiece arc;
        arc.arc = true;
        arc.a = s;
        arc.b = e;
        arc.radius = r[i];
        arc.centre = add(v[i].at, mul(unit(add(u, w)), r[i] / std::sin(theta / 2)));
        arc.normal = unit(cross3(sub(s, arc.centre), sub(e, arc.centre)));
        arc.angle = std::numbers::pi - theta;
        arc.point = v[i].point;
        arc.tight = tight[i] != 0;
        out.pieces.push_back(arc);
        cur = e;
    }
    out.samples.push_back(v[0].at);
    for (const PathPiece& p : out.pieces) {
        out.length += p.length();
        if (p.arc) {
            const int steps = std::max(2, static_cast<int>(std::ceil(p.angle / (std::numbers::pi / 18))));
            for (int k = 1; k < steps; ++k) out.samples.push_back(p.arcPoint(p.angle * k / steps));
        }
        out.samples.push_back(p.b);
    }
    return out;
}

BentPath bendPath(const std::vector<Point3>& pts, double radius) {
    std::vector<BendVertex> v(pts.size());
    for (std::size_t i = 0; i < pts.size(); ++i) {
        v[i].at = pts[i];
        v[i].point = static_cast<int>(i) - 1;
    }
    return bendVertices(v, radius);
}

namespace {

// The band's width direction after a corner from run t0 to run t1: a fold (turn in the band's plane) mirrors it about
// the crease line, a bend (turn across the flat side) carries it. True for a fold.
bool turnBand(Point3& across, const Point3& t0, const Point3& t1) {
    const Point3 n = cross3(t0, t1);
    bool fold = false;
    if (norm3(n) > 1e-9) {
        const Point3 axis = unit(n);
        const Point3 normal = unit(cross3(t0, across));
        fold = std::fabs(dot3(axis, normal)) > std::fabs(dot3(axis, across));
        if (fold) {
            const Point3 crease = unit(add(t0, t1));
            if (norm3(crease) > 0.5) across = sub(mul(crease, 2 * dot3(across, crease)), across);
        }
    }
    across = unit(sub(across, mul(t1, dot3(across, t1))));  // square to the new run
    if (norm3(across) < 0.5) across = unit(cross3(Point3{0, 0, 1}, t1));
    if (norm3(across) < 0.5) across = unit(cross3(Point3{0, 1, 0}, t1));
    return fold;
}

}  // namespace

FlatBand bandCourse(const std::vector<Point3>& pts, Point3 start, double width, double thickness) {
    FlatBand out;
    out.width = width;
    out.thickness = thickness;
    std::vector<Point3> legs;  // unit runs, with the control point they end at
    std::vector<int> endPoint;
    for (std::size_t i = 1; i < pts.size(); ++i) {
        const Point3 d = sub(pts[i], pts[i - 1]);
        if (norm3(d) < 1e-6) continue;
        legs.push_back(unit(d));
        endPoint.push_back(static_cast<int>(i) - 1);  // pts[i] is control point i - 1 (or node b)
    }
    if (legs.empty()) return out;
    Point3 across = unit(sub(start, mul(legs[0], dot3(start, legs[0]))));
    if (norm3(across) < 0.5) {
        // No wish at the start: make the first turn a bend across the flat side; straight on: flat to world Z.
        for (std::size_t k = 1; k < legs.size() && norm3(across) < 0.5; ++k) {
            const Point3 n = cross3(legs[0], legs[k]);
            if (norm3(n) > 1e-6) across = unit(n);
        }
        if (norm3(across) < 0.5) across = unit(cross3(Point3{0, 0, 1}, legs[0]));
        if (norm3(across) < 0.5) across = unit(cross3(Point3{0, 1, 0}, legs[0]));
    }
    out.across = across;
    for (std::size_t k = 1; k < legs.size(); ++k) {
        const double turn = std::acos(std::clamp(dot3(legs[k - 1], legs[k]), -1.0, 1.0)) * 180.0 / std::numbers::pi;
        if (turnBand(across, legs[k - 1], legs[k]) && turn > 0.5) {
            BandFold f;
            f.point = endPoint[k - 1];
            f.angle = turn;
            f.at = pts[static_cast<std::size_t>(f.point) + 1];
            out.folds.push_back(f);
        }
    }
    return out;
}

std::vector<BandBox> bandBoxes(const std::vector<Point3>& samples, Point3 across, const std::vector<Point3>& folds) {
    std::vector<BandBox> out;
    Point3 prevT{};
    for (std::size_t i = 1; i < samples.size(); ++i) {
        const Point3 d = sub(samples[i], samples[i - 1]);
        const double l = norm3(d);
        if (l < 1e-6) continue;
        const Point3 t = mul(d, 1.0 / l);
        if (norm3(prevT) < 0.5) {  // first run
            across = unit(sub(across, mul(t, dot3(across, t))));
            if (norm3(across) < 0.5) across = unit(cross3(Point3{0, 0, 1}, t));
            if (norm3(across) < 0.5) across = unit(cross3(Point3{0, 1, 0}, t));
        } else {
            const bool atFold = std::any_of(folds.begin(), folds.end(), [&](const Point3& f) { return dist(f, samples[i - 1]) < 1e-6; });
            if (atFold) {
                const Point3 crease = unit(add(prevT, t));
                if (norm3(crease) > 0.5) across = sub(mul(crease, 2 * dot3(across, crease)), across);
            }
            across = unit(sub(across, mul(t, dot3(across, t))));  // carried along: square to the new run, no twist
            if (norm3(across) < 0.5) across = unit(cross3(Point3{0, 0, 1}, t));
        }
        prevT = t;
        BandBox b;
        b.centre = mul(add(samples[i], samples[i - 1]), 0.5);
        b.uz = t;
        b.ux = across;
        b.uy = cross3(t, across);
        b.length = l;
        out.push_back(b);
    }
    return out;
}
std::vector<BandSection> bandSections(const std::vector<Point3>& samples, Point3 across, const std::vector<Point3>& folds, double width,
                                      double thickness) {
    std::vector<BandSection> out;
    const std::vector<BandBox> runs = bandBoxes(samples, across, folds);
    if (runs.empty()) return out;
    const double hw = width / 2;
    Point3 lift{};  // one thickness up after each fold
    auto section = [&](const Point3& at, const Point3& ux, const Point3& n) {
        out.push_back({add(add(at, mul(ux, hw)), lift), add(add(at, mul(ux, -hw)), lift), n});
    };
    auto startOf = [](const BandBox& b) { return sub(b.centre, mul(b.uz, b.length / 2)); };
    section(startOf(runs[0]), runs[0].ux, runs[0].uy);
    for (std::size_t k = 1; k < runs.size(); ++k) {
        const BandBox &a = runs[k - 1], &b = runs[k];
        const Point3 at = startOf(b);
        const bool fold = std::any_of(folds.begin(), folds.end(), [&](const Point3& f) { return dist(f, at) < 1e-6; });
        if (fold) {
            // The crease: the bisector of the two runs in the band's plane; the edges end on it.
            const Point3 crease = unit(add(a.uz, b.uz));
            const double c = dot3(crease, a.ux);
            const double reach = std::fabs(c) > 0.05 ? hw / c : hw;
            out.push_back({add(add(at, mul(crease, reach)), lift), add(add(at, mul(crease, -reach)), lift), a.uy});
            lift = add(lift, mul(a.uy, thickness));
            out.push_back({add(add(at, mul(crease, reach)), lift), add(add(at, mul(crease, -reach)), lift), b.uy});
        } else {
            section(at, unit(add(a.ux, b.ux)), unit(add(a.uy, b.uy)));
        }
    }
    const BandBox& last = runs.back();
    section(add(last.centre, mul(last.uz, last.length / 2)), last.ux, last.uy);
    return out;
}

std::shared_ptr<core::Mesh> bandMesh(const std::vector<BandSection>& sections, double thickness) {
    auto m = std::make_shared<core::Mesh>();
    const double ht = thickness / 2;
    auto quad = [&](const Point3& p0, const Point3& p1, const Point3& p2, const Point3& p3) {
        const Point3 n = unit(cross3(sub(p1, p0), sub(p3, p0)));
        const auto base = static_cast<std::uint32_t>(m->positions.size() / 3);
        for (const Point3* p : {&p0, &p1, &p2, &p3}) vertex(*m, p->x, p->y, p->z, n.x, n.y, n.z);
        m->indices.insert(m->indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
    };
    auto corners = [&](const BandSection& s) {
        return std::array<Point3, 4>{add(s.left, mul(s.normal, ht)), add(s.right, mul(s.normal, ht)), add(s.right, mul(s.normal, -ht)),
                                     add(s.left, mul(s.normal, -ht))};  // top left, top right, bottom right, bottom left
    };
    for (std::size_t i = 1; i < sections.size(); ++i) {
        const auto a = corners(sections[i - 1]), b = corners(sections[i]);
        quad(a[0], a[1], b[1], b[0]);  // top
        quad(a[2], a[3], b[3], b[2]);  // bottom
        quad(a[1], a[2], b[2], b[1]);  // right side
        quad(a[3], a[0], b[0], b[3]);  // left side
    }
    if (!sections.empty()) {
        const auto s = corners(sections.front()), e = corners(sections.back());
        quad(s[0], s[3], s[2], s[1]);
        quad(e[0], e[1], e[2], e[3]);
    }
    finish(*m);
    return m;
}

ConnectorExit connectorExit(const core::Harness& h, const core::Node& n, const lib::Library* library) {
    ConnectorExit out;
    if (n.kind != core::NodeKind::Connector) return out;
    double depth = 15.0, extra = 0.0;  // 15 mm: the box drawn for a connector without library solids
    auto clampMm = [](double v) { return std::isfinite(v) ? std::clamp(v, 0.0, 10000.0) : 0.0; };  // IO-07
    // A point or direction [x, y, z] of the attributes, in the connector frame (IO-07: three finite numbers).
    auto vec = [](const lib::Part& p, const char* key) -> std::optional<Point3> {
        const core::Json* a = p.attributes.find(key);
        if (!a || !a->isArray() || a->items().size() != 3) return std::nullopt;
        Point3 q;
        double* c[] = {&q.x, &q.y, &q.z};
        for (std::size_t i = 0; i < 3; ++i) {
            const core::Json& e = a->items()[i];
            if (!e.isNumber() || !std::isfinite(e.num()) || std::fabs(e.num()) > 1000.0) return std::nullopt;
            *c[i] = e.num();
        }
        return q;
    };
    const core::Connector* c = core::findById(h.connectors, n.ref);
    if (!c || !library) {
        out.straight = depth;
        return out;
    }
    if (!c->part.empty())
        if (auto part = library->resolve(c->part)) {
            if (part->connector && !part->connector->body.empty()) {
                depth = 0.0;
                for (const lib::BodySolid& s : part->connector->body)
                    depth = std::max(depth, s.type == "cylinder" ? s.z + s.length : s.z + s.d / 2);
            }
            extra = std::max(extra, clampMm(part->attributes.num("straight_exit_mm", 0.0)));
            // A connector with its own cable outlet (an angled M12): the bundle leaves there, unless a backshell says.
            const auto point = vec(*part, "exit_point"), dir = vec(*part, "exit_dir");
            if (point && dir && norm3(*dir) > 1e-9) {
                out.backshell = true;
                out.point = *point;
                out.dir = unit(*dir);
                out.passThrough = part->attributes.str("termination") == "idc";
            }
        }
    bool fromAccessory = false;
    for (const core::PartRef& a : c->accessories) {
        if (a.empty()) continue;
        auto part = library->resolve(a);
        if (!part) continue;
        extra = std::max(extra, clampMm(part->attributes.num("straight_exit_mm", 0.0)));
        // A backshell with a cable exit: the bundle leaves there, along its direction.
        const auto point = vec(*part, "exit_point"), dir = vec(*part, "exit_dir");
        if (!fromAccessory && point && dir && norm3(*dir) > 1e-9) {
            fromAccessory = true;
            out.backshell = true;
            out.passThrough = false;
            out.point = *point;
            out.dir = unit(*dir);
        }
    }
    out.straight = out.backshell ? extra : std::clamp(depth, 0.0, 10000.0) + extra;
    return out;
}

double straightExit(const core::Harness& h, const core::Node& n, const lib::Library* library) {
    return connectorExit(h, n, library).straight;
}
namespace {

// R3D-02, R3D-11: the frame of connector node `n` as seen from segment `s`, whose point next to the node is `next`.
// A connector whose cable leaves across its axis (an IDC socket, an angled outlet, a 90 degree backshell) is oriented
// automatically with that exit along the cable and its mating face down (rear up, world +Z; +Y for a vertical
// cable). On a connector along a flat cable (two segments) the cable passes straight through: the frame follows the
// line through the node, and each side uses the exit mirrored to its side (`mirrored`). A set rear axis wins.
struct NodeFrame {
    Point3 ux{1, 0, 0}, uy{0, 1, 0}, uz{0, 0, 1};
    bool mirrored = false;
    bool degenerate = false;
};
NodeFrame connectorFrame(const core::Harness& h, const core::Node& n, const core::Segment& s, const Point3& at, const Point3& next,
                         const ConnectorExit& e) {
    NodeFrame f;
    const double roll = n.roll3d.value_or(0.0);
    const bool lateral = e.backshell && std::fabs(e.dir.z) < 0.9;
    // The point next to the node on segment g, from the stored data (its control point, or its placed far node).
    auto adjacent = [&](const core::Segment& g) -> std::optional<Point3> {
        if (!g.path3d.empty()) return g.a == n.id ? g.path3d.front() : g.path3d.back();
        if (const core::Node* far = core::findById(h.nodes, g.a == n.id ? g.b : g.a); far && far->position3d) return *far->position3d;
        return std::nullopt;
    };
    std::optional<Point3> otherNext;  // IDC connector along a flat cable: the point next to it on its other segment
    Point3 refNext = next;            // otherwise one frame for all its segments: the first segment's point
    if (lateral) {
        const core::Segment* other = nullptr;
        const core::Segment* first = nullptr;
        int count = 0;
        for (const core::Segment& g : h.segments)
            if (g.a == n.id || g.b == n.id) {
                ++count;
                if (!first) first = &g;
                if (g.id != s.id) other = &g;
            }
        if (e.passThrough && count == 2 && other) otherNext = adjacent(*other);
        else if (first && first->id != s.id)
            if (const auto q = adjacent(*first)) refNext = *q;
    }
    if (n.axis3d || !lateral) {
        Point3 axis = n.axis3d ? *n.axis3d : sub(next, at);
        f.degenerate = norm3(axis) < 1e-9;
        if (f.degenerate) axis = {0, 0, 1};
        frameOf(axis, f.ux, f.uy, f.uz, roll);
        if (lateral && otherNext) {
            const Point3 w = add(mul(f.ux, e.dir.x), add(mul(f.uy, e.dir.y), mul(f.uz, e.dir.z)));
            f.mirrored = dot3(sub(next, at), w) < 0;
        }
        return f;
    }
    f.mirrored = otherNext.has_value();
    Point3 target = otherNext ? sub(next, *otherNext) : sub(refNext, at);
    if (norm3(target) < 1e-9) {
        f.degenerate = true;
        target = {1, 0, 0};
    }
    target = unit(target);
    const Point3 up = std::fabs(target.z) < 0.999 ? Point3{0, 0, 1} : Point3{0, 1, 0};
    f.uz = unit(sub(up, mul(target, dot3(up, target))));
    Point3 v{e.dir.x, e.dir.y, 0.0};
    if (f.mirrored) v = mul(v, -1.0);
    if (norm3(v) < 1e-9) v = {0, 1, 0};
    v = unit(v);
    const double phi = std::atan2(v.y, v.x);
    const Point3 q = cross3(f.uz, target);
    f.ux = add(mul(target, std::cos(phi)), mul(q, -std::sin(phi)));
    f.uy = add(mul(target, std::sin(phi)), mul(q, std::cos(phi)));
    if (roll != 0.0) {
        const double a = roll * kPi / 180.0, c = std::cos(a), sn = std::sin(a);
        const Point3 x = f.ux, y = f.uy;
        f.ux = add(mul(x, c), mul(y, sn));
        f.uy = add(mul(y, c), mul(x, -sn));
    }
    return f;
}

}  // namespace
BentPath segmentPath(const core::Harness& h, const core::Segment& s, const std::vector<Point3>& pts, double radius,
                     const lib::Library* library, const std::set<int>* sharp) {
    const std::size_t m = s.path3d.size();
    if (pts.size() != m + 2) return bendPath(pts, radius);
    // Distance of the arc ends from a corner placed `s0 + t` from `origin` along `dir`, turning towards `other`: the
    // t that makes the arc start where the straight part ends (a few fixed-point steps; at most 10 radii).
    auto offset = [&](const Point3& origin, const Point3& dir, double s0, const Point3& other) {
        double t = radius;
        for (int it = 0; it < 16; ++it) {
            const Point3 corner = add(origin, mul(dir, s0 + t));
            const Point3 w = sub(other, corner);
            if (norm3(w) < 1e-9) return 0.0;
            const double theta = std::acos(std::clamp(dot3(mul(dir, -1.0), unit(w)), -1.0, 1.0));
            if (theta > std::numbers::pi - 1e-4) return 0.0;  // `other` is straight ahead: no bend
            const double next = std::min(radius / std::tan(theta / 2), 10 * radius);
            const bool done = std::fabs(next - t) < 1e-6;
            t = next;
            if (done) break;
        }
        return t;
    };
    // Through points: control points carrying a routing aid (matched on the stored points, so a point being dragged
    // keeps its aid), with half the aid's width.
    std::map<std::size_t, double> through;
    for (const core::RoutingAid& aid : h.aids) {
        if (aid.segment != s.id) continue;
        for (std::size_t k = 0; k < m; ++k) {
            if (dist(aid.position, s.path3d[k]) > 1e-3) continue;
            double width = 0.0;
            if (library && !aid.part.empty())
                if (auto part = library->resolve(aid.part)) {
                    const double w = part->attributes.num("width_mm", 0.0);
                    width = std::isfinite(w) ? std::clamp(w, 0.0, 1000.0) : 0.0;
                }
            through[k] = std::max(through.contains(k) ? through[k] : 0.0, width / 2);
        }
    }
    const core::Node* na = core::findById(h.nodes, s.a);
    const core::Node* nb = core::findById(h.nodes, s.b);
    // R3D-11: where and along what the bundle leaves a connector node: its exit (the rear of the body, or the exit
    // of its backshell) in the node frame (rear axis Node::axis3d, else towards `other`; roll Node::roll3d).
    struct Leave {
        Point3 start, dir;
        double straight = 0.0;
        core::Id node;
        bool directed = false;  // a set rear axis or a backshell exit: the bundle may have to turn after it
    };
    auto leave = [&](const core::Node* n, const Point3& at, const Point3& other) -> std::optional<Leave> {
        if (!n || n->kind != core::NodeKind::Connector) return std::nullopt;
        const ConnectorExit e = connectorExit(h, *n, library);
        const NodeFrame f = connectorFrame(h, *n, s, at, other, e);
        const double m = f.mirrored ? -1.0 : 1.0;  // the other side of a connector the cable passes through
        Leave l;
        l.directed = (n->axis3d.has_value() || e.backshell) && !f.degenerate;
        l.start = add(at, add(mul(f.ux, m * e.point.x), add(mul(f.uy, m * e.point.y), mul(f.uz, e.point.z))));
        l.dir = unit(add(mul(f.ux, m * e.dir.x), add(mul(f.uy, m * e.dir.y), mul(f.uz, e.dir.z))));
        l.straight = e.straight;
        l.node = n->id;
        return l;
    };
    // The corner after the straight run, turning towards `other` (none when `other` is straight ahead).
    auto exitCorner = [&](const Leave& l, const Point3& other) -> std::optional<BendVertex> {
        if (!l.directed) return std::nullopt;  // automatic axis: the bundle leaves towards the next point
        const double t = offset(l.start, l.dir, l.straight, other);
        if (t < 1e-6) return std::nullopt;
        BendVertex x;
        x.at = add(l.start, mul(l.dir, l.straight + t));
        x.node = l.node;
        return x;
    };
    std::vector<BendVertex> v;
    v.push_back({pts.front(), -1, false, 0.0, {}});
    if (const auto l = leave(na, pts.front(), pts[1])) {
        if (dist(l->start, pts.front()) > 1e-9) v.push_back({l->start, -1, false, 0.0, {}});  // inside the backshell
        v.back().straightNext = l->straight;
        if (auto corner = exitCorner(*l, pts[1])) v.push_back(*corner);
    }    for (std::size_t k = 0; k < m; ++k) {
        const Point3 p = pts[k + 1], prev = pts[k], next = pts[k + 2];
        const auto it = through.find(k);
        if (it == through.end()) {
            const bool fold = sharp && sharp->contains(static_cast<int>(k));  // a flat cable fold: a sharp crease
            v.push_back({p, static_cast<int>(k), !fold, 0.0, {}});
            continue;
        }
        const double half = it->second;
        Point3 d = unit(add(unit(sub(p, prev)), unit(sub(next, p))));
        if (norm3(d) < 0.5) d = unit(sub(next, prev));
        if (norm3(d) < 0.5) {
            v.push_back({p, static_cast<int>(k), true, 0.0, {}});
            continue;
        }
        if (const double t1 = offset(p, mul(d, -1.0), half, prev); t1 > 1e-6)
            v.push_back({sub(p, mul(d, half + t1)), static_cast<int>(k), true, half, {}});
        else
            v.back().straightNext = std::max(v.back().straightNext, half);
        v.push_back({p, static_cast<int>(k), false, half, {}});
        if (const double t2 = offset(p, d, half, next); t2 > 1e-6) v.push_back({add(p, mul(d, half + t2)), static_cast<int>(k), true, 0.0, {}});
    }
    if (const auto l = leave(nb, pts.back(), pts[m])) {
        if (auto corner = exitCorner(*l, pts[m])) {
            corner->straightNext = l->straight;
            v.push_back(*corner);
        } else {
            v.back().straightNext = std::max(v.back().straightNext, l->straight);
        }
        if (dist(l->start, pts.back()) > 1e-9) v.push_back({l->start, -1, false, 0.0, {}});
    }
    v.push_back({pts.back(), -1, false, 0.0, {}});    return bendVertices(v, radius);
}

Placement place(const core::Harness& h, const lib::Library* library) {
    return place(h, layout::analyze(h, library), library);
}

namespace {

// Bend radius a segment is drawn with: its minimum, at least its own diameter.
double segmentRadius(const core::Harness& h, const core::Segment& s, const layout::Analysis& an, const lib::Library* library) {
    const auto load = an.segments.find(s.id);
    const double tube = std::max(kMinTube, load != an.segments.end() ? load->second.diameter : 0.0);
    return std::max(tube, layout::minBendRadius(h, s.id, an, library).radius);
}

}  // namespace

Placement place(const core::Harness& h, const layout::Analysis& an, const lib::Library* library) {
    Placement p;
    const layout::Flat flat = layout::flatten(h);
    for (const core::Node& n : h.nodes) {
        if (n.position3d) {
            p.node[n.id] = *n.position3d;
            p.placed[n.id] = true;
            continue;
        }
        const auto f = flat.pos.find(n.id);
        p.node[n.id] = f != flat.pos.end() ? Point3{f->second.x, -f->second.y, 0.0} : Point3{};
        p.placed[n.id] = false;
    }
    // A node not placed yet next to placed ones (e.g. a connector added after the 3D routing): at its layout offset
    // from its placed neighbour, so it shows up beside the routed harness instead of at the layout's own place.
    {
        std::set<core::Id> anchored;
        for (const auto& [id, placed] : p.placed)
            if (placed) anchored.insert(id);
        if (!anchored.empty())
            for (bool grew = true; grew;) {
                grew = false;
                for (const core::Segment& s : h.segments)
                    for (const auto& [from, to] : {std::pair{s.a, s.b}, std::pair{s.b, s.a}}) {
                        if (!anchored.contains(from) || anchored.contains(to) || !p.node.contains(to)) continue;
                        const auto fa = flat.pos.find(from), fb = flat.pos.find(to);
                        if (fa == flat.pos.end() || fb == flat.pos.end()) continue;
                        const Point3 at = p.node.at(from);
                        p.node[to] = Point3{at.x + fb->second.x - fa->second.x, at.y - (fb->second.y - fa->second.y), at.z};
                        anchored.insert(to);
                        grew = true;
                    }
            }
    }
    for (const core::Segment& s : h.segments) {
        const auto a = p.node.find(s.a), b = p.node.find(s.b);
        if (a == p.node.end() || b == p.node.end()) continue;
        std::vector<Point3> pts{a->second};
        pts.insert(pts.end(), s.path3d.begin(), s.path3d.end());
        pts.push_back(b->second);
        // NET-22: one flat cable and nothing else on the segment: a flat band of the part's width and thickness.
        // It starts with its width along the contact rows of an IDC connector at node a (the connector frame's x);
        // turns in its own plane are folds, sharp corners.
        std::set<int> folds;
        if (const auto load = an.segments.find(s.id); load != an.segments.end())
            if (const auto band = layout::flatBand(h, load->second, library)) {
                Point3 start{};
                if (const core::Node* na = core::findById(h.nodes, s.a); na && na->kind == core::NodeKind::Connector)
                    if (norm3(sub(pts[1], pts[0])) > 1e-9) start = connectorFrame(h, *na, s, pts[0], pts[1], connectorExit(h, *na, library)).ux;
                FlatBand fb = bandCourse(pts, start, band->first, band->second);
                for (const BandFold& f : fb.folds) folds.insert(f.point);
                p.bands[s.id] = std::move(fb);
            }
        BentPath bent = segmentPath(h, s, pts, segmentRadius(h, s, an, library), library, folds.empty() ? nullptr : &folds);
        if (auto band = p.bands.find(s.id); band != p.bands.end()) {  // where the folds are along the path
            double at = 0;
            for (const PathPiece& piece : bent.pieces) {
                at += piece.length();
                for (BandFold& f : band->second.folds)
                    if (!piece.arc && dist(piece.b, f.at) < 1e-6) f.distance = at;
            }
        }
        if (p.placed[s.a] && p.placed[s.b]) p.length3d[s.id] = bent.length;
        p.bent[s.id] = std::move(bent);
        p.path[s.id] = std::move(pts);
    }
    // Connector orientation and bodies (R3D-02, LIB-03).
    for (const core::Node& n : h.nodes) {
        if (n.kind != core::NodeKind::Connector) continue;
        const Point3 at = p.node.at(n.id);
        NodeBody b;
        b.origin = at;
        // The frame the cable exit uses (connectorFrame), seen from the first segment at the node.
        bool framed = false;
        const ConnectorExit exit = connectorExit(h, n, library);
        for (const core::Segment& s : h.segments) {
            if (s.a != n.id && s.b != n.id) continue;
            const auto& pts = p.path.at(s.id);
            const Point3 next = s.a == n.id ? pts[1] : pts[pts.size() - 2];
            if (norm3(sub(next, at)) <= 1e-6) continue;
            const NodeFrame fr = connectorFrame(h, n, s, at, next, exit);
            b.ux = fr.ux, b.uy = fr.uy, b.uz = fr.uz;
            framed = true;
            break;
        }
        if (!framed) frameOf(n.axis3d ? *n.axis3d : Point3{0, 0, 1}, b.ux, b.uy, b.uz, n.roll3d.value_or(0.0));
        p.axis[n.id] = b.uz;
        const core::Connector* c = core::findById(h.connectors, n.ref);
        std::optional<lib::Part> part;
        if (c && library && !c->part.empty())
            if (auto r = library->resolve(c->part)) part = std::move(*r);
        auto local = [&](double x, double y, double z) { return add(at, add(mul(b.ux, x), add(mul(b.uy, y), mul(b.uz, z)))); };
        auto direction = [&](double x, double y, double z) { return add(mul(b.ux, x), add(mul(b.uy, y), mul(b.uz, z))); };
        // A library solid in the node frame; one with its own axis gets a frame along it, its y as near the
        // connector y as it can (LIB-06: an angled backshell exit).
        auto solidOf = [&](const lib::BodySolid& s) {
            Solid3d o;
            o.cylinder = s.type == "cylinder";
            o.origin = local(s.x, s.y, s.z);
            o.ux = b.ux, o.uy = b.uy, o.uz = b.uz;
            if (s.ax != 0.0 || s.ay != 0.0 || s.az != 1.0) {
                o.uz = unit(direction(s.ax, s.ay, s.az));
                Point3 y = sub(b.uy, mul(o.uz, dot3(b.uy, o.uz)));
                if (norm3(y) < 1e-6) y = sub(b.ux, mul(o.uz, dot3(b.ux, o.uz)));
                o.uy = unit(y);
                o.ux = cross3(o.uy, o.uz);
            }
            o.w = s.w, o.h = s.h, o.d = s.d, o.diameter = s.diameter, o.length = s.length;
            return o;
        };
        if (part && part->connector && !part->connector->body.empty()) {
            b.fromLibrary = true;
            for (const lib::BodySolid& s : part->connector->body) b.solids.push_back(solidOf(s));
        } else {
            double w = 20, hh = 20;
            if (part && part->connector && part->connector->face.width > 0) {
                w = part->connector->face.width;
                hh = part->connector->face.height > 0 ? part->connector->face.height : w;
            }
            Solid3d o;
            o.origin = local(0, 0, 7.5);
            o.ux = b.ux, o.uy = b.uy, o.uz = b.uz;
            o.w = w, o.h = hh, o.d = 15;
            b.solids.push_back(o);
        }
        // LIB-06: the bodies of its backshell and accessories, in the same frame.
        b.accessoryFrom = b.solids.size();
        if (c && library)
            for (const core::PartRef& a : c->accessories) {
                if (a.empty()) continue;
                if (auto acc = library->resolve(a); acc && !acc->body.empty())
                    for (const lib::BodySolid& s : acc->body) b.solids.push_back(solidOf(s));
            }
        if (part && !part->stepModel.empty() && !part->source.empty()) {
            std::error_code ec;
            const std::filesystem::path f = (std::filesystem::path(part->source).parent_path() / std::filesystem::path(part->stepModel)).lexically_normal();
            if (std::filesystem::is_regular_file(f, ec)) b.stepFile = f.string();
        }
        p.bodies[n.id] = std::move(b);
    }
    return p;
}

std::vector<LengthNote> fixedLengthNotes(const core::Harness& h, const lib::Library* library, double slack) {
    std::vector<LengthNote> out;
    const Placement p = place(h, library);
    for (const core::Segment& s : h.segments) {
        if (!s.fixed) continue;
        const auto l = p.length3d.find(s.id);
        if (l == p.length3d.end()) continue;
        if (l->second > s.length + 0.5 || l->second < s.length - slack) out.push_back({s.id, s.length, l->second});
    }
    return out;
}

core::CommandList lengthCommands(const core::Harness& h, const lib::Library* library) {
    core::CommandList cmds;
    const Placement p = place(h, library);
    for (const core::Segment& s : h.segments) {
        if (s.fixed) continue;
        const auto l = p.length3d.find(s.id);
        if (l == p.length3d.end()) continue;
        const double len = roundLength(l->second);
        if (std::fabs(len - s.length) < 1e-9) continue;
        core::Segment n = s;
        n.length = len;
        cmds.push_back(core::makeUpdate(std::move(n)));
    }
    return cmds;
}

std::vector<std::string> updateLengthsFrom3d(core::HarnessDocument& doc, const lib::Library* library) {
    core::CommandList cmds = lengthCommands(doc.harness(), library);
    std::vector<std::string> names;
    if (cmds.empty()) return names;
    const Placement p = place(doc.harness(), library);
    for (const core::Segment& s : doc.harness().segments)
        if (!s.fixed && p.length3d.contains(s.id) && std::fabs(roundLength(p.length3d.at(s.id)) - s.length) > 1e-9) names.push_back(s.name);
    doc.beginGroup("Lengths from 3D");
    doc.execute("Lengths from 3D", std::move(cmds));
    doc.execute("Update lengths", layout::syncLengthCommands(doc.harness()));
    doc.endGroup();
    return names;
}

void moveNodes3d(core::HarnessDocument& doc, const std::vector<std::pair<Id, Point3>>& moves, const lib::Library* library) {
    core::CommandList cmds;
    for (const auto& [id, pos] : moves)
        if (const core::Node* n = core::findById(doc.harness().nodes, id)) {
            const Point3 q = round01(pos);
            if (n->position3d == q) continue;
            core::Node m = *n;
            m.position3d = q;
            cmds.push_back(core::makeUpdate(std::move(m)));
        }
    if (cmds.empty()) return;
    executeWithLengths(doc, "Move in 3D", std::move(cmds), library);
}

core::Result<void> setSegmentPath3d(core::HarnessDocument& doc, const Id& segment, std::vector<Point3> points, const lib::Library* library) {
    const core::Segment* s = core::findById(doc.harness().segments, segment);
    if (!s) return core::fail(core::ErrorCode::NotFound, "segment not found");
    if (points.size() > 1024) return core::fail(core::ErrorCode::InvalidFormat, "more than 1024 points");
    for (Point3& q : points) {
        if (!std::isfinite(q.x) || !std::isfinite(q.y) || !std::isfinite(q.z) || std::fabs(q.x) > 1e7 || std::fabs(q.y) > 1e7 ||
            std::fabs(q.z) > 1e7)
            return core::fail(core::ErrorCode::InvalidFormat, "point out of range");
        q = round01(q);
    }
    if (s->path3d == points) return {};
    core::CommandList cmds;
    // R3D-07: an aid on a control point follows it (same index when no point was added or removed).
    if (points.size() == s->path3d.size())
        for (const core::RoutingAid& a : doc.harness().aids) {
            if (a.segment != segment) continue;
            for (std::size_t k = 0; k < points.size(); ++k)
                if (norm3(sub(a.position, s->path3d[k])) < 1e-6 && !(points[k] == s->path3d[k])) {
                    core::RoutingAid m = a;
                    m.position = points[k];
                    cmds.push_back(core::makeUpdate(std::move(m)));
                    break;
                }
        }
    core::Segment n = *s;
    n.path3d = std::move(points);
    cmds.push_back(core::makeUpdate(std::move(n)));
    executeWithLengths(doc, "Edit 3D path", std::move(cmds), library);
    return {};
}

core::Result<void> setNodeAxis3d(core::HarnessDocument& doc, const Id& node, std::optional<Point3> axis) {
    const core::Node* n = core::findById(doc.harness().nodes, node);
    if (!n) return core::fail(core::ErrorCode::NotFound, "node not found");
    if (axis) {
        if (!std::isfinite(axis->x) || !std::isfinite(axis->y) || !std::isfinite(axis->z) || norm3(*axis) < 1e-9)
            return core::fail(core::ErrorCode::InvalidFormat, "the axis needs a direction");
        const Point3 u = unit(*axis);
        axis = Point3{std::round(u.x * 1e6) / 1e6, std::round(u.y * 1e6) / 1e6, std::round(u.z * 1e6) / 1e6};
    }
    if (n->axis3d == axis) return {};
    core::Node m = *n;
    m.axis3d = axis;
    core::CommandList cmds;
    cmds.push_back(core::makeUpdate(std::move(m)));
    doc.execute("Orient in 3D", std::move(cmds));
    return {};
}

core::Result<void> setNodeRoll3d(core::HarnessDocument& doc, const Id& node, double degrees) {
    const core::Node* n = core::findById(doc.harness().nodes, node);
    if (!n) return core::fail(core::ErrorCode::NotFound, "node not found");
    if (!std::isfinite(degrees)) return core::fail(core::ErrorCode::InvalidFormat, "the roll needs an angle");
    double r = std::fmod(degrees, 360.0);
    if (r < 0) r += 360.0;
    r = std::round(r * 100.0) / 100.0;
    if (r >= 360.0) r = 0.0;
    const std::optional<double> roll = r == 0.0 ? std::nullopt : std::optional<double>(r);  // 0 is the default
    if (n->roll3d == roll) return {};
    core::Node m = *n;
    m.roll3d = roll;
    core::CommandList cmds;
    cmds.push_back(core::makeUpdate(std::move(m)));
    doc.execute("Turn connector", std::move(cmds));
    return {};
}

double rollToward(const Point3& axis, const Point3& keyDirection) {
    Point3 ux, uy, uz;
    frameOf(axis, ux, uy, uz);
    const double x = keyDirection.x * ux.x + keyDirection.y * ux.y + keyDirection.z * ux.z;
    const double y = keyDirection.x * uy.x + keyDirection.y * uy.y + keyDirection.z * uy.z;
    if (std::hypot(x, y) < 1e-9) return 0.0;
    // The key (uy) turned by the roll lands on the direction: uy' = uy cos - ux sin.
    double deg = std::atan2(-x, y) * 180.0 / kPi;
    if (deg < 0) deg += 360.0;
    return deg;
}

core::Result<core::Id> addRoutingAid(core::HarnessDocument& doc, const Id& segment, Point3 at, const core::PartRef& part, const lib::Library* library) {
    const core::Segment* s = core::findById(doc.harness().segments, segment);
    if (!s) return core::fail(core::ErrorCode::NotFound, "segment not found");
    if (!std::isfinite(at.x) || !std::isfinite(at.y) || !std::isfinite(at.z)) return core::fail(core::ErrorCode::InvalidFormat, "point out of range");
    const Placement p = place(doc.harness(), library);
    const std::vector<Point3>& pts = p.path.at(segment);
    std::size_t piece = 0;
    double off = 0;
    Point3 q = round01(nearestOnPolyline(pts, at, piece, off));
    std::vector<Point3> path = s->path3d;
    bool existing = false;
    for (const Point3& c : path)
        if (norm3(sub(c, q)) < 1.0) {
            q = c;
            existing = true;
            break;
        }
    if (!existing) {
        if (norm3(sub(q, pts.front())) < 1e-6 || norm3(sub(q, pts.back())) < 1e-6)
            return core::fail(core::ErrorCode::InvalidFormat, "a routing aid goes on the run of a segment, not on its end node");
        path.insert(path.begin() + static_cast<std::ptrdiff_t>(piece), q);  // pts[piece] is node a or point piece - 1
    }
    core::RoutingAid a;
    a.id = core::newUuid();
    a.segment = segment;
    a.position = q;
    a.part = part;
    const Id id = a.id;
    core::CommandList cmds;
    cmds.push_back(core::makeAdd(std::move(a)));
    if (!existing) {
        core::Segment n = *s;
        n.path3d = std::move(path);
        cmds.push_back(core::makeUpdate(std::move(n)));
    }
    executeWithLengths(doc, "Add routing aid", std::move(cmds), library);
    return id;
}

double aidOffPath(const core::Harness& h, const Placement& p, const core::RoutingAid& aid) {
    const core::Segment* s = core::findById(h.segments, aid.segment);
    if (!s) return -1;
    // Against the path the bundle really takes, along its bends: an aid on a corner point is off the arc.
    const auto bent = p.bent.find(s->id);
    if (bent == p.bent.end() || bent->second.samples.empty()) return -1;
    std::size_t piece = 0;
    double d = 0;
    nearestOnPolyline(bent->second.samples, aid.position, piece, d);
    return d;
}

std::size_t placeFromLayout(core::HarnessDocument& doc, double z, const lib::Library* library) {
    const Placement p = place(doc.harness(), library);
    const bool started = std::any_of(p.placed.begin(), p.placed.end(), [](const auto& kv) { return kv.second; });
    core::CommandList cmds;
    for (const core::Node& n : doc.harness().nodes) {
        if (n.position3d) continue;
        core::Node m = n;
        Point3 q = p.node.at(n.id);
        if (!started) q.z = z;  // otherwise where it is shown: beside its placed neighbour
        m.position3d = round01(q);
        cmds.push_back(core::makeUpdate(std::move(m)));
    }
    const std::size_t count = cmds.size();
    if (count) executeWithLengths(doc, "Place in 3D from layout", std::move(cmds), library);
    return count;
}

NodeMove3d planNodeMove3d(const core::Harness& h, const layout::Analysis& an, const lib::Library* library, const Id& node, Point3 target,
                          bool keepFixed) {
    NodeMove3d out;
    const Placement base = place(h, an, library);
    const auto start = base.node.find(node);
    if (start == base.node.end()) return out;
    const layout::Flat flat = layout::flatten(h);
    layout::DragSide side;
    if (flat.pos.contains(node)) side = layout::dragSide(h, flat, node, {node});
    if (side.nodes.empty()) side.nodes = {node};
    Point3 q = target;
    if (const core::Segment* s = side.segment.empty() ? nullptr : core::findById(h.segments, side.segment);
        s && base.node.contains(side.anchor)) {
        out.segment = s->id;
        out.fixed = s->fixed;
        // The path of the segment with the node at `at` (path_3d runs from node a to node b).
        auto pathWith = [&](const Point3& at) {
            std::vector<Point3> p{s->a == node ? at : base.node.at(side.anchor)};
            p.insert(p.end(), s->path3d.begin(), s->path3d.end());
            p.push_back(s->a == node ? base.node.at(side.anchor) : at);
            return p;
        };
        const double r = segmentRadius(h, *s, an, library);
        if (s->fixed && keepFixed && base.placed.at(side.anchor)) {
            // From the point before the node (its last control point, or the anchor).
            const Point3 from = s->path3d.empty() ? base.node.at(side.anchor) : (s->a == node ? s->path3d.front() : s->path3d.back());
            Point3 dir = unit(sub(target, from));
            if (norm3(dir) < 0.5) dir = unit(sub(start->second, from));
            auto lengthAt = [&](double d) { return segmentPath(h, *s, pathWith(add(from, mul(dir, d))), r, library).length; };
            if (norm3(dir) > 0.5 && lengthAt(0) <= s->length) {
                double lo = 0, hi = std::max(1.0, s->length);
                while (lengthAt(hi) < s->length && hi < 1e7) hi *= 2;
                for (int i = 0; i < 60; ++i) {
                    const double mid = (lo + hi) / 2;
                    (lengthAt(mid) < s->length ? lo : hi) = mid;
                }
                q = add(from, mul(dir, (lo + hi) / 2));
                out.held = true;
            }
        }
        out.length = segmentPath(h, *s, pathWith(q), r, library).length;
    }
    const Point3 delta = sub(q, start->second);
    out.nodes[node] = q;
    const std::set<Id> carried(side.nodes.begin(), side.nodes.end());
    for (const Id& n : side.nodes)
        if (n != node && base.placed.contains(n) && base.placed.at(n)) out.nodes[n] = add(base.node.at(n), delta);
    for (const core::Segment& g : h.segments) {
        if (!carried.contains(g.a) || !carried.contains(g.b) || g.path3d.empty()) continue;
        std::vector<Point3> p = g.path3d;
        for (Point3& x : p) x = add(x, delta);
        out.paths[g.id] = std::move(p);
        for (const core::RoutingAid& a : h.aids)
            if (a.segment == g.id) out.aids[a.id] = add(a.position, delta);
    }
    return out;
}

core::Harness withMove(core::Harness h, const NodeMove3d& m) {
    for (core::Node& n : h.nodes)
        if (const auto it = m.nodes.find(n.id); it != m.nodes.end()) n.position3d = it->second;
    for (core::Segment& s : h.segments)
        if (const auto it = m.paths.find(s.id); it != m.paths.end()) s.path3d = it->second;
    for (core::RoutingAid& a : h.aids)
        if (const auto it = m.aids.find(a.id); it != m.aids.end()) a.position = it->second;
    return h;
}

void applyNodeMove3d(core::HarnessDocument& doc, const NodeMove3d& m, const lib::Library* library) {
    core::CommandList cmds;
    for (const auto& [id, pos] : m.nodes)
        if (const core::Node* n = core::findById(doc.harness().nodes, id)) {
            const Point3 q = round01(pos);
            if (n->position3d == q) continue;
            core::Node c = *n;
            c.position3d = q;
            cmds.push_back(core::makeUpdate(std::move(c)));
        }
    for (const auto& [id, pts] : m.paths)
        if (const core::Segment* s = core::findById(doc.harness().segments, id)) {
            core::Segment c = *s;
            c.path3d = pts;
            for (Point3& x : c.path3d) x = round01(x);
            if (c.path3d == s->path3d) continue;
            cmds.push_back(core::makeUpdate(std::move(c)));
        }
    for (const auto& [id, pos] : m.aids)
        if (const core::RoutingAid* a = core::findById(doc.harness().aids, id)) {
            core::RoutingAid c = *a;
            c.position = round01(pos);
            if (c.position == a->position) continue;
            cmds.push_back(core::makeUpdate(std::move(c)));
        }
    if (cmds.empty()) return;
    executeWithLengths(doc, "Move in 3D", std::move(cmds), library);
}

Point3 limitControlPoint(const core::Harness& h, const layout::Analysis& an, const lib::Library* library, const Id& segment, int index,
                         Point3 from, Point3 target) {
    const core::Segment* s = core::findById(h.segments, segment);
    if (!s || !s->fixed || index < 0 || index >= static_cast<int>(s->path3d.size())) return target;
    const Placement base = place(h, an, library);
    if (!base.placed.contains(s->a) || !base.placed.contains(s->b) || !base.placed.at(s->a) || !base.placed.at(s->b)) return target;
    const double r = segmentRadius(h, *s, an, library);
    auto lengthAt = [&](double t) {
        std::vector<Point3> pts{base.node.at(s->a)};
        pts.insert(pts.end(), s->path3d.begin(), s->path3d.end());
        pts.push_back(base.node.at(s->b));
        pts[static_cast<std::size_t>(index) + 1] = add(from, mul(sub(target, from), t));
        return segmentPath(h, *s, pts, r, library).length;
    };
    const double limit = s->length + 1e-6;
    if (lengthAt(1) <= limit || lengthAt(0) > limit) return target;
    double lo = 0, hi = 1;
    for (int i = 0; i < 50; ++i) {
        const double mid = (lo + hi) / 2;
        (lengthAt(mid) <= limit ? lo : hi) = mid;
    }
    return add(from, mul(sub(target, from), lo));
}

// ---- drawing ---------------------------------------------------------------------------------------------

std::shared_ptr<const core::Mesh> unitCylinder(int sides) {
    auto m = std::make_shared<core::Mesh>();
    const double r = 0.5;
    for (int i = 0; i <= sides; ++i) {  // side: two rings with radial normals
        const double a = 2 * std::numbers::pi * i / sides, c = std::cos(a), s = std::sin(a);
        vertex(*m, r * c, r * s, 0, c, s, 0);
        vertex(*m, r * c, r * s, 1, c, s, 0);
    }
    for (int i = 0; i < sides; ++i) {
        const auto k = static_cast<std::uint32_t>(2 * i);
        m->indices.insert(m->indices.end(), {k, k + 2, k + 1, k + 1, k + 2, k + 3});
    }
    for (int cap = 0; cap < 2; ++cap) {  // flat caps
        const double z = cap, nz = cap ? 1 : -1;
        const auto centre = static_cast<std::uint32_t>(m->positions.size() / 3);
        vertex(*m, 0, 0, z, 0, 0, nz);
        for (int i = 0; i <= sides; ++i) {
            const double a = 2 * std::numbers::pi * i / sides;
            vertex(*m, r * std::cos(a), r * std::sin(a), z, 0, 0, nz);
        }
        for (int i = 0; i < sides; ++i) {
            const auto k = centre + 1 + static_cast<std::uint32_t>(i);
            if (cap) m->indices.insert(m->indices.end(), {centre, k, k + 1});
            else m->indices.insert(m->indices.end(), {centre, k + 1, k});
        }
    }
    finish(*m);
    return m;
}

std::shared_ptr<const core::Mesh> unitSphere(int rings, int sides) {
    auto m = std::make_shared<core::Mesh>();
    for (int i = 0; i <= rings; ++i) {
        const double t = std::numbers::pi * i / rings, st = std::sin(t), ct = std::cos(t);
        for (int j = 0; j <= sides; ++j) {
            const double p = 2 * std::numbers::pi * j / sides;
            const double nx = st * std::cos(p), ny = st * std::sin(p), nz = ct;
            vertex(*m, 0.5 * nx, 0.5 * ny, 0.5 * nz, nx, ny, nz);
        }
    }
    const auto row = static_cast<std::uint32_t>(sides + 1);
    for (int i = 0; i < rings; ++i)
        for (int j = 0; j < sides; ++j) {
            const auto k = static_cast<std::uint32_t>(i) * row + static_cast<std::uint32_t>(j);
            m->indices.insert(m->indices.end(), {k, k + row, k + 1, k + 1, k + row, k + row + 1});
        }
    finish(*m);
    return m;
}

std::shared_ptr<const core::Mesh> unitCube() {
    auto m = std::make_shared<core::Mesh>();
    struct Face {
        Point3 n, u, v;  // outward normal and two axes across the face with cross(u, v) = n
    };
    const Face faces[] = {{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}},  {{-1, 0, 0}, {0, 1, 0}, {0, 0, -1}},
                          {{0, 1, 0}, {0, 0, 1}, {1, 0, 0}},  {{0, -1, 0}, {0, 0, 1}, {-1, 0, 0}},
                          {{0, 0, 1}, {1, 0, 0}, {0, 1, 0}},  {{0, 0, -1}, {1, 0, 0}, {0, -1, 0}}};
    for (const Face& f : faces) {
        const auto base = static_cast<std::uint32_t>(m->positions.size() / 3);
        for (const auto& [a, b] : {std::pair{-1.0, -1.0}, {1.0, -1.0}, {1.0, 1.0}, {-1.0, 1.0}})
            vertex(*m, 0.5 * (f.n.x + a * f.u.x + b * f.v.x), 0.5 * (f.n.y + a * f.u.y + b * f.v.y),
                   0.5 * (f.n.z + a * f.u.z + b * f.v.z), f.n.x, f.n.y, f.n.z);
        m->indices.insert(m->indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
    }
    finish(*m);
    return m;
}

void HarnessLayer::clear(render::Scene& scene) {
    if (m_scene == &scene && m_epoch == scene.epoch())
        for (render::InstanceId id : m_instances) scene.removeInstance(id);
    m_instances.clear();
    m_picks.clear();
}

void HarnessLayer::build(render::Scene& scene, const core::Harness& h, const Placement& p, const layout::Analysis& a,
                         const std::vector<Id>& selected, const std::optional<Id>& showPointsOf) {
    clear(scene);
    if (m_scene != &scene || m_epoch != scene.epoch()) {
        m_scene = &scene;
        m_epoch = scene.epoch();
        m_cylinder = scene.addMesh(unitCylinder());
        m_sphere = scene.addMesh(unitSphere());
        m_cube = scene.addMesh(unitCube());
        m_bands.clear();
    }
    std::size_t bandsUsed = 0;
    const std::set<Id> sel(selected.begin(), selected.end());
    auto add = [&](render::MeshHandle mesh, const render::Mat4& m, std::uint32_t rgba, HarnessPick pick, bool isSelected) {
        const auto user = kHarnessUserBit | static_cast<std::uint32_t>(m_picks.size());
        const render::InstanceId id = scene.addInstance(mesh, m, rgba, user);
        if (isSelected) scene.setSelected(id, true);
        m_instances.push_back(id);
        m_picks.push_back(std::move(pick));
    };
    std::map<Id, double> nodeSize;  // largest bundle at each node
    for (const core::Segment& s : h.segments) {
        const auto path = p.path.find(s.id);
        if (path == p.path.end()) continue;
        const auto load = a.segments.find(s.id);
        const double d = std::max(kMinTube, load != a.segments.end() ? load->second.diameter : 0.0);
        nodeSize[s.a] = std::max(nodeSize[s.a], d);
        nodeSize[s.b] = std::max(nodeSize[s.b], d);
        const bool isSel = sel.contains(s.id);
        const auto& pts = path->second;
        const auto bent = p.bent.find(s.id);
        // R3D-05: along the bends; R3D-12: a bend tighter than the minimum bend radius in red, also while dragging.
        std::vector<std::pair<Point3, bool>> draw;  // sample, the run to it is on a tight bend
        if (bent != p.bent.end() && !bent->second.pieces.empty()) {
            draw.push_back({bent->second.pieces.front().a, false});
            for (const PathPiece& piece : bent->second.pieces) {
                if (piece.arc) {
                    const int steps = std::max(2, static_cast<int>(std::ceil(piece.angle / (std::numbers::pi / 18))));
                    for (int k = 1; k < steps; ++k) draw.push_back({piece.arcPoint(piece.angle * k / steps), piece.tight});
                }
                draw.push_back({piece.b, piece.arc && piece.tight});
            }
        } else {
            for (const Point3& q : pts) draw.push_back({q, false});
        }
        // NET-22: a flat cable alone on the segment is a flat band (red where a bend is too tight).
        if (const auto band = p.bands.find(s.id); band != p.bands.end()) {
            std::vector<Point3> line;
            for (const auto& q : draw) line.push_back(q.first);
            std::vector<Point3> creases;
            for (const BandFold& f : band->second.folds) creases.push_back(f.at);
            // One continuous strip mesh per band (meshes reused from build to build); tight bends marked by thin
            // red tubes on the strip.
            const auto sections = bandSections(line, band->second.across, creases, band->second.width, band->second.thickness);
            if (sections.size() >= 2) {
                auto mesh = bandMesh(sections, band->second.thickness);
                render::MeshHandle handle = 0;
                if (bandsUsed < m_bands.size()) {
                    handle = m_bands[bandsUsed];
                    scene.replaceMesh(handle, mesh);
                } else {
                    handle = scene.addMesh(mesh);
                    m_bands.push_back(handle);
                }
                ++bandsUsed;
                add(handle, render::Mat4::translation({0, 0, 0}), kFlatColor, {HarnessPick::Kind::Segment, s.id, -1}, isSel);
            }
            for (std::size_t k = 1; k < draw.size(); ++k)
                if (draw[k].second && dist(draw[k - 1].first, draw[k].first) > 1e-6)
                    add(m_cylinder, alongSegment(draw[k - 1].first, draw[k].first, band->second.thickness * 2), kTightColor,
                        {HarnessPick::Kind::Segment, s.id, -1}, isSel);
        } else {
            for (std::size_t i = 1; i < draw.size(); ++i) {
                if (dist(draw[i - 1].first, draw[i].first) < 1e-6) continue;
                const std::uint32_t colour = draw[i].second ? kTightColor : kTubeColor;
                add(m_cylinder, alongSegment(draw[i - 1].first, draw[i].first, d), colour, {HarnessPick::Kind::Segment, s.id, -1}, isSel);
                if (i + 1 < draw.size())
                    add(m_sphere, ballAt(draw[i].first, d), draw[i].second || draw[i + 1].second ? kTightColor : kTubeColor,
                        {HarnessPick::Kind::Segment, s.id, -1}, isSel);
            }
        }
        if (showPointsOf && *showPointsOf == s.id)
            for (std::size_t k = 0; k < s.path3d.size(); ++k)  // pts[k + 1] is control point k
                add(m_cube, ballAt(pts[k + 1], std::max(6.0, d * 1.6)), kPointColor, {HarnessPick::Kind::ControlPoint, s.id, static_cast<int>(k)}, false);
    }
    for (const core::Node& n : h.nodes) {
        const auto at = p.node.find(n.id);
        if (at == p.node.end()) continue;
        const bool isSel = sel.contains(n.id) || sel.contains(n.ref);
        std::uint32_t rgba = n.kind == core::NodeKind::Connector ? kConnectorColor : kNodeColor;
        if (!p.placed.at(n.id)) rgba = (rgba & 0xFFFFFF00u) | kUnplacedAlpha;
        if (const auto body = p.bodies.find(n.id); body != p.bodies.end()) {  // LIB-03: the connector body
            for (const Solid3d& s : body->second.solids) {
                if (s.cylinder) add(m_cylinder, frameMatrix(s.origin, s.ux, s.uy, s.uz, s.diameter, s.diameter, s.length), rgba,
                                    {HarnessPick::Kind::Node, n.id, -1}, isSel);
                else add(m_cube, frameMatrix(s.origin, s.ux, s.uy, s.uz, s.w, s.h, s.d), rgba, {HarnessPick::Kind::Node, n.id, -1}, isSel);
            }
            // R3D-02: a mark on the key side (face view "up"), so the roll can be seen; view only, not exported.
            const NodeBody& b = body->second;
            double up = 5.0;
            for (const Solid3d& s : b.solids) {
                const Point3 d = sub(s.origin, b.origin);
                up = std::max(up, d.x * b.uy.x + d.y * b.uy.y + d.z * b.uy.z + (s.cylinder ? s.diameter : s.h) / 2);
            }
            const double k = up + 2.0;  // `add` here is the instance lambda: the point is written out
            const Point3 mark{b.origin.x + b.uy.x * k + b.uz.x * 2.0, b.origin.y + b.uy.y * k + b.uz.y * 2.0,
                              b.origin.z + b.uy.z * k + b.uz.z * 2.0};
            add(m_cube, frameMatrix(mark, b.ux, b.uy, b.uz, 3.0, 3.0, 3.0), kKeyColor, {HarnessPick::Kind::Node, n.id, -1}, isSel);
            continue;
        }
        add(m_sphere, ballAt(at->second, std::max(6.0, nodeSize[n.id] * 1.5)), rgba, {HarnessPick::Kind::Node, n.id, -1}, isSel);
    }
    // R3D-07: a ring across the path at every routing aid.
    for (const core::RoutingAid& aid : h.aids) {
        const auto bent = p.bent.find(aid.segment);
        if (bent == p.bent.end() || bent->second.samples.size() < 2) continue;
        const std::vector<Point3>& line = bent->second.samples;
        std::size_t piece = 0;
        double off = 0;
        nearestOnPolyline(line, aid.position, piece, off);
        const Point3 dir = piece + 1 < line.size() ? sub(line[piece + 1], line[piece]) : Point3{0, 0, 1};
        Point3 ux, uy, uz;
        frameOf(dir, ux, uy, uz);
        const double d = segmentDiameter(a, aid.segment) + 6.0;
        add(m_cylinder, frameMatrix(sub(aid.position, mul(uz, 4.0)), ux, uy, uz, d, d, 8.0), kAidColor, {HarnessPick::Kind::Aid, aid.id, -1},
            sel.contains(aid.id));
    }
    // Replacing a band mesh above moved the scene to a new epoch; that is our own change, not a cleared scene: keep
    // the instances ours, or the next build would leave them in the scene (the first harness stayed on screen).
    m_epoch = scene.epoch();
}

std::optional<HarnessPick> HarnessLayer::pick(std::uint32_t userId) const {
    if (!(userId & kHarnessUserBit)) return std::nullopt;
    const std::uint32_t i = userId & ~kHarnessUserBit;
    if (i >= m_picks.size()) return std::nullopt;
    return m_picks[i];
}

}  // namespace lvd::route3d
