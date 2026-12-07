// SPDX-License-Identifier: Apache-2.0
#include "io/step/step_export.h"

#include <BinXCAFDrivers.hxx>
#include <IFSelect_ReturnStatus.hxx>
#include <IGESControl_Controller.hxx>
#include <IGESControl_Writer.hxx>
#include <Interface_Static.hxx>
#include <Quantity_Color.hxx>
#include <Quantity_ColorRGBA.hxx>
#include <STEPCAFControl_Writer.hxx>
#include <STEPControl_Controller.hxx>
#include <STEPControl_StepModelType.hxx>
#include <Standard_Failure.hxx>
#include <TCollection_ExtendedString.hxx>
#include <TDF_Label.hxx>
#include <TDataStd_Name.hxx>
#include <TDocStd_Application.hxx>
#include <TDocStd_Document.hxx>
#include <TopExp.hxx>
#include <TopLoc_Location.hxx>
#include <TopoDS_Shape.hxx>
#include <XCAFApp_Application.hxx>
#include <XCAFDoc_ColorTool.hxx>
#include <XCAFDoc_DocumentTool.hxx>
#include <XCAFDoc_LayerTool.hxx>
#include <XCAFDoc_ShapeTool.hxx>
#include <gp_Trsf.hxx>

#include <fstream>
#include <map>
#include <mutex>

#include "geom/occt_access.h"
#include "geom/shape_data.h"
#include "infra/log.h"

namespace lvd::io::step_iges {
namespace fs = std::filesystem;
namespace {

using core::ErrorCode;
using core::fail;
constexpr const char* kLog = "io.step_iges";
constexpr int kMaxDepth = 64;

struct Builder {
    const ExportOptions& opt;
    occ::handle<XCAFDoc_ShapeTool> shapes;
    occ::handle<XCAFDoc_ColorTool> colors;
    occ::handle<XCAFDoc_LayerTool> layers;
    std::map<const void*, TDF_Label> protos;
    std::size_t nodes = 0;

    void decorate(const TDF_Label& l, const ImportedNode& n) {
        const std::string& nm = n.partName.empty() ? n.name : n.partName;
        if (opt.writeNames && !nm.empty()) TDataStd_Name::Set(l, TCollection_ExtendedString(nm.c_str(), true));
        if (opt.writeColors && n.faceColors && n.shape && !n.shape->isNull()) writeFaceColors(l, n);
        if (opt.writeColors && n.color) {
            const Quantity_Color c(n.color->r, n.color->g, n.color->b, Quantity_TOC_sRGB);
            colors->SetColor(l, Quantity_ColorRGBA(c, n.color->a), XCAFDoc_ColorSurf);
        }
        if (opt.writeLayers && !n.layer.empty())
            layers->SetLayer(l, TCollection_ExtendedString(n.layer.c_str(), true));
    }

    // Per-face colours (XC-01): styled faces through sub-shape labels; a part whose faces all share one colour is styled once.
    void writeFaceColors(const TDF_Label& l, const ImportedNode& n) {
        const std::vector<std::uint32_t>& fc = *n.faceColors;
        const TopoDS_Shape occ = geom::toOcct(*n.shape);
        geom::ShapeIndexedMap faces;
        TopExp::MapShapes(occ, TopAbs_FACE, faces);
        if (fc.empty() || static_cast<std::size_t>(faces.Extent()) != fc.size()) return;  // not parallel to this shape: skip, never guess
        auto quantity = [](std::uint32_t rgba) {
            const Quantity_Color c(((rgba >> 24) & 0xFF) / 255.0, ((rgba >> 16) & 0xFF) / 255.0, ((rgba >> 8) & 0xFF) / 255.0, Quantity_TOC_sRGB);
            return Quantity_ColorRGBA(c, 1.0f);
        };
        bool uniform = fc[0] != 0;
        for (std::uint32_t v : fc) uniform = uniform && v == fc[0];
        if (uniform && !n.color) {
            colors->SetColor(l, quantity(fc[0]), XCAFDoc_ColorSurf);
            return;
        }
        for (int i = 1; i <= faces.Extent(); ++i) {
            const std::uint32_t v = fc[static_cast<std::size_t>(i - 1)];
            if (v == 0) continue;
            TDF_Label sub = shapes->AddSubShape(l, faces.FindKey(i));
            if (sub.IsNull()) continue;
            colors->SetColor(sub, quantity(v), XCAFDoc_ColorSurf);
        }
    }

    static TopLoc_Location toLocation(const geom::Transform& t) {
        gp_Trsf trsf;
        trsf.SetValues(t.m[0], t.m[1], t.m[2], t.m[3], t.m[4], t.m[5], t.m[6], t.m[7], t.m[8], t.m[9], t.m[10], t.m[11]);
        return TopLoc_Location(trsf);
    }

