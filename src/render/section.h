// SPDX-License-Identifier: Apache-2.0
#pragma once
// Section view planes (SPEC §6.4 F1: "Section view (plane, multiple planes)"). Up to kMaxSectionPlanes clipping planes
// are applied in the shaders to every instance (so LOD and instancing are unaffected); the cut can be shown hollow or
// capped (stencil based, see renderer.cpp). Pure data + helpers, unit-tested without a GPU.

#include <array>
#include <cstddef>

#include "core/mesh.h"
#include "render/math.h"

namespace lvd::render {

struct SectionPlane {
    bool enabled = false;
    Vec3 normal{1, 0, 0};  // points to the side that is REMOVED
    float offset = 0;      // plane: dot(normal, p) = offset

    // True when the point is clipped away (on the removed side).
    bool clips(const Vec3& p) const { return enabled && dot(normal, p) - offset > 0; }
};

constexpr std::size_t kMaxSectionPlanes = 3;

enum class Axis { X, Y, Z };

struct SectionSet {
    std::array<SectionPlane, kMaxSectionPlanes> planes;
    bool cap = true;  // fill the cut with a solid colour (otherwise the cut shows the hollow inside)

    bool any() const {
        for (const SectionPlane& p : planes)
            if (p.enabled) return true;
        return false;
    }
    std::size_t enabledCount() const {
        std::size_t n = 0;
        for (const SectionPlane& p : planes) n += p.enabled ? 1 : 0;
        return n;
    }
    // True when any enabled plane clips the point.
    bool clips(const Vec3& p) const {
        for (const SectionPlane& s : planes)
            if (s.clips(p)) return true;
        return false;
    }
};

// Unit normal of the axis (+X, +Y or +Z); `flip` reverses it, i.e. keeps the other half.
Vec3 axisNormal(Axis axis, bool flip = false);

// Plane through `point` whose removed side is `normal`.
SectionPlane planeThrough(const Vec3& point, const Vec3& normal);

// Range of offsets for which the plane with unit `normal` cuts the box: [min, max] of dot(normal, corner).
void offsetRange(const core::Aabb& box, const Vec3& normal, float& lo, float& hi);

// Moves the plane to `fraction` (0..1) of the box range along its normal.
float offsetAtFraction(const core::Aabb& box, const Vec3& normal, float fraction);

// Reverses the removed side while keeping the plane in place.
void flipPlane(SectionPlane& plane);

}  // namespace lvd::render
