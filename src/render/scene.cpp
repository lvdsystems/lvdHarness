// SPDX-License-Identifier: Apache-2.0
#include "render/scene.h"

#include <algorithm>
#include <atomic>
#include <limits>
#include <mutex>

namespace lvd::render {

namespace {
std::atomic<std::uint64_t> g_nextEpoch{1};
}

// --- frustum -------------------------------------------------------------------------------------
Frustum Frustum::fromViewProjection(const Mat4& vp) {
    auto row = [&](int r) { return std::array<float, 4>{vp.at(r, 0), vp.at(r, 1), vp.at(r, 2), vp.at(r, 3)}; };
    const auto r0 = row(0), r1 = row(1), r2 = row(2), r3 = row(3);
    Frustum f;
    auto set = [&](size_t i, float sign, const std::array<float, 4>& r) {
        Plane p;
        p.n = {r3[0] + sign * r[0], r3[1] + sign * r[1], r3[2] + sign * r[2]};
        p.d = r3[3] + sign * r[3];
        const float l = length(p.n);
        if (l > 0) {
            p.n = p.n / l;
            p.d /= l;
        }
        f.planes[i] = p;
    };
    set(0, 1, r0);
    set(1, -1, r0);
    set(2, 1, r1);
    set(3, -1, r1);
    set(4, 1, r2);
    set(5, -1, r2);
    return f;
}

bool Frustum::intersectsSphere(const Vec3& c, float r) const {
    for (const Plane& p : planes)
        if (dot(p.n, c) + p.d < -r) return false;
    return true;
}

bool Frustum::intersectsAabb(const Vec3& lo, const Vec3& hi) const {
    for (const Plane& p : planes) {
        // positive vertex: the corner furthest along the plane normal
        const Vec3 v{p.n.x >= 0 ? hi.x : lo.x, p.n.y >= 0 ? hi.y : lo.y, p.n.z >= 0 ? hi.z : lo.z};
        if (dot(p.n, v) + p.d < 0) return false;
    }
    return true;
}

// --- LOD -----------------------------------------------------------------------------------------
std::size_t selectLod(std::span<const LodLevel> lods, float projectedPx) {
    if (lods.empty()) return 0;
    for (std::size_t i = 0; i + 1 < lods.size(); ++i)
        if (projectedPx >= lods[i].minPixels) return i;
    return lods.size() - 1;
}

// --- bounds --------------------------------------------------------------------------------------
core::Aabb computeBounds(const core::Mesh& mesh) {
    core::Aabb b;
    const std::size_t n = mesh.positions.size() / 3;
    if (n == 0) return b;
    b.min = {std::numeric_limits<float>::max(), std::numeric_limits<float>::max(), std::numeric_limits<float>::max()};
    b.max = {std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest(),
             std::numeric_limits<float>::lowest()};
    for (std::size_t i = 0; i < n; ++i)
        for (std::size_t k = 0; k < 3; ++k) {
            const float v = mesh.positions[i * 3 + k];
            b.min[k] = std::min(b.min[k], v);
            b.max[k] = std::max(b.max[k], v);
        }
    b.valid = true;
    return b;
}

void transformAabb(const Mat4& m, const core::Aabb& local, Vec3& lo, Vec3& hi) {
    // Arvo: transform an AABB by an affine matrix in 9 mul-adds per axis.
    lo = hi = {m.m[12], m.m[13], m.m[14]};
    float* l[3] = {&lo.x, &lo.y, &lo.z};
    float* h[3] = {&hi.x, &hi.y, &hi.z};
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) {
            const float e = m.at(i, j) * local.min[static_cast<size_t>(j)];
            const float f = m.at(i, j) * local.max[static_cast<size_t>(j)];
            *l[i] += std::min(e, f);
            *h[i] += std::max(e, f);
        }
}

// --- scene ---------------------------------------------------------------------------------------
struct Scene::EdgeCache {
    std::mutex mutex;
    std::vector<std::shared_ptr<const EdgeIndex>> byMesh;
};