    // Returns the label of the prototype (shape or assembly) for `n`.
    core::Result<TDF_Label> build(const ImportedNode& n, int depth) {
        if (depth > kMaxDepth || ++nodes > 1'000'000) return fail(ErrorCode::Unsupported, "product structure too deep or too large");
        if (n.shape && !n.shape->isNull()) {
            const void* key = n.shape->identity();
            if (auto it = protos.find(key); it != protos.end()) return it->second;
            TDF_Label l = shapes->AddShape(geom::toOcct(*n.shape), false);
            decorate(l, n);
            protos.emplace(key, l);
            return l;
        }
        TDF_Label asmLabel = shapes->NewShape();
        decorate(asmLabel, n);
        for (const ImportedNode& c : n.children) {
            auto child = build(c, depth + 1);
            if (!child) return child;
            TDF_Label comp = shapes->AddComponent(asmLabel, *child, toLocation(c.transform));
            if (opt.writeNames && !c.name.empty() && !comp.IsNull())
                TDataStd_Name::Set(comp, TCollection_ExtendedString(c.name.c_str(), true));
        }
        return asmLabel;
    }
};

}  // namespace

core::Result<void> exportStep(const ImportedNode& root, const fs::path& file, const ExportOptions& opt,
                              const core::OpContext& ctx) {
    if (ctx.cancelled()) return fail(ErrorCode::Cancelled, "export cancelled");
    geom::ensureKernelLogging();
    try {
        occ::handle<TDocStd_Application> app = XCAFApp_Application::GetApplication();
        static std::once_flag once;
        std::call_once(once, [&] { BinXCAFDrivers::DefineFormat(app); });
        occ::handle<TDocStd_Document> doc;
        app->NewDocument("BinXCAF", doc);
        if (doc.IsNull()) return fail(ErrorCode::Internal, "cannot create the XDE document");
        struct Closer {
            occ::handle<TDocStd_Application> app;
            occ::handle<TDocStd_Document> doc;
            ~Closer() {
                try { app->Close(doc); } catch (...) {}
            }
        } closer{app, doc};

        Builder b{opt, XCAFDoc_DocumentTool::ShapeTool(doc->Main()), XCAFDoc_DocumentTool::ColorTool(doc->Main()),
                  XCAFDoc_DocumentTool::LayerTool(doc->Main()), {}, 0};
        auto top = b.build(root, 0);
        if (!top) return std::unexpected(top.error());
        b.shapes->UpdateAssemblies();
        ctx.report(0.4, "build");
        if (ctx.cancelled()) return fail(ErrorCode::Cancelled, "export cancelled");

        STEPControl_Controller::Init();  // defines the write.step.* parameters on first use
        const char* schema = opt.schema == StepSchema::Ap203 ? "AP203" : (opt.schema == StepSchema::Ap214 ? "AP214IS" : "AP242DIS");
        if (!Interface_Static::SetCVal("write.step.schema", schema))
            LVD_LOG_WARN(kLog, "could not select STEP schema {}", schema);

        STEPCAFControl_Writer writer;
        writer.SetColorMode(opt.writeColors);
        writer.SetNameMode(opt.writeNames);
        writer.SetLayerMode(opt.writeLayers);
        if (!writer.Transfer(doc, STEPControl_AsIs)) return fail(ErrorCode::Internal, "STEP transfer failed");
        ctx.report(0.8, "transfer");

        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        if (!out) return fail(ErrorCode::Io, "cannot open output file");
        if (writer.WriteStream(out) != IFSelect_RetDone) return fail(ErrorCode::Internal, "STEP writer failed");
        out.flush();
        if (!out) return fail(ErrorCode::Io, "write error on output file");
    } catch (const Standard_Failure& e) {
        LVD_LOG_WARN(kLog, "export failed in kernel: {}", e.what());
        return fail(ErrorCode::Internal, "STEP export failed in the geometry kernel");
    }
    ctx.report(1.0, "done");
    return {};
}

core::Result<void> exportStep(const geom::Shape& shape, const fs::path& file, const ExportOptions& opt,
                              const core::OpContext& ctx) {
    if (shape.isNull()) return fail(ErrorCode::NotFound, "exportStep: null shape");
    ImportedNode n;
    n.name = pathToUtf8(file.stem());
    n.shape = shape;
    return exportStep(n, file, opt, ctx);
}

core::Result<void> exportIges(const geom::Shape& shape, const fs::path& file, const core::OpContext& ctx) {
    if (shape.isNull()) return fail(ErrorCode::NotFound, "exportIges: null shape");
    if (ctx.cancelled()) return fail(ErrorCode::Cancelled, "export cancelled");
    geom::ensureKernelLogging();
    try {
        IGESControl_Controller::Init();
        IGESControl_Writer writer("MM", 0);
        if (!writer.AddShape(geom::toOcct(shape))) return fail(ErrorCode::Internal, "IGES transfer failed");
        writer.ComputeModel();
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        if (!out) return fail(ErrorCode::Io, "cannot open output file");
        if (!writer.Write(out)) return fail(ErrorCode::Internal, "IGES writer failed");
        out.flush();
        if (!out) return fail(ErrorCode::Io, "write error on output file");
    } catch (const Standard_Failure& e) {
        LVD_LOG_WARN(kLog, "IGES export failed in kernel: {}", e.what());
        return fail(ErrorCode::Internal, "IGES export failed in the geometry kernel");
    }
    return {};
}

}  // namespace lvd::io::step_iges
