// SPDX-License-Identifier: Apache-2.0
#include "geom/measure.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepBuilderAPI_MakeVertex.hxx>
#include <BRepExtrema_DistShapeShape.hxx>
#include <BRepGProp.hxx>
#include <BRep_Tool.hxx>
#include <GProp_GProps.hxx>
#include <Standard_Failure.hxx>
#include <TopLoc_Location.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Vertex.hxx>
#include <gp_Ax1.hxx>
#include <gp_Circ.hxx>
#include <gp_Cone.hxx>
#include <gp_Cylinder.hxx>
#include <gp_Dir.hxx>
#include <gp_Lin.hxx>
#include <gp_Pln.hxx>
#include <gp_Pnt.hxx>
#include <gp_Sphere.hxx>
#include <gp_Torus.hxx>
#include <gp_Trsf.hxx>

#include <cmath>

#include "geom/occt_access.h"
#include "geom/shape_data.h"
#include "infra/log.h"

namespace lvd::geom {
namespace {

using core::TopoKind;
using core::ErrorCode;
using core::GeomType;
using core::fail;

gp_Trsf toTrsf(const Transform& t) {
    gp_Trsf r;
    r.SetValues(t.m[0], t.m[1], t.m[2], t.m[3], t.m[4], t.m[5], t.m[6], t.m[7], t.m[8], t.m[9], t.m[10], t.m[11]);
    return r;
}

Vec3 pnt(const gp_Pnt& p) { return {p.X(), p.Y(), p.Z()}; }
Vec3 dirOf(const gp_Dir& d) { return {d.X(), d.Y(), d.Z()}; }

// Entity of the shape with the handle's index; a null shape when out of range.
TopoDS_Shape entityOf(const ShapeData& d, const core::EntityHandle& h) {
    const ShapeIndexedMap& m = h.kind == TopoKind::Face ? d.faces : (h.kind == TopoKind::Edge ? d.edges : d.vertices);
    if (h.index >= static_cast<std::uint32_t>(m.Extent())) return {};
    return m.FindKey(static_cast<int>(h.index) + 1);
}

}  // namespace

core::Result<EntityGeometry> describe(const Shape& s, const core::EntityHandle& h, const Transform& placement) {
    if (s.isNull()) return fail(ErrorCode::NotFound, "describe: null shape");
    const ShapeData& d = *shapeData(s);
    const TopoDS_Shape ent = entityOf(d, h);
    if (ent.IsNull()) return fail(ErrorCode::InvalidFormat, "describe: not an entity of the shape");
    EntityGeometry g;
    g.kind = h.kind;
    try {
        const gp_Trsf trsf = toTrsf(placement);
        auto place = [&](const gp_Pnt& p) { return pnt(p.Transformed(trsf)); };
        auto placeDir = [&](const gp_Dir& v) { return dirOf(v.Transformed(trsf)); };
        if (h.kind == TopoKind::Face) {
            const TopoDS_Face& f = TopoDS::Face(ent);
            BRepAdaptor_Surface surf(f, false);
            GProp_GProps props;
            BRepGProp::SurfaceProperties(f, props);
            g.size = props.Mass();
            g.centroid = place(props.CentreOfMass());
            g.point = g.centroid;
            switch (surf.GetType()) {
                case GeomAbs_Plane: {
                    g.type = GeomType::Plane;
                    const gp_Pln pl = surf.Plane();
                    gp_Dir n = pl.Axis().Direction();
                    if (f.Orientation() == TopAbs_REVERSED) n.Reverse();
                    g.point = place(pl.Location());
                    g.dir = placeDir(n);
                    g.hasDir = g.dirOriented = true;
                    break;
                }
                case GeomAbs_Cylinder: {
                    g.type = GeomType::Cylinder;
                    const gp_Cylinder c = surf.Cylinder();
                    g.radius = c.Radius();
                    g.point = place(c.Location());
                    g.dir = placeDir(c.Axis().Direction());
                    g.hasDir = true;
                    break;
                }
                case GeomAbs_Cone: {
                    g.type = GeomType::Cone;
                    const gp_Cone c = surf.Cone();
                    g.radius = c.RefRadius();
                    g.point = place(c.Location());
                    g.dir = placeDir(c.Axis().Direction());
                    g.hasDir = true;
                    break;
                }
                case GeomAbs_Sphere: {
                    g.type = GeomType::Sphere;
                    const gp_Sphere sp = surf.Sphere();
                    g.radius = sp.Radius();
                    g.point = place(sp.Location());
                    break;
                }
                case GeomAbs_Torus: {
                    g.type = GeomType::Torus;
                    const gp_Torus t = surf.Torus();
                    g.radius = t.MinorRadius();
                    g.majorRadius = t.MajorRadius();
                    g.point = place(t.Location());
                    g.dir = placeDir(t.Axis().Direction());
                    g.hasDir = true;
                    break;
                }
                case GeomAbs_BezierSurface:
                case GeomAbs_BSplineSurface: g.type = GeomType::BSplineSurface; break;
                default: g.type = GeomType::OtherSurface; break;
            }
        } else if (h.kind == TopoKind::Edge) {
            const TopoDS_Edge& e = TopoDS::Edge(ent);
            g.type = GeomType::OtherCurve;
            if (!BRep_Tool::Degenerated(e)) {
                BRepAdaptor_Curve cur(e);
                GProp_GProps props;
                BRepGProp::LinearProperties(e, props);
                g.size = props.Mass();
                g.centroid = place(props.CentreOfMass());
                g.point = g.centroid;
                const double t0 = cur.FirstParameter(), t1 = cur.LastParameter();
                if (std::isfinite(t0) && std::isfinite(t1)) {
                    g.start = place(cur.Value(t0));
                    g.end = place(cur.Value(t1));
                    g.hasEnds = true;
                }
                switch (cur.GetType()) {
                    case GeomAbs_Line: {
                        g.type = GeomType::Line;
                        const gp_Lin l = cur.Line();
                        g.point = place(l.Location());
                        g.dir = placeDir(l.Direction());
                        g.hasDir = true;
                        if (g.hasEnds) {  // orient from start to end
                            const Vec3 se{g.end[0] - g.start[0], g.end[1] - g.start[1], g.end[2] - g.start[2]};
                            if (se[0] * g.dir[0] + se[1] * g.dir[1] + se[2] * g.dir[2] < 0)
                                for (double& v : g.dir) v = -v;
                        }
                        break;
                    }
                    case GeomAbs_Circle: {
                        g.type = GeomType::Circle;
                        const gp_Circ c = cur.Circle();
                        g.radius = c.Radius();
                        g.point = place(c.Location());
                        g.dir = placeDir(c.Axis().Direction());
                        g.hasDir = true;
                        break;
                    }
                    case GeomAbs_Ellipse: g.type = GeomType::Ellipse; break;
                    case GeomAbs_BezierCurve:
                    case GeomAbs_BSplineCurve: g.type = GeomType::BSplineCurve; break;
                    default: break;
                }
            }
        } else {
            g.type = GeomType::Point;
            g.point = g.centroid = place(BRep_Tool::Pnt(TopoDS::Vertex(ent)));
        }
    } catch (const Standard_Failure& e) {
        LVD_LOG_WARN("geom", "describe failed: {}", e.what());
        return fail(ErrorCode::Internal, "measuring failed in the geometry kernel");
    }
    return g;
}

core::Result<DistanceResult> minDistance(const Shape& a, const core::EntityHandle& ha, const Transform& ta, const Shape& b,
                                         const core::EntityHandle& hb, const Transform& tb, const core::OpContext& ctx) {
    if (a.isNull() || b.isNull()) return fail(ErrorCode::NotFound, "minDistance: null shape");
    const TopoDS_Shape ea = entityOf(*shapeData(a), ha), eb = entityOf(*shapeData(b), hb);
    if (ea.IsNull() || eb.IsNull()) return fail(ErrorCode::InvalidFormat, "minDistance: not an entity of the shape");
    if (ctx.cancelled()) return fail(ErrorCode::Cancelled, "measure cancelled");
    try {
        // Moved() only changes the location: the geometry is shared and the shapes stay untouched.
        const TopoDS_Shape pa = ea.Moved(TopLoc_Location(toTrsf(ta))), pb = eb.Moved(TopLoc_Location(toTrsf(tb)));
        BRepExtrema_DistShapeShape dss(pa, pb);
        if (!dss.IsDone() || dss.NbSolution() < 1) return fail(ErrorCode::Internal, "the distance could not be computed");
        DistanceResult r;
        r.distance = dss.Value();
        r.pointA = pnt(dss.PointOnShape1(1));
        r.pointB = pnt(dss.PointOnShape2(1));
        return r;
    } catch (const Standard_Failure& e) {
        LVD_LOG_WARN("geom", "minDistance failed: {}", e.what());
        return fail(ErrorCode::Internal, "measuring failed in the geometry kernel");
    }
}


core::Result<DistanceResult> distanceToPoint(const Shape& s, const core::EntityHandle& h, const Transform& t, const Vec3& p,
                                             const core::OpContext& ctx) {
    if (s.isNull()) return fail(ErrorCode::NotFound, "distanceToPoint: null shape");
    const TopoDS_Shape e = entityOf(*shapeData(s), h);
    if (e.IsNull()) return fail(ErrorCode::InvalidFormat, "distanceToPoint: not an entity of the shape");
    if (ctx.cancelled()) return fail(ErrorCode::Cancelled, "measure cancelled");
    try {
        const TopoDS_Shape placed = e.Moved(TopLoc_Location(toTrsf(t)));
        const TopoDS_Vertex v = BRepBuilderAPI_MakeVertex(gp_Pnt(p[0], p[1], p[2]));
        BRepExtrema_DistShapeShape dss(placed, v);
        if (!dss.IsDone() || dss.NbSolution() < 1) return fail(ErrorCode::Internal, "the distance could not be computed");
        DistanceResult r;
        r.distance = dss.Value();
        r.pointA = pnt(dss.PointOnShape1(1));
        r.pointB = pnt(dss.PointOnShape2(1));
        return r;
    } catch (const Standard_Failure& ex) {
        LVD_LOG_WARN("geom", "distanceToPoint failed: {}", ex.what());
        return fail(ErrorCode::Internal, "measuring failed in the geometry kernel");
    }
}

}  // namespace lvd::geom
