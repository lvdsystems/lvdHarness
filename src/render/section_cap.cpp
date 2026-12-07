// SPDX-License-Identifier: Apache-2.0
#include "render/section_cap.h"

#include <algorithm>
#include <cmath>
#include <span>

namespace lvd::render {

namespace {

constexpr float kEps = 1e-4f;

// Range of dot(normal, p) - offset over the box.
void planeRange(const Vec3& lo, const Vec3& hi, const SectionPlane& plane, float& dmin, float& dmax) {
    const Vec3 c = (lo + hi) * 0.5f, h = (hi - lo) * 0.5f;
    const float d = dot(plane.normal, c) - plane.offset;
    const float r = std::fabs(plane.normal.x) * h.x + std::fabs(plane.normal.y) * h.y + std::fabs(plane.normal.z) * h.z;
    dmin = d - r;
    dmax = d + r;
}

float axisOf(const Vec3& v, int axis) { return axis == 0 ? v.x : (axis == 1 ? v.y : v.z); }

struct Item {
    InstanceId id;
    Vec3 lo, hi;
};

// Can a point of the plane be inside both bodies? Necessary: it lies in the common part of the two boxes.
bool mayOverlapOnPlane(const Item& a, const Item& b, const SectionPlane& plane) {
    const Vec3 lo{std::max(a.lo.x, b.lo.x), std::max(a.lo.y, b.lo.y), std::max(a.lo.z, b.lo.z)};
    const Vec3 hi{std::min(a.hi.x, b.hi.x), std::min(a.hi.y, b.hi.y), std::min(a.hi.z, b.hi.z)};
    if (hi.x - lo.x <= kEps || hi.y - lo.y <= kEps || hi.z - lo.z <= kEps) return false;  // touching bodies share no volume
    float dmin = 0, dmax = 0;
    planeRange(lo, hi, plane, dmin, dmax);
    return dmin <= kEps && dmax >= -kEps;
}

}  // namespace

bool crossesPlane(const Instance& inst, const SectionPlane& plane) {
    float dmin = 0, dmax = 0;
    planeRange(inst.worldMin, inst.worldMax, plane, dmin, dmax);
    return dmin <= kEps && dmax >= -kEps;
}

CapPlan planSectionCap(const Scene& scene, const SectionPlane& plane) {
    CapPlan out;
    const std::span<const Instance> all = scene.instances();
    out.group.assign(all.size(), kNoCapGroup);
    if (!plane.enabled) return out;

    std::vector<Item> items;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Instance& in = all[i];
        if (!in.alive || !in.visible || in.mesh >= scene.meshCount()) continue;
        if (scene.mesh(in.mesh).lods[0].mesh->indices.empty()) continue;  // line-only underlay
        if (!crossesPlane(in, plane)) continue;
        items.push_back({static_cast<InstanceId>(i), in.worldMin, in.worldMax});
    }
    out.crossing = items.size();
    if (items.empty()) return out;

    // Sweep along the axis with the widest spread so that the active set stays small.
    Vec3 lo = items[0].lo, hi = items[0].hi;
    for (const Item& it : items) {
        lo = {std::min(lo.x, it.lo.x), std::min(lo.y, it.lo.y), std::min(lo.z, it.lo.z)};
        hi = {std::max(hi.x, it.hi.x), std::max(hi.y, it.hi.y), std::max(hi.z, it.hi.z)};
    }
    int axis = 0;
    for (int a = 1; a < 3; ++a)
        if (axisOf(hi, a) - axisOf(lo, a) > axisOf(hi, axis) - axisOf(lo, axis)) axis = a;
    std::sort(items.begin(), items.end(), [&](const Item& a, const Item& b) {
        const float la = axisOf(a.lo, axis), lb = axisOf(b.lo, axis);
        return la != lb ? la < lb : a.id < b.id;
    });

    std::vector<std::uint16_t> color(items.size(), 0);
    std::vector<std::uint32_t> stamp;  // stamp[c] == k + 1: colour c is taken by a neighbour of item k
    std::vector<std::size_t> active;
    std::uint32_t colors = 0;
    for (std::size_t k = 0; k < items.size(); ++k) {
        const float start = axisOf(items[k].lo, axis);
        active.erase(std::remove_if(active.begin(), active.end(),
                                    [&](std::size_t j) { return axisOf(items[j].hi, axis) < start; }),
                     active.end());
        for (std::size_t j : active)
            if (mayOverlapOnPlane(items[k], items[j], plane)) {
                if (color[j] >= stamp.size()) stamp.resize(static_cast<std::size_t>(color[j]) + 1, 0);
                stamp[color[j]] = static_cast<std::uint32_t>(k) + 1;
            }
        std::uint32_t c = 0;
        while (c < stamp.size() && stamp[c] == static_cast<std::uint32_t>(k) + 1) ++c;
        if (c >= kNoCapGroup) c = kNoCapGroup - 1;  // absurd scenes: the last group is shared, accept the rare cancellation
        color[k] = static_cast<std::uint16_t>(c);
        colors = std::max(colors, c + 1);
        active.push_back(k);
    }
    for (std::size_t k = 0; k < items.size(); ++k) out.group[items[k].id] = color[k];
    out.groupCount = colors;
    return out;
}

const CapPlan& CapPlanner::plan(const Scene& scene, const SectionPlane& plane, std::size_t slot) {
    Entry& e = m_entries[std::min(slot, m_entries.size() - 1)];
    if (!e.valid || e.epoch != scene.epoch() || e.revision != scene.revision() || e.normal.x != plane.normal.x ||
        e.normal.y != plane.normal.y || e.normal.z != plane.normal.z || e.offset != plane.offset) {
        e.plan = planSectionCap(scene, plane);
        e.valid = true;
        e.epoch = scene.epoch();
        e.revision = scene.revision();
        e.normal = plane.normal;
        e.offset = plane.offset;
    }
    return e.plan;
}

}  // namespace lvd::render
