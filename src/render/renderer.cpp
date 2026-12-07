// SPDX-License-Identifier: Apache-2.0
#include "render/renderer.h"

#include <QColor>
#include <QFile>
#include <QMatrix4x4>
#include <QString>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

#include "infra/log.h"

namespace lvd::render {

namespace {

constexpr std::uint32_t kVertexStride = 28;   // pos(12) normal(12) rgba8(4)
constexpr std::uint32_t kInstanceFloats = 20; // mat4 + colour
constexpr std::uint32_t kInstanceStride = kInstanceFloats * 4;
constexpr std::uint32_t kHighlight = 0xFF9A1AFF;

// Uniform slices (one FrameUbo each): the pipelines are shared, the slice selects colour and clipping.
constexpr int kSliceShaded = 0;      // lit faces, all section planes clip
constexpr int kSliceFlatBg = 1;      // faces in the background colour (hidden line styles)
constexpr int kSliceEdges = 2;       // edge colour
constexpr int kSliceHidden = 3;      // dimmed hidden edges
constexpr int kSliceCap = 4;         // + plane: cap colour, the plane itself does not clip
constexpr int kSliceHighlight = 7;   // highlight colour (edge ribbons)
constexpr int kSliceStencil = 8;     // + plane: only this plane clips (cap parity pass)
constexpr int kSliceGhost = 11;      // lit faces drawn translucent (params.w = opacity)

struct FrameUbo {
    float viewProj[16];
    float eye[4];
    float lightDir[4];
    float clip[3][4];
    float params[4];  // x = flat colour mode, y = mask of enabled section planes, z = left-out plane + 1
    float flatColor[4];
};
static_assert(sizeof(FrameUbo) == 176);

QShader loadShader(const QString& name) {
    QFile f(QStringLiteral(":/shaders/") + name);
    if (!f.open(QIODevice::ReadOnly)) {
        LVD_LOG_ERROR("render", "shader resource {} not found", name.toStdString());
        return {};
    }
    return QShader::fromSerialized(f.readAll());
}

void unpack(std::uint32_t rgba, float out[4]) {
    out[0] = static_cast<float>((rgba >> 24) & 0xFF) / 255.0f;
    out[1] = static_cast<float>((rgba >> 16) & 0xFF) / 255.0f;
    out[2] = static_cast<float>((rgba >> 8) & 0xFF) / 255.0f;
    out[3] = static_cast<float>(rgba & 0xFF) / 255.0f;
}

double msSince(std::chrono::steady_clock::time_point t0) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

void pushVertex(std::vector<float>& v, const Vec3& p) { v.insert(v.end(), {p.x, p.y, p.z}); }

}  // namespace

Renderer::Renderer() = default;
Renderer::~Renderer() { releaseResources(); }

void Renderer::clearMeshes() {
    m_meshes.clear();
    m_sceneEpoch = 0;
}

void Renderer::releaseResources() {
    clearMeshes();
    m_triPipe.reset();
    m_edgePipe.reset();
    m_edgeNoDepth.reset();
    m_edgeHidden.reset();
    for (auto& s : m_stencilMark) s.reset();
    m_stencilClear.reset();
    m_capPipe.reset();
    m_overlayFace.reset();
    m_ghostPipe.reset();
    m_ribbonPipe.reset();
    for (auto& s : m_srb) s.reset();
    m_ubuf.reset();
    m_instBuf.reset();
    m_instCapacity = 0;
    m_dynVb.reset();
    m_dynCapacity = 0;
    m_rhi = nullptr;
}

bool Renderer::initialize(QRhi* rhi, QRhiRenderPassDescriptor* rp, int sampleCount) {
    // Pipelines depend on the render pass; GPU meshes and buffers only on the QRhi, so a resize or a
    // sample-count change keeps the uploaded meshes.
    if (m_rhi != rhi) {
        releaseResources();
        m_rhi = rhi;
        m_uboStride = static_cast<std::size_t>(rhi->ubufAligned(sizeof(FrameUbo)));
        m_ubuf.reset(rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer,
                                    static_cast<quint32>(m_uboStride * kSlices)));
        if (!m_ubuf->create()) {
            LVD_LOG_ERROR("render", "uniform buffer creation failed");
            releaseResources();
            return false;
        }
        for (int i = 0; i < kSlices; ++i) {
            m_srb[i].reset(rhi->newShaderResourceBindings());
            m_srb[i]->setBindings({QRhiShaderResourceBinding::uniformBuffer(
                0, QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage, m_ubuf.get(),
                static_cast<quint32>(m_uboStride * static_cast<std::size_t>(i)), sizeof(FrameUbo))});
            if (!m_srb[i]->create()) {
                LVD_LOG_ERROR("render", "shader resource bindings creation failed");
                releaseResources();
                return false;
            }
        }
    }
    m_triPipe.reset();
    m_edgePipe.reset();
    m_edgeNoDepth.reset();
    m_edgeHidden.reset();
    for (auto& s : m_stencilMark) s.reset();
    m_stencilClear.reset();
    m_capPipe.reset();
    m_overlayFace.reset();
    m_ghostPipe.reset();
    m_ribbonPipe.reset();
    if (!createPipelines(rp, sampleCount)) {
        releaseResources();
        return false;
    }
    LVD_LOG_INFO("render", "renderer initialised on backend {}", rhi->backendName());
    return true;
}

