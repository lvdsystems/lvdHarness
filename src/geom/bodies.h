// SPDX-License-Identifier: Apache-2.0
#pragma once
// Splits a shape into its bodies (solids, plus one group for faces that belong to no solid) for
// display and per-body visibility (XC-01 viewer, model tree). No OCCT types.

#include <cstdint>
#include <vector>

#include "core/error.h"
#include "geom/shape.h"

namespace lvd::geom {

struct BodyPart {
    Shape shape;                           // a solid, a compound of loose faces, or the input itself when there is one body
    bool isSolid = false;
    // faceHandles[k] = EntityHandle::index (in the ORIGINAL shape's enumeration, see geom/topology.h) of the k-th face of
    // `shape`. Lets callers map a face key of the body mesh back to the persistent ID of the original shape (MD-04).
    std::vector<std::uint32_t> faceHandles;
    // Same for edges: edgeHandles[k] = EntityHandle::index in the ORIGINAL shape of the k-th edge of `shape` (maps MeshEdge::edgeKey).
    std::vector<std::uint32_t> edgeHandles;
};

// One entry when the shape holds a single body (the original Shape, identity table); otherwise one per solid followed by
// the loose-face group when present. Never throws.
core::Result<std::vector<BodyPart>> splitBodies(const Shape& s);

}  // namespace lvd::geom
