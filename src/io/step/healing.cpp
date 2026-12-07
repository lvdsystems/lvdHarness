// SPDX-License-Identifier: Apache-2.0
#include "io/step/healing.h"

#include <BRepBuilderAPI_Sewing.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRep_Tool.hxx>
#include <ShapeExtend_Status.hxx>
#include <ShapeFix_Shape.hxx>
#include <Standard_Failure.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <algorithm>

#include "geom/occt_access.h"
#include "infra/log.h"

namespace lvd::io::step_iges {
namespace {

using core::ErrorCode;
using core::fail;
constexpr const char* kLog = "io.step_iges";

double maxTolerance(const geom::Shape& s) {
    double m = 0;
    const TopoDS_Shape& sh = geom::toOcct(s);
    for (TopExp_Explorer ex(sh, TopAbs_VERTEX); ex.More(); ex.Next())
        m = std::max(m, BRep_Tool::Tolerance(TopoDS::Vertex(ex.Current())));
    for (TopExp_Explorer ex(sh, TopAbs_EDGE); ex.More(); ex.Next())
        m = std::max(m, BRep_Tool::Tolerance(TopoDS::Edge(ex.Current())));
    for (TopExp_Explorer ex(sh, TopAbs_FACE); ex.More(); ex.Next())
        m = std::max(m, BRep_Tool::Tolerance(TopoDS::Face(ex.Current())));
    return m;
}

void fillCounts(const geom::Shape& s, std::size_t& f, std::size_t& e, std::size_t& v) {
    f = s.faceCount();
    e = s.edgeCount();
    v = s.vertexCount();
}

bool isValid(const geom::Shape& s) { return BRepCheck_Analyzer(geom::toOcct(s)).IsValid(); }

}  // namespace

void HealingReport::merge(const HealingReport& o) {
    performed = performed || o.performed;
    changed = changed || o.changed;
    sewingPerformed = sewingPerformed || o.sewingPerformed;
    validityChecked = validityChecked || o.validityChecked;
    validBefore = validBefore && o.validBefore;
    validAfter = validAfter && o.validAfter;
    facesBefore += o.facesBefore;
    facesAfter += o.facesAfter;
    edgesBefore += o.edgesBefore;
    edgesAfter += o.edgesAfter;
    verticesBefore += o.verticesBefore;
    verticesAfter += o.verticesAfter;
    maxToleranceBefore = std::max(maxToleranceBefore, o.maxToleranceBefore);
    maxToleranceAfter = std::max(maxToleranceAfter, o.maxToleranceAfter);
    sewFreeEdges += o.sewFreeEdges;
    sewMultipleEdges += o.sewMultipleEdges;
    for (const auto& a : o.actions)
        if (std::find(actions.begin(), actions.end(), a) == actions.end()) actions.push_back(a);
}

core::Result<HealResult> healShape(const geom::Shape& s, const HealingOptions& opt, const core::OpContext& ctx) {
    if (s.isNull()) return fail(ErrorCode::NotFound, "healShape: null shape");
    if (ctx.cancelled()) return fail(ErrorCode::Cancelled, "healing cancelled");
    HealResult res;
    res.shape = s;
    HealingReport& rep = res.report;
    fillCounts(s, rep.facesBefore, rep.edgesBefore, rep.verticesBefore);
    rep.facesAfter = rep.facesBefore;
    rep.edgesAfter = rep.edgesBefore;
    rep.verticesAfter = rep.verticesBefore;
    if (!opt.enabled) return res;

    try {
        rep.performed = true;
        rep.maxToleranceBefore = maxTolerance(s);
        if (opt.checkValidity) {
            rep.validityChecked = true;
            rep.validBefore = isValid(s);
        }
        TopoDS_Shape current = geom::toOcct(s);

        if (opt.sew) {
            BRepBuilderAPI_Sewing sewer(opt.sewingTolerance);
            sewer.Add(current);
            sewer.Perform();
            const TopoDS_Shape sewn = sewer.SewedShape();
            rep.sewFreeEdges = static_cast<std::size_t>(sewer.NbFreeEdges());
            rep.sewMultipleEdges = static_cast<std::size_t>(sewer.NbMultipleEdges());
            if (!sewn.IsNull()) {
                current = sewn;
                rep.sewingPerformed = true;
                rep.actions.push_back("sewing performed");
            }
        }
        if (ctx.cancelled()) return fail(ErrorCode::Cancelled, "healing cancelled");

        occ::handle<ShapeFix_Shape> fixer = new ShapeFix_Shape(current);
        fixer->SetPrecision(opt.precision);
        fixer->SetMinTolerance(opt.minTolerance);
        fixer->SetMaxTolerance(opt.maxTolerance);
        fixer->FixSolidMode() = opt.fixSolid ? 1 : 0;
        fixer->FixFreeShellMode() = opt.fixShell ? 1 : 0;
        fixer->FixFreeFaceMode() = opt.fixFace ? 1 : 0;
        fixer->FixFreeWireMode() = opt.fixWire ? 1 : 0;
        fixer->FixSameParameterMode() = opt.fixSameParameter ? 1 : 0;
        fixer->FixVertexPositionMode() = opt.fixVertexPosition ? 1 : 0;
        const bool ok = fixer->Perform();
        const TopoDS_Shape fixed = fixer->Shape();
        if (ok && !fixed.IsNull()) {
            if (!fixed.IsSame(current)) rep.actions.push_back("ShapeFix modified the shape");
            current = fixed;
        }

        geom::Shape out = geom::fromOcct(current);
        if (rep.sewingPerformed || !current.IsSame(geom::toOcct(s))) {
            rep.changed = true;
        } else {
            out = s;  // untouched: keep the identical shared object
        }
        res.shape = out;
        fillCounts(out, rep.facesAfter, rep.edgesAfter, rep.verticesAfter);
        rep.maxToleranceAfter = maxTolerance(out);
        if (rep.maxToleranceAfter != rep.maxToleranceBefore) {
            rep.changed = true;
            rep.actions.push_back("tolerances adjusted");
        }
        if (rep.facesAfter != rep.facesBefore || rep.edgesAfter != rep.edgesBefore) rep.changed = true;
        if (opt.checkValidity) rep.validAfter = isValid(out);
        if (!rep.validAfter) rep.actions.push_back("shape still invalid after healing");
        if (rep.changed)
            LVD_LOG_INFO(kLog, "healing changed shape: faces {}->{}, edges {}->{}, tol {:.3g}->{:.3g}",
                         rep.facesBefore, rep.facesAfter, rep.edgesBefore, rep.edgesAfter,
                         rep.maxToleranceBefore, rep.maxToleranceAfter);
    } catch (const Standard_Failure& e) {
        LVD_LOG_WARN(kLog, "healing failed: {}", e.what());
        res.shape = s;
        rep.actions.push_back("healing failed in the kernel; original shape kept");
    }
    return res;
}

}  // namespace lvd::io::step_iges