bool Renderer::createPipelines(QRhiRenderPassDescriptor* rp, int sampleCount) {
    const QShader mvs = loadShader(QStringLiteral("mesh.vert.qsb")), mfs = loadShader(QStringLiteral("mesh.frag.qsb"));
    const QShader lvs = loadShader(QStringLiteral("line.vert.qsb")), lfs = loadShader(QStringLiteral("line.frag.qsb"));
    const QShader fvs = loadShader(QStringLiteral("fill.vert.qsb")), ffs = loadShader(QStringLiteral("fill.frag.qsb"));
    if (!mvs.isValid() || !mfs.isValid() || !lvs.isValid() || !lfs.isValid() || !fvs.isValid() || !ffs.isValid()) return false;

    QRhiVertexInputLayout meshLayout;
    meshLayout.setBindings({QRhiVertexInputBinding(kVertexStride),
                            QRhiVertexInputBinding(kInstanceStride, QRhiVertexInputBinding::PerInstance)});
    meshLayout.setAttributes({QRhiVertexInputAttribute(0, 0, QRhiVertexInputAttribute::Float3, 0),
                              QRhiVertexInputAttribute(0, 1, QRhiVertexInputAttribute::Float3, 12),
                              QRhiVertexInputAttribute(0, 2, QRhiVertexInputAttribute::UNormByte4, 24),
                              QRhiVertexInputAttribute(1, 3, QRhiVertexInputAttribute::Float4, 0),
                              QRhiVertexInputAttribute(1, 4, QRhiVertexInputAttribute::Float4, 16),
                              QRhiVertexInputAttribute(1, 5, QRhiVertexInputAttribute::Float4, 32),
                              QRhiVertexInputAttribute(1, 6, QRhiVertexInputAttribute::Float4, 48),
                              QRhiVertexInputAttribute(1, 7, QRhiVertexInputAttribute::Float4, 64)});
    QRhiVertexInputLayout lineLayout;
    lineLayout.setBindings({QRhiVertexInputBinding(12),
                            QRhiVertexInputBinding(kInstanceStride, QRhiVertexInputBinding::PerInstance)});
    lineLayout.setAttributes({QRhiVertexInputAttribute(0, 0, QRhiVertexInputAttribute::Float3, 0),
                              QRhiVertexInputAttribute(1, 1, QRhiVertexInputAttribute::Float4, 0),
                              QRhiVertexInputAttribute(1, 2, QRhiVertexInputAttribute::Float4, 16),
                              QRhiVertexInputAttribute(1, 3, QRhiVertexInputAttribute::Float4, 32),
                              QRhiVertexInputAttribute(1, 4, QRhiVertexInputAttribute::Float4, 48)});

    struct Options {
        bool depthTest = true, depthWrite = false;
        QRhiGraphicsPipeline::CompareOp op = QRhiGraphicsPipeline::LessOrEqual;
        bool bias = false;
        bool colorWrite = true;
        bool blend = false;
        bool stencil = false;
        QRhiGraphicsPipeline::StencilOpState stencilOp;
        std::uint32_t stencilWriteMask = 0xFF;
    };
    auto make = [&](QRhiGraphicsPipeline::Topology topo, const QShader& vs, const QShader& fs,
                    const QRhiVertexInputLayout& layout, const Options& o) -> std::unique_ptr<QRhiGraphicsPipeline> {
        std::unique_ptr<QRhiGraphicsPipeline> p(m_rhi->newGraphicsPipeline());
        p->setTopology(topo);
        p->setShaderStages({{QRhiShaderStage::Vertex, vs}, {QRhiShaderStage::Fragment, fs}});
        p->setVertexInputLayout(layout);
        p->setShaderResourceBindings(m_srb[0].get());
        p->setRenderPassDescriptor(rp);
        p->setSampleCount(sampleCount);
        p->setCullMode(QRhiGraphicsPipeline::None);
        p->setDepthTest(o.depthTest);
        p->setDepthWrite(o.depthWrite);
        p->setDepthOp(o.op);
        if (o.bias) {  // push faces back so coincident feature edges win the depth test
            p->setDepthBias(4);
            p->setSlopeScaledDepthBias(2.0f);
        }
        if (o.stencil) {
            p->setStencilTest(true);
            p->setStencilFront(o.stencilOp);
            p->setStencilBack(o.stencilOp);
            p->setStencilReadMask(0xFF);
            p->setStencilWriteMask(o.stencilWriteMask);
        }
        QRhiGraphicsPipeline::TargetBlend blend;
        if (!o.colorWrite) blend.colorWrite = {};
        if (o.blend) {
            blend.enable = true;
            blend.srcColor = QRhiGraphicsPipeline::SrcAlpha;
            blend.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
            blend.srcAlpha = QRhiGraphicsPipeline::One;
            blend.dstAlpha = QRhiGraphicsPipeline::OneMinusSrcAlpha;
        }
        p->setTargetBlends({blend});
        if (!p->create()) {
            LVD_LOG_ERROR("render", "graphics pipeline creation failed");
            return nullptr;
        }
        return p;
    };
    using Tri = QRhiGraphicsPipeline;
    m_triPipe = make(Tri::Triangles, mvs, mfs, meshLayout, {true, true, Tri::Less, true});
    m_edgePipe = make(Tri::Lines, lvs, lfs, lineLayout, {true, false, Tri::LessOrEqual});
    m_edgeNoDepth = make(Tri::Lines, lvs, lfs, lineLayout, {false, false, Tri::Always});
    m_edgeHidden = make(Tri::Lines, lvs, lfs, lineLayout, {true, false, Tri::Greater});

    // Section cap, per plane and batch of up to kCapBits body groups: (1) the surfaces of the bodies of group g that stay on the
    // kept side flip stencil bit g; no colour, no depth. (2) a quad on the plane is drawn where any bit is set (the ray passes
    // through a solid at the cut) and clears the bits again. Bodies of one group never overlap on the plane (section_cap.h).
    bool markOk = true;
    for (int bit = 0; bit < kCapBits; ++bit) {
        Options mark;
        mark.depthTest = false;
        mark.colorWrite = false;
        mark.stencil = true;
        mark.stencilOp.compareOp = Tri::Always;
        mark.stencilOp.failOp = Tri::Keep;
        mark.stencilOp.depthFailOp = Tri::Keep;
        mark.stencilOp.passOp = Tri::Invert;
        mark.stencilWriteMask = 1u << bit;
        m_stencilMark[bit] = make(Tri::Triangles, mvs, mfs, meshLayout, mark);
        markOk = markOk && m_stencilMark[bit] != nullptr;
    }
    // Wipes bits that a cap quad could not clear (fragments discarded by another section plane, plane behind the eye).
    QRhiVertexInputLayout clipLayout;
    clipLayout.setBindings({QRhiVertexInputBinding(12)});
    clipLayout.setAttributes({QRhiVertexInputAttribute(0, 0, QRhiVertexInputAttribute::Float3, 0)});
    Options wipe;
    wipe.depthTest = false;
    wipe.colorWrite = false;
    wipe.stencil = true;
    wipe.stencilOp.compareOp = Tri::Always;
    wipe.stencilOp.failOp = Tri::StencilZero;
    wipe.stencilOp.depthFailOp = Tri::StencilZero;
    wipe.stencilOp.passOp = Tri::StencilZero;
    m_stencilClear = make(Tri::Triangles, fvs, ffs, clipLayout, wipe);
    Options cap;
    cap.depthWrite = true;
    cap.stencil = true;
    cap.stencilOp.compareOp = Tri::NotEqual;  // reference value 0
    cap.stencilOp.failOp = Tri::Keep;
    cap.stencilOp.depthFailOp = Tri::StencilZero;
    cap.stencilOp.passOp = Tri::StencilZero;
    m_capPipe = make(Tri::Triangles, lvs, lfs, lineLayout, cap);

    Options overlay;  // same triangles as the base draw, no depth bias: wins the LessOrEqual test against the biased faces
    m_overlayFace = make(Tri::Triangles, mvs, mfs, meshLayout, overlay);
    m_ribbonPipe = make(Tri::Triangles, lvs, lfs, lineLayout, {true, false, Tri::LessOrEqual});
    Options ghost;   // translucent preview: blended over the opaque scene, no depth writes
    ghost.blend = true;
    m_ghostPipe = make(Tri::Triangles, mvs, mfs, meshLayout, ghost);
    return m_ghostPipe && m_triPipe && m_edgePipe && m_edgeNoDepth && m_edgeHidden && markOk && m_stencilClear && m_capPipe && m_overlayFace && m_ribbonPipe;
}

