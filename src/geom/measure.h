// SPDX-License-Identifier: Apache-2.0
#pragma once
// Exact B-rep measurement (SPEC §6.4 F1: Measure). Works on the entities of a geom::Shape addressed by their opaque
// EntityHandle (MD-04): exact face area / edge length / radius, defining geometry (plane, axis, circle, line) and the
// minimum distance between two entities, each under a placement transform. No OCCT types in this header.

#include "core/error.h"
#include "core/id_map.h"
#include "core/persistent_id.h"
#include "core/progress.h"
#include "geom/shape.h"

namespace lvd::geom {

// Defining geometry of one face, edge or vertex, in world coordinates (the placement is applied). Units: mm.
struct EntityGeometry {
    core::TopoKind kind = core::TopoKind::Face;
    core::GeomType type = core::GeomType::Unknown;
    double size = 0;         // face: area (mm^2); edge: length (mm); vertex: 0
    double radius = 0;       // sphere / cylinder / circle radius, cone reference radius, torus minor radius; else 0
    double majorRadius = 0;  // torus only
    Vec3 point{0, 0, 0};     // vertex: position; plane: a point on it; cylinder / cone / torus: a point on the axis;
                             // sphere / circle: centre; line: a point on it; other entities: centroid
    Vec3 dir{0, 0, 0};       // plane: outward unit normal; cylinder / cone / torus / circle: unit axis (circle: its
                             // normal); line: unit direction start to end; zero when not applicable
    bool hasDir = false;
    bool dirOriented = false;  // true when the sign of `dir` has a meaning (plane normal), false for axes and lines
    Vec3 start{0, 0, 0}, end{0, 0, 0};  // edge end points (a closed edge has start == end)
    bool hasEnds = false;
    Vec3 centroid{0, 0, 0};  // centre of mass (face: area centroid, edge: length centroid), for annotation
};

// Fails with InvalidFormat when the handle does not name an entity of the shape. Never throws.
core::Result<EntityGeometry> describe(const Shape& s, const core::EntityHandle& h, const Transform& placement = {});

struct DistanceResult {
    double distance = 0;                    // minimum distance (0 when the entities touch or overlap)
    Vec3 pointA{0, 0, 0}, pointB{0, 0, 0};  // closest points, world coordinates
};

// Minimum distance between entity `ha` of `a` placed by `ta` and entity `hb` of `b` placed by `tb`. Can be slow on large
// B-spline faces: call it on a worker (INF-08); `ctx` is checked before the kernel call.
core::Result<DistanceResult> minDistance(const Shape& a, const core::EntityHandle& ha, const Transform& ta, const Shape& b,
                                         const core::EntityHandle& hb, const Transform& tb,
                                         const core::OpContext& ctx = {});


// Minimum distance between an entity (placed by `t`) and a free point (world coordinates); `pointA` is the closest point on
// the entity, `pointB` is `p`.
core::Result<DistanceResult> distanceToPoint(const Shape& s, const core::EntityHandle& h, const Transform& t, const Vec3& p,
                                             const core::OpContext& ctx = {});

}  // namespace lvd::geom
