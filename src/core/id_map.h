// SPDX-License-Identifier: Apache-2.0
#pragma once
// IdMap: persistent id <-> opaque entity handle + geometric signature (MD-04, XC-03, XC-04).
// The signature is what re-import / regeneration matching works on (surface/curve type, size,
// centroid, bbox, adjacency). Pure C++: no OCCT types.

#include <array>
#include <cstdint>
#include <unordered_map>
#include <vector>

#include "core/persistent_id.h"

namespace lvd::core {

// Unified surface / curve / point classification, kernel independent.
enum class GeomType : std::uint8_t {
    Unknown = 0,
    // surfaces
    Plane, Cylinder, Cone, Sphere, Torus, BezierSurface, BSplineSurface, SurfaceOfRevolution,
    SurfaceOfExtrusion, OffsetSurface, OtherSurface,
    // curves
    Line, Circle, Ellipse, Hyperbola, Parabola, BezierCurve, BSplineCurve, OffsetCurve, OtherCurve,
    // vertices
    Point,
};

struct EntitySignature {
    TopoKind kind = TopoKind::Face;
    GeomType type = GeomType::Unknown;
    double size = 0;                            // face area (mm^2), edge length (mm), vertex 0
    double radius = 0;                          // cylinder/cone/sphere/torus/circle radius, else 0
    std::array<double, 3> centroid{0, 0, 0};    // mm
    std::array<double, 3> bboxMin{0, 0, 0};
    std::array<double, 3> bboxMax{0, 0, 0};
    std::array<double, 3> axis{0, 0, 0};        // plane normal / cylinder axis / line direction,
                                                // sign-normalised; zero when not applicable
    std::uint64_t adjacencyHash = 0;            // hash of the sorted neighbour type codes
    std::uint32_t adjacencyCount = 0;           // number of distinct neighbours
};

struct IdEntry {
    PersistentId id;
    EntityHandle handle;
    EntitySignature signature;
};

class IdMap {
public:
    // Returns false (and leaves the map unchanged) when the id or the handle is already present
    // or the id is null.
    bool add(const IdEntry& e) {
        if (e.id.isNull()) return false;
        if (m_byId.contains(e.id) || m_byHandle.contains(key(e.handle))) return false;
        m_byId.emplace(e.id, m_entries.size());
        m_byHandle.emplace(key(e.handle), m_entries.size());
        m_entries.push_back(e);
        ++m_counts[static_cast<std::size_t>(e.handle.kind)];
        return true;
    }

    const IdEntry* find(const PersistentId& id) const {
        auto it = m_byId.find(id);
        return it == m_byId.end() ? nullptr : &m_entries[it->second];
    }
    const IdEntry* find(const EntityHandle& h) const {
        auto it = m_byHandle.find(key(h));
        return it == m_byHandle.end() ? nullptr : &m_entries[it->second];
    }
    bool contains(const PersistentId& id) const { return m_byId.contains(id); }

    const std::vector<IdEntry>& entries() const { return m_entries; }
    std::size_t size() const { return m_entries.size(); }
    std::size_t count(TopoKind k) const { return m_counts[static_cast<std::size_t>(k)]; }
    bool empty() const { return m_entries.empty(); }

    void clear() {
        m_entries.clear();
        m_byId.clear();
        m_byHandle.clear();
        m_counts = {0, 0, 0};
    }

private:
    static std::uint64_t key(const EntityHandle& h) {
        return (static_cast<std::uint64_t>(h.kind) << 32) | h.index;
    }
    std::vector<IdEntry> m_entries;
    std::unordered_map<PersistentId, std::size_t, PersistentIdHash> m_byId;
    std::unordered_map<std::uint64_t, std::size_t> m_byHandle;
    std::array<std::size_t, 3> m_counts{0, 0, 0};
};

}  // namespace lvd::core
