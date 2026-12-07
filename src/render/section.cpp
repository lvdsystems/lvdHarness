// SPDX-License-Identifier: Apache-2.0
#include "render/section.h"

#include <algorithm>

namespace lvd::render {

Vec3 axisNormal(Axis axis, bool flip) {
    Vec3 n = axis == Axis::X ? Vec3{1, 0, 0} : (axis == Axis::Y ? Vec3{0, 1, 0} : Vec3{0, 0, 1});
    return flip ? -n : n;
}

SectionPlane planeThrough(const Vec3& point, const Vec3& normal) {
    SectionPlane p;
    p.enabled = true;
    p.normal = normalized(normal);
    p.offset = dot(p.normal, point);
    return p;
}

void offsetRange(const core::Aabb& box, const Vec3& normal, float& lo, float& hi) {
    lo = hi = 0;
    if (!box.valid) return;
    bool first = true;
    for (int i = 0; i < 8; ++i) {
        const Vec3 c{box.min[0] * ((i & 1) ? 0.0f : 1.0f) + box.max[0] * ((i & 1) ? 1.0f : 0.0f),
                     box.min[1] * ((i & 2) ? 0.0f : 1.0f) + box.max[1] * ((i & 2) ? 1.0f : 0.0f),
                     box.min[2] * ((i & 4) ? 0.0f : 1.0f) + box.max[2] * ((i & 4) ? 1.0f : 0.0f)};
        const float d = dot(normal, c);
        if (first) {
            lo = hi = d;
            first = false;
        } else {
            lo = std::min(lo, d);
            hi = std::max(hi, d);
        }
    }
}

float offsetAtFraction(const core::Aabb& box, const Vec3& normal, float fraction) {
    float lo = 0, hi = 0;
    offsetRange(box, normal, lo, hi);
    return lo + (hi - lo) * std::clamp(fraction, 0.0f, 1.0f);
}

void flipPlane(SectionPlane& plane) {
    plane.normal = -plane.normal;
    plane.offset = -plane.offset;
}

}  // namespace lvd::render
