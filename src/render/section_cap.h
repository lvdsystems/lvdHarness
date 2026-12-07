// SPDX-License-Identifier: Apache-2.0
#pragma once
// Capping plan of a section plane (SPEC §6.4 F1: capped cut of overlapping and nested bodies).
//
// The cap is a stencil parity cut: the surfaces of a closed body on the kept side of the plane flip a stencil bit, and the
// cap is drawn where the bit is odd, i.e. where the view ray meets the plane inside that body. Parity is a property of ONE
// closed body: where two bodies of the same bit overlap on the plane the flips cancel and the cut would show a hole. Hence
// every body (scene instance) that crosses the plane is given a group number such that no two bodies of one group can
// overlap on the plane (their boxes' common part does not reach the plane); the renderer gives each group its own stencil bit
// and the cap is the union of the groups. Bodies that do not cross the plane contribute an even parity and are not drawn
// into the stencil at all. Pure CPU, unit-tested without a GPU.

#include <array>
#include <cstdint>
#include <vector>

#include "render/scene.h"
#include "render/section.h"

namespace lvd::render {

constexpr std::uint16_t kNoCapGroup = 0xFFFF;

struct CapPlan {
    std::vector<std::uint16_t> group;  // by InstanceId: group of an instance crossing the plane, kNoCapGroup otherwise
    std::uint32_t groupCount = 0;
    std::size_t crossing = 0;          // live, visible instances crossing the plane

    std::uint16_t groupOf(InstanceId id) const { return id < group.size() ? group[id] : kNoCapGroup; }
};

// True when the world box of the instance reaches both sides of the plane (touching counts).
bool crossesPlane(const Instance& inst, const SectionPlane& plane);

// Groups the live, visible instances that cross `plane` (greedy colouring of the box-overlap graph, sweep and prune).
// Instances without triangles (2D underlays) are ignored.
CapPlan planSectionCap(const Scene& scene, const SectionPlane& plane);

// Plans per section plane slot, recomputed only when the scene (epoch, revision) or the plane changed.
class CapPlanner {
public:
    const CapPlan& plan(const Scene& scene, const SectionPlane& plane, std::size_t slot);

private:
    struct Entry {
        bool valid = false;
        std::uint64_t epoch = 0, revision = 0;
        Vec3 normal;
        float offset = 0;
        CapPlan plan;
    };
    std::array<Entry, kMaxSectionPlanes> m_entries;
};

}  // namespace lvd::render
