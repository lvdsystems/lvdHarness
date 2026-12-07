// SPDX-License-Identifier: Apache-2.0
#pragma once
// Plain tessellated mesh shared by geom/ (producer), io/sw display lists (producer) and render/
// (consumer). No OCCT or Qt types. Units: millimetres, right-handed, Z up (document space).

#include <array>
#include <cstdint>
#include <vector>

namespace lvd::core {

struct Aabb {
    std::array<float, 3> min{0, 0, 0};
    std::array<float, 3> max{0, 0, 0};
    bool valid = false;
};

// A run of triangles belonging to one B-rep face (or one source face of a display list).
struct MeshFace {
    std::uint32_t firstIndex = 0;  // offset into Mesh::indices
    std::uint32_t indexCount = 0;  // multiple of 3
    std::uint32_t faceKey = 0;     // stable per-mesh face number; map to persistent IDs outside (MD-04)
    std::uint32_t rgba = 0xB0B0B0FF;
};

// A run of line segments of Mesh::edgeSegments that belongs to one B-rep edge (or one derived edge chain).
struct MeshEdge {
    std::uint32_t firstSegment = 0;  // index of the first segment (segment k spans edgeSegments[6k .. 6k+5])
    std::uint32_t segmentCount = 0;
    std::uint32_t edgeKey = 0;       // stable per-mesh edge number; map to persistent IDs outside (MD-04)
};

struct Mesh {
    std::vector<float> positions;       // xyz per vertex
    std::vector<float> normals;         // xyz per vertex, same count as positions
    std::vector<std::uint32_t> indices; // triangle list
    std::vector<MeshFace> faces;        // partition of `indices`
    std::vector<float> edgeSegments;    // 2 xyz points per line segment (feature edges)
    // Partition of `edgeSegments` into edges. Empty when the producer has no edge identity (display lists):
    // render::Scene then derives chains from the segment connectivity (render/edges.h).
    std::vector<MeshEdge> edges;
    Aabb bounds;

    std::size_t vertexCount() const { return positions.size() / 3; }
    std::size_t triangleCount() const { return indices.size() / 3; }
    bool empty() const { return indices.empty(); }
};

}  // namespace lvd::core