Scene::Scene() : m_edgeCache(std::make_unique<EdgeCache>()), m_epoch(g_nextEpoch.fetch_add(1)) {}
Scene::~Scene() = default;
Scene::Scene(Scene&&) noexcept = default;
Scene& Scene::operator=(Scene&&) noexcept = default;

std::shared_ptr<const EdgeIndex> Scene::edgeIndex(MeshHandle h) const {
    if (h >= m_meshes.size()) return nullptr;
    {
        const std::lock_guard lock(m_edgeCache->mutex);
        if (h < m_edgeCache->byMesh.size() && m_edgeCache->byMesh[h]) return m_edgeCache->byMesh[h];
    }
    auto built = buildEdgeIndex(*m_meshes[h].lods[0].mesh);  // outside the lock: can take a while on big meshes
    const std::lock_guard lock(m_edgeCache->mutex);
    if (m_edgeCache->byMesh.size() <= h) m_edgeCache->byMesh.resize(m_meshes.size());
    if (!m_edgeCache->byMesh[h]) m_edgeCache->byMesh[h] = std::move(built);
    return m_edgeCache->byMesh[h];
}

MeshHandle Scene::addMesh(std::shared_ptr<const core::Mesh> mesh) {
    std::vector<LodLevel> lods(1);
    lods[0].mesh = std::move(mesh);
    return addMesh(std::move(lods));
}

MeshHandle Scene::addMesh(std::vector<LodLevel> lods) {
    lods.erase(std::remove_if(lods.begin(), lods.end(), [](const LodLevel& l) { return !l.mesh; }), lods.end());
    if (lods.empty()) return std::numeric_limits<MeshHandle>::max();
    MeshEntry e;
    e.bounds = lods[0].mesh->bounds.valid ? lods[0].mesh->bounds : computeBounds(*lods[0].mesh);
    e.lods = std::move(lods);
    m_meshes.push_back(std::move(e));
    return static_cast<MeshHandle>(m_meshes.size() - 1);
}

void Scene::updateBounds(Instance& inst) const {
    const core::Aabb& lb = m_meshes[inst.mesh].bounds;
    if (!lb.valid) {
        inst.worldMin = inst.worldMax = inst.centre = {inst.transform.m[12], inst.transform.m[13], inst.transform.m[14]};
        inst.radius = 0;
        return;
    }
    transformAabb(inst.transform, lb, inst.worldMin, inst.worldMax);
    inst.centre = (inst.worldMin + inst.worldMax) * 0.5f;
    inst.radius = length(inst.worldMax - inst.worldMin) * 0.5f;
}

bool Scene::replaceMesh(MeshHandle h, std::shared_ptr<const core::Mesh> mesh) {
    if (h >= m_meshes.size() || !mesh) return false;
    MeshEntry& e = m_meshes[h];
    LodLevel l;
    l.mesh = std::move(mesh);
    e.bounds = l.mesh->bounds.valid ? l.mesh->bounds : computeBounds(*l.mesh);
    e.lods.clear();
    e.lods.push_back(std::move(l));
    {
        const std::lock_guard lock(m_edgeCache->mutex);
        if (h < m_edgeCache->byMesh.size()) m_edgeCache->byMesh[h].reset();
    }
    for (Instance& inst : m_instances)
        if (inst.alive && inst.mesh == h) updateBounds(inst);
    ++m_revision;
    m_epoch = g_nextEpoch.fetch_add(1);
    return true;
}

InstanceId Scene::addInstance(MeshHandle mesh, const Mat4& transform, std::uint32_t rgba, std::uint32_t userId) {
    if (mesh >= m_meshes.size()) return std::numeric_limits<InstanceId>::max();
    Instance inst;
    inst.mesh = mesh;
    inst.transform = transform;
    inst.rgba = rgba;
    inst.userId = userId;
    updateBounds(inst);
    m_instances.push_back(inst);
    ++m_live;
    ++m_revision;
    return static_cast<InstanceId>(m_instances.size() - 1);
}

