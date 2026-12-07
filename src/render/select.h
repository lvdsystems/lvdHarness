// SPDX-License-Identifier: Apache-2.0
#pragma once
// Entity picking under a selection filter (SPEC §6.4 F1: "Selection filters"): vertices, edges and faces of the visible
// instances, nearest to the cursor. Vertices win over edges and edges over faces when the cursor is within their pixel
// tolerance, as in SolidWorks. Body and component selection are model-tree concepts and are resolved by the caller from
// the instance of the hit (app/model). Edge and vertex candidates must not be hidden behind a face or clipped by a section.

#include <optional>

#include "render/camera.h"
#include "render/scene.h"
#include "render/section.h"

namespace lvd::render {

enum class HitKind { Vertex, Edge, Face };

struct SelectFilter {
    bool vertices = true;
    bool edges = true;
    bool faces = true;
    float vertexPx = 9.0f;  // pick radius in pixels
    float edgePx = 6.0f;
};

struct EntityHit {
    HitKind kind = HitKind::Face;
    InstanceId instance = 0;
    std::uint32_t userId = 0;
    std::uint32_t key = kNoFace;      // face key / edge key; for a vertex the key of the edge it ends
    Vec3 point;                       // world: surface hit, closest point on the edge, vertex position
    Vec3 normal{0, 0, 1};             // world, faces only
    float distance = 0;               // along the pick ray
    bool endpointStart = false;       // vertex: first (true) or last point of the edge chain
};

// (px, py) are pixel coordinates in the camera's viewport, origin top-left.
std::optional<EntityHit> pickEntity(const Scene& scene, const Camera& camera, float px, float py, const SelectFilter& filter,
                                    const SectionSet* section = nullptr);

// World bounds of one face or edge of an instance (zoom to selection); invalid when the key is unknown.
core::Aabb entityBounds(const Scene& scene, InstanceId instance, HitKind kind, std::uint32_t key);

// Distance in pixels from point (px, py) to the segment a-b (2D).
float pointSegmentDistance2d(float px, float py, float ax, float ay, float bx, float by, float* t = nullptr);

}  // namespace lvd::render
