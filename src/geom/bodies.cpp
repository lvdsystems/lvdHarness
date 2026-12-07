// SPDX-License-Identifier: Apache-2.0
#include "geom/bodies.h"

#include <BRep_Builder.hxx>
#include <Standard_Failure.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>

#include "geom/occt_access.h"
#include "geom/shape_data.h"
#include "infra/log.h"

namespace lvd::geom {
namespace {

using core::ErrorCode;
using core::fail;

BodyPart makePart(const TopoDS_Shape& sub, bool solid, const ShapeIndexedMap& originalFaces, const ShapeIndexedMap& originalEdges) {
    BodyPart p;
    p.shape = fromOcct(sub);
    p.isSolid = solid;
    const ShapeData* d = shapeData(p.shape);
    for (int i = 1; i <= d->faces.Extent(); ++i) {
        const int idx = originalFaces.FindIndex(d->faces.FindKey(i));
        p.faceHandles.push_back(idx > 0 ? static_cast<std::uint32_t>(idx - 1) : 0u);
    }
    for (int i = 1; i <= d->edges.Extent(); ++i) {
        const int idx = originalEdges.FindIndex(d->edges.FindKey(i));
        p.edgeHandles.push_back(idx > 0 ? static_cast<std::uint32_t>(idx - 1) : 0u);
    }
    return p;
}

}  // namespace

core::Result<std::vector<BodyPart>> splitBodies(const Shape& s) {
    if (s.isNull()) return fail(ErrorCode::NotFound, "splitBodies: null shape");
    std::vector<BodyPart> out;
    try {
        const ShapeData& d = *shapeData(s);
        std::vector<TopoDS_Shape> solids;
        {
            ShapeIndexedMap seen;
            for (TopExp_Explorer ex(d.shape, TopAbs_SOLID); ex.More(); ex.Next()) {
                const int before = seen.Extent();
                seen.Add(ex.Current());
                if (seen.Extent() > before) solids.push_back(ex.Current());
            }
        }
        TopoDS_Compound loose;
        bool anyLoose = false;
        {
            BRep_Builder bb;
            bb.MakeCompound(loose);
            ShapeIndexedMap seen;
            for (TopExp_Explorer ex(d.shape, TopAbs_FACE, TopAbs_SOLID); ex.More(); ex.Next()) {
                const int before = seen.Extent();
                seen.Add(ex.Current());
                if (seen.Extent() > before) {
                    bb.Add(loose, ex.Current());
                    anyLoose = true;
                }
            }
        }
        const std::size_t groups = solids.size() + (anyLoose ? 1 : 0);
        if (groups <= 1) {
            BodyPart p;
            p.shape = s;
            p.isSolid = !solids.empty();
            p.faceHandles.resize(s.faceCount());
            p.edgeHandles.resize(s.edgeCount());
            for (std::size_t i = 0; i < p.edgeHandles.size(); ++i) p.edgeHandles[i] = static_cast<std::uint32_t>(i);
            for (std::size_t i = 0; i < p.faceHandles.size(); ++i) p.faceHandles[i] = static_cast<std::uint32_t>(i);
            out.push_back(std::move(p));
            return out;
        }
        for (const TopoDS_Shape& sol : solids) out.push_back(makePart(sol, true, d.faces, d.edges));
        if (anyLoose) out.push_back(makePart(loose, false, d.faces, d.edges));
    } catch (const Standard_Failure& e) {
        LVD_LOG_WARN("geom", "splitBodies failed: {}", e.what());
        return fail(ErrorCode::Internal, "splitting bodies failed in the geometry kernel");
    }
    return out;
}

}  // namespace lvd::geom
