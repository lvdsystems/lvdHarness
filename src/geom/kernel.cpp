// SPDX-License-Identifier: Apache-2.0
#include "geom/kernel.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAlgoAPI_Common.hxx>
#include <BRepAlgoAPI_Cut.hxx>
#include <BRepAlgoAPI_Fuse.hxx>
#include <BRepBndLib.hxx>
#include <BRep_Tool.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepCheck_Result.hxx>
#include <BRepCheck_Status.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Edge.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepGProp.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCone.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepPrimAPI_MakeSphere.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <Message_ProgressIndicator.hxx>
#include <Message_ProgressRange.hxx>
#include <Message_ProgressScope.hxx>
#include <Standard_Failure.hxx>
#include <gp_Ax2.hxx>
#include <gp_Trsf.hxx>

#include <algorithm>
#include <cmath>

#include "geom/occt_access.h"
#include "geom/progress_bridge.h"
#include "geom/shape_data.h"
#include "infra/log.h"

namespace lvd::geom {
namespace {

using core::ErrorCode;
using core::fail;

constexpr const char* kLog = "geom";

bool finitePositive(double v) { return std::isfinite(v) && v > 0.0; }

const char* messageOf(const Standard_Failure& e) {
    const char* m = e.what();
    return m ? m : "?";
}

template <typename F>
Result<Shape> guarded(const char* what, F&& f) {
    try {
        TopoDS_Shape s = f();
        if (s.IsNull()) return fail(ErrorCode::Internal, std::string(what) + " produced a null shape");
        return fromOcct(s);
    } catch (const Standard_Failure& e) {
        LVD_LOG_WARN(kLog, "{} failed: {}", what, messageOf(e));
        return fail(ErrorCode::Internal, std::string(what) + " failed in the geometry kernel");
    }
}

template <typename Op>
Result<Shape> boolean(const char* what, const Shape& a, const Shape& b, const core::OpContext& ctx) {
    if (a.isNull() || b.isNull()) return fail(ErrorCode::NotFound, std::string(what) + ": null operand");
    if (ctx.cancelled()) return fail(ErrorCode::Cancelled, std::string(what) + " cancelled");
    try {
        occ::handle<ProgressBridge> ind = new ProgressBridge(ctx, what);
        Op op(toOcct(a), toOcct(b), ind->Start());
        if (ctx.cancelled()) return fail(ErrorCode::Cancelled, std::string(what) + " cancelled");
        if (!op.IsDone() || op.HasErrors()) {
            return fail(ErrorCode::Internal, std::string(what) + " failed in the geometry kernel");
        }
        return fromOcct(op.Shape());
    } catch (const Standard_Failure& e) {
        LVD_LOG_WARN(kLog, "{} failed: {}", what, messageOf(e));
        return fail(ErrorCode::Internal, std::string(what) + " failed in the geometry kernel");
    }
}

gp_Pnt pnt(const Vec3& v) { return gp_Pnt(v[0], v[1], v[2]); }

}  // namespace

Result<Shape> makeBox(double dx, double dy, double dz, Vec3 corner) {
    if (!finitePositive(dx) || !finitePositive(dy) || !finitePositive(dz))
        return fail(ErrorCode::InvalidFormat, "makeBox: dimensions must be finite and positive");
    return guarded("makeBox", [&] { return BRepPrimAPI_MakeBox(pnt(corner), dx, dy, dz).Shape(); });
}

Result<Shape> makeCylinder(double radius, double height, Vec3 base) {
    if (!finitePositive(radius) || !finitePositive(height))
        return fail(ErrorCode::InvalidFormat, "makeCylinder: dimensions must be finite and positive");
    return guarded("makeCylinder", [&] {
        return BRepPrimAPI_MakeCylinder(gp_Ax2(pnt(base), gp::DZ()), radius, height).Shape();
    });
}

Result<Shape> makeCone(double radius1, double radius2, double height, Vec3 base) {
    if (!std::isfinite(radius1) || !std::isfinite(radius2) || radius1 < 0 || radius2 < 0 ||
        !finitePositive(height) || (radius1 == 0 && radius2 == 0))
        return fail(ErrorCode::InvalidFormat, "makeCone: invalid dimensions");
    return guarded("makeCone", [&] {
        return BRepPrimAPI_MakeCone(gp_Ax2(pnt(base), gp::DZ()), radius1, radius2, height).Shape();
    });
}

Result<Shape> makeSphere(double radius, Vec3 centre) {
    if (!finitePositive(radius))
        return fail(ErrorCode::InvalidFormat, "makeSphere: radius must be finite and positive");
    return guarded("makeSphere", [&] { return BRepPrimAPI_MakeSphere(pnt(centre), radius).Shape(); });
}

Result<Shape> fuse(const Shape& a, const Shape& b, const core::OpContext& ctx) {
    return boolean<BRepAlgoAPI_Fuse>("fuse", a, b, ctx);
}
Result<Shape> cut(const Shape& a, const Shape& b, const core::OpContext& ctx) {
    return boolean<BRepAlgoAPI_Cut>("cut", a, b, ctx);
}
Result<Shape> common(const Shape& a, const Shape& b, const core::OpContext& ctx) {
    return boolean<BRepAlgoAPI_Common>("common", a, b, ctx);
}

Result<Shape> transformed(const Shape& s, const Transform& t) {
    if (s.isNull()) return fail(ErrorCode::NotFound, "transformed: null shape");
    for (double v : t.m)
        if (!std::isfinite(v)) return fail(ErrorCode::InvalidFormat, "transformed: non-finite matrix");
    return guarded("transformed", [&] {
        gp_Trsf trsf;
        trsf.SetValues(t.m[0], t.m[1], t.m[2], t.m[3], t.m[4], t.m[5], t.m[6], t.m[7], t.m[8], t.m[9],
                       t.m[10], t.m[11]);
        return BRepBuilderAPI_Transform(toOcct(s), trsf, true).Shape();
    });
}

Result<Box3d> bounds(const Shape& s) {
    if (s.isNull()) return fail(ErrorCode::NotFound, "bounds: null shape");
    try {
        Bnd_Box box;
        BRepBndLib::AddOptimal(toOcct(s), box, false, false);
        if (box.IsVoid()) return Box3d{};
        Box3d out;
        double x0, y0, z0, x1, y1, z1;
        box.Get(x0, y0, z0, x1, y1, z1);
        out.min = {x0, y0, z0};
        out.max = {x1, y1, z1};
        out.valid = true;
        return out;
    } catch (const Standard_Failure&) {
        return fail(ErrorCode::Internal, "bounds failed in the geometry kernel");
    }
}

Result<double> volume(const Shape& s, bool adaptive) {
    if (s.isNull()) return fail(ErrorCode::NotFound, "volume: null shape");
    try {
        GProp_GProps props;
        if (adaptive) BRepGProp::VolumeProperties(toOcct(s), props, 1e-7);
        else BRepGProp::VolumeProperties(toOcct(s), props);  // adaptive integration: curved faces need it for 1e-6 accuracy (SW-02)
        return props.Mass();
    } catch (const Standard_Failure&) {
        return fail(ErrorCode::Internal, "volume failed in the geometry kernel");
    }
}

Result<bool> isValid(const Shape& s) {
    if (s.isNull()) return fail(ErrorCode::NotFound, "isValid: null shape");
    try {
        return BRepCheck_Analyzer(toOcct(s)).IsValid();
    } catch (const Standard_Failure&) {
        return fail(ErrorCode::Internal, "validity check failed in the geometry kernel");
    }
}

std::vector<std::string> validityIssues(const Shape& s, std::size_t maxIssues) {
    std::vector<std::string> out;
    if (s.isNull()) return out;
    try {
        static const char* const names[] = {"NoError", "InvalidPointOnCurve", "InvalidPointOnCurveOnSurface", "InvalidPointOnSurface",
                                            "No3DCurve", "Multiple3DCurve", "Invalid3DCurve", "NoCurveOnSurface", "InvalidCurveOnSurface",
                                            "InvalidCurveOnClosedSurface", "InvalidSameRangeFlag", "InvalidSameParameterFlag",
                                            "InvalidDegeneratedFlag", "FreeEdge", "InvalidMultiConnexity", "InvalidRange", "EmptyWire",
                                            "RedundantEdge", "SelfIntersectingWire", "NoSurface", "InvalidWire", "RedundantWire",
                                            "IntersectingWires", "InvalidImbricationOfWires", "EmptyShell", "RedundantFace",
                                            "InvalidImbricationOfShells", "UnorientableShape", "NotClosed", "NotConnected",
                                            "SubshapeNotInShape", "BadOrientation", "BadOrientationOfSubshape", "InvalidPolygonOnTriangulation",
                                            "InvalidToleranceValue", "EnclosedRegion", "CheckFail"};
        const ShapeData* d = shapeData(s);
        BRepCheck_Analyzer an(d->shape);
        static const char* const kinds[] = {"COMPOUND", "COMPSOLID", "SOLID", "SHELL", "FACE", "WIRE", "EDGE", "VERTEX", "SHAPE"};
        // own statuses of a result, then the statuses it has in the context of other shapes ("Status@FACE")
        auto statusText = [&](const Handle(BRepCheck_Result)& r, const TopoDS_Shape& self) {
            std::string msg;
            auto add = [&](const std::string& t) { msg += std::string(msg.empty() ? "" : ", ") + t; };
            for (const auto& status : r->Status()) {
                if (status == BRepCheck_NoError) continue;
                const auto code = static_cast<int>(status);
                add(code >= 0 && code < 37 ? names[code] : "?");
            }
            for (r->InitContextIterator(); r->MoreShapeInContext(); r->NextShapeInContext()) {
                if (r->ContextualShape().IsSame(self)) continue;
                for (const auto& status : r->StatusOnShape()) {
                    if (status == BRepCheck_NoError) continue;
                    const auto code = static_cast<int>(status);
                    std::string where = kinds[static_cast<int>(r->ContextualShape().ShapeType())];
                    if (r->ContextualShape().ShapeType() == TopAbs_FACE) where += "#" + std::to_string(d->faces.FindIndex(r->ContextualShape()) - 1);  // enumerate() index
                    add(std::string(code >= 0 && code < 37 ? names[code] : "?") + "@" + where);
                }
            }
            return msg;
        };
        auto scan = [&](const ShapeIndexedMap& map, const char* label) {
            for (int i = 1; i <= map.Extent() && out.size() < maxIssues; ++i) {
                const Handle(BRepCheck_Result) r = an.Result(map.FindKey(i));
                if (r.IsNull()) continue;
                const std::string msg = statusText(r, map.FindKey(i));
                if (msg.empty()) continue;
                std::string what;
                if (map.FindKey(i).ShapeType() == TopAbs_EDGE) {  // the kind of curve helps to find the cause
                    const TopoDS_Edge& e = TopoDS::Edge(map.FindKey(i));
                    if (BRep_Tool::Degenerated(e)) {
                        what = " [degenerated]";
                    } else {
                        BRepAdaptor_Curve ac(e);
                        static const char* const curveNames[] = {"Line", "Circle", "Ellipse", "Hyperbola", "Parabola", "BezierCurve", "BSplineCurve", "OffsetCurve", "OtherCurve"};
                        const int t = static_cast<int>(ac.GetType());
                        what = std::string(" [") + (t >= 0 && t < 9 ? curveNames[t] : "?") + (BRep_Tool::IsClosed(e) ? ", closed" : "") + "]";
                    }
                }
                out.push_back(std::string(label) + " " + std::to_string(i - 1) + what + ": " + msg);
            }
        };
        auto scanKind = [&](TopAbs_ShapeEnum kind, const char* label) {
            int i = 0;
            for (TopExp_Explorer ex(d->shape, kind); ex.More() && out.size() < maxIssues; ex.Next(), ++i) {
                const Handle(BRepCheck_Result) r = an.Result(ex.Current());
                if (r.IsNull()) continue;
                const std::string msg = statusText(r, ex.Current());
                if (!msg.empty()) out.push_back(std::string(label) + " " + std::to_string(i) + ": " + msg);
            }
        };
        // connectivity of every shell through shared edges (components smaller than the largest are listed)
        for (TopExp_Explorer sh(d->shape, TopAbs_SHELL); sh.More() && out.size() < maxIssues; sh.Next()) {
            std::vector<TopoDS_Shape> faceList;
            for (TopExp_Explorer fe(sh.Current(), TopAbs_FACE); fe.More(); fe.Next()) faceList.push_back(fe.Current());
            std::vector<int> comp(faceList.size(), -1);
            ShapeIndexedMap edgeOwner;  // edge -> first face index via parallel vector
            std::vector<std::vector<int>> facesOfEdge;
            for (std::size_t i = 0; i < faceList.size(); ++i)
                for (TopExp_Explorer ee(faceList[i], TopAbs_EDGE); ee.More(); ee.Next()) {
                    const int k = edgeOwner.Add(ee.Current());
                    if (static_cast<std::size_t>(k) > facesOfEdge.size()) facesOfEdge.resize(static_cast<std::size_t>(k));
                    facesOfEdge[static_cast<std::size_t>(k) - 1].push_back(static_cast<int>(i));
                }
            int nComp = 0;
            for (std::size_t i = 0; i < faceList.size(); ++i) {
                if (comp[i] >= 0) continue;
                std::vector<int> stack{static_cast<int>(i)};
                comp[i] = nComp;
                while (!stack.empty()) {
                    const int f = stack.back();
                    stack.pop_back();
                    for (TopExp_Explorer ee(faceList[static_cast<std::size_t>(f)], TopAbs_EDGE); ee.More(); ee.Next()) {
                        const int k = edgeOwner.FindIndex(ee.Current());
                        for (int g : facesOfEdge[static_cast<std::size_t>(k) - 1])
                            if (comp[static_cast<std::size_t>(g)] < 0) {
                                comp[static_cast<std::size_t>(g)] = nComp;
                                stack.push_back(g);
                            }
                    }
                }
                ++nComp;
            }
            if (nComp > 1) {
                std::string msg = "shell has " + std::to_string(nComp) + " edge-connected components; faces (enumerate index) of the smaller ones:";
                std::vector<int> sizes(static_cast<std::size_t>(nComp), 0);
                for (int c : comp) ++sizes[static_cast<std::size_t>(c)];
                const int big = static_cast<int>(std::max_element(sizes.begin(), sizes.end()) - sizes.begin());
                int shown = 0;
                for (std::size_t i = 0; i < faceList.size() && shown < 12; ++i)
                    if (comp[i] != big) {
                        msg += " " + std::to_string(d->faces.FindIndex(faceList[i]) - 1);
                        ++shown;
                    }
                out.push_back(msg);
            }
        }
        if (d->shape.ShapeType() == TopAbs_COMPOUND) {
            if (const Handle(BRepCheck_Result) r = an.Result(d->shape); !r.IsNull()) {
                const std::string msg = statusText(r, d->shape);
                if (!msg.empty()) out.push_back("compound 0: " + msg);
            }
        }
        scanKind(TopAbs_SOLID, "solid");
        scanKind(TopAbs_SHELL, "shell");
        scanKind(TopAbs_WIRE, "wire");
        scan(d->faces, "face");
        scan(d->edges, "edge");
        scan(d->vertices, "vertex");
    } catch (const Standard_Failure&) {
    }
    return out;
}

Result<double> area(const Shape& s, bool adaptive) {
    if (s.isNull()) return fail(ErrorCode::NotFound, "area: null shape");
    try {
        GProp_GProps props;
        if (adaptive) BRepGProp::SurfaceProperties(toOcct(s), props, 1e-7);
        else BRepGProp::SurfaceProperties(toOcct(s), props);
        return props.Mass();
    } catch (const Standard_Failure&) {
        return fail(ErrorCode::Internal, "area failed in the geometry kernel");
    }
}

Result<double> faceArea(const Shape& s, std::uint32_t faceIndex, bool adaptive) {
    if (s.isNull()) return fail(ErrorCode::NotFound, "faceArea: null shape");
    const ShapeData& d = *shapeData(s);
    if (faceIndex >= static_cast<std::uint32_t>(d.faces.Extent())) return fail(ErrorCode::InvalidFormat, "faceArea: not a face of the shape");
    try {
        GProp_GProps props;
        const TopoDS_Shape& f = d.faces.FindKey(static_cast<int>(faceIndex) + 1);
        if (adaptive) BRepGProp::SurfaceProperties(f, props, 1e-7);
        else BRepGProp::SurfaceProperties(f, props);
        return props.Mass();
    } catch (const Standard_Failure&) {
        return fail(ErrorCode::Internal, "faceArea failed in the geometry kernel");
    }
}

}  // namespace lvd::geom
