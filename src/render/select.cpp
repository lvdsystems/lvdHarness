// SPDX-License-Identifier: Apache-2.0
#include "render/select.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "render/picking.h"

namespace lvd::render {

float pointSegmentDistance2d(float px, float py, float ax, float ay, float bx, float by, float* t) {
    const float dx = bx - ax, dy = by - ay;
    const float l2 = dx * dx + dy * dy;
    float s = l2 > 0 ? ((px - ax) * dx + (py - ay) * dy) / l2 : 0.0f;
    s = std::clamp(s, 0.0f, 1.0f);
    if (t) *t = s;
    const float cx = ax + dx * s - px, cy = ay + dy * s - py;
    return std::sqrt(cx * cx + cy * cy);
}

namespace {

struct Screen {
    Mat4 vp;
    float w = 1, h = 1;
    // Pixel position of a world point; false when behind the camera.
    bool project(const Vec3& p, float& sx, float& sy) const {
        float cw = 0;
        const Vec3 n = vp.project(p, &cw);
        if (cw <= 1e-6f) return false;
        sx = (n.x * 0.5f + 0.5f) * w;
        sy = (0.5f - n.y * 0.5f) * h;
        return true;
    }
};

struct EdgeCandidate {
    float px = std::numeric_limits<float>::max();  // pixel distance
    float depth = 0;
    Vec3 point;
    InstanceId instance = 0;
    std::uint32_t userId = 0, key = 0;
    bool start = false;
    bool valid = false;
    void offer(float d, float dep, const Vec3& p, InstanceId inst, std::uint32_t user, std::uint32_t k, bool st = false) {
        if (!valid || d < px - 1e-4f || (std::fabs(d - px) <= 1e-4f && dep < depth)) {
            px = d;
            depth = dep;
            point = p;
            instance = inst;
            userId = user;
            key = k;
            start = st;
            valid = true;
        }
    }
};

}  // namespace

std::optional<EntityHit> pickEntity(const Scene& scene, const Camera& camera, float px, float py, const SelectFilter& filter,
                                    const SectionSet* section) {
    float nx = 0, ny = 0;
    camera.pixelToNdc(px, py, nx, ny);
    const Ray ray = camera.pickRay(nx, ny);
    const std::optional<PickResult> face = pick(scene, ray, section);

    EdgeCandidate bestVertex, bestEdge;
    if (filter.vertices || filter.edges) {
        Screen sc;
        sc.vp = camera.viewProjection();
        sc.w = static_cast<float>(camera.viewportWidth());
        sc.h = static_cast<float>(camera.viewportHeight());
        const float tol = std::max(filter.edgePx, filter.vertexPx);
        const float worldPerPixel0 = camera.isPerspective() ? 2.0f * std::tan(camera.fovY() * 0.5f) / sc.h : 2.0f * camera.halfHeightAtTarget() / sc.h;

        struct Cand {
            float t;
            InstanceId id;
        };
        std::vector<Cand> cands;
        const auto insts = scene.instances();
        for (std::size_t i = 0; i < insts.size(); ++i) {
            const Instance& in = insts[i];
            if (!in.alive || !in.visible) continue;
            // screen rectangle of the world box, inflated by the tolerance
            float minx = std::numeric_limits<float>::max(), miny = minx, maxx = std::numeric_limits<float>::lowest(), maxy = maxx;
            bool behind = false;
            for (int c = 0; c < 8; ++c) {
                const Vec3 corner{(c & 1) ? in.worldMax.x : in.worldMin.x, (c & 2) ? in.worldMax.y : in.worldMin.y,
                                  (c & 4) ? in.worldMax.z : in.worldMin.z};
                float sx, sy;
                if (!sc.project(corner, sx, sy)) {
                    behind = true;
                    break;
                }
                minx = std::min(minx, sx);
                maxx = std::max(maxx, sx);
                miny = std::min(miny, sy);
                maxy = std::max(maxy, sy);
            }
            if (!behind && (px < minx - tol || px > maxx + tol || py < miny - tol || py > maxy + tol)) continue;
            cands.push_back({length(in.centre - ray.origin), static_cast<InstanceId>(i)});
        }
        std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.t < b.t; });
        if (cands.size() > 48) cands.resize(48);  // the nearest instances under the cursor are the ones the user means

