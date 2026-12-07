// SPDX-License-Identifier: Apache-2.0
#pragma once
// Kernel-agnostic shape handle (D-01). This header contains no OpenCASCADE types so that core/,
// app/ and render/ may include it; the kernel object lives behind an opaque pointer and is only
// reachable through geom/occt_access.h (geom/, io/step/, mech/, features/ only).

#include <array>
#include <cmath>
#include <cstddef>
#include <memory>

namespace lvd::geom {

struct ShapeData;  // defined in shape_data.h (OCCT)

using Vec3 = std::array<double, 3>;

// Rigid / affine placement, row-major 3x4: [R | t]. Units: millimetres.
struct Transform {
    std::array<double, 12> m{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
    static Transform translation(double x, double y, double z) {
        Transform t;
        t.m[3] = x;
        t.m[7] = y;
        t.m[11] = z;
        return t;
    }
    bool isIdentity() const {
        static constexpr std::array<double, 12> kId{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
        for (std::size_t i = 0; i < 12; ++i)
            if (std::abs(m[i] - kId[i]) > 1e-12) return false;
        return true;
    }
};

struct Box3d {
    Vec3 min{0, 0, 0};
    Vec3 max{0, 0, 0};
    bool valid = false;
    double diagonal() const {
        if (!valid) return 0;
        const double dx = max[0] - min[0], dy = max[1] - min[1], dz = max[2] - min[2];
        return std::sqrt(dx * dx + dy * dy + dz * dz);
    }
};

enum class ShapeKind { Null, Compound, CompSolid, Solid, Shell, Face, Wire, Edge, Vertex };

// Shared, immutable handle. Copies are cheap and thread-safe to read concurrently.
class Shape {
public:
    Shape() = default;

    bool isNull() const { return !m_data; }
    ShapeKind kind() const;
    std::size_t faceCount() const;
    std::size_t edgeCount() const;
    std::size_t vertexCount() const;
    std::size_t solidCount() const;

    // Identity of the underlying kernel object (same object => same id). For caches only.
    const void* identity() const;

    friend bool operator==(const Shape& a, const Shape& b) { return a.m_data == b.m_data; }

private:
    std::shared_ptr<const ShapeData> m_data;
    friend const ShapeData* shapeData(const Shape&);
    friend Shape makeShape(std::shared_ptr<const ShapeData>);
};

}  // namespace lvd::geom
