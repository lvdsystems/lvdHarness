// SPDX-License-Identifier: Apache-2.0
#pragma once
// GPU renderer on Qt RHI (SPEC D-03). Consumes a render::Scene: every unique mesh (and LOD) is uploaded to
// GPU buffers once, and all instances of a mesh are drawn with one instanced draw (per-instance 4x4 transform
// + colour override). Frustum culling and LOD selection run on the CPU (scene.h).
//
// Section views clip every instance in the shaders (up to kMaxSectionPlanes planes); the cut can be capped with a stencil
// parity pass per plane and per group of bodies that cannot overlap on that plane (section_cap.h), so that overlapping and
// nested bodies do not cancel each other. Face and edge highlights are drawn as overlays on top of the unchanged instance draws.
//
// The class is widget-agnostic: app::ViewportWidget (a QRhiWidget) owns one and forwards initialize/render.
// Must only be used from the thread that owns the QRhi (the GUI thread for QRhiWidget).

#include <rhi/qrhi.h>

#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>

#include "render/camera.h"
#include "render/scene.h"
#include "render/section.h"
#include "render/section_cap.h"

namespace lvd::render {

enum class DisplayStyle {
    Shaded,
    ShadedWithEdges,
    Wireframe,           // feature edges only, no depth test
    HiddenLinesRemoved,  // depth pre-pass in background colour, then visible edges
    HiddenLinesVisible   // as above plus hidden edges drawn dimmed
};

// A face or an edge of one instance drawn in a highlight colour on top of the model (selection feedback).
struct OverlayItem {
    enum class Kind { Face, Edge };
    Kind kind = Kind::Face;
    InstanceId instance = 0;
    std::uint32_t key = kNoFace;  // MeshFace::faceKey or MeshEdge::edgeKey of the instance's mesh
};

struct FrameParams {
    const Scene* scene = nullptr;
    const Camera* camera = nullptr;
    DisplayStyle style = DisplayStyle::ShadedWithEdges;
    SectionSet section;
    std::uint32_t capColor = 0xD65C47FF;  // 0xRRGGBBAA, colour of the cut when SectionSet::cap is set
    std::vector<OverlayItem> overlays;
    std::uint32_t highlightColor = 0xFF9A1AFF;  // 0xRRGGBBAA, faces and edges of `overlays`
    std::uint32_t background = 0xF4F6FAFF;  // 0xRRGGBBAA
    CullOptions cull;
    float overlayEdgePx = 3.0f;  // width of highlighted edges
};

struct FrameStats {
    CullStats cull;
    std::size_t drawCalls = 0;
    std::size_t triangles = 0;        // triangles submitted (after LOD)
    std::size_t gpuMeshes = 0;        // mesh LOD levels resident on the GPU
    std::size_t uploadedThisFrame = 0;
    std::size_t pendingUploads = 0;   // visible mesh LODs not yet uploaded (frame budget); caller should re-render
    std::size_t capPasses = 0;        // section planes drawn with a capped cut
    std::size_t capGroups = 0;        // most body groups (stencil bits) of one plane
    std::size_t capBodies = 0;        // bodies drawn into the stencil, summed over the planes
    std::size_t capTriangles = 0;     // triangles of those stencil draws
    std::size_t capBatches = 0;       // cap quads drawn (8 groups per quad)
    double capPlanMs = 0;             // CPU time of the group planning (a cache lookup unless the scene or the plane changed)
    double cullMs = 0;
    double recordMs = 0;              // CPU time to build the frame's command buffer
};

class Renderer {
public:
    Renderer();
    ~Renderer();
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    // (Re)creates pipelines for the given render pass. Returns false (and logs) on shader/pipeline failure.
    bool initialize(QRhi* rhi, QRhiRenderPassDescriptor* rp, int sampleCount);
    void releaseResources();
    bool isInitialized() const { return m_rhi != nullptr; }

    // Records the frame into `cb` (begins and ends the render pass on `rt`).
    void render(QRhiCommandBuffer* cb, QRhiRenderTarget* rt, const FrameParams& params);

    const FrameStats& stats() const { return m_stats; }
    // Upper bound of vertex+index bytes uploaded per frame, so that a huge scene appears progressively.
    void setUploadBudgetBytes(std::size_t b) { m_uploadBudget = b; }

private:
    struct GpuMesh {
        std::unique_ptr<QRhiBuffer> vertex, index, edges;
        std::uint32_t indexCount = 0;
        std::uint32_t edgeVertexCount = 0;
        bool ready = false;  // usable for drawing (triangles and/or edges uploaded)
    };
    // Uniform slices: see slice* constants in renderer.cpp.
    static constexpr int kSlices = 12;
    static constexpr int kCapBits = 8;  // stencil bits: body groups per cap batch

    bool createPipelines(QRhiRenderPassDescriptor* rp, int sampleCount);
    GpuMesh* ensureMesh(const Scene& scene, MeshHandle h, std::uint32_t lod, QRhiResourceUpdateBatch* ru,
                        std::size_t& budgetLeft, bool& pending);
    void clearMeshes();

    QRhi* m_rhi = nullptr;
    std::unique_ptr<QRhiBuffer> m_ubuf;
    std::unique_ptr<QRhiBuffer> m_instBuf;
    std::size_t m_instCapacity = 0;
    std::unique_ptr<QRhiBuffer> m_dynVb;  // cap quads and highlight ribbons (world space positions)
    std::size_t m_dynCapacity = 0;
    std::size_t m_uboStride = 0;
    std::unique_ptr<QRhiShaderResourceBindings> m_srb[kSlices];
    std::unique_ptr<QRhiGraphicsPipeline> m_triPipe;
    std::unique_ptr<QRhiGraphicsPipeline> m_edgePipe;     // depth test LessOrEqual
    std::unique_ptr<QRhiGraphicsPipeline> m_edgeNoDepth;  // wireframe
    std::unique_ptr<QRhiGraphicsPipeline> m_edgeHidden;   // depth test Greater
    std::unique_ptr<QRhiGraphicsPipeline> m_stencilMark[kCapBits];  // section cap: parity of one group in its own bit, no colour/depth
    std::unique_ptr<QRhiGraphicsPipeline> m_stencilClear;           // clears the stencil with a clip space triangle
    std::unique_ptr<QRhiGraphicsPipeline> m_capPipe;                // section cap: quad where any parity bit is odd
    std::unique_ptr<QRhiGraphicsPipeline> m_overlayFace;  // highlighted face runs
    std::unique_ptr<QRhiGraphicsPipeline> m_ghostPipe;    // translucent instances (alpha byte of the colour override in 1..254): feature preview
    std::unique_ptr<QRhiGraphicsPipeline> m_ribbonPipe;   // highlighted edges as camera facing ribbons

    std::unordered_map<std::uint64_t, GpuMesh> m_meshes;
    std::uint64_t m_sceneEpoch = 0;
    std::size_t m_uploadBudget = 32u * 1024u * 1024u;

    std::vector<VisibleInstance> m_visible;
    std::vector<float> m_instData;
    std::vector<float> m_dynData;
    CapPlanner m_capPlanner;
    FrameStats m_stats;
};

}  // namespace lvd::render
