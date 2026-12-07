// SPDX-License-Identifier: Apache-2.0
#include "render/picking.h"

#include <algorithm>
#include <limits>

#include "render/section.h"

namespace lvd::render {

std::optional<float> rayTriangle(const Ray& ray, const Vec3& a, const Vec3& b, const Vec3& c, float tMin) {
    const Vec3 e1 = b - a, e2 = c - a;
    const Vec3 p = cross(ray.dir, e2);
    const float det = dot(e1, p);
    if (std::fabs(det) < 1e-20f) return std::nullopt;
    const float inv = 1.0f / det;
    const Vec3 s = ray.origin - a;
    const float u = dot(s, p) * inv;
    if (u < 0.0f || u > 1.0f) return std::nullopt;
    const Vec3 q = cross(s, e1);
    const float v = dot(ray.dir, q) * inv;
    if (v < 0.0f || u + v > 1.0f) return std::nullopt;
    const float t = dot(e2, q) * inv;
    if (t <= tMin) return std::nullopt;
    return t;
}

std::optional<float> rayAabb(const Ray& ray, const Vec3& lo, const Vec3& hi) {
    float t0 = 0.0f, t1 = std::numeric_limits<float>::max();
    const float o[3] = {ray.origin.x, ray.origin.y, ray.origin.z};
    const float d[3] = {ray.dir.x, ray.dir.y, ray.dir.z};
    const float l[3] = {lo.x, lo.y, lo.z};
    const float h[3] = {hi.x, hi.y, hi.z};
    for (int i = 0; i < 3; ++i) {
        if (std::fabs(d[i]) < 1e-20f) {
            if (o[i] < l[i] || o[i] > h[i]) return std::nullopt;
            continue;
        }
        float ta = (l[i] - o[i]) / d[i], tb = (h[i] - o[i]) / d[i];
        if (ta > tb) std::swap(ta, tb);
        t0 = std::max(t0, ta);
        t1 = std::min(t1, tb);
        if (t0 > t1) return std::nullopt;
    }
    return t0;
}

namespace {

Vec3 vertex(const core::Mesh& m, std::uint32_t i) {
    const std::size_t k = static_cast<std::size_t>(i) * 3;
    return {m.positions[k], m.positions[k + 1], m.positions[k + 2]};
}

struct LocalHit {
    float t = std::numeric_limits<float>::max();
    std::uint32_t faceKey = kNoFace;
    Vec3 normal;
    bool hit = false;
};

// Tests the triangle run [first, first+count) of the index buffer; hostile-input safe (bounds checked).
void testRun(const core::Mesh& m, const Ray& r, std::uint32_t first, std::uint32_t count, std::uint32_t faceKey,
             const Mat4& toWorld, const SectionSet* section, LocalHit& best) {
    const std::size_t vcount = m.positions.size() / 3;
    const std::size_t end = std::min<std::size_t>(static_cast<std::size_t>(first) + count, m.indices.size());
    for (std::size_t i = first; i + 3 <= end; i += 3) {
        const std::uint32_t ia = m.indices[i], ib = m.indices[i + 1], ic = m.indices[i + 2];
        if (ia >= vcount || ib >= vcount || ic >= vcount) continue;
        const Vec3 a = vertex(m, ia), b = vertex(m, ib), c = vertex(m, ic);
        const auto t = rayTriangle(r, a, b, c);
        if (!t || *t >= best.t) continue;
        if (section && section->any()) {
            const Vec3 hitWorld = toWorld.transformPoint(r.origin + r.dir * *t);
            if (section->clips(hitWorld)) continue;
        }
        best.t = *t;
        best.faceKey = faceKey;
        best.normal = normalized(cross(b - a, c - a));
        best.hit = true;
    }
}

}  // namespace

std::optional<PickResult> pick(const Scene& scene, const Ray& ray, const SectionSet* section) {
    struct Cand {
        float t;
        InstanceId id;
    };
    std::vector<Cand> cands;
    const auto insts = scene.instances();
    for (std::size_t i = 0; i < insts.size(); ++i) {
        const Instance& in = insts[i];
        if (!in.alive || !in.visible) continue;
        if (auto t = rayAabb(ray, in.worldMin, in.worldMax)) cands.push_back({*t, static_cast<InstanceId>(i)});
    }
    std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.t < b.t; });

    std::optional<PickResult> best;
    float bestT = std::numeric_limits<float>::max();
    for (const Cand& c : cands) {
        if (c.t > bestT) break;  // remaining candidates start behind the best hit
        const Instance& in = insts[c.id];
        bool ok = false;
        const Mat4 inv = in.transform.inverse(&ok);
        if (!ok) continue;
        // Local-space ray. Direction is not renormalised so that t stays the world-space parameter.
        Ray local{inv.transformPoint(ray.origin), inv.transformDir(ray.dir)};
        const core::Mesh& mesh = *scene.mesh(in.mesh).lods[0].mesh;
        LocalHit lh;
        if (mesh.faces.empty()) {
            testRun(mesh, local, 0, static_cast<std::uint32_t>(mesh.indices.size()), kNoFace, in.transform, section, lh);
        } else {
            for (const core::MeshFace& f : mesh.faces)
                testRun(mesh, local, f.firstIndex, f.indexCount, f.faceKey, in.transform, section, lh);
        }
        if (lh.hit && lh.t < bestT) {
            bestT = lh.t;
            PickResult pr;
            pr.instance = c.id;
            pr.userId = in.userId;
            pr.faceKey = lh.faceKey;
            pr.distance = lh.t;
            pr.point = ray.origin + ray.dir * lh.t;
            pr.normal = normalized(in.transform.transformDir(lh.normal));  // adequate for rigid + uniform scale
            best = pr;
        }
    }
    return best;
}


std::optional<PickResult> pick(const Scene& scene, const Ray& ray, const SectionPlane* section) {
    if (!section) return pick(scene, ray, static_cast<const SectionSet*>(nullptr));
    SectionSet set;
    set.planes[0] = *section;
    return pick(scene, ray, &set);
}

}  // namespace lvd::render