        for (const Cand& cd : cands) {
            const Instance& in = insts[cd.id];
            const auto idx = scene.edgeIndex(in.mesh);
            if (!idx) continue;
            for (const EdgeChain& ch : idx->chains) {
                bool haveA = false;
                float ax = 0, ay = 0;
                Vec3 wa;
                for (std::uint32_t k = 0; k < ch.pointCount; ++k) {
                    const Vec3 wb = in.transform.transformPoint(idx->point(ch.firstPoint + k));
                    float bx = 0, by = 0;
                    const bool okb = sc.project(wb, bx, by);
                    // vertices: first / last point of the chain
                    if (filter.vertices && okb && (k == 0 || k + 1 == ch.pointCount)) {
                        const float d = std::hypot(bx - px, by - py);
                        if (d <= filter.vertexPx && !(section && section->clips(wb))) {
                            const float depth = dot(wb - ray.origin, ray.dir);
                            const float wpp = camera.isPerspective() ? worldPerPixel0 * depth : worldPerPixel0;
                            if (!face || depth <= face->distance + (tol + 2.0f) * wpp + 1e-4f * depth)
                                bestVertex.offer(d, depth, wb, cd.id, in.userId, ch.key, k == 0);
                        }
                    }
                    if (filter.edges && haveA && okb) {
                        float s = 0;
                        const float d = pointSegmentDistance2d(px, py, ax, ay, bx, by, &s);
                        if (d <= filter.edgePx) {
                            const Vec3 wp = wa + (wb - wa) * s;
                            if (!(section && section->clips(wp))) {
                                const float depth = dot(wp - ray.origin, ray.dir);
                                const float wpp = camera.isPerspective() ? worldPerPixel0 * depth : worldPerPixel0;
                                if (!face || depth <= face->distance + (tol + 2.0f) * wpp + 1e-4f * depth)
                                    bestEdge.offer(d, depth, wp, cd.id, in.userId, ch.key);
                            }
                        }
                    }
                    haveA = okb;
                    ax = bx;
                    ay = by;
                    wa = wb;
                }
            }
        }
    }

    EntityHit hit;
    if (filter.vertices && bestVertex.valid) {
        hit.kind = HitKind::Vertex;
        hit.instance = bestVertex.instance;
        hit.userId = bestVertex.userId;
        hit.key = bestVertex.key;
        hit.point = bestVertex.point;
        hit.distance = bestVertex.depth;
        hit.endpointStart = bestVertex.start;
        return hit;
    }
    if (filter.edges && bestEdge.valid) {
        hit.kind = HitKind::Edge;
        hit.instance = bestEdge.instance;
        hit.userId = bestEdge.userId;
        hit.key = bestEdge.key;
        hit.point = bestEdge.point;
        hit.distance = bestEdge.depth;
        return hit;
    }
    if (filter.faces && face) {
        hit.kind = HitKind::Face;
        hit.instance = face->instance;
        hit.userId = face->userId;
        hit.key = face->faceKey;
        hit.point = face->point;
        hit.normal = face->normal;
        hit.distance = face->distance;
        return hit;
    }
    return std::nullopt;
}


core::Aabb entityBounds(const Scene& scene, InstanceId instance, HitKind kind, std::uint32_t key) {
    core::Aabb box;
    if (instance >= scene.instanceCount()) return box;
    const Instance& in = scene.instance(instance);
    auto grow = [&](const Vec3& local) {
        const Vec3 w = in.transform.transformPoint(local);
        if (!box.valid) {
            box.min = {w.x, w.y, w.z};
            box.max = {w.x, w.y, w.z};
            box.valid = true;
            return;
        }
        box.min = {std::min(box.min[0], w.x), std::min(box.min[1], w.y), std::min(box.min[2], w.z)};
        box.max = {std::max(box.max[0], w.x), std::max(box.max[1], w.y), std::max(box.max[2], w.z)};
    };
    const core::Mesh& mesh = *scene.mesh(in.mesh).lods[0].mesh;
    const std::size_t nv = mesh.positions.size() / 3;
    if (kind == HitKind::Face) {
        for (const core::MeshFace& f : mesh.faces) {
            if (f.faceKey != key) continue;
            const std::size_t end = std::min<std::size_t>(static_cast<std::size_t>(f.firstIndex) + f.indexCount, mesh.indices.size());
            for (std::size_t i = f.firstIndex; i < end; ++i) {
                const std::uint32_t v = mesh.indices[i];
                if (v < nv) grow({mesh.positions[v * 3ull], mesh.positions[v * 3ull + 1], mesh.positions[v * 3ull + 2]});
            }
        }
    } else if (kind == HitKind::Edge) {
        if (const auto idx = scene.edgeIndex(in.mesh))
            if (const EdgeChain* c = idx->find(key))
                for (std::uint32_t i = 0; i < c->pointCount; ++i) grow(idx->point(c->firstPoint + i));
    }
    return box;
}

}  // namespace lvd::render
