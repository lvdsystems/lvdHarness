// SPDX-License-Identifier: Apache-2.0
#pragma once
// CPU-side render scene: unique meshes (each with optional LODs) and many instances of them
// (SPEC PF-01/PF-02: 10k instances / 1k unique parts, GPU instancing + LOD + frustum culling).
// Pure C++, no Qt, no GPU. Meshes are immutable once added so the GPU layer uploads each exactly once.

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include "core/mesh.h"
#include "render/camera.h"
#include "render/edges.h"
#include "render/math.h"

namespace lvd::render {

using MeshHandle = std::uint32_t;
using InstanceId = std::uint32_t;
constexpr std::uint32_t kNoFace = 0xFFFFFFFFu;

// --- frustum -----------------------------------------------------------------------------------
struct Plane {
    Vec3 n;
    float d = 0;  // inside: dot(n, p) + d >= 0
};

struct Frustum {
    std::array<Plane, 6> planes;  // left, right, bottom, top, near, far

    // Gribb/Hartmann extraction; viewProj uses OpenGL clip depth [-1, 1].
    static Frustum fromViewProjection(const Mat4& viewProj);
    bool intersectsSphere(const Vec3& c, float r) const;
    bool intersectsAabb(const Vec3& lo, const Vec3& hi) const;
};

// --- LOD ---------------------------------------------------------------------------------------
struct LodLevel {
    std::shared_ptr<const core::Mesh> mesh;
    // This level is used while the instance's projected diameter is >= minPixels. Levels are ordered
    // from most to least detailed, so thresholds descend; the last level is the fallback.
    float minPixels = 0.0f;
};

// Index of the LOD to draw for a projected diameter in pixels.
std::size_t selectLod(std::span<const LodLevel> lods, float projectedPx);

// --- scene -------------------------------------------------------------------------------------
struct MeshEntry {
    std::vector<LodLevel> lods;  // never empty
    core::Aabb bounds;           // of lods[0], always valid for non-empty meshes
};

struct Instance {
    MeshHandle mesh = 0;
    Mat4 transform;
    std::uint32_t rgba = 0;    // colour override 0xRRGGBBAA; alpha 0 = keep the mesh's own face colours
    std::uint32_t userId = 0;  // opaque id for the caller (selection, document mapping)
    bool visible = true;
    bool selected = false;
    bool alive = true;
    // cached world-space bounds
    Vec3 worldMin, worldMax, centre;
    float radius = 0;
};

class Scene {
public:
    Scene();
    ~Scene();
    Scene(Scene&&) noexcept;
    Scene& operator=(Scene&&) noexcept;

    // Adds a mesh with one level of detail.
    MeshHandle addMesh(std::shared_ptr<const core::Mesh> mesh);
    // Adds a mesh with several LODs (lods[0] is the most detailed). Returns UINT32_MAX if lods is empty.
    MeshHandle addMesh(std::vector<LodLevel> lods);

    // Replaces the single-LOD content of a mesh in place (parametric part: the body after a regeneration). Instances keep their handle
    // and have their bounds recomputed; the GPU cache is rebuilt on the next frame (the scene epoch changes).
    bool replaceMesh(MeshHandle h, std::shared_ptr<const core::Mesh> mesh);

    InstanceId addInstance(MeshHandle mesh, const Mat4& transform, std::uint32_t rgba = 0, std::uint32_t userId = 0);
    void setTransform(InstanceId id, const Mat4& transform);
    void setColor(InstanceId id, std::uint32_t rgba);
    void setVisible(InstanceId id, bool visible);
    void setSelected(InstanceId id, bool selected);
    void removeInstance(InstanceId id);
    void clear();

    std::size_t meshCount() const { return m_meshes.size(); }
    std::size_t instanceCount() const { return m_instances.size(); }  // including removed slots
    std::size_t liveInstanceCount() const { return m_live; }
    const MeshEntry& mesh(MeshHandle h) const { return m_meshes[h]; }
    const Instance& instance(InstanceId i) const { return m_instances[i]; }
    std::span<const Instance> instances() const { return m_instances; }

    // World bounds of all live, visible instances (invalid when empty).
    core::Aabb worldBounds() const;
    core::Aabb instanceBounds(InstanceId id) const;

    // Edge identity of a mesh (producer edge keys, or chains derived from the segment connectivity), built on first use and
    // cached. Thread-safe; the returned index is immutable. Null for an invalid handle.
    std::shared_ptr<const EdgeIndex> edgeIndex(MeshHandle h) const;

    // Unique per Scene object; bumped by clear(). Lets the GPU cache detect a different/cleared scene.
    std::uint64_t epoch() const { return m_epoch; }
    // Bumped by every change that moves, hides, adds or removes an instance (not by colour / selection changes); lets caches of
    // derived data (section cap plans) tell whether they are still valid.
    std::uint64_t revision() const { return m_revision; }

private:
    void updateBounds(Instance& inst) const;

    struct EdgeCache;
    std::vector<MeshEntry> m_meshes;
    std::unique_ptr<EdgeCache> m_edgeCache;
    std::vector<Instance> m_instances;
    std::size_t m_live = 0;
    std::uint64_t m_epoch = 0;
    std::uint64_t m_revision = 0;
};

// --- culling -----------------------------------------------------------------------------------
struct VisibleInstance {
    InstanceId instance = 0;
    std::uint32_t lod = 0;
    MeshHandle mesh = 0;
};

struct CullStats {
    std::size_t total = 0;
    std::size_t visible = 0;
    std::size_t culledFrustum = 0;
    std::size_t culledSmall = 0;
};

struct CullOptions {
    float minPixels = 1.0f;  // instances smaller than this on screen are skipped
};

// Frustum + small-object culling and LOD selection. `out` is sorted by (mesh, lod) so the renderer can
// issue one instanced draw per run (material batching). Returns statistics.
CullStats cullScene(const Scene& scene, const Camera& camera, std::vector<VisibleInstance>& out,
                    const CullOptions& options = {});

// World-space AABB of a local AABB under an affine transform.
void transformAabb(const Mat4& m, const core::Aabb& local, Vec3& lo, Vec3& hi);
// Computes bounds from positions when mesh.bounds is not valid.
core::Aabb computeBounds(const core::Mesh& mesh);

}  // namespace lvd::render
