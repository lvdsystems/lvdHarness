// SPDX-License-Identifier: Apache-2.0
#pragma once
// Edge identity of a tessellated mesh: ordered polylines per B-rep edge (from core::Mesh::edges) or, for meshes without
// edge identity (SolidWorks display lists), chains derived from the connectivity of Mesh::edgeSegments. Used for edge
// picking, edge highlighting and mesh-based measurement. Pure CPU, hostile-input safe.

#include <cstdint>
#include <memory>
#include <vector>

#include "core/mesh.h"
#include "render/math.h"

namespace lvd::render {

struct EdgeChain {
    std::uint32_t key = 0;         // MeshEdge::edgeKey, or the chain ordinal when derived
    std::uint32_t firstPoint = 0;  // index into EdgeIndex::points (in points, not floats)
    std::uint32_t pointCount = 0;  // >= 2
    bool closed = false;           // last point == first point
};

struct EdgeIndex {
    std::vector<EdgeChain> chains;
    std::vector<float> points;  // xyz, mesh-local
    bool derived = false;       // true when keys are chain ordinals rather than producer edge keys

    Vec3 point(std::uint32_t i) const {
        const std::size_t k = static_cast<std::size_t>(i) * 3;
        return {points[k], points[k + 1], points[k + 2]};
    }
    const EdgeChain* find(std::uint32_t key) const;
    // Polyline length in mesh units.
    double length(const EdgeChain& c) const;
};

// Builds the index. Uses Mesh::edges when present, otherwise derives chains (segments sharing an end point and meeting at
// a vertex of valence 2 are joined). Never throws; ignores out-of-range runs.
std::shared_ptr<const EdgeIndex> buildEdgeIndex(const core::Mesh& mesh);

}  // namespace lvd::render
