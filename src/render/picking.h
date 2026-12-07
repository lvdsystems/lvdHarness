// SPDX-License-Identifier: Apache-2.0
#pragma once
// CPU picking: ray vs instance bounds, then ray vs triangles of the full-detail mesh (SPEC §6.4 F1:
// selection, measure). Returns instance id, per-mesh faceKey (never a raw OCCT index, MD-04) and hit point.

#include <optional>

#include "render/scene.h"

namespace lvd::render {

struct PickResult {
    InstanceId instance = 0;
    std::uint32_t userId = 0;
    std::uint32_t faceKey = kNoFace;  // MeshFace::faceKey of the hit face, kNoFace when the mesh has no faces
    Vec3 point;                       // world space
    Vec3 normal;                      // world-space geometric normal of the hit triangle (unit)
    float distance = 0;               // along the ray
};

// Moller-Trumbore, double sided. Returns the ray parameter t > tMin on hit.
std::optional<float> rayTriangle(const Ray& ray, const Vec3& a, const Vec3& b, const Vec3& c, float tMin = 0.0f);

// Slab test; returns entry parameter (0 if the origin is inside) or nullopt.
std::optional<float> rayAabb(const Ray& ray, const Vec3& lo, const Vec3& hi);

struct SectionPlane;  // render/section.h
struct SectionSet;

// Nearest hit over all live, visible instances. Triangles on the clipped side of an enabled section
// plane (when given) are ignored so that the user picks what they see.
std::optional<PickResult> pick(const Scene& scene, const Ray& ray, const SectionPlane* section = nullptr);
std::optional<PickResult> pick(const Scene& scene, const Ray& ray, const SectionSet* section);

}  // namespace lvd::render
