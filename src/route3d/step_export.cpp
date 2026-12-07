// SPDX-License-Identifier: Apache-2.0
#include "route3d/step_export.h"

#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepOffsetAPI_ThruSections.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepPrimAPI_MakeSphere.hxx>
#include <BRepPrimAPI_MakeTorus.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRep_Builder.hxx>
#include <TopoDS_Compound.hxx>
#include <gp_Ax2.hxx>
#include <gp_Ax3.hxx>
#include <gp_Trsf.hxx>

#include <algorithm>
#include <cmath>
#include <map>
#include <numbers>
#include <set>

#include "geom/occt_access.h"
#include "infra/log.h"
#include "io/step/step_export.h"
#include "io/step/step_import.h"
#include "layout/layout.h"
#include "route3d/harness3d.h"

namespace lvd::route3d {

namespace {

namespace fs = std::filesystem;
namespace step = io::step_iges;
using core::Point3;

constexpr double kMinTube = 3.0;          // as drawn in the 3D stage
constexpr double kDefaultWall = 0.5;      // covering wall when the part does not say
constexpr double kAidLength = 8.0;        // routing aid ring along the path

gp_Pnt pnt(const Point3& p) {
    return {p.x, p.y, p.z};
}

Point3 sub(const Point3& a, const Point3& b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}

double len(const Point3& a) {
    return std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z);
}

Point3 lerp(const Point3& a, const Point3& b, double t) {
    return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t};
}

Point3 arcAt(const PathPiece& p, double phi) {
    return p.arcPoint(phi);
}

// The pieces of a path between arc lengths s0 and s1.
std::vector<PathPiece> clip(const std::vector<PathPiece>& pieces, double s0, double s1) {
    std::vector<PathPiece> out;
    double at = 0;
    for (const PathPiece& p : pieces) {
        const double l = p.length();
        const double from = std::max(s0, at), to = std::min(s1, at + l);
        if (to - from > 1e-6 && l > 1e-9) {
            const double t0 = (from - at) / l, t1 = (to - at) / l;
            PathPiece q = p;
            if (p.arc) {
                q.a = arcAt(p, p.angle * t0);
                q.b = arcAt(p, p.angle * t1);
                q.angle = p.angle * (t1 - t0);
            } else {
                q.a = lerp(p.a, p.b, t0);
                q.b = lerp(p.a, p.b, t1);
            }
            out.push_back(q);
        }
        at += l;
    }
    return out;
}

// Solids of a tube of radius r along the pieces: cylinders and torus sections, balls where an arc is too tight for a
// torus (its radius not larger than the tube's).
TopoDS_Compound tube(const std::vector<PathPiece>& pieces, double r) {
    BRep_Builder b;
    TopoDS_Compound c;
    b.MakeCompound(c);
    for (const PathPiece& p : pieces) {
        if (!p.arc) {
            const Point3 d = sub(p.b, p.a);
            const double l = len(d);
            if (l < 1e-6) continue;
            b.Add(c, BRepPrimAPI_MakeCylinder(gp_Ax2(pnt(p.a), gp_Dir(d.x, d.y, d.z)), r, l).Shape());
        } else if (p.radius > r * 1.001 && p.angle > 1e-6) {
            const Point3 x = sub(p.a, p.centre);
            b.Add(c, BRepPrimAPI_MakeTorus(gp_Ax2(pnt(p.centre), gp_Dir(p.normal.x, p.normal.y, p.normal.z), gp_Dir(x.x, x.y, x.z)), p.radius, r,
                                          p.angle)
                         .Shape());
        } else {
            const int steps = std::max(2, static_cast<int>(std::ceil(p.angle / (std::numbers::pi / 12))));
            Point3 prev = p.a;
            b.Add(c, BRepPrimAPI_MakeSphere(pnt(prev), r).Shape());
            for (int k = 1; k <= steps; ++k) {
                const Point3 q = arcAt(p, p.angle * k / steps);
                const Point3 d = sub(q, prev);
                if (len(d) > 1e-6) b.Add(c, BRepPrimAPI_MakeCylinder(gp_Ax2(pnt(prev), gp_Dir(d.x, d.y, d.z)), r, len(d)).Shape());
                b.Add(c, BRepPrimAPI_MakeSphere(pnt(q), r).Shape());
                prev = q;
            }
        }
    }
    return c;
}

