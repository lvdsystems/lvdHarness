// SPDX-License-Identifier: Apache-2.0
#pragma once
// Per-shape enumeration of faces / edges / vertices with geometric signatures, and the IdMap
// builder (MD-04, XC-03). Entities are identified by opaque core::EntityHandle values; no OCCT
// indices are exposed. EntityHandle::index of a face is the faceKey used in core::Mesh.

#include <vector>

#include "core/error.h"
#include "core/id_map.h"
#include "core/progress.h"
#include "geom/shape.h"

namespace lvd::geom {

using core::Result;

struct EntityInfo {
    core::EntityHandle handle;
    core::EntitySignature signature;
};

struct ShapeTopology {
    std::vector<EntityInfo> faces;
    std::vector<EntityInfo> edges;
    std::vector<EntityInfo> vertices;

    const std::vector<EntityInfo>& of(core::TopoKind k) const {
        return k == core::TopoKind::Face ? faces : (k == core::TopoKind::Edge ? edges : vertices);
    }
};

// Cancellable (INF-08). Deterministic: the same Shape instance always yields the same handles.
Result<ShapeTopology> enumerate(const Shape& s, const core::OpContext& ctx = {});

// Assigns a fresh PersistentId to every entity of `topo` (XC-03).
core::IdMap makeIdMap(const ShapeTopology& topo);

// enumerate() + makeIdMap().
Result<core::IdMap> computeIdMap(const Shape& s, const core::OpContext& ctx = {});

}  // namespace lvd::geom