void Scene::setTransform(InstanceId id, const Mat4& transform) {
    if (id >= m_instances.size()) return;
    m_instances[id].transform = transform;
    updateBounds(m_instances[id]);
    ++m_revision;
}
void Scene::setColor(InstanceId id, std::uint32_t rgba) {
    if (id < m_instances.size()) m_instances[id].rgba = rgba;
}
void Scene::setVisible(InstanceId id, bool visible) {
    if (id < m_instances.size() && m_instances[id].visible != visible) {
        m_instances[id].visible = visible;
        ++m_revision;
    }
}
void Scene::setSelected(InstanceId id, bool selected) {
    if (id < m_instances.size()) m_instances[id].selected = selected;
}
void Scene::removeInstance(InstanceId id) {
    if (id < m_instances.size() && m_instances[id].alive) {
        m_instances[id].alive = false;
        --m_live;
        ++m_revision;
    }
}

void Scene::clear() {
    m_meshes.clear();
    {
        const std::lock_guard lock(m_edgeCache->mutex);
        m_edgeCache->byMesh.clear();
    }
    m_instances.clear();
    m_live = 0;
    ++m_revision;
    m_epoch = g_nextEpoch.fetch_add(1);
}

core::Aabb Scene::worldBounds() const {
    core::Aabb b;
    for (const Instance& i : m_instances) {
        if (!i.alive || !i.visible) continue;
        if (!b.valid) {
            b.min = {i.worldMin.x, i.worldMin.y, i.worldMin.z};
            b.max = {i.worldMax.x, i.worldMax.y, i.worldMax.z};
            b.valid = true;
            continue;
        }
        b.min = {std::min(b.min[0], i.worldMin.x), std::min(b.min[1], i.worldMin.y), std::min(b.min[2], i.worldMin.z)};
        b.max = {std::max(b.max[0], i.worldMax.x), std::max(b.max[1], i.worldMax.y), std::max(b.max[2], i.worldMax.z)};
    }
    return b;
}

core::Aabb Scene::instanceBounds(InstanceId id) const {
    core::Aabb b;
    if (id >= m_instances.size()) return b;
    const Instance& i = m_instances[id];
    b.min = {i.worldMin.x, i.worldMin.y, i.worldMin.z};
    b.max = {i.worldMax.x, i.worldMax.y, i.worldMax.z};
    b.valid = m_meshes[i.mesh].bounds.valid;
    return b;
}

// --- culling -------------------------------------------------------------------------------------
CullStats cullScene(const Scene& scene, const Camera& camera, std::vector<VisibleInstance>& out,
                    const CullOptions& options) {
    CullStats st;
    out.clear();
    const Frustum fr = Frustum::fromViewProjection(camera.viewProjection());
    const auto insts = scene.instances();
    for (std::size_t idx = 0; idx < insts.size(); ++idx) {
        const Instance& in = insts[idx];
        if (!in.alive || !in.visible) continue;
        ++st.total;
        if (!fr.intersectsSphere(in.centre, in.radius) || !fr.intersectsAabb(in.worldMin, in.worldMax)) {
            ++st.culledFrustum;
            continue;
        }
        const float px = camera.projectedDiameterPx(in.centre, in.radius);
        if (px < options.minPixels) {
            ++st.culledSmall;
            continue;
        }
        const MeshEntry& me = scene.mesh(in.mesh);
        out.push_back({static_cast<InstanceId>(idx), static_cast<std::uint32_t>(selectLod(me.lods, px)), in.mesh});
    }
    std::sort(out.begin(), out.end(), [](const VisibleInstance& a, const VisibleInstance& b) {
        if (a.mesh != b.mesh) return a.mesh < b.mesh;
        if (a.lod != b.lod) return a.lod < b.lod;
        return a.instance < b.instance;
    });
    st.visible = out.size();
    return st;
}

}  // namespace lvd::render