// NET-22: a flat cable band of width w and thickness t along the pieces, as boxes on the sampled path (arcs every
// 10 degrees), the band carried without twist (bandBoxes).
TopoDS_Compound band(const std::vector<PathPiece>& pieces, double w, double t, const Point3& across, const std::vector<Point3>& folds) {
    std::vector<Point3> samples;
    for (const PathPiece& p : pieces) {
        if (samples.empty()) samples.push_back(p.a);
        if (p.arc) {
            const int steps = std::max(2, static_cast<int>(std::ceil(p.angle / (std::numbers::pi / 18))));
            for (int k = 1; k < steps; ++k) samples.push_back(p.arcPoint(p.angle * k / steps));
        }
        samples.push_back(p.b);
    }
    BRep_Builder b;
    TopoDS_Compound c;
    b.MakeCompound(c);
    // The same strip as the 3D view: a ruled solid between each pair of cross-sections (bandSections).
    const std::vector<BandSection> sections = bandSections(samples, across, folds, w, t);
    auto rectangle = [&](const BandSection& s) {
        const Point3 up{s.normal.x * t / 2, s.normal.y * t / 2, s.normal.z * t / 2};
        auto plus = [](const Point3& p, const Point3& q) { return Point3{p.x + q.x, p.y + q.y, p.z + q.z}; };
        BRepBuilderAPI_MakePolygon poly(pnt(plus(s.left, up)), pnt(plus(s.right, up)), pnt(sub(s.right, up)), pnt(sub(s.left, up)), true);
        return poly.Wire();
    };
    for (std::size_t i = 1; i < sections.size(); ++i) {
        if (len(sub(sections[i].left, sections[i - 1].left)) < 1e-6 && len(sub(sections[i].right, sections[i - 1].right)) < 1e-6) continue;
        BRepOffsetAPI_ThruSections loft(true, true);
        loft.AddWire(rectangle(sections[i - 1]));
        loft.AddWire(rectangle(sections[i]));
        loft.Build();
        if (loft.IsDone()) b.Add(c, loft.Shape());
    }    return c;
}

step::Color rgb(double r, double g, double b) {
    return {static_cast<float>(r), static_cast<float>(g), static_cast<float>(b), 1.0f};
}