Renderer::GpuMesh* Renderer::ensureMesh(const Scene& scene, MeshHandle h, std::uint32_t lod, QRhiResourceUpdateBatch* ru,
                                        std::size_t& budgetLeft, bool& pending) {
    const std::uint64_t key = (static_cast<std::uint64_t>(h) << 16) | std::min<std::uint32_t>(lod, 0xFFFF);
    auto it = m_meshes.find(key);
    if (it != m_meshes.end()) return it->second.ready ? &it->second : nullptr;

    const core::Mesh& mesh = *scene.mesh(h).lods[lod].mesh;
    const std::size_t vcount = mesh.positions.size() / 3;
    const std::size_t bytes = vcount * kVertexStride + mesh.indices.size() * 4 + mesh.edgeSegments.size() * 4;
    if (bytes > budgetLeft && budgetLeft != m_uploadBudget) {  // always allow at least one upload per frame
        pending = true;
        return nullptr;
    }
    budgetLeft = bytes >= budgetLeft ? 0 : budgetLeft - bytes;

    GpuMesh gm;
    // Line-only meshes (2D underlays such as DXF) have edges but no triangles.
    const bool edgesOnly = mesh.indices.empty() && mesh.edgeSegments.size() >= 6;
    bool valid = edgesOnly || (vcount > 0 && !mesh.indices.empty() && mesh.indices.size() % 3 == 0);
    for (std::uint32_t idx : mesh.indices) {
        if (idx >= vcount) {  // hostile / corrupt input: never hand bad indices to the GPU
            valid = false;
            break;
        }
    }
    if (!valid) {
        LVD_LOG_WARN("render", "mesh {} lod {} rejected: invalid index data", h, lod);
        m_meshes.emplace(key, std::move(gm));  // indexCount == 0 marks "unusable"
        return nullptr;
    }

    if (edgesOnly) {
        const std::size_t nEdge = mesh.edgeSegments.size() / 3 / 2 * 2;
        gm.edges.reset(m_rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer, static_cast<quint32>(nEdge * 12)));
        if (gm.edges->create()) {
            ru->uploadStaticBuffer(gm.edges.get(), mesh.edgeSegments.data());
            gm.edgeVertexCount = static_cast<std::uint32_t>(nEdge);
            gm.ready = true;
        } else {
            LVD_LOG_ERROR("render", "GPU buffer creation failed for mesh {}", h);
            gm = GpuMesh{};
        }
        ++m_stats.uploadedThisFrame;
        auto ins = m_meshes.emplace(key, std::move(gm)).first;
        return ins->second.ready ? &ins->second : nullptr;
    }

    std::vector<std::uint8_t> vb(vcount * kVertexStride);
    const bool haveNormals = mesh.normals.size() == mesh.positions.size();
    std::vector<std::uint32_t> colors(vcount, 0xFFB0B0B0u);  // ABGR in memory = RGBA bytes B0 B0 B0 FF
    for (const core::MeshFace& f : mesh.faces) {
        const std::uint32_t c = ((f.rgba & 0xFF) << 24) | (((f.rgba >> 8) & 0xFF) << 16) | (((f.rgba >> 16) & 0xFF) << 8) |
                                ((f.rgba >> 24) & 0xFF);
        const std::size_t end = std::min<std::size_t>(static_cast<std::size_t>(f.firstIndex) + f.indexCount, mesh.indices.size());
        for (std::size_t i = f.firstIndex; i < end; ++i) colors[mesh.indices[i]] = c | 0xFF000000u;
    }
    for (std::size_t v = 0; v < vcount; ++v) {
        std::uint8_t* dst = vb.data() + v * kVertexStride;
        std::memcpy(dst, &mesh.positions[v * 3], 12);
        if (haveNormals) {
            std::memcpy(dst + 12, &mesh.normals[v * 3], 12);
        } else {
            const float up[3] = {0, 0, 1};
            std::memcpy(dst + 12, up, 12);
        }
        std::memcpy(dst + 24, &colors[v], 4);
    }

    gm.vertex.reset(m_rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer, static_cast<quint32>(vb.size())));
    gm.index.reset(m_rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::IndexBuffer,
                                    static_cast<quint32>(mesh.indices.size() * 4)));
    bool ok = gm.vertex->create() && gm.index->create();
    if (ok) {
        ru->uploadStaticBuffer(gm.vertex.get(), vb.data());
        ru->uploadStaticBuffer(gm.index.get(), mesh.indices.data());
        gm.indexCount = static_cast<std::uint32_t>(mesh.indices.size());
        gm.ready = true;
    }
    const std::size_t nEdgeVerts = mesh.edgeSegments.size() / 3 / 2 * 2;
    if (ok && nEdgeVerts > 0) {
        gm.edges.reset(m_rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer, static_cast<quint32>(nEdgeVerts * 12)));
        if (gm.edges->create()) {
            ru->uploadStaticBuffer(gm.edges.get(), mesh.edgeSegments.data());
            gm.edgeVertexCount = static_cast<std::uint32_t>(nEdgeVerts);
        } else {
            gm.edges.reset();
        }
    }
    if (!ok) {
        LVD_LOG_ERROR("render", "GPU buffer creation failed for mesh {}", h);
        gm = GpuMesh{};
    }
    ++m_stats.uploadedThisFrame;
    auto ins = m_meshes.emplace(key, std::move(gm)).first;
    return ins->second.ready ? &ins->second : nullptr;
}

