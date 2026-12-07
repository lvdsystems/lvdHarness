// SPDX-License-Identifier: Apache-2.0
#pragma once
// OCCT-side storage of a geom::Shape. Internal to geom/ and the modules allowed to use OCCT.

#include <NCollection_IndexedMap.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopoDS_Shape.hxx>

#include "geom/shape.h"

namespace lvd::geom {

using ShapeIndexedMap = NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher>;

struct ShapeData {
    TopoDS_Shape shape;
    // Deterministic enumeration (TopExp::MapShapes order). The 0-based position here is the
    // opaque EntityHandle::index; it never leaves geom/ in any other form.
    ShapeIndexedMap faces;
    ShapeIndexedMap edges;
    ShapeIndexedMap vertices;
    std::size_t solids = 0;
};

const ShapeData* shapeData(const Shape& s);
Shape makeShape(std::shared_ptr<const ShapeData> d);

}  // namespace lvd::geom