Point3 add(const Point3& a, const Point3& b) {
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}
Point3 mul(const Point3& a, double s) {
    return {a.x * s, a.y * s, a.z * s};
}
double dot(const Point3& a, const Point3& b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
Point3 cross(const Point3& a, const Point3& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
Point3 unit(const Point3& a) {
    const double l = len(a);
    return l > 1e-12 ? mul(a, 1 / l) : Point3{0, 0, 1};
}
// Rodrigues: `p` turned by `phi` about the unit axis `n`.
Point3 rotate(const Point3& p, const Point3& n, double phi) {
    return add(add(mul(p, std::cos(phi)), mul(cross(n, p), std::sin(phi))), mul(n, dot(n, p) * (1 - std::cos(phi))));
}

// STP-03: the pieces of a strand at offset (u, v) from the centre line. The frame (U, V) starts square to the first
// piece and is carried along: unchanged on a straight run, turned with an arc about its normal.
std::vector<PathPiece> offsetPieces(const std::vector<PathPiece>& pieces, double u, double v) {
    std::vector<PathPiece> out;
    if (pieces.empty()) return out;
    const PathPiece& first = pieces.front();
    Point3 t0 = first.arc ? unit(cross(first.normal, sub(first.a, first.centre))) : unit(sub(first.b, first.a));
    const Point3 helper = std::fabs(t0.z) < 0.9 ? Point3{0, 0, 1} : Point3{1, 0, 0};
    Point3 U = unit(cross(helper, t0)), V = cross(t0, U);
    for (const PathPiece& p : pieces) {
        const Point3 o = add(mul(U, u), mul(V, v));
        PathPiece q = p;
        q.a = add(p.a, o);
        if (!p.arc) {
            q.b = add(p.b, o);
        } else {
            q.centre = add(p.centre, mul(p.normal, dot(o, p.normal)));
            q.radius = len(sub(q.a, q.centre));
            q.b = add(q.centre, rotate(sub(q.a, q.centre), p.normal, p.angle));
            U = rotate(U, p.normal, p.angle);
            V = rotate(V, p.normal, p.angle);
        }
        out.push_back(q);
    }
    return out;
}

TopoDS_Shape solidOf(const Solid3d& s) {
    if (s.cylinder)
        return BRepPrimAPI_MakeCylinder(gp_Ax2(pnt(s.origin), gp_Dir(s.uz.x, s.uz.y, s.uz.z), gp_Dir(s.ux.x, s.ux.y, s.ux.z)), s.diameter / 2,
                                        s.length)
            .Shape();
    const Point3 corner = add(s.origin, add(mul(s.ux, -s.w / 2), add(mul(s.uy, -s.h / 2), mul(s.uz, -s.d / 2))));
    return BRepPrimAPI_MakeBox(gp_Ax2(pnt(corner), gp_Dir(s.uz.x, s.uz.y, s.uz.z), gp_Dir(s.ux.x, s.ux.y, s.ux.z)), s.w, s.h, s.d).Shape();
}

// Colour of a strand from the first colour code of the wire ("WH/BU" -> white).
std::array<float, 3> wireColor(const std::string& code) {
    const std::string c = code.substr(0, code.find_first_of("/-_ "));
    static const std::map<std::string, std::array<float, 3>> k = {
        {"BK", {0.1f, 0.1f, 0.1f}},   {"BN", {0.45f, 0.27f, 0.1f}}, {"RD", {0.8f, 0.1f, 0.1f}},  {"OG", {0.95f, 0.5f, 0.1f}},
        {"OR", {0.95f, 0.5f, 0.1f}},  {"YE", {0.95f, 0.85f, 0.1f}}, {"GN", {0.1f, 0.6f, 0.2f}},  {"BU", {0.1f, 0.3f, 0.85f}},
        {"VT", {0.5f, 0.2f, 0.7f}},   {"VI", {0.5f, 0.2f, 0.7f}},   {"GY", {0.5f, 0.5f, 0.5f}},  {"WH", {0.95f, 0.95f, 0.95f}},
        {"PK", {0.95f, 0.6f, 0.7f}}};
    const auto it = k.find(c);
    return it != k.end() ? it->second : std::array<float, 3>{0.76f, 0.25f, 0.05f};
}

// Round strands of the given diameters packed in rings: the largest in the centre, then rings one largest diameter
// further out, filled in turn.
std::vector<std::pair<double, double>> pack(const std::vector<double>& diameters) {
    std::vector<std::pair<double, double>> out;
    if (diameters.empty()) return out;
    const double dmax = *std::max_element(diameters.begin(), diameters.end());
    out.push_back({0, 0});
    double ring = 0;
    std::size_t i = 1;
    while (i < diameters.size()) {
        ring += dmax;
        const std::size_t cap = std::max<std::size_t>(1, static_cast<std::size_t>(std::floor(2 * std::numbers::pi * ring / dmax)));
        const std::size_t n = std::min(cap, diameters.size() - i);
        for (std::size_t k = 0; k < n; ++k, ++i) {
            const double a = 2 * std::numbers::pi * static_cast<double>(k) / static_cast<double>(n);
            out.push_back({ring * std::cos(a), ring * std::sin(a)});
        }
    }
    return out;
}

}  // namespace

StepModel harnessStepModel(const core::Harness& h, const lib::Library* library) {
    StepModel m;
    m.name = h.info.partNumber.empty() ? (h.info.title.empty() ? std::string("Harness") : h.info.title)
                                       : h.info.partNumber + (h.info.revision.empty() ? std::string() : " rev " + h.info.revision);
    const layout::Analysis an = layout::analyze(h, library);
    const Placement p = place(h, an, library);
    std::map<core::Id, double> nodeBundle;
    for (const core::Segment& s : h.segments) {
        const auto bent = p.bent.find(s.id);
        if (bent == p.bent.end()) continue;
        const auto load = an.segments.find(s.id);
        const double d = std::max(kMinTube, load != an.segments.end() ? load->second.diameter : 0.0);
        nodeBundle[s.a] = std::max(nodeBundle[s.a], d);
        nodeBundle[s.b] = std::max(nodeBundle[s.b], d);
        StepModel::Tube bundle;
        bundle.name = s.name.empty() ? std::string("Bundle") : s.name;
        bundle.partName = "BUNDLE " + bundle.name;
        bundle.pieces = bent->second.pieces;
        bundle.radius = d / 2;
        bundle.color = {0.76f, 0.25f, 0.05f};
        if (const auto band = p.bands.find(s.id); band != p.bands.end()) {  // NET-22: a flat cable band
            bundle.bandWidth = band->second.width;
            bundle.bandThickness = band->second.thickness;
            bundle.bandAcross = band->second.across;
            for (const BandFold& f : band->second.folds) bundle.bandFolds.push_back(f.at);
            bundle.color = {0.61f, 0.64f, 0.69f};
            bundle.partName = "FLAT CABLE " + bundle.name;
            m.tubes.push_back(bundle);
            continue;
        }
        if (load != an.segments.end()) {  // STP-03: single wires, and each outermost cable once
            std::vector<std::pair<std::string, std::pair<double, std::string>>> items;  // name, (diameter, colour)
            std::set<core::Id> cables;
            for (const core::Id& wid : load->second.wires) {
                const core::Wire* w = core::findById(h.wires, wid);
                if (!w) continue;
                bool est = false;
                if (!w->cable.empty()) {
                    const core::Cable* c = core::findById(h.cables, w->cable);
                    if (!c) continue;
                    const auto outer = core::outerCables(h, *c);
                    const core::Cable* top = outer.empty() ? c : outer.back();
                    if (!cables.insert(top->id).second) continue;
                    items.push_back({top->name, {layout::cableOd(h, *top, library, est), std::string("GY")}});
                } else {
                    items.push_back({w->name, {layout::wireOd(h, *w, library, est), w->color}});
                }
            }
            std::stable_sort(items.begin(), items.end(), [](const auto& a, const auto& b) { return a.second.first > b.second.first; });
            std::vector<double> ds;
            for (const auto& it : items) ds.push_back(std::max(0.3, it.second.first));
            const auto at = pack(ds);
            for (std::size_t k = 0; k < items.size(); ++k)
                bundle.strands.push_back({items[k].first, at[k].first, at[k].second, ds[k] / 2, wireColor(items[k].second.second)});
        }
        m.tubes.push_back(bundle);
        // Coverings over their range; positions along the segment scale to the 3D path.
        for (const core::Covering& cv : h.coverings) {
            if (cv.segment != s.id || s.length <= 0) continue;
            const double l = bent->second.length;
            const double s0 = std::clamp(cv.start / s.length, 0.0, 1.0) * l, s1 = std::clamp(cv.end / s.length, 0.0, 1.0) * l;
            double wall = kDefaultWall;
            if (library && !cv.part.empty())
                if (auto part = library->resolve(cv.part); part && part->attributes.num("wall_mm", 0.0) > 0)
                    wall = part->attributes.num("wall_mm", 0.0);
            StepModel::Tube cover;
            cover.pieces = clip(bent->second.pieces, s0, s1);
            if (cover.pieces.empty()) continue;
            cover.name = cv.part.mpn.empty() ? "Covering on " + bundle.name : cv.part.mpn;
            cover.partName = cover.name;
            cover.radius = d / 2 + wall;
            cover.color = {0.15f, 0.15f, 0.17f};
            cover.covering = true;
            m.tubes.push_back(std::move(cover));
        }
    }
    for (const core::RoutingAid& aid : h.aids) {  // R3D-07
        const auto load = an.segments.find(aid.segment);
        const double d = std::max(kMinTube, load != an.segments.end() ? load->second.diameter : 0.0);
        const auto pts = p.path.find(aid.segment);
        if (pts == p.path.end()) continue;
        Point3 dir{0, 0, 1};
        double best = 1e300;
        for (std::size_t i = 1; i < pts->second.size(); ++i) {  // direction of the run nearest to the aid
            const Point3 a = pts->second[i - 1], b = pts->second[i];
            const Point3 ab = sub(b, a);
            const double l2 = dot(ab, ab);
            const double t = l2 > 1e-12 ? std::clamp(dot(sub(aid.position, a), ab) / l2, 0.0, 1.0) : 0.0;
            const double e = len(sub(aid.position, add(a, mul(ab, t))));
            if (e < best && l2 > 1e-12) best = e, dir = ab;
        }
        StepModel::Body body;
        body.name = aid.part.mpn.empty() ? std::string("Routing aid") : aid.part.mpn;
        body.partName = body.name;
        body.at = aid.position;
        Solid3d ring;
        ring.cylinder = true;
        ring.uz = unit(dir);
        const Point3 helper = std::fabs(ring.uz.z) < 0.9 ? Point3{0, 0, 1} : Point3{1, 0, 0};
        ring.ux = unit(cross(helper, ring.uz));
        ring.uy = cross(ring.uz, ring.ux);
        ring.origin = sub(aid.position, mul(ring.uz, kAidLength / 2));
        ring.diameter = d + 6;
        ring.length = kAidLength;
        body.solids.push_back(ring);
        body.color = {0.3f, 0.49f, 0.06f};
        m.bodies.push_back(std::move(body));
    }
    for (const core::Node& n : h.nodes) {
        if (n.kind == core::NodeKind::Branch) continue;
        const auto at = p.node.find(n.id);
        if (at == p.node.end()) continue;
        StepModel::Body body;
        std::string name = n.name, part;
        if (const core::Connector* c = core::findById(h.connectors, n.ref)) name = c->refdes, part = c->part.mpn;
        else if (const core::Splice* s = core::findById(h.splices, n.ref)) name = s->name, part = s->part.mpn;
        else if (const core::Terminal* t = core::findById(h.terminals, n.ref)) name = t->name, part = t->part.mpn;
        else if (const core::Component* k = core::findById(h.components, n.ref)) name = k->name, part = k->part.mpn;
        body.name = name;
        body.partName = part.empty() ? name : part;
        body.at = at->second;
        body.size = std::max(6.0, nodeBundle[n.id] * 1.5);
        body.color = {0.2f, 0.25f, 0.33f};
        std::optional<StepModel::Body> accessories;
        if (const auto nb = p.bodies.find(n.id); nb != p.bodies.end()) {
            const std::vector<Solid3d>& all = nb->second.solids;
            const std::size_t split = std::min(nb->second.accessoryFrom, all.size());
            body.solids.assign(all.begin(), all.begin() + static_cast<std::ptrdiff_t>(split));
            body.stepFile = nb->second.stepFile;
            body.ux = nb->second.ux, body.uy = nb->second.uy, body.uz = nb->second.uz;
            body.color = {0.18f, 0.43f, 0.88f};
            if (split < all.size()) {  // LIB-06: its backshell and accessories, also beside a vendor model
                accessories = body;
                accessories->name = name + " accessories";
                accessories->partName = accessories->name;
                accessories->solids.assign(all.begin() + static_cast<std::ptrdiff_t>(split), all.end());
                accessories->stepFile.clear();
                accessories->color = {0.55f, 0.58f, 0.62f};
            }
        }
        m.bodies.push_back(std::move(body));
        if (accessories) m.bodies.push_back(std::move(*accessories));
    }
    return m;
}

core::Result<StepExportReport> exportStepModel(const StepModel& m, const fs::path& file, const StepExportOptions& options,
                                               const core::OpContext& ctx) {
    StepExportReport report;
    step::ImportedNode root;
    root.name = m.name;
    root.partName = m.name;
    try {
        geom::ensureKernelLogging();
        for (const StepModel::Tube& t : m.tubes) {
            if (ctx.cancelled()) return core::fail(core::ErrorCode::Cancelled, "cancelled");
            step::ImportedNode n;
            n.name = t.name;
            n.partName = t.partName;
            if (t.bandWidth > 0 && t.bandThickness > 0) {  // NET-22: a flat cable band (one solid, also with --wires)
                n.shape = geom::fromOcct(band(t.pieces, t.bandWidth, t.bandThickness, t.bandAcross, t.bandFolds));
                n.color = step::Color{t.color[0], t.color[1], t.color[2], 1.0f};
            } else if (options.individualWires && !t.covering && !t.strands.empty()) {  // STP-03: an assembly of its wires
                for (const StepModel::Strand& s : t.strands) {
                    step::ImportedNode w;
                    w.name = s.name;
                    w.partName = s.name;
                    w.shape = geom::fromOcct(tube(offsetPieces(t.pieces, s.u, s.v), s.radius));
                    w.color = step::Color{s.color[0], s.color[1], s.color[2], 1.0f};
                    n.children.push_back(std::move(w));
                    ++report.wires;
                }
            } else {
                n.shape = geom::fromOcct(tube(t.pieces, t.radius));
                n.color = step::Color{t.color[0], t.color[1], t.color[2], 1.0f};
            }
            root.children.push_back(std::move(n));
            ++(t.covering ? report.coverings : report.bundles);
        }
        for (const StepModel::Body& b : m.bodies) {
            step::ImportedNode n;
            n.name = b.name;
            n.partName = b.partName;
            const Point3& c = b.at;
            n.color = step::Color{b.color[0], b.color[1], b.color[2], 1.0f};
            bool vendor = false;
            if (!b.stepFile.empty()) {  // LIB-06: the vendor model, placed in the connector frame
                step::ImportOptions io;
                io.generateIds = false;
                if (auto model = step::importFile(b.stepFile, io, ctx); model) {
                    gp_Trsf t;
                    t.SetTransformation(gp_Ax3(pnt(c), gp_Dir(b.uz.x, b.uz.y, b.uz.z), gp_Dir(b.ux.x, b.ux.y, b.ux.z)), gp_Ax3());
                    step::ImportedNode wrapper = std::move(model->root);
                    geom::Transform g;
                    const gp_XYZ tr = t.TranslationPart();
                    const gp_Mat r = t.VectorialPart();
                    for (int i = 0; i < 3; ++i) {
                        for (int j = 0; j < 3; ++j) g.m[static_cast<std::size_t>(i * 4 + j)] = r.Value(i + 1, j + 1);
                        g.m[static_cast<std::size_t>(i * 4 + 3)] = tr.Coord(i + 1);
                    }
                    n.transform = g;
                    n.children.push_back(std::move(wrapper));
                    vendor = true;
                    ++report.vendorModels;
                } else {
                    LVD_LOG_WARN("route3d", "vendor STEP {} not read: {}", b.stepFile, model.error().message);
                }
            }
            if (!vendor) {
                if (!b.solids.empty()) {
                    BRep_Builder bb;
                    TopoDS_Compound cc;
                    bb.MakeCompound(cc);
                    for (const Solid3d& s : b.solids) bb.Add(cc, solidOf(s));
                    n.shape = geom::fromOcct(cc);
                } else {
                    n.shape = geom::fromOcct(BRepPrimAPI_MakeSphere(pnt(c), b.size / 2).Shape());
                }
            }
            root.children.push_back(std::move(n));
            ++report.bodies;
        }
    } catch (const std::exception& e) {  // Standard_Failure derives from std::exception in OCCT 8
        return core::fail(core::ErrorCode::Internal, std::string("solid construction failed: ") + e.what());
    }
    if (!options.context.empty()) {  // STP-03: with the context, in its own coordinates (STP-04)
        step::ImportOptions io;
        io.generateIds = false;
        auto model = step::importFile(options.context, io, ctx);
        if (!model) return std::unexpected(model.error());
        step::ImportedNode harness = std::move(root);
        step::ImportedNode top;
        top.name = harness.name + " in " + (model->root.name.empty() ? std::string("context") : model->root.name);
        top.partName = top.name;
        top.children.push_back(std::move(harness));
        top.children.push_back(std::move(model->root));
        root = std::move(top);
        report.withContext = true;
    }
    if (auto r = step::exportStep(root, file, {}, ctx); !r) return std::unexpected(r.error());
    LVD_LOG_INFO("route3d", "STEP export: {} bundles ({} wires), {} coverings, {} bodies ({} vendor models){}", report.bundles, report.wires,
                 report.coverings, report.bodies, report.vendorModels, report.withContext ? ", with the context" : "");
    return report;
}

core::Result<StepExportReport> exportHarnessStep(const core::Harness& h, const lib::Library* library, const fs::path& file,
                                                 const StepExportOptions& options, const core::OpContext& ctx) {
    return exportStepModel(harnessStepModel(h, library), file, options, ctx);
}

}  // namespace lvd::route3d
