// SPDX-License-Identifier: Apache-2.0
#include "geom/tessellate.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepBuilderAPI_Copy.hxx>
#include <BRepLib_ToolTriangulatedShape.hxx>
#include <BRepMesh_IncrementalMesh.hxx>
#include <BRep_Tool.hxx>
#include <GCPnts_TangentialDeflection.hxx>
#include <IMeshTools_Parameters.hxx>
#include <Poly_Triangulation.hxx>
#include <Standard_Failure.hxx>
#include <TopExp.hxx>
#include <TopLoc_Location.hxx>
#include "geom/shape_data.h"
#include <TopoDS.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Face.hxx>
#include <gp_Pnt.hxx>
#include <gp_Trsf.hxx>

#include <algorithm>
#include <cmath>
#include <limits>

#include "geom/occt_access.h"
#include "geom/progress_bridge.h"
#include "infra/log.h"

namespace lvd::geom {
namespace {

using core::ErrorCode;
using core::fail;
constexpr const char* kLog = "geom";

void growBounds(core::Aabb& b, float x, float y, float z) {
    if (!b.valid) {
        b.min = {x, y, z};
        b.max = {x, y, z};
        b.valid = true;
        return;
    }
    b.min[0] = std::min(b.min[0], x);
    b.min[1] = std::min(b.min[1], y);
    b.min[2] = std::min(b.min[2], z);
    b.max[0] = std::max(b.max[0], x);
    b.max[1] = std::max(b.max[1], y);
    b.max[2] = std::max(b.max[2], z);
}

}  // namespace

core::Result<core::Mesh> tessellate(const Shape& s, const TessellationParams& params, const core::OpContext& ctx) {
    if (s.isNull()) return fail(ErrorCode::NotFound, "tessellate: null shape");
    if (!(params.linearDeflection > 0.0) || !std::isfinite(params.linearDeflection) ||
        !(params.angularDeflection > 0.0) || !std::isfinite(params.angularDeflection))
        return fail(ErrorCode::InvalidFormat, "tessellate: deflections must be finite and positive");
    if (ctx.cancelled()) return fail(ErrorCode::Cancelled, "tessellate cancelled");

    core::Mesh mesh;
    try {
        // Mesh a topological copy that shares the geometry: the input Shape stays unmodified.
        BRepBuilderAPI_Copy copier(toOcct(s), /*copyGeom=*/false, /*copyMesh=*/false);
        const TopoDS_Shape work = copier.Shape();

        IMeshTools_Parameters mp;
        mp.Deflection = params.linearDeflection;
        mp.DeflectionInterior = params.linearDeflection;
        mp.Angle = params.angularDeflection;
        mp.AngleInterior = params.angularDeflection;
        mp.Relative = params.relative;
        mp.InParallel = params.parallel;
        mp.InternalVerticesMode = true;
        mp.ControlSurfaceDeflection = true;

        occ::handle<ProgressBridge> ind = new ProgressBridge(ctx, "tessellate");
        {
            BRepMesh_IncrementalMesh mesher(work, mp, ind->Start());
            (void)mesher;
        }
        if (ctx.cancelled()) return fail(ErrorCode::Cancelled, "tessellate cancelled");

        ShapeIndexedMap faces, edges;
        TopExp::MapShapes(work, TopAbs_FACE, faces);
        TopExp::MapShapes(work, TopAbs_EDGE, edges);
        const int nf = faces.Extent();
        std::size_t skipped = 0;

        for (int fi = 1; fi <= nf; ++fi) {
            if ((fi & 0x0F) == 0) {
                if (ctx.cancelled()) return fail(ErrorCode::Cancelled, "tessellate cancelled");
                ctx.report(0.8 + 0.15 * fi / nf, "tessellate");
            }
            const TopoDS_Face& face = TopoDS::Face(faces.FindKey(fi));
            TopLoc_Location loc;
            const occ::handle<Poly_Triangulation>& tri = BRep_Tool::Triangulation(face, loc);
            if (tri.IsNull() || tri->NbTriangles() == 0 || tri->NbNodes() == 0) {
                ++skipped;
                continue;
            }
            if (!tri->HasNormals()) BRepLib_ToolTriangulatedShape::ComputeNormals(face, tri);
            const bool reversed = face.Orientation() == TopAbs_REVERSED;
            const gp_Trsf trsf = loc.Transformation();
            const bool hasNormals = tri->HasNormals();

            const std::uint32_t base = static_cast<std::uint32_t>(mesh.positions.size() / 3);
            const int nn = tri->NbNodes();
            if (static_cast<std::size_t>(base) + static_cast<std::size_t>(nn) >
                std::numeric_limits<std::uint32_t>::max() / 2)
                return fail(ErrorCode::Unsupported, "tessellate: mesh too large");
            for (int i = 1; i <= nn; ++i) {
                gp_Pnt p = tri->Node(i);
                p.Transform(trsf);
                const float x = static_cast<float>(p.X()), y = static_cast<float>(p.Y()),
                            z = static_cast<float>(p.Z());
                mesh.positions.insert(mesh.positions.end(), {x, y, z});
                growBounds(mesh.bounds, x, y, z);
                if (hasNormals) {
                    gp_Dir n = tri->Normal(i);
                    n.Transform(trsf);
                    if (reversed) n.Reverse();  // node normals follow the surface, not the face orientation
                    mesh.normals.insert(mesh.normals.end(), {static_cast<float>(n.X()),
                                                             static_cast<float>(n.Y()),
                                                             static_cast<float>(n.Z())});
                } else {
                    mesh.normals.insert(mesh.normals.end(), {0.f, 0.f, 1.f});
                }
            }
            core::MeshFace mf;
            mf.firstIndex = static_cast<std::uint32_t>(mesh.indices.size());
            mf.faceKey = static_cast<std::uint32_t>(fi - 1);
            mf.rgba = params.rgba;
            const int nt = tri->NbTriangles();
            for (int t = 1; t <= nt; ++t) {
                int a, b, c;
                tri->Triangle(t).Get(a, b, c);
                if (a < 1 || b < 1 || c < 1 || a > nn || b > nn || c > nn) continue;  // defensive
                if (reversed) std::swap(b, c);
                mesh.indices.push_back(base + static_cast<std::uint32_t>(a - 1));
                mesh.indices.push_back(base + static_cast<std::uint32_t>(b - 1));
                mesh.indices.push_back(base + static_cast<std::uint32_t>(c - 1));
            }
            mf.indexCount = static_cast<std::uint32_t>(mesh.indices.size()) - mf.firstIndex;
            if (mf.indexCount > 0) mesh.faces.push_back(mf);
        }
        if (skipped > 0) LVD_LOG_DEBUG(kLog, "tessellate: {} faces without triangulation", skipped);

        if (params.featureEdges) {
            const int ne = edges.Extent();
            for (int ei = 1; ei <= ne; ++ei) {
                if ((ei & 0x3F) == 0 && ctx.cancelled()) return fail(ErrorCode::Cancelled, "tessellate cancelled");
                const TopoDS_Edge& e = TopoDS::Edge(edges.FindKey(ei));
                if (BRep_Tool::Degenerated(e)) continue;
                BRepAdaptor_Curve cur(e);
                GCPnts_TangentialDeflection disc(cur, params.angularDeflection, params.linearDeflection);
                const int np = disc.NbPoints();
                core::MeshEdge me;
                me.firstSegment = static_cast<std::uint32_t>(mesh.edgeSegments.size() / 6);
                me.edgeKey = static_cast<std::uint32_t>(ei - 1);
                for (int i = 1; i < np; ++i) {
                    const gp_Pnt a = disc.Value(i), b = disc.Value(i + 1);
                    mesh.edgeSegments.insert(mesh.edgeSegments.end(),
                                             {static_cast<float>(a.X()), static_cast<float>(a.Y()),
                                              static_cast<float>(a.Z()), static_cast<float>(b.X()),
                                              static_cast<float>(b.Y()), static_cast<float>(b.Z())});
                }
                me.segmentCount = static_cast<std::uint32_t>(mesh.edgeSegments.size() / 6) - me.firstSegment;
                if (me.segmentCount > 0) mesh.edges.push_back(me);
            }
        }
        ctx.report(1.0, "tessellate");
    } catch (const Standard_Failure& e) {
        LVD_LOG_WARN(kLog, "tessellate failed: {}", e.what());
        return fail(ErrorCode::Internal, "tessellation failed in the geometry kernel");
    }
    return mesh;
}

}  // namespace lvd::geom
