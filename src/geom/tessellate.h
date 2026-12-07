// SPDX-License-Identifier: Apache-2.0
#pragma once
// B-rep -> triangle mesh (D-01, PF-04). The result uses core::Mesh: one MeshFace run per B-rep
// face with faceKey == EntityHandle::index of that face (see geom/topology.h), plus feature-edge
// polylines (as segments) and bounds. The Shape is never modified (meshing runs on a topological
// copy), so it is safe to tessellate the same Shape from several threads.

#include "core/error.h"
#include "core/mesh.h"
#include "core/progress.h"
#include "geom/shape.h"

namespace lvd::geom {

struct TessellationParams {
    double linearDeflection = 0.1;    // mm (or fraction of the edge size when `relative`)
    double angularDeflection = 0.5;   // radians
    bool relative = false;
    bool parallel = true;             // let the kernel mesh faces on several threads
    bool featureEdges = true;         // also produce Mesh::edgeSegments
    std::uint32_t rgba = 0xB0B0B0FF;  // default face colour
};

core::Result<core::Mesh> tessellate(const Shape& s, const TessellationParams& params = {},
                                    const core::OpContext& ctx = {});

}  // namespace lvd::geom
