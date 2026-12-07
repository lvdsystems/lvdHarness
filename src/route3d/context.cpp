// SPDX-License-Identifier: Apache-2.0
#include "route3d/context.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <unordered_map>

#include "geom/bodies.h"
#include "geom/kernel.h"
#include "geom/measure.h"
#include "geom/tessellate.h"
#include "infra/log.h"
#include "io/step/sha256.h"
#include "io/step/step_import.h"

namespace lvd::route3d {

namespace {

namespace fs = std::filesystem;
using core::ErrorCode;
using core::fail;
namespace step = io::step_iges;

constexpr std::uint32_t kGhostAlpha = 0x48;  // transparent components: alpha of the colour override (1..254 = ghost)
constexpr std::uint32_t kDefaultColor = 0xB0B4BAFFu;

std::uint32_t packRgba(const step::Color& c) {
    auto b = [](float v) { return static_cast<std::uint32_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
    return (b(c.r) << 24) | (b(c.g) << 16) | (b(c.b) << 8) | 0xFFu;
}

// geom::Transform is a row-major 3x4 [R|t] for column vectors; render::Mat4 is column-major.
render::Mat4 toMat4(const geom::Transform& t) {
    render::Mat4 r;
    for (std::size_t row = 0; row < 3; ++row)
        for (std::size_t col = 0; col < 4; ++col) r.m[col * 4 + row] = static_cast<float>(t.m[row * 4 + col]);
    return r;
}

geom::Transform compose(const geom::Transform& a, const geom::Transform& b) {  // a o b: apply b first
    geom::Transform o;
    for (std::size_t r = 0; r < 3; ++r) {
        for (std::size_t c = 0; c < 3; ++c) {
            double v = 0;
            for (std::size_t k = 0; k < 3; ++k) v += a.m[r * 4 + k] * b.m[k * 4 + c];
            o.m[r * 4 + c] = v;
        }
        double t = a.m[r * 4 + 3];
        for (std::size_t k = 0; k < 3; ++k) t += a.m[r * 4 + k] * b.m[k * 4 + 3];
        o.m[r * 4 + 3] = t;
    }
    return o;
}

struct Builder {
    LoadedContext& out;
    const core::OpContext& ctx;
    std::unordered_map<const void*, std::vector<render::MeshHandle>> cache;  // shared shapes are tessellated once
    std::size_t uniqueTotal = 1, uniqueDone = 0;

    core::Result<const std::vector<render::MeshHandle>*> meshesOf(const geom::Shape& shape, const std::vector<std::uint32_t>* faceColors) {
        if (auto it = cache.find(shape.identity()); it != cache.end()) return &it->second;
        auto bodies = geom::splitBodies(shape);
        if (!bodies) return std::unexpected(bodies.error());
        std::vector<render::MeshHandle> handles;
        for (geom::BodyPart& part : *bodies) {
            if (ctx.cancelled()) return fail(ErrorCode::Cancelled, "cancelled");
            geom::TessellationParams tp;
            double diag = 0;
            if (auto b = geom::bounds(part.shape)) diag = b->diagonal();
            tp.linearDeflection = std::max(0.05, diag * 0.002);  // context: coarse is enough
            tp.angularDeflection = 0.35;
            tp.rgba = kDefaultColor;
            core::OpContext tc;
            tc.cancel = ctx.cancel;
            auto mesh = geom::tessellate(part.shape, tp, tc);
            if (!mesh) {
                if (mesh.error().code == ErrorCode::Cancelled) return std::unexpected(mesh.error());
                out.warnings.push_back("a body could not be tessellated and is not shown");
                continue;
            }
            if (mesh->empty()) continue;
            for (core::MeshFace& f : mesh->faces) {
                const std::uint32_t key = f.faceKey < part.faceHandles.size() ? part.faceHandles[f.faceKey] : f.faceKey;
                if (faceColors && key < faceColors->size() && (*faceColors)[key] != 0) f.rgba = (*faceColors)[key];
            }
            out.triangles += mesh->triangleCount();
            handles.push_back(out.scene->addMesh(std::make_shared<const core::Mesh>(std::move(*mesh))));
        }
        ++uniqueDone;
        ctx.report(0.5 + 0.5 * static_cast<double>(uniqueDone) / static_cast<double>(std::max<std::size_t>(uniqueTotal, 1)), "tessellate");
        return &(cache[shape.identity()] = std::move(handles));
    }

    core::Result<void> add(const step::ImportedNode& n, int parent, const std::string& name, const geom::Transform& parentWorld) {
        if (ctx.cancelled()) return fail(ErrorCode::Cancelled, "cancelled");
        const geom::Transform world = compose(parentWorld, n.transform);
        ContextPart part;
        part.name = name;
        part.path = parent < 0 ? name : out.parts[static_cast<std::size_t>(parent)].path + "/" + name;
        part.parent = parent;
        part.leaf = n.shape.has_value();
        part.rgba = n.color ? packRgba(*n.color) : 0u;
        const int self = static_cast<int>(out.parts.size());
        out.parts.push_back(std::move(part));
        if (n.shape) {
            auto meshes = meshesOf(*n.shape, n.faceColors.get());
            if (!meshes) return std::unexpected(meshes.error());
            const std::uint32_t instRgba = n.faceColors ? 0u : out.parts[static_cast<std::size_t>(self)].rgba;
            out.parts[static_cast<std::size_t>(self)].instanceRgba = instRgba;
            for (render::MeshHandle h : **meshes) {
                const render::InstanceId id = out.scene->addInstance(h, toMat4(world), instRgba, static_cast<std::uint32_t>(self));
                out.parts[static_cast<std::size_t>(self)].instances.push_back(id);
                out.shapes[id] = {*n.shape, world};
            }
        }
        // Children: equally named siblings get "#2", "#3"... so that every path is unique and stable.
        std::map<std::string, int> seen;
        for (const step::ImportedNode& c : n.children) {
            std::string base = c.name.empty() ? (c.shape ? "Part" : "Assembly") : c.name;
            std::replace(base.begin(), base.end(), '/', '_');
            const int k = ++seen[base];
            if (auto r = add(c, self, k == 1 ? base : base + "#" + std::to_string(k), world); !r) return r;
        }
        return {};
    }
};

void countShapes(const step::ImportedNode& n, std::set<const void*>& shapes) {
    if (n.shape) shapes.insert(n.shape->identity());
    for (const auto& c : n.children) countShapes(c, shapes);
}

}  // namespace

core::Result<LoadedContext> loadContext(const fs::path& file, const core::OpContext& ctx) {
    step::ImportOptions io;
    io.documentDir = file.parent_path();
    io.generateIds = false;  // the context is only looked at and snapped to
    core::OpContext ic;
    ic.cancel = ctx.cancel;
    if (ctx.progress) ic.progress = [&ctx](double f, std::string_view stage) { ctx.report(0.5 * f, stage); };
    auto model = step::importFile(file, io, ic);
    if (!model) return std::unexpected(model.error());
    LoadedContext out;
    out.scene = std::make_shared<render::Scene>();
    out.sha256 = model->source.sha256;
    out.warnings = model->warnings;
    Builder b{out, ctx, {}};
    std::set<const void*> shapes;
    countShapes(model->root, shapes);
    b.uniqueTotal = shapes.size();
    std::string rootName = model->root.name;
    if (rootName.empty()) {
        const std::u8string stem = file.stem().u8string();
        rootName.assign(stem.begin(), stem.end());
    }
    std::replace(rootName.begin(), rootName.end(), '/', '_');
    if (auto r = b.add(model->root, -1, rootName, geom::Transform{}); !r) return std::unexpected(r.error());
    LVD_LOG_INFO("route3d", "context: {} components, {} meshes, {} triangles", out.parts.size(), out.scene->meshCount(), out.triangles);
    return out;
}

std::vector<int> subtree(const LoadedContext& c, int part) {
    std::vector<int> out;
    if (part < 0 || static_cast<std::size_t>(part) >= c.parts.size()) return out;
    std::vector<bool> in(c.parts.size(), false);
    in[static_cast<std::size_t>(part)] = true;
    out.push_back(part);
    for (std::size_t i = static_cast<std::size_t>(part) + 1; i < c.parts.size(); ++i) {  // parents come first
        const int p = c.parts[i].parent;
        if (p >= 0 && in[static_cast<std::size_t>(p)]) {
            in[i] = true;
            out.push_back(static_cast<int>(i));
        }
    }
    return out;
}

void applyState(LoadedContext& c, const core::MechanicalContext& state) {
    if (!c.scene) return;
    const std::set<std::string> hidden(state.hidden.begin(), state.hidden.end());
    const std::set<std::string> ghost(state.transparent.begin(), state.transparent.end());
    std::vector<bool> isHidden(c.parts.size(), false), isGhost(c.parts.size(), false);
    for (std::size_t i = 0; i < c.parts.size(); ++i) {
        const ContextPart& p = c.parts[i];
        const bool up = p.parent >= 0;
        isHidden[i] = hidden.contains(p.path) || (up && isHidden[static_cast<std::size_t>(p.parent)]);
        isGhost[i] = ghost.contains(p.path) || (up && isGhost[static_cast<std::size_t>(p.parent)]);
        for (render::InstanceId id : p.instances) {
            c.scene->setVisible(id, !isHidden[i]);
            std::uint32_t rgba = p.instanceRgba;
            if (isGhost[i]) rgba = ((p.rgba ? p.rgba : kDefaultColor) & 0xFFFFFF00u) | kGhostAlpha;
            c.scene->setColor(id, rgba);
        }
    }
}

Snap snapAt(const LoadedContext& c, const render::PickResult& hit, const render::Vec3& towardsViewer) {
    Snap s;
    s.point = {hit.point.x, hit.point.y, hit.point.z};
    const double vx = towardsViewer.x, vy = towardsViewer.y, vz = towardsViewer.z;
    auto facing = [&](core::Point3 a) {  // turned towards the viewer
        if (a.x * vx + a.y * vy + a.z * vz < 0) a = {-a.x, -a.y, -a.z};
        return a;
    };
    s.axis = facing({hit.normal.x, hit.normal.y, hit.normal.z});
    const auto shape = c.shapes.find(hit.instance);
    if (shape == c.shapes.end() || hit.faceKey == render::kNoFace) return s;
    auto g = geom::describe(shape->second.shape, core::EntityHandle{core::TopoKind::Face, hit.faceKey}, shape->second.world);
    if (!g || !g->hasDir) return s;
    const core::Point3 dir{g->dir[0], g->dir[1], g->dir[2]};
    if (g->type == core::GeomType::Cylinder) {
        const core::Point3 o{g->point[0], g->point[1], g->point[2]};
        const double t = (s.point.x - o.x) * dir.x + (s.point.y - o.y) * dir.y + (s.point.z - o.z) * dir.z;
        s.point = {o.x + dir.x * t, o.y + dir.y * t, o.z + dir.z * t};
        s.axis = facing(dir);
        s.hole = true;
        s.radius = g->radius;
    } else if (g->type == core::GeomType::Plane) {
        s.axis = facing(dir);
    }
    return s;
}

int findPart(const LoadedContext& c, const std::string& name) {
    if (name.empty()) return -1;
    auto lower = [](std::string x) {
        std::transform(x.begin(), x.end(), x.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        return x;
    };
    const std::string want = lower(name);
    int suffix = -1;
    for (std::size_t i = 0; i < c.parts.size(); ++i) {
        const std::string n = lower(c.parts[i].name);
        if (n == want) return static_cast<int>(i);
        if (suffix < 0 && n.size() > want.size() && n.compare(n.size() - want.size(), want.size(), want) == 0 &&
            std::string(" -_:").find(n[n.size() - want.size() - 1]) != std::string::npos)
            suffix = static_cast<int>(i);
    }
    return suffix;
}

std::optional<core::Point3> partCentre(const LoadedContext& c, int part) {
    if (!c.scene) return std::nullopt;
    core::Aabb box;
    for (int i : subtree(c, part))
        for (render::InstanceId id : c.parts[static_cast<std::size_t>(i)].instances) {
            const core::Aabb b = c.scene->instanceBounds(id);
            if (!b.valid) continue;
            for (std::size_t k = 0; k < 3; ++k) {
                if (!box.valid || b.min[k] < box.min[k]) box.min[k] = b.min[k];
                if (!box.valid || b.max[k] > box.max[k]) box.max[k] = b.max[k];
            }
            box.valid = true;
        }
    if (!box.valid) return std::nullopt;
    return core::Point3{(box.min[0] + box.max[0]) / 2.0, (box.min[1] + box.max[1]) / 2.0, (box.min[2] + box.max[2]) / 2.0};
}

std::string fileSha256(const fs::path& file) {
    auto h = step::sha256File(file);
    return h ? *h : std::string{};
}

}  // namespace lvd::route3d
