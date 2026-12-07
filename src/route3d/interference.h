// SPDX-License-Identifier: Apache-2.0
#pragma once
// R3D-09: interference between the harness and the mechanical context. The bundle of every segment with both ends
// placed is followed along its bent 3D path; where its surface goes into a context body (a triangle of the body's
// mesh closer to the centre line than the bundle radius, or the centre line crossing it) the pair segment/component
// is reported once, with the deepest point. The first 2 bundle diameters (at least 15 mm) from a connector, splice,
// terminal or component node are not checked: that is where the harness meets the part it plugs into.
// Plain data in and out, no Qt and no OCCT: the GUI copies the meshes on its thread and runs this on a worker.

#include <memory>
#include <vector>

#include "core/harness.h"
#include "core/mesh.h"
#include "core/progress.h"
#include "layout/layout.h"
#include "render/scene.h"
#include "route3d/harness3d.h"

namespace lvd::route3d {

struct ContextBody {
    std::shared_ptr<const core::Mesh> mesh;
    render::Mat4 transform;
    int part = -1;  // index in LoadedContext::parts
};

// The visible, live instances of a context scene that are not part of the harness (userId < kHarnessUserBit).
std::vector<ContextBody> contextBodies(const render::Scene& scene);

struct Interference {
    core::Id segment;
    int part = -1;
    core::Point3 at;     // deepest point on the bundle centre line
    double depth = 0.0;  // how far the bundle surface goes into the body (mm); the bundle radius when it crosses it
};

std::vector<Interference> findInterference(const std::vector<ContextBody>& bodies, const core::Harness& h, const Placement& p,
                                           const layout::Analysis& an, const core::OpContext& ctx = {});

}  // namespace lvd::route3d
