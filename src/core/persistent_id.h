// SPDX-License-Identifier: Apache-2.0
#pragma once
// Persistent identifiers for topological entities (MD-04, XC-03). 128-bit UUID, locale-invariant
// canonical text form. No OCCT types; the entity handle below is an opaque per-shape index that
// only the owning geom/ Shape instance can interpret.

#include <compare>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

#include "core/uuid.h"

namespace lvd::core {

enum class TopoKind : std::uint8_t { Face = 0, Edge = 1, Vertex = 2 };

inline const char* toString(TopoKind k) {
    switch (k) {
        case TopoKind::Face: return "face";
        case TopoKind::Edge: return "edge";
        case TopoKind::Vertex: return "vertex";
    }
    return "?";
}

class PersistentId {
public:
    constexpr PersistentId() = default;
    constexpr PersistentId(std::uint64_t hi, std::uint64_t lo) : m_hi(hi), m_lo(lo) {}

    static PersistentId generate() {
        auto id = fromString(newUuid());
        return id ? *id : PersistentId{};
    }

    // Accepts the canonical 36-character form (any hex case). Returns nullopt on anything else.
    static std::optional<PersistentId> fromString(std::string_view s) {
        if (s.size() != 36) return std::nullopt;
        std::uint64_t acc[2] = {0, 0};
        int nibbles = 0;
        for (std::size_t i = 0; i < s.size(); ++i) {
            const char c = s[i];
            if (i == 8 || i == 13 || i == 18 || i == 23) {
                if (c != '-') return std::nullopt;
                continue;
            }
            int v;
            if (c >= '0' && c <= '9') v = c - '0';
            else if (c >= 'a' && c <= 'f') v = c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') v = c - 'A' + 10;
            else return std::nullopt;
            acc[nibbles / 16] = (acc[nibbles / 16] << 4) | static_cast<std::uint64_t>(v);
            ++nibbles;
        }
        return PersistentId{acc[0], acc[1]};
    }

    std::string toString() const {
        static constexpr char kHex[] = "0123456789abcdef";
        std::string s;
        s.reserve(36);
        for (int i = 0; i < 32; ++i) {
            if (i == 8 || i == 12 || i == 16 || i == 20) s.push_back('-');
            const std::uint64_t word = i < 16 ? m_hi : m_lo;
            const int shift = (15 - (i % 16)) * 4;
            s.push_back(kHex[(word >> shift) & 0xF]);
        }
        return s;
    }

    constexpr bool isNull() const { return m_hi == 0 && m_lo == 0; }
    constexpr std::uint64_t hi() const { return m_hi; }
    constexpr std::uint64_t lo() const { return m_lo; }

    friend constexpr auto operator<=>(const PersistentId&, const PersistentId&) = default;

private:
    std::uint64_t m_hi = 0;
    std::uint64_t m_lo = 0;
};

struct PersistentIdHash {
    std::size_t operator()(const PersistentId& id) const noexcept {
        std::uint64_t h = id.hi() * 0x9E3779B97F4A7C15ull;
        h ^= (h >> 29);
        h += id.lo() * 0xC2B2AE3D27D4EB4Full;
        h ^= (h >> 32);
        return static_cast<std::size_t>(h);
    }
};

// Opaque reference to one entity of one geom::Shape instance. Meaningless without that Shape;
// never persisted (the PersistentId is what gets stored).
struct EntityHandle {
    TopoKind kind = TopoKind::Face;
    std::uint32_t index = 0;
    friend constexpr auto operator<=>(const EntityHandle&, const EntityHandle&) = default;
};

}  // namespace lvd::core

template <>
struct std::hash<lvd::core::PersistentId> : lvd::core::PersistentIdHash {};
