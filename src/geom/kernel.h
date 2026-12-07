// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <string>
#include <vector>
// Kernel factory and query helpers (D-01). Everything returns geom::Shape; no OCCT types leak.
// Failures are reported as Result errors; kernel exceptions never cross this boundary.

#include "core/error.h"
#include "core/progress.h"
#include "geom/shape.h"

namespace lvd::geom {

using core::Result;

// --- primitives (mostly for tests and simple features); lengths in mm ---------------------
Result<Shape> makeBox(double dx, double dy, double dz, Vec3 corner = {0, 0, 0});
// Axis +Z, base centre at `base`.
Result<Shape> makeCylinder(double radius, double height, Vec3 base = {0, 0, 0});
Result<Shape> makeCone(double radius1, double radius2, double height, Vec3 base = {0, 0, 0});
Result<Shape> makeSphere(double radius, Vec3 centre = {0, 0, 0});

// --- booleans and placement -----------------------------------------------------------------
Result<Shape> fuse(const Shape& a, const Shape& b, const core::OpContext& ctx = {});
Result<Shape> cut(const Shape& a, const Shape& b, const core::OpContext& ctx = {});
Result<Shape> common(const Shape& a, const Shape& b, const core::OpContext& ctx = {});
Result<Shape> transformed(const Shape& s, const Transform& t);

// --- queries ----------------------------------------------------------------------------------
// Tight (non-tessellation based) axis-aligned bounding box.
Result<Box3d> bounds(const Shape& s);
// Volume in mm^3 (solids; signed volume of closed shells), surface area in mm^2.
Result<double> volume(const Shape& s, bool adaptive = true);
Result<double> area(const Shape& s, bool adaptive = true);
// Area (mm^2) of one face of the shape, by the face index of geom::enumerate(); adaptive integration like area() (the plain Gauss rule of
// enumerate() signatures is 0.2 % off on small faces with several curved edges).
Result<double> faceArea(const Shape& s, std::uint32_t faceIndex, bool adaptive = true);
// Kernel validity analysis (BRepCheck): true when the shape is topologically and geometrically consistent. Can be slow on large shapes.
Result<bool> isValid(const Shape& s);
// Human-readable list of the first `maxIssues` invalid sub-shapes ("face 12: InvalidPointOnSurface, ..."); indices are the face / edge /
// vertex positions of geom::enumerate(). Diagnostics only.
std::vector<std::string> validityIssues(const Shape& s, std::size_t maxIssues = 20);

}  // namespace lvd::geom
