// SPDX-License-Identifier: Apache-2.0
#include "geom/topology.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepBndLib.hxx>
#include <BRepGProp.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <Standard_Failure.hxx>
#include <TopExp.hxx>
#include <NCollection_IndexedDataMap.hxx>
#include <NCollection_List.hxx>
#include <TopExp_Explorer.hxx>
#include <GeomAbs_CurveType.hxx>
#include <GeomAbs_SurfaceType.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Vertex.hxx>
#include <gp_Pnt.hxx>

#include <algorithm>
#include <cmath>

#include "geom/occt_access.h"
#include "geom/shape_data.h"
#include "infra/log.h"

namespace lvd::geom {
namespace {

using core::TopoKind;
using core::EntitySignature;
using core::ErrorCode;
using core::GeomType;
using core::fail;

using AncestorMap =
    NCollection_IndexedDataMap<TopoDS_Shape, NCollection_List<TopoDS_Shape>, TopTools_ShapeMapHasher>;

constexpr const char* kLog = "geom";

GeomType surfaceType(GeomAbs_SurfaceType t) {
    switch (t) {
        case GeomAbs_Plane: return GeomType::Plane;
        case GeomAbs_Cylinder: return GeomType::Cylinder;
        case GeomAbs_Cone: return GeomType::Cone;
        case GeomAbs_Sphere: return GeomType::Sphere;
        case GeomAbs_Torus: return GeomType::Torus;
        case GeomAbs_BezierSurface: return GeomType::BezierSurface;
        case GeomAbs_BSplineSurface: return GeomType::BSplineSurface;
        case GeomAbs_SurfaceOfRevolution: return GeomType::SurfaceOfRevolution;
        case GeomAbs_SurfaceOfExtrusion: return GeomType::SurfaceOfExtrusion;
        case GeomAbs_OffsetSurface: return GeomType::OffsetSurface;
        default: return GeomType::OtherSurface;
    }
}

GeomType curveType(GeomAbs_CurveType t) {
    switch (t) {
        case GeomAbs_Line: return GeomType::Line;
        case GeomAbs_Circle: return GeomType::Circle;
        case GeomAbs_Ellipse: return GeomType::Ellipse;
        case GeomAbs_Hyperbola: return GeomType::Hyperbola;
        case GeomAbs_Parabola: return GeomType::Parabola;
        case GeomAbs_BezierCurve: return GeomType::BezierCurve;
        case GeomAbs_BSplineCurve: return GeomType::BSplineCurve;
        case GeomAbs_OffsetCurve: return GeomType::OffsetCurve;
        default: return GeomType::OtherCurve;
    }
}

std::array<double, 3> normalisedAxis(const gp_Dir& d) {
    std::array<double, 3> a{d.X(), d.Y(), d.Z()};
    for (double v : a) {
        if (std::abs(v) > 1e-9) {
            if (v < 0)
                for (double& w : a) w = -w;
            break;
        }
    }
    return a;
}

void setBox(EntitySignature& sig, const TopoDS_Shape& s) {
    Bnd_Box box;
    BRepBndLib::AddOptimal(s, box, false, false);
    if (box.IsVoid()) return;
    double x0, y0, z0, x1, y1, z1;
    box.Get(x0, y0, z0, x1, y1, z1);
    sig.bboxMin = {x0, y0, z0};
    sig.bboxMax = {x1, y1, z1};
}

std::uint64_t hashCodes(std::vector<std::uint8_t>& codes) {
    std::sort(codes.begin(), codes.end());
    std::uint64_t h = 1469598103934665603ull;  // FNV-1a
    for (std::uint8_t c : codes) {
        h ^= c;
        h *= 1099511628211ull;
    }
    return h;
}

void setAdjacency(EntitySignature& sig, std::vector<std::uint8_t>& codes) {
    sig.adjacencyCount = static_cast<std::uint32_t>(codes.size());
    sig.adjacencyHash = hashCodes(codes);
}

}  // namespace

Result<ShapeTopology> enumerate(const Shape& s, const core::OpContext& ctx) {
    if (s.isNull()) return fail(ErrorCode::NotFound, "enumerate: null shape");
    if (ctx.cancelled()) return fail(ErrorCode::Cancelled, "enumerate cancelled");
    const ShapeData& d = *shapeData(s);
    ShapeTopology topo;
    try {
        const int nf = d.faces.Extent(), ne = d.edges.Extent(), nv = d.vertices.Extent();
        const double total = static_cast<double>(nf + ne + nv);
        std::size_t done = 0;
        auto tick = [&]() -> bool {
            ++done;
            if ((done & 0x1F) == 0) {
                if (ctx.cancelled()) return false;
                ctx.report(static_cast<double>(done) / (total > 0 ? total : 1), "signatures");
            }
            return true;
        };
        const auto cancelledErr = [] { return fail(ErrorCode::Cancelled, "enumerate cancelled"); };

        AncestorMap edgeToFaces, vertexToEdges;
        TopExp::MapShapesAndAncestors(d.shape, TopAbs_EDGE, TopAbs_FACE, edgeToFaces);
        TopExp::MapShapesAndAncestors(d.shape, TopAbs_VERTEX, TopAbs_EDGE, vertexToEdges);

        // Per-entity type codes, needed for the adjacency hashes.
        std::vector<GeomType> faceType(static_cast<std::size_t>(nf)), edgeType(static_cast<std::size_t>(ne));

        topo.faces.reserve(static_cast<std::size_t>(nf));
        for (int i = 1; i <= nf; ++i) {
            const TopoDS_Face& f = TopoDS::Face(d.faces.FindKey(i));
            EntityInfo info;
            info.handle = {TopoKind::Face, static_cast<std::uint32_t>(i - 1)};
            EntitySignature& sig = info.signature;
            sig.kind = TopoKind::Face;
            BRepAdaptor_Surface surf(f, false);
            sig.type = surfaceType(surf.GetType());
            switch (surf.GetType()) {
                case GeomAbs_Plane: sig.axis = normalisedAxis(surf.Plane().Axis().Direction()); break;
                case GeomAbs_Cylinder:
                    sig.axis = normalisedAxis(surf.Cylinder().Axis().Direction());
                    sig.radius = surf.Cylinder().Radius();
                    break;
                case GeomAbs_Cone:
                    sig.axis = normalisedAxis(surf.Cone().Axis().Direction());
                    sig.radius = surf.Cone().RefRadius();
                    break;
                case GeomAbs_Sphere: sig.radius = surf.Sphere().Radius(); break;
                case GeomAbs_Torus:
                    sig.axis = normalisedAxis(surf.Torus().Axis().Direction());
                    sig.radius = surf.Torus().MajorRadius();
                    break;
                default: break;
            }
            GProp_GProps props;
            BRepGProp::SurfaceProperties(f, props);
            sig.size = props.Mass();
            const gp_Pnt c = props.CentreOfMass();
            sig.centroid = {c.X(), c.Y(), c.Z()};
            setBox(sig, f);
            faceType[static_cast<std::size_t>(i - 1)] = sig.type;
            topo.faces.push_back(info);
            if (!tick()) return cancelledErr();
        }

        topo.edges.reserve(static_cast<std::size_t>(ne));
        for (int i = 1; i <= ne; ++i) {
            const TopoDS_Edge& e = TopoDS::Edge(d.edges.FindKey(i));
            EntityInfo info;
            info.handle = {TopoKind::Edge, static_cast<std::uint32_t>(i - 1)};
            EntitySignature& sig = info.signature;
            sig.kind = TopoKind::Edge;
            if (BRep_Tool::Degenerated(e)) {
                sig.type = GeomType::OtherCurve;
                setBox(sig, e);
            } else {
                BRepAdaptor_Curve cur(e);
                sig.type = curveType(cur.GetType());
                switch (cur.GetType()) {
                    case GeomAbs_Line: sig.axis = normalisedAxis(cur.Line().Direction()); break;
                    case GeomAbs_Circle:
                        sig.axis = normalisedAxis(cur.Circle().Axis().Direction());
                        sig.radius = cur.Circle().Radius();
                        break;
                    default: break;
                }
                GProp_GProps props;
                BRepGProp::LinearProperties(e, props);
                sig.size = props.Mass();
                const gp_Pnt c = props.CentreOfMass();
                sig.centroid = {c.X(), c.Y(), c.Z()};
                setBox(sig, e);
            }
            edgeType[static_cast<std::size_t>(i - 1)] = sig.type;
            topo.edges.push_back(info);
            if (!tick()) return cancelledErr();
        }

        topo.vertices.reserve(static_cast<std::size_t>(nv));
        for (int i = 1; i <= nv; ++i) {
            const TopoDS_Vertex& v = TopoDS::Vertex(d.vertices.FindKey(i));
            EntityInfo info;
            info.handle = {TopoKind::Vertex, static_cast<std::uint32_t>(i - 1)};
            EntitySignature& sig = info.signature;
            sig.kind = TopoKind::Vertex;
            sig.type = GeomType::Point;
            const gp_Pnt p = BRep_Tool::Pnt(v);
            sig.centroid = {p.X(), p.Y(), p.Z()};
            sig.bboxMin = sig.bboxMax = sig.centroid;
            std::vector<std::uint8_t> codes;
            const int vi = vertexToEdges.FindIndex(v);
            if (vi > 0) {
                std::vector<int> seen;
                for (const TopoDS_Shape& es : vertexToEdges.FindFromIndex(vi)) {
                    const int ei = d.edges.FindIndex(es);
                    if (ei <= 0 || std::find(seen.begin(), seen.end(), ei) != seen.end()) continue;
                    seen.push_back(ei);
                    codes.push_back(static_cast<std::uint8_t>(edgeType[static_cast<std::size_t>(ei - 1)]));
                }
            }
            setAdjacency(sig, codes);
            topo.vertices.push_back(info);
            if (!tick()) return cancelledErr();
        }

        // Edge adjacency: types of the distinct faces sharing the edge.
        for (int i = 1; i <= ne; ++i) {
            std::vector<std::uint8_t> codes;
            const TopoDS_Shape& e = d.edges.FindKey(i);
            const int ei = edgeToFaces.FindIndex(e);
            if (ei > 0) {
                std::vector<int> seen;
                for (const TopoDS_Shape& fs : edgeToFaces.FindFromIndex(ei)) {
                    const int fi = d.faces.FindIndex(fs);
                    if (fi <= 0 || std::find(seen.begin(), seen.end(), fi) != seen.end()) continue;
                    seen.push_back(fi);
                    codes.push_back(static_cast<std::uint8_t>(faceType[static_cast<std::size_t>(fi - 1)]));
                }
            }
            setAdjacency(topo.edges[static_cast<std::size_t>(i - 1)].signature, codes);
        }

        // Face adjacency: types of the distinct faces across its edges.
        for (int i = 1; i <= nf; ++i) {
            std::vector<std::uint8_t> codes;
            std::vector<int> seen{i};
            for (TopExp_Explorer ex(d.faces.FindKey(i), TopAbs_EDGE); ex.More(); ex.Next()) {
                const int ei = edgeToFaces.FindIndex(ex.Current());
                if (ei <= 0) continue;
                for (const TopoDS_Shape& fs : edgeToFaces.FindFromIndex(ei)) {
                    const int fi = d.faces.FindIndex(fs);
                    if (fi <= 0 || std::find(seen.begin(), seen.end(), fi) != seen.end()) continue;
                    seen.push_back(fi);
                    codes.push_back(static_cast<std::uint8_t>(faceType[static_cast<std::size_t>(fi - 1)]));
                }
            }
            setAdjacency(topo.faces[static_cast<std::size_t>(i - 1)].signature, codes);
        }
        ctx.report(1.0, "signatures");
    } catch (const Standard_Failure& e) {
        LVD_LOG_WARN(kLog, "enumerate failed: {}", e.what());
        return fail(ErrorCode::Internal, "topology enumeration failed in the geometry kernel");
    }
    return topo;
}

core::IdMap makeIdMap(const ShapeTopology& topo) {
    core::IdMap map;
    for (auto kind : {TopoKind::Face, TopoKind::Edge, TopoKind::Vertex}) {
        for (const EntityInfo& e : topo.of(kind)) {
            core::IdEntry entry{core::PersistentId::generate(), e.handle, e.signature};
            while (!map.add(entry)) entry.id = core::PersistentId::generate();  // astronomically rare
        }
    }
    return map;
}

Result<core::IdMap> computeIdMap(const Shape& s, const core::OpContext& ctx) {
    auto topo = enumerate(s, ctx);
    if (!topo) return std::unexpected(topo.error());
    return makeIdMap(*topo);
}

}  // namespace lvd::geom
