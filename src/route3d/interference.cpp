// SPDX-License-Identifier: Apache-2.0
#include "route3d/interference.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <unordered_map>

namespace lvd::route3d {

namespace {

using core::Point3;

constexpr double kCell = 20.0;  // mm, grid cell of the triangle index
constexpr double kTolerance = 0.05;

struct V {
    double x, y, z;
};
V operator-(V a, V b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}
V operator+(V a, V b) {
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}
V operator*(V a, double s) {
    return {a.x * s, a.y * s, a.z * s};
}
double dot(V a, V b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
V cross(V a, V b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
V v(const Point3& p) {
    return {p.x, p.y, p.z};
}

struct Tri {
    V a, b, c;
    int part;
};

// Closest point of triangle abc to p (Ericson, Real-Time Collision Detection 5.1.5).
V closest(V p, V a, V b, V c) {
    const V ab = b - a, ac = c - a, ap = p - a;
    const double d1 = dot(ab, ap), d2 = dot(ac, ap);
    if (d1 <= 0 && d2 <= 0) return a;
    const V bp = p - b;
    const double d3 = dot(ab, bp), d4 = dot(ac, bp);
    if (d3 >= 0 && d4 <= d3) return b;
    const double vc = d1 * d4 - d3 * d2;
    if (vc <= 0 && d1 >= 0 && d3 <= 0) return a + ab * (d1 / (d1 - d3));
    const V cp = p - c;
    const double d5 = dot(ab, cp), d6 = dot(ac, cp);
    if (d6 >= 0 && d5 <= d6) return c;
    const double vb = d5 * d2 - d1 * d6;
    if (vb <= 0 && d2 >= 0 && d6 <= 0) return a + ac * (d2 / (d2 - d6));
    const double va = d3 * d6 - d5 * d4;
    if (va <= 0 && (d4 - d3) >= 0 && (d5 - d6) >= 0) return b + (c - b) * ((d4 - d3) / ((d4 - d3) + (d5 - d6)));
    const double denom = 1.0 / (va + vb + vc);
    return a + ab * (vb * denom) + ac * (vc * denom);
}

// The segment p0-p1 crosses triangle abc (Moller-Trumbore, t in [0, 1]).
bool crosses(V p0, V p1, const Tri& t) {
    const V d = p1 - p0, e1 = t.b - t.a, e2 = t.c - t.a;
    const V h = cross(d, e2);
    const double det = dot(e1, h);
    if (std::fabs(det) < 1e-12) return false;
    const double f = 1.0 / det;
    const V s = p0 - t.a;
    const double u = f * dot(s, h);
    if (u < 0 || u > 1) return false;
    const V q = cross(s, e1);
    const double w = f * dot(d, q);
    if (w < 0 || u + w > 1) return false;
    const double k = f * dot(e2, q);
    return k >= 0 && k <= 1;
}

std::int64_t cellOf(double x) {
    return static_cast<std::int64_t>(std::floor(x / kCell));
}
std::uint64_t key(std::int64_t i, std::int64_t j, std::int64_t k) {
    const auto m = [](std::int64_t a) { return static_cast<std::uint64_t>(a + (1 << 20)) & 0x1FFFFFu; };
    return (m(i) << 42) | (m(j) << 21) | m(k);
}

Point3 pointAt(const PathPiece& p, double t) {
    return p.at(t);
}

}  // namespace

std::vector<ContextBody> contextBodies(const render::Scene& scene) {
    std::vector<ContextBody> out;
    for (const render::Instance& i : scene.instances()) {
        if (!i.alive || !i.visible || (i.userId & kHarnessUserBit)) continue;
        const render::MeshEntry& m = scene.mesh(i.mesh);
        if (m.lods.empty() || !m.lods.front().mesh) continue;
        out.push_back({m.lods.front().mesh, i.transform, static_cast<int>(i.userId)});
    }
    return out;
}

std::vector<Interference> findInterference(const std::vector<ContextBody>& bodies, const core::Harness& h, const Placement& p,
                                           const layout::Analysis& an, const core::OpContext& ctx) {
    std::vector<Interference> out;
    // World triangles in a uniform grid.
    std::vector<Tri> tris;
    for (const ContextBody& b : bodies) {
        const core::Mesh& m = *b.mesh;
        auto at = [&](std::uint32_t k) {
            const render::Vec3 q = b.transform.transformPoint({m.positions[3 * k], m.positions[3 * k + 1], m.positions[3 * k + 2]});
            return V{q.x, q.y, q.z};
        };
        for (std::size_t t = 0; t + 2 < m.indices.size(); t += 3) {
            const std::uint32_t i0 = m.indices[t], i1 = m.indices[t + 1], i2 = m.indices[t + 2];
            if (3 * static_cast<std::size_t>(std::max({i0, i1, i2})) + 2 >= m.positions.size()) continue;  // hostile mesh
            tris.push_back({at(i0), at(i1), at(i2), b.part});
        }
    }
    std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> grid;
    for (std::uint32_t t = 0; t < tris.size(); ++t) {
        const Tri& x = tris[t];
        const std::int64_t i0 = cellOf(std::min({x.a.x, x.b.x, x.c.x})), i1 = cellOf(std::max({x.a.x, x.b.x, x.c.x}));
        const std::int64_t j0 = cellOf(std::min({x.a.y, x.b.y, x.c.y})), j1 = cellOf(std::max({x.a.y, x.b.y, x.c.y}));
        const std::int64_t k0 = cellOf(std::min({x.a.z, x.b.z, x.c.z})), k1 = cellOf(std::max({x.a.z, x.b.z, x.c.z}));
        if ((i1 - i0 + 1) * (j1 - j0 + 1) * (k1 - k0 + 1) > 200000) continue;  // absurd triangle
        for (std::int64_t i = i0; i <= i1; ++i)
            for (std::int64_t j = j0; j <= j1; ++j)
                for (std::int64_t k = k0; k <= k1; ++k) grid[key(i, j, k)].push_back(t);
    }
    if (tris.empty()) return out;
    std::vector<std::uint32_t> stamp(tris.size(), 0);
    std::uint32_t visit = 0;

    std::map<std::pair<core::Id, int>, Interference> worst;
    std::size_t done = 0;
    for (const core::Segment& s : h.segments) {
        ++done;
        if (ctx.cancelled()) return {};
        ctx.report(static_cast<double>(done) / static_cast<double>(std::max<std::size_t>(h.segments.size(), 1)), "interference");
        if (!p.length3d.contains(s.id)) continue;
        const BentPath& bent = p.bent.at(s.id);
        const auto load = an.segments.find(s.id);
        const auto band = p.bands.find(s.id);
        const bool isBand = band != p.bands.end();
        // A round bundle is probed along its centre line with its radius; a flat cable band (NET-22) along lines
        // spread over its width, each with half its thickness.
        const double d = std::max(3.0, load != an.segments.end() ? load->second.diameter : 0.0);
        const double r = isBand ? std::max(0.3, band->second.thickness / 2) : d / 2;
        const double skip = std::max(15.0, 2 * (isBand ? band->second.width : d));
        auto ends = [&](const core::Node* n) { return n && n->kind != core::NodeKind::Branch; };
        const bool skipA = ends(core::findById(h.nodes, s.a)), skipB = ends(core::findById(h.nodes, s.b));
        const double total = bent.length, step = std::clamp(r / 2, 0.5, 5.0);
        // One probe line: points every `step` along a polyline, each checked against the triangles near it.
        auto probeLine = [&](const std::vector<Point3>& line) {
            double sAt = 0;
            bool havePrev = false;
            Point3 prev{};
            for (std::size_t seg = 1; seg < line.size(); ++seg) {
                const Point3 a = line[seg - 1], b = line[seg];
                const double l = std::sqrt((b.x - a.x) * (b.x - a.x) + (b.y - a.y) * (b.y - a.y) + (b.z - a.z) * (b.z - a.z));
                if (l < 1e-9) continue;
                const int n = std::max(1, static_cast<int>(std::ceil(l / step)));
                for (int i = (seg == 1 ? 0 : 1); i <= n; ++i) {
                    const double f = static_cast<double>(i) / n, sHere = sAt + l * f;
                    const Point3 q{a.x + (b.x - a.x) * f, a.y + (b.y - a.y) * f, a.z + (b.z - a.z) * f};
                    const bool checked = !(skipA && sHere < skip) && !(skipB && sHere > total - skip);
                    if (checked) {
                        const V c = v(q);
                        const V lo{std::min(c.x, havePrev ? prev.x : c.x) - r, std::min(c.y, havePrev ? prev.y : c.y) - r,
                                   std::min(c.z, havePrev ? prev.z : c.z) - r};
                        const V hi{std::max(c.x, havePrev ? prev.x : c.x) + r, std::max(c.y, havePrev ? prev.y : c.y) + r,
                                   std::max(c.z, havePrev ? prev.z : c.z) + r};
                        ++visit;
                        for (std::int64_t ia = cellOf(lo.x); ia <= cellOf(hi.x); ++ia)
                            for (std::int64_t ib = cellOf(lo.y); ib <= cellOf(hi.y); ++ib)
                                for (std::int64_t ie = cellOf(lo.z); ie <= cellOf(hi.z); ++ie) {
                                    const auto cell = grid.find(key(ia, ib, ie));
                                    if (cell == grid.end()) continue;
                                    for (std::uint32_t t : cell->second) {
                                        if (stamp[t] == visit) continue;
                                        stamp[t] = visit;
                                        const Tri& tri = tris[t];
                                        const V cp = closest(c, tri.a, tri.b, tri.c);
                                        const V dv = c - cp;
                                        const double dist = std::sqrt(dot(dv, dv));
                                        double depth = dist < r - kTolerance ? r - dist : 0.0;
                                        if (havePrev && crosses(v(prev), c, tri)) depth = std::max(depth, r);
                                        if (depth <= 0) continue;
                                        Interference& w = worst[{s.id, tri.part}];
                                        if (depth > w.depth) w = {s.id, tri.part, q, depth};
                                    }
                                }
                    }
                    prev = q;
                    havePrev = checked;
                }
                sAt += l;
            }
        };
        // The centre line through the bends (fine samples on the arcs).
        std::vector<Point3> centre;
        for (const PathPiece& piece : bent.pieces) {
            const int n = piece.arc ? std::max(2, static_cast<int>(std::ceil(piece.length() / step))) : 1;
            if (centre.empty()) centre.push_back(piece.a);
            for (int i = 1; i <= n; ++i) centre.push_back(pointAt(piece, static_cast<double>(i) / n));
        }
        if (!isBand) {
            probeLine(centre);
            continue;
        }
        std::vector<Point3> creases;
        for (const BandFold& fo : band->second.folds) creases.push_back(fo.at);
        const std::vector<BandBox> boxes = bandBoxes(centre, band->second.across, creases);
        const double w = band->second.width;
        const int lanes = std::max(2, static_cast<int>(std::ceil(w / std::max(1.0, 2 * r)))) + 1;
        for (int k = 0; k < lanes; ++k) {
            const double off = -w / 2 + r + (w - 2 * r) * k / (lanes - 1);
            std::vector<Point3> line;
            for (const BandBox& x : boxes) {
                const Point3 o{x.ux.x * off, x.ux.y * off, x.ux.z * off};
                const Point3 a{x.centre.x - x.uz.x * x.length / 2 + o.x, x.centre.y - x.uz.y * x.length / 2 + o.y, x.centre.z - x.uz.z * x.length / 2 + o.z};
                const Point3 b{x.centre.x + x.uz.x * x.length / 2 + o.x, x.centre.y + x.uz.y * x.length / 2 + o.y, x.centre.z + x.uz.z * x.length / 2 + o.z};
                if (line.empty()) line.push_back(a);
                else line.back() = Point3{(line.back().x + a.x) / 2, (line.back().y + a.y) / 2, (line.back().z + a.z) / 2};
                line.push_back(b);
            }
            probeLine(line);
        }
    }    for (auto& [k, w] : worst) out.push_back(w);
    std::sort(out.begin(), out.end(), [](const Interference& a, const Interference& b) { return a.depth > b.depth; });
    return out;
}

}  // namespace lvd::route3d
