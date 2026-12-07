// SPDX-License-Identifier: Apache-2.0
#include "render/edges.h"

#include <algorithm>
#include <cmath>
#include <deque>
#include <unordered_map>

namespace lvd::render {

const EdgeChain* EdgeIndex::find(std::uint32_t key) const {
    for (const EdgeChain& c : chains)
        if (c.key == key) return &c;
    return nullptr;
}

double EdgeIndex::length(const EdgeChain& c) const {
    double len = 0;
    for (std::uint32_t i = 1; i < c.pointCount; ++i) {
        const Vec3 a = point(c.firstPoint + i - 1), b = point(c.firstPoint + i);
        len += static_cast<double>(render::length(b - a));
    }
    return len;
}

namespace {

struct CellKey {
    std::int64_t x, y, z;
    bool operator==(const CellKey& o) const { return x == o.x && y == o.y && z == o.z; }
};
struct CellHash {
    std::size_t operator()(const CellKey& k) const noexcept {
        std::uint64_t h = static_cast<std::uint64_t>(k.x) * 0x9E3779B97F4A7C15ull;
        h ^= static_cast<std::uint64_t>(k.y) + 0x7F4A7C15ull + (h << 6) + (h >> 2);
        h ^= static_cast<std::uint64_t>(k.z) * 0xC2B2AE3D27D4EB4Full + (h << 6) + (h >> 2);
        return static_cast<std::size_t>(h);
    }
};

void pushPoint(EdgeIndex& idx, float x, float y, float z) {
    idx.points.insert(idx.points.end(), {x, y, z});
}

bool near3(const float* a, const float* b, float eps2) {
    const float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
    return dx * dx + dy * dy + dz * dz <= eps2;
}

float extentOf(const std::vector<float>& seg) {
    if (seg.size() < 6) return 1.0f;
    float lo[3] = {seg[0], seg[1], seg[2]}, hi[3] = {seg[0], seg[1], seg[2]};
    for (std::size_t i = 0; i + 2 < seg.size(); i += 3)
        for (int k = 0; k < 3; ++k) {
            lo[k] = std::min(lo[k], seg[i + static_cast<std::size_t>(k)]);
            hi[k] = std::max(hi[k], seg[i + static_cast<std::size_t>(k)]);
        }
    const float dx = hi[0] - lo[0], dy = hi[1] - lo[1], dz = hi[2] - lo[2];
    const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
    return d > 0 ? d : 1.0f;
}

void fromRuns(const core::Mesh& mesh, EdgeIndex& idx) {
    const std::size_t nseg = mesh.edgeSegments.size() / 6;
    const float eps = extentOf(mesh.edgeSegments) * 1e-5f;
    for (const core::MeshEdge& e : mesh.edges) {
        if (e.segmentCount == 0 || static_cast<std::size_t>(e.firstSegment) + e.segmentCount > nseg) continue;
        EdgeChain c;
        c.key = e.edgeKey;
        c.firstPoint = static_cast<std::uint32_t>(idx.points.size() / 3);
        const float* base = mesh.edgeSegments.data() + static_cast<std::size_t>(e.firstSegment) * 6;
        pushPoint(idx, base[0], base[1], base[2]);
        pushPoint(idx, base[3], base[4], base[5]);
        for (std::uint32_t k = 1; k < e.segmentCount; ++k) {
            const float* s = base + static_cast<std::size_t>(k) * 6;
            const float* last = idx.points.data() + idx.points.size() - 3;
            if (!near3(s, last, eps * eps)) pushPoint(idx, s[0], s[1], s[2]);  // not contiguous: keep the jump
            pushPoint(idx, s[3], s[4], s[5]);
        }
        c.pointCount = static_cast<std::uint32_t>(idx.points.size() / 3) - c.firstPoint;
        const float* f = idx.points.data() + static_cast<std::size_t>(c.firstPoint) * 3;
        const float* l = idx.points.data() + idx.points.size() - 3;
        c.closed = c.pointCount > 2 && near3(f, l, eps * eps);
        idx.chains.push_back(c);
    }
}

void derive(const core::Mesh& mesh, EdgeIndex& idx) {
    idx.derived = true;
    const std::size_t nseg = mesh.edgeSegments.size() / 6;
    if (nseg == 0) return;
    const float cell = std::max(extentOf(mesh.edgeSegments) * 1e-5f, 1e-6f);
    std::unordered_map<CellKey, std::uint32_t, CellHash> vid;
    vid.reserve(nseg * 2);
    std::vector<std::uint32_t> endpoint(nseg * 2);  // vertex id per segment end
    std::uint32_t nv = 0;
    for (std::size_t s = 0; s < nseg; ++s) {
        for (int e = 0; e < 2; ++e) {
            const float* p = mesh.edgeSegments.data() + s * 6 + static_cast<std::size_t>(e) * 3;
            const CellKey k{static_cast<std::int64_t>(std::llround(p[0] / cell)), static_cast<std::int64_t>(std::llround(p[1] / cell)),
                            static_cast<std::int64_t>(std::llround(p[2] / cell))};
            auto [it, inserted] = vid.emplace(k, nv);
            if (inserted) ++nv;
            endpoint[s * 2 + static_cast<std::size_t>(e)] = it->second;
        }
    }
    // incident segment ends per vertex (CSR)
    std::vector<std::uint32_t> start(static_cast<std::size_t>(nv) + 1, 0);
    for (std::size_t i = 0; i < endpoint.size(); ++i) ++start[endpoint[i] + 1];
    for (std::size_t v = 0; v < nv; ++v) start[v + 1] += start[v];
    std::vector<std::uint32_t> incident(endpoint.size());  // segment*2 + end
    {
        std::vector<std::uint32_t> fill(start.begin(), start.end() - 1);
        for (std::size_t i = 0; i < endpoint.size(); ++i) incident[fill[endpoint[i]]++] = static_cast<std::uint32_t>(i);
    }
    auto valence = [&](std::uint32_t v) { return start[v + 1] - start[v]; };

    std::vector<char> used(nseg, 0);
    // Walks from the end `end` of segment `seg` (already in the chain), appending segments while the vertex has valence 2.
    auto walk = [&](std::uint32_t seg, int end, std::deque<std::uint32_t>& order, bool forward) {
        std::uint32_t curSeg = seg;
        int curEnd = end;
        for (;;) {
            const std::uint32_t v = endpoint[static_cast<std::size_t>(curSeg) * 2 + static_cast<std::size_t>(curEnd)];
            if (valence(v) != 2) return;
            std::uint32_t other = ~0u;
            for (std::uint32_t k = start[v]; k < start[v + 1]; ++k)
                if (incident[k] / 2 != curSeg) other = incident[k];
            if (other == ~0u) return;
            const std::uint32_t os = other / 2;
            if (used[os]) return;  // came around a closed loop
            used[os] = 1;
            const int oe = static_cast<int>(other & 1u);  // end of `os` that touches v; the far end is 1 - oe
            if (forward) order.push_back(os * 2 + static_cast<std::uint32_t>(oe));  // store (seg, entry end)
            else order.push_front(os * 2 + static_cast<std::uint32_t>(1 - oe));  // travel enters at the far end
            curSeg = os;
            curEnd = 1 - oe;
        }
    };

    std::uint32_t ordinal = 0;
    for (std::size_t s0 = 0; s0 < nseg; ++s0) {
        if (used[s0]) continue;
        used[s0] = 1;
        std::deque<std::uint32_t> order;  // entries: seg*2 + entry end (travel direction: entry end -> far end)
        order.push_back(static_cast<std::uint32_t>(s0) * 2);
        walk(static_cast<std::uint32_t>(s0), 1, order, true);
        walk(static_cast<std::uint32_t>(s0), 0, order, false);
        // Emit the ordered polyline. For the backward extension the entry end is the one touching the later segment.
        EdgeChain c;
        c.key = ordinal++;
        c.firstPoint = static_cast<std::uint32_t>(idx.points.size() / 3);
        for (std::size_t i = 0; i < order.size(); ++i) {
            const std::uint32_t seg = order[i] / 2;
            const int entry = static_cast<int>(order[i] & 1u);
            const float* a = mesh.edgeSegments.data() + static_cast<std::size_t>(seg) * 6 + static_cast<std::size_t>(entry) * 3;
            const float* b = mesh.edgeSegments.data() + static_cast<std::size_t>(seg) * 6 + static_cast<std::size_t>(1 - entry) * 3;
            if (i == 0) pushPoint(idx, a[0], a[1], a[2]);
            pushPoint(idx, b[0], b[1], b[2]);
        }
        c.pointCount = static_cast<std::uint32_t>(idx.points.size() / 3) - c.firstPoint;
        const std::uint32_t firstV = endpoint[static_cast<std::size_t>(order.front() / 2) * 2 + (order.front() & 1u)];
        const std::uint32_t lastV = endpoint[static_cast<std::size_t>(order.back() / 2) * 2 + (1 - (order.back() & 1u))];
        c.closed = c.pointCount > 2 && firstV == lastV;
        idx.chains.push_back(c);
    }
}

}  // namespace

std::shared_ptr<const EdgeIndex> buildEdgeIndex(const core::Mesh& mesh) {
    auto idx = std::make_shared<EdgeIndex>();
    if (!mesh.edges.empty()) fromRuns(mesh, *idx);
    else derive(mesh, *idx);
    return idx;
}

}  // namespace lvd::render
