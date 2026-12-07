// SPDX-License-Identifier: Apache-2.0
#pragma once
// The only door between geom::Shape and OpenCASCADE. Include only from src/geom/,
// src/io/step/, src/mech/, src/features/ (NFR-05).

#include <TopoDS_Shape.hxx>

#include "geom/shape.h"

namespace lvd::geom {

// Null shape => returns a static null TopoDS_Shape.
const TopoDS_Shape& toOcct(const Shape& s);

// Redirects OCCT's console messages to LVD_LOG (category "geom", debug; alarms/failures as warnings).
// Idempotent and thread-safe; called automatically by fromOcct() and the STEP/IGES modules.
void ensureKernelLogging();

// Wraps (and enumerates) a kernel shape. A null input yields a null Shape.
Shape fromOcct(const TopoDS_Shape& s);

}  // namespace lvd::geom