void Renderer::render(QRhiCommandBuffer* cb, QRhiRenderTarget* rt, const FrameParams& p) {
    const auto tStart = std::chrono::steady_clock::now();
    m_stats = FrameStats{};
    QRhiResourceUpdateBatch* ru = m_rhi->nextResourceUpdateBatch();

    // background
    float bg[4];
    unpack(p.background, bg);
    const QColor clear = QColor::fromRgbF(bg[0], bg[1], bg[2], 1.0f);

    struct Draw {
        GpuMesh* mesh;
        std::uint32_t first, count;
    };
    std::vector<Draw> draws;
    std::vector<Draw> ghostDraws;   // translucent instances (alpha 1..254), drawn after the opaque scene
    float ghostAlpha = 0.0f;
    struct FaceOverlay {
        GpuMesh* mesh;
        std::uint32_t firstIndex, indexCount, slot;
    };
    std::vector<FaceOverlay> faceOverlays;
    struct DynRange {
        std::uint32_t first, count;
    };
    std::vector<DynRange> capQuads(kMaxSectionPlanes, DynRange{0, 0});  // by plane
    struct CapElem {  // one visible body that crosses a section plane
        std::uint16_t group;
        GpuMesh* mesh;
        std::uint32_t visibleIndex;
    };
    struct CapRun {  // instanced stencil draw of consecutive bodies of one group and one mesh
        GpuMesh* mesh;
        std::uint32_t first, count, slot;  // slot: dense group number of the plane, bit = slot % kCapBits, batch = slot / kCapBits
    };
    std::vector<CapElem> capElems[kMaxSectionPlanes];
    std::vector<CapRun> capRuns[kMaxSectionPlanes];
    DynRange wipeTri{0, 0};
    DynRange ribbons{0, 0};
    std::uint32_t identitySlot = 0;
    const Mat4 identity;

    const bool wantCaps = p.section.cap && p.section.any() &&
                          (p.style == DisplayStyle::Shaded || p.style == DisplayStyle::ShadedWithEdges);
    m_dynData.clear();

    if (p.scene && p.camera) {
        const Scene& scene = *p.scene;
        if (m_sceneEpoch != scene.epoch()) {
            clearMeshes();
            m_sceneEpoch = scene.epoch();
        }
        const auto tCull = std::chrono::steady_clock::now();
        m_stats.cull = cullScene(scene, *p.camera, m_visible, p.cull);
        m_stats.cullMs = msSince(tCull);

        const CapPlan* plans[kMaxSectionPlanes] = {};
        if (wantCaps) {
            const auto tPlan = std::chrono::steady_clock::now();
            for (std::size_t pi = 0; pi < kMaxSectionPlanes; ++pi)
                if (p.section.planes[pi].enabled) plans[pi] = &m_capPlanner.plan(scene, p.section.planes[pi], pi);
            m_stats.capPlanMs = msSince(tPlan);
        }

        m_instData.clear();
        m_instData.reserve(m_visible.size() * kInstanceFloats);
        std::size_t budget = m_uploadBudget;
        std::size_t i = 0;
        while (i < m_visible.size()) {
            std::size_t j = i;
            while (j < m_visible.size() && m_visible[j].mesh == m_visible[i].mesh && m_visible[j].lod == m_visible[i].lod) ++j;
            bool pending = false;
            GpuMesh* gm = ensureMesh(scene, m_visible[i].mesh, m_visible[i].lod, ru, budget, pending);
            if (pending) m_stats.pendingUploads += j - i;
            if (gm) {
                const auto first = static_cast<std::uint32_t>(m_instData.size() / kInstanceFloats);
                for (std::size_t k = i; k < j; ++k) {
                    const Instance& in = scene.instance(m_visible[k].instance);
                    m_instData.insert(m_instData.end(), in.transform.m.begin(), in.transform.m.end());
                    const std::uint32_t rgba = in.selected ? kHighlight : in.rgba;
                    float c[4] = {0, 0, 0, 0};
                    if ((rgba & 0xFF) != 0) unpack(rgba | 0xFF, c);
                    m_instData.insert(m_instData.end(), c, c + 4);
                }
                const std::uint32_t firstRgba = scene.instance(m_visible[i].instance).rgba;
                const std::uint32_t firstAlpha = firstRgba & 0xFF;
                if (firstAlpha > 0 && firstAlpha < 0xFF && !scene.instance(m_visible[i].instance).selected) {
                    ghostDraws.push_back({gm, first, static_cast<std::uint32_t>(j - i)});
                    ghostAlpha = std::max(ghostAlpha, static_cast<float>(firstAlpha) / 255.0f);
                } else {
                    draws.push_back({gm, first, static_cast<std::uint32_t>(j - i)});
                }
                if (gm->index && !(firstAlpha > 0 && firstAlpha < 0xFF)) {
                    for (std::size_t pi = 0; pi < kMaxSectionPlanes; ++pi) {
                        if (!plans[pi]) continue;
                        for (std::size_t k = i; k < j; ++k) {
                            const std::uint16_t g = plans[pi]->groupOf(m_visible[k].instance);
                            if (g != kNoCapGroup) capElems[pi].push_back({g, gm, static_cast<std::uint32_t>(k)});
                        }
                    }
                }
            }
            i = j;
        }
        m_stats.gpuMeshes = m_meshes.size();

        // An identity instance for everything that is already in world coordinates (cap quads, ribbons).
        identitySlot = static_cast<std::uint32_t>(m_instData.size() / kInstanceFloats);
        m_instData.insert(m_instData.end(), identity.m.begin(), identity.m.end());
        m_instData.insert(m_instData.end(), {0.0f, 0.0f, 0.0f, 0.0f});

        // Stencil draws of the cap: the bodies crossing each plane, ordered by group and then by mesh (still one instanced draw
        // per run). Group numbers are made dense so that every used group owns one of the kCapBits stencil bits of a batch.
        for (std::size_t pi = 0; pi < kMaxSectionPlanes; ++pi) {
            std::vector<CapElem>& el = capElems[pi];
            if (el.empty()) continue;
            std::stable_sort(el.begin(), el.end(), [](const CapElem& a, const CapElem& b) { return a.group < b.group; });
            std::uint32_t slot = 0;
            for (std::size_t e = 0; e < el.size(); ++e) {
                if (e > 0 && el[e].group != el[e - 1].group) ++slot;
                const auto first = static_cast<std::uint32_t>(m_instData.size() / kInstanceFloats);
                const Instance& in = scene.instance(m_visible[el[e].visibleIndex].instance);
                m_instData.insert(m_instData.end(), in.transform.m.begin(), in.transform.m.end());
                m_instData.insert(m_instData.end(), {0.0f, 0.0f, 0.0f, 0.0f});
                std::vector<CapRun>& runs = capRuns[pi];
                if (!runs.empty() && runs.back().slot == slot && runs.back().mesh == el[e].mesh)
                    ++runs.back().count;
                else
                    runs.push_back({el[e].mesh, first, 1, slot});
            }
            m_stats.capGroups = std::max<std::size_t>(m_stats.capGroups, slot + 1);
            m_stats.capBodies += el.size();
        }

        // Section caps: a quad on each enabled plane, large enough to cover the scene.
        if (wantCaps) {
            const core::Aabb wb = scene.worldBounds();
            if (wb.valid) {
                const Vec3 c{(wb.min[0] + wb.max[0]) * 0.5f, (wb.min[1] + wb.max[1]) * 0.5f, (wb.min[2] + wb.max[2]) * 0.5f};
                const float r = 0.5f * length(Vec3{wb.max[0] - wb.min[0], wb.max[1] - wb.min[1], wb.max[2] - wb.min[2]}) * 1.05f + 1e-3f;
                for (std::size_t pi = 0; pi < kMaxSectionPlanes; ++pi) {
                    const SectionPlane& sp = p.section.planes[pi];
                    if (!sp.enabled) continue;
                    const Vec3 n = sp.normal;
                    const Vec3 centre = c - n * (dot(n, c) - sp.offset);
                    const Vec3 helper = std::fabs(n.x) < 0.9f ? Vec3{1, 0, 0} : Vec3{0, 1, 0};
                    const Vec3 u = normalized(cross(helper, n)) * r, v = normalized(cross(n, u)) * r;
                    const Vec3 q[4] = {centre - u - v, centre + u - v, centre + u + v, centre - u + v};
                    capQuads[pi].first = static_cast<std::uint32_t>(m_dynData.size() / 3);
                    for (int k : {0, 1, 2, 0, 2, 3}) pushVertex(m_dynData, q[k]);
                    capQuads[pi].count = 6;
                }
                wipeTri.first = static_cast<std::uint32_t>(m_dynData.size() / 3);
                for (const Vec3& v : {Vec3{-1, -1, 0}, Vec3{3, -1, 0}, Vec3{-1, 3, 0}}) pushVertex(m_dynData, v);
                wipeTri.count = 3;
            }
        }

        // Highlights.
        const Camera& cam = *p.camera;
        const float hh = static_cast<float>(std::max(1, cam.viewportHeight()));
        ribbons.first = static_cast<std::uint32_t>(m_dynData.size() / 3);
        for (const OverlayItem& o : p.overlays) {
            if (o.instance >= scene.instanceCount()) continue;
            const Instance& in = scene.instance(o.instance);
            if (!in.alive || !in.visible) continue;
            if (o.kind == OverlayItem::Kind::Face) {
                bool pending = false;
                GpuMesh* gm = ensureMesh(scene, in.mesh, 0, ru, budget, pending);
                if (pending) m_stats.pendingUploads += 1;
                if (!gm || !gm->index) continue;
                const core::Mesh& mesh = *scene.mesh(in.mesh).lods[0].mesh;
                const auto slot = static_cast<std::uint32_t>(m_instData.size() / kInstanceFloats);
                m_instData.insert(m_instData.end(), in.transform.m.begin(), in.transform.m.end());
                float c[4];
                unpack(p.highlightColor | 0xFF, c);
                m_instData.insert(m_instData.end(), c, c + 4);
                for (const core::MeshFace& f : mesh.faces)
                    if (f.faceKey == o.key) faceOverlays.push_back({gm, f.firstIndex, f.indexCount, slot});
            } else {
                const auto idx = scene.edgeIndex(in.mesh);
                const EdgeChain* ch = idx ? idx->find(o.key) : nullptr;
                if (!ch) continue;
                for (std::uint32_t k = 1; k < ch->pointCount; ++k) {
                    const Vec3 a = in.transform.transformPoint(idx->point(ch->firstPoint + k - 1));
                    const Vec3 b = in.transform.transformPoint(idx->point(ch->firstPoint + k));
                    const Vec3 mid = (a + b) * 0.5f;
                    const Vec3 toEye = cam.isPerspective() ? normalized(cam.eye() - mid) : cam.back();
                    const float depth = cam.isPerspective() ? std::max(1e-3f, dot(mid - cam.eye(), cam.forward())) : 1.0f;
                    const float worldPerPx = cam.isPerspective() ? 2.0f * depth * std::tan(cam.fovY() * 0.5f) / hh
                                                                 : 2.0f * cam.halfHeightAtTarget() / hh;
                    const float half = 0.5f * p.overlayEdgePx * worldPerPx;
                    const Vec3 t = normalized(b - a);
                    const Vec3 side = normalized(cross(t, toEye)) * half;
                    const Vec3 lift = toEye * (half * 0.75f);  // pulled towards the eye so that it wins against the surface
                    const Vec3 q[4] = {a - side + lift, a + side + lift, b + side + lift, b - side + lift};
                    for (int qi : {0, 1, 2, 0, 2, 3}) pushVertex(m_dynData, q[qi]);
                }
            }
        }
        ribbons.count = static_cast<std::uint32_t>(m_dynData.size() / 3) - ribbons.first;
    }

    // instance buffer
    const std::size_t instCount = m_instData.size() / kInstanceFloats;
    if (instCount > m_instCapacity) {
        std::size_t cap = std::max<std::size_t>({1024, instCount, m_instCapacity + m_instCapacity / 2});
        if (!m_instBuf) m_instBuf.reset(m_rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::VertexBuffer, 0));
        m_instBuf->setSize(static_cast<quint32>(cap * kInstanceStride));
        if (m_instBuf->create()) m_instCapacity = cap;
        else {
            LVD_LOG_ERROR("render", "instance buffer allocation failed");
            m_instCapacity = 0;
            draws.clear();
            faceOverlays.clear();
            for (auto& r : capRuns) r.clear();
        }
    }
    if (instCount > 0 && instCount <= m_instCapacity)
        ru->updateDynamicBuffer(m_instBuf.get(), 0, static_cast<quint32>(instCount * kInstanceStride), m_instData.data());
    else {
        draws.clear();
        faceOverlays.clear();
        for (auto& r : capRuns) r.clear();
        ribbons.count = 0;
        for (DynRange& r : capQuads) r.count = 0;
    }

    // dynamic world-space vertices (cap quads and ribbons)
    const std::size_t dynVerts = m_dynData.size() / 3;
    if (dynVerts > m_dynCapacity) {
        const std::size_t cap = std::max<std::size_t>({256, dynVerts, m_dynCapacity + m_dynCapacity / 2});
        if (!m_dynVb) m_dynVb.reset(m_rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::VertexBuffer, 0));
        m_dynVb->setSize(static_cast<quint32>(cap * 12));
        if (m_dynVb->create()) m_dynCapacity = cap;
        else {
            LVD_LOG_ERROR("render", "dynamic vertex buffer allocation failed");
            m_dynCapacity = 0;
        }
    }
    const bool dynOk = dynVerts > 0 && dynVerts <= m_dynCapacity;
    if (dynOk) ru->updateDynamicBuffer(m_dynVb.get(), 0, static_cast<quint32>(dynVerts * 12), m_dynData.data());
    if (!dynOk) {
        ribbons.count = 0;
        wipeTri.count = 0;
        for (DynRange& r : capQuads) r.count = 0;
    }

    // per-frame uniforms, one slice per use (see kSlice*)
    const Camera* cam = p.camera;
    Mat4 corr;
    {
        const QMatrix4x4 c = m_rhi->clipSpaceCorrMatrix();
        std::memcpy(corr.m.data(), c.constData(), sizeof(float) * 16);
    }
    int enabledMask = 0;
    for (std::size_t pi = 0; pi < kMaxSectionPlanes; ++pi)
        if (p.section.planes[pi].enabled) enabledMask |= 1 << pi;
    FrameUbo ubo[kSlices];
    const bool darkBg = (0.299f * bg[0] + 0.587f * bg[1] + 0.114f * bg[2]) < 0.5f;
    for (auto& u : ubo) std::memset(&u, 0, sizeof(u));
    if (cam) {
        const Mat4 vp = corr * cam->viewProjection();
        const Vec3 eye = cam->isPerspective() ? cam->eye() : cam->back();
        const Vec3 light = normalized(cam->right() * -0.5f + cam->up() * 0.7f + cam->back() * 0.6f);
        for (auto& u : ubo) {
            std::memcpy(u.viewProj, vp.m.data(), sizeof(u.viewProj));
            u.eye[0] = eye.x; u.eye[1] = eye.y; u.eye[2] = eye.z; u.eye[3] = cam->isPerspective() ? 0.0f : 1.0f;
            u.lightDir[0] = light.x; u.lightDir[1] = light.y; u.lightDir[2] = light.z;
            for (std::size_t pi = 0; pi < kMaxSectionPlanes; ++pi) {
                const SectionPlane& sp = p.section.planes[pi];
                u.clip[pi][0] = sp.normal.x; u.clip[pi][1] = sp.normal.y; u.clip[pi][2] = sp.normal.z; u.clip[pi][3] = sp.offset;
            }
            u.params[1] = static_cast<float>(enabledMask);
        }
    }
    ubo[kSliceGhost].params[3] = ghostAlpha > 0.0f ? ghostAlpha : 0.5f;
    ubo[kSliceFlatBg].params[0] = 1.0f;
    std::memcpy(ubo[kSliceFlatBg].flatColor, bg, sizeof(bg));
    const bool contrastEdges = p.style != DisplayStyle::ShadedWithEdges;
    const float edgeV = contrastEdges ? (darkBg ? 0.92f : 0.08f) : 0.05f;
    const float edgeCol[4] = {edgeV, edgeV, edgeV + (contrastEdges ? 0.0f : 0.02f), 1};
    std::memcpy(ubo[kSliceEdges].flatColor, edgeCol, sizeof(edgeCol));
    const float hid = darkBg ? 0.45f : 0.62f;
    const float hiddenCol[4] = {hid, hid, hid, 1};
    std::memcpy(ubo[kSliceHidden].flatColor, hiddenCol, sizeof(hiddenCol));
    float capCol[4];
    unpack(p.capColor | 0xFF, capCol);
    for (int pi = 0; pi < static_cast<int>(kMaxSectionPlanes); ++pi) {
        FrameUbo& cu = ubo[kSliceCap + pi];
        std::memcpy(cu.flatColor, capCol, sizeof(capCol));
        cu.params[2] = static_cast<float>(pi + 1);  // the plane itself must not clip its own cap
        ubo[kSliceStencil + pi].params[1] = static_cast<float>(1 << pi);  // only the plane being capped clips the parity pass
    }
    unpack(p.highlightColor | 0xFF, ubo[kSliceHighlight].flatColor);
    for (int s = 0; s < kSlices; ++s)
        ru->updateDynamicBuffer(m_ubuf.get(), static_cast<quint32>(m_uboStride * static_cast<std::size_t>(s)),
                                sizeof(FrameUbo), &ubo[s]);

    cb->beginPass(rt, clear, {1.0f, 0}, ru);
    const QSize px = rt->pixelSize();
    const QRhiViewport vpRect(0, 0, static_cast<float>(px.width()), static_cast<float>(px.height()));

    auto drawFaces = [&](QRhiGraphicsPipeline* pipe, int slice, const std::vector<Draw>& list) {
        cb->setGraphicsPipeline(pipe);
        cb->setViewport(vpRect);
        cb->setShaderResources(m_srb[slice].get());
        for (const Draw& d : list) {
            if (!d.mesh->index) continue;  // line-only mesh
            const QRhiCommandBuffer::VertexInput in[2] = {{d.mesh->vertex.get(), 0},
                                                          {m_instBuf.get(), static_cast<quint32>(d.first) * kInstanceStride}};
            cb->setVertexInput(0, 2, in, d.mesh->index.get(), 0, QRhiCommandBuffer::IndexUInt32);
            cb->drawIndexed(d.mesh->indexCount, d.count);
            ++m_stats.drawCalls;
            m_stats.triangles += static_cast<std::size_t>(d.mesh->indexCount / 3) * d.count;
        }
    };
    auto drawEdges = [&](QRhiGraphicsPipeline* pipe, int slice, bool lineOnlyMeshes = false, const std::vector<Draw>* only = nullptr) {
        cb->setGraphicsPipeline(pipe);
        cb->setViewport(vpRect);
        cb->setShaderResources(m_srb[slice].get());
        for (const Draw& d : (only ? *only : draws)) {
            if (!d.mesh->edges || (lineOnlyMeshes && d.mesh->index)) continue;
            const QRhiCommandBuffer::VertexInput in[2] = {{d.mesh->edges.get(), 0},
                                                          {m_instBuf.get(), static_cast<quint32>(d.first) * kInstanceStride}};
            cb->setVertexInput(0, 2, in);
            cb->draw(d.mesh->edgeVertexCount, d.count);
            ++m_stats.drawCalls;
        }
    };
    auto drawDynamic = [&](QRhiGraphicsPipeline* pipe, int slice, const DynRange& r) {
        if (r.count == 0 || !m_dynVb) return;
        cb->setGraphicsPipeline(pipe);
        cb->setViewport(vpRect);
        cb->setShaderResources(m_srb[slice].get());
        const QRhiCommandBuffer::VertexInput in[2] = {{m_dynVb.get(), 0},
                                                      {m_instBuf.get(), identitySlot * kInstanceStride}};
        cb->setVertexInput(0, 2, in);
        cb->draw(r.count, 1, r.first, 0);
        ++m_stats.drawCalls;
    };
    // Cut surfaces of the section planes (stencil parity per group of bodies, see createPipelines() and section_cap.h).
    auto drawCaps = [&] {
        if (!wantCaps) return;
        std::size_t batchesLeft = 0;
        for (std::size_t pi = 0; pi < kMaxSectionPlanes; ++pi)
            if (p.section.planes[pi].enabled && capQuads[pi].count > 0 && !capRuns[pi].empty())
                batchesLeft += capRuns[pi].back().slot / kCapBits + 1;
        for (int pi = 0; pi < static_cast<int>(kMaxSectionPlanes); ++pi) {
            const auto upi = static_cast<std::size_t>(pi);
            const std::vector<CapRun>& runs = capRuns[upi];
            if (!p.section.planes[upi].enabled || capQuads[upi].count == 0 || runs.empty()) continue;
            ++m_stats.capPasses;
            for (std::size_t r = 0; r < runs.size();) {
                const std::uint32_t batch = runs[r].slot / kCapBits;
                std::uint32_t bit = kCapBits;  // pipeline in use
                for (; r < runs.size() && runs[r].slot / kCapBits == batch; ++r) {
                    const CapRun& run = runs[r];
                    if (run.slot % kCapBits != bit) {
                        bit = run.slot % kCapBits;
                        cb->setGraphicsPipeline(m_stencilMark[bit].get());
                        cb->setViewport(vpRect);
                        cb->setShaderResources(m_srb[kSliceStencil + pi].get());
                    }
                    const QRhiCommandBuffer::VertexInput in[2] = {{run.mesh->vertex.get(), 0},
                                                                  {m_instBuf.get(), run.first * kInstanceStride}};
                    cb->setVertexInput(0, 2, in, run.mesh->index.get(), 0, QRhiCommandBuffer::IndexUInt32);
                    cb->drawIndexed(run.mesh->indexCount, run.count);
                    ++m_stats.drawCalls;
                    m_stats.capTriangles += static_cast<std::size_t>(run.mesh->indexCount / 3) * run.count;
                }
                // The cap: where any bit is odd, and clear the bits it passes.
                cb->setGraphicsPipeline(m_capPipe.get());
                cb->setViewport(vpRect);
                cb->setShaderResources(m_srb[kSliceCap + pi].get());
                cb->setStencilRef(0);
                const QRhiCommandBuffer::VertexInput quad[2] = {{m_dynVb.get(), 0}, {m_instBuf.get(), identitySlot * kInstanceStride}};
                cb->setVertexInput(0, 2, quad);
                cb->draw(capQuads[upi].count, 1, capQuads[upi].first, 0);
                ++m_stats.drawCalls;
                ++m_stats.capBatches;
                // Bits left behind (cap fragments clipped by another plane) must not leak into the next batch.
                if (--batchesLeft > 0 && wipeTri.count > 0) {
                    cb->setGraphicsPipeline(m_stencilClear.get());
                    cb->setViewport(vpRect);
                    cb->setShaderResources(m_srb[kSliceShaded].get());
                    const QRhiCommandBuffer::VertexInput tri[1] = {{m_dynVb.get(), 0}};
                    cb->setVertexInput(0, 1, tri);
                    cb->draw(wipeTri.count, 1, wipeTri.first, 0);
                    ++m_stats.drawCalls;
                }
            }
        }
    };

    if (!draws.empty()) {
        switch (p.style) {
            case DisplayStyle::Shaded:
                drawFaces(m_triPipe.get(), kSliceShaded, draws);
                drawCaps();
                drawEdges(m_edgePipe.get(), kSliceEdges, true);  // 2D underlays have no faces: keep their lines visible
                break;
            case DisplayStyle::ShadedWithEdges:
                drawFaces(m_triPipe.get(), kSliceShaded, draws);
                drawCaps();
                drawEdges(m_edgePipe.get(), kSliceEdges);
                break;
            case DisplayStyle::Wireframe:
                drawEdges(m_edgeNoDepth.get(), kSliceEdges);
                break;
            case DisplayStyle::HiddenLinesRemoved:
                drawFaces(m_triPipe.get(), kSliceFlatBg, draws);
                drawEdges(m_edgePipe.get(), kSliceEdges);
                break;
            case DisplayStyle::HiddenLinesVisible:
                drawFaces(m_triPipe.get(), kSliceFlatBg, draws);
                drawEdges(m_edgeHidden.get(), kSliceHidden);
                drawEdges(m_edgePipe.get(), kSliceEdges);
                break;
        }
    }
    if (!ghostDraws.empty() && p.style != DisplayStyle::Wireframe) {   // translucent preview over the opaque scene
        drawFaces(m_ghostPipe.get(), kSliceGhost, ghostDraws);
        drawEdges(m_edgePipe.get(), kSliceEdges, false, &ghostDraws);
    } else if (!ghostDraws.empty()) {
        drawEdges(m_edgeNoDepth.get(), kSliceEdges, false, &ghostDraws);
    }
    if (!faceOverlays.empty()) {
        cb->setGraphicsPipeline(m_overlayFace.get());
        cb->setViewport(vpRect);
        cb->setShaderResources(m_srb[kSliceShaded].get());
        for (const FaceOverlay& f : faceOverlays) {
            const QRhiCommandBuffer::VertexInput in[2] = {{f.mesh->vertex.get(), 0},
                                                          {m_instBuf.get(), f.slot * kInstanceStride}};
            cb->setVertexInput(0, 2, in, f.mesh->index.get(), 0, QRhiCommandBuffer::IndexUInt32);
            cb->drawIndexed(f.indexCount, 1, f.firstIndex, 0, 0);
            ++m_stats.drawCalls;
        }
    }
    drawDynamic(m_ribbonPipe.get(), kSliceHighlight, ribbons);
    cb->endPass();
    m_stats.recordMs = msSince(tStart);
}

}  // namespace lvd::render
