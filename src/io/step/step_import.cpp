// SPDX-License-Identifier: Apache-2.0
#include "io/step/step_import.h"

#include <BinXCAFDrivers.hxx>
#include <IFSelect_ReturnStatus.hxx>
#include <IGESCAFControl_Reader.hxx>
#include <Quantity_Color.hxx>
#include <Quantity_ColorRGBA.hxx>
#include <STEPCAFControl_Reader.hxx>
#include <Standard_Failure.hxx>
#include <TDF_Label.hxx>
#include <TDF_Tool.hxx>
#include <TDataStd_Name.hxx>
#include <TDocStd_Application.hxx>
#include <TDocStd_Document.hxx>
#include <TCollection_AsciiString.hxx>
#include <TCollection_ExtendedString.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopLoc_Location.hxx>
#include <XCAFApp_Application.hxx>
#include <XCAFDoc_ColorTool.hxx>
#include <XCAFDoc_DocumentTool.hxx>
#include <XCAFDoc_LayerTool.hxx>
#include <XCAFDoc_ShapeTool.hxx>
#include <gp_Trsf.hxx>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <system_error>

#include "core/uuid.h"
#include "geom/occt_access.h"
#include "geom/progress_bridge.h"
#include "geom/shape_data.h"
#include "geom/topology.h"
#include "infra/log.h"

namespace lvd::io::step_iges {
namespace fs = std::filesystem;
namespace {

using core::ErrorCode;
using core::fail;
constexpr const char* kLog = "io.step_iges";
constexpr int kMaxDepth = 64;
constexpr std::size_t kMaxNodes = 1'000'000;

std::string toUtf8(const TCollection_ExtendedString& s) {
    std::string out;
    const int n = s.Length();
    for (int i = 1; i <= n; ++i) {
        char32_t c = static_cast<char16_t>(s.Value(i));
        if (c >= 0xD800 && c < 0xDC00 && i < n) {
            const char32_t lo = static_cast<char16_t>(s.Value(i + 1));
            if (lo >= 0xDC00 && lo < 0xE000) {
                c = 0x10000 + ((c - 0xD800) << 10) + (lo - 0xDC00);
                ++i;
            }
        }
        if (c < 0x80) {
            out.push_back(static_cast<char>(c));
        } else if (c < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (c >> 6)));
            out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
        } else if (c < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (c >> 12)));
            out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (c >> 18)));
            out.push_back(static_cast<char>(0x80 | ((c >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
        }
    }
    return out;
}

std::string nameOf(const TDF_Label& l) {
    occ::handle<TDataStd_Name> n;
    if (l.FindAttribute(TDataStd_Name::GetID(), n)) return toUtf8(n->Get());
    return {};
}

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// Returns nullopt when the content matches neither format.
std::optional<SourceFormat> sniff(const fs::path& file) {
    const std::string ext = lower(pathToUtf8(file.extension()));
    if (ext == ".stp" || ext == ".step" || ext == ".p21") return SourceFormat::Step;
    if (ext == ".igs" || ext == ".iges") return SourceFormat::Iges;
    std::ifstream in(file, std::ios::binary);
    char head[256] = {};
    in.read(head, sizeof head - 1);
    const std::string h(head, static_cast<std::size_t>(in.gcount()));
    if (h.find("ISO-10303-21") != std::string::npos) return SourceFormat::Step;
    if (h.size() >= 80 && h[72] == 'S') return SourceFormat::Iges;
    return std::nullopt;
}

bool contains(const std::string& hay, const char* needle) { return hay.find(needle) != std::string::npos; }

// Cheap structural checks so that garbage / truncated files fail with a precise diagnostic
// before they reach the kernel readers.
core::Result<void> precheck(const fs::path& file, SourceFormat fmt, std::uint64_t size) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return fail(ErrorCode::Io, "cannot open input file");
    std::string head(4096, '\0');
    in.read(head.data(), static_cast<std::streamsize>(head.size()));
    head.resize(static_cast<std::size_t>(in.gcount()));
    in.clear();
    std::string tail;
    if (size > 4096) {
        in.seekg(static_cast<std::streamoff>(size - 4096));
        tail.assign(4096, '\0');
        in.read(tail.data(), 4096);
        tail.resize(static_cast<std::size_t>(in.gcount()));
    } else {
        tail = head;
    }
    if (fmt == SourceFormat::Step) {
        if (!contains(head, "ISO-10303-21")) return fail(ErrorCode::InvalidFormat, "not a STEP file: missing ISO-10303-21 header");
        if (!contains(tail, "END-ISO-10303-21")) return fail(ErrorCode::InvalidFormat, "STEP file is truncated: missing END-ISO-10303-21 trailer");
    } else {
        if (head.size() < 80 || head[72] != 'S') return fail(ErrorCode::InvalidFormat, "not an IGES file: missing start section");
        // Terminate section: line starting with 'S' ... 'T' in column 73.
        bool hasT = false;
        for (std::size_t i = 0; i + 73 <= tail.size(); ++i)
            if (tail[i + 72] == 'T' && (i == 0 || tail[i - 1] == '\n')) hasT = true;
        if (!hasT) return fail(ErrorCode::InvalidFormat, "IGES file is truncated: missing terminate section");
    }
    return {};
}

// The IGES reader only takes narrow file names; non-ASCII paths are read through an ASCII-named
// temporary copy so that they work regardless of the Windows ANSI code page.
class ScopedAsciiPath {
public:
    explicit ScopedAsciiPath(const fs::path& p) : m_path(p) {
        const std::u8string u = p.u8string();
        bool ascii = true;
        for (char8_t c : u)
            if (c >= 0x80) ascii = false;
        if (ascii) return;
        std::error_code ec;
        m_tmp = fs::temp_directory_path(ec) / ("lvd_igs_" + core::newUuid() + ".igs");
        if (ec) { m_ok = false; return; }
        fs::copy_file(p, m_tmp, fs::copy_options::overwrite_existing, ec);
        if (ec) { m_ok = false; return; }
        m_path = m_tmp;
    }
    ~ScopedAsciiPath() {
        if (!m_tmp.empty()) {
            std::error_code ec;
            fs::remove(m_tmp, ec);
        }
    }
    ScopedAsciiPath(const ScopedAsciiPath&) = delete;
    ScopedAsciiPath& operator=(const ScopedAsciiPath&) = delete;
    bool ok() const { return m_ok; }
    const fs::path& path() const { return m_path; }

private:
    fs::path m_path, m_tmp;
    bool m_ok = true;
};

void ensureFormats(const occ::handle<TDocStd_Application>& app) {
    static std::once_flag once;
    std::call_once(once, [&] { BinXCAFDrivers::DefineFormat(app); });
}

struct Part {
    geom::Shape shape;
    std::shared_ptr<const core::IdMap> ids;
    std::shared_ptr<const std::vector<std::uint32_t>> faceColors;
};

struct Walker {
    const ImportOptions& opt;
    const core::OpContext& ctx;
    occ::handle<XCAFDoc_ShapeTool> shapes;
    occ::handle<XCAFDoc_ColorTool> colors;
    occ::handle<XCAFDoc_LayerTool> layers;
    SourceFormat fmt;
    ImportedModel& model;
    std::map<std::string, Part> parts;  // keyed by label entry
    std::set<std::string> failedParts;
    std::size_t nodes = 0;
    std::size_t partsTotal = 0;
    std::size_t partsDone = 0;
    bool cancelled = false;

    std::optional<Color> colorOf(const TDF_Label& l) const {
        if (!opt.readColors || colors.IsNull()) return std::nullopt;
        Quantity_ColorRGBA c;
        for (XCAFDoc_ColorType t : {XCAFDoc_ColorSurf, XCAFDoc_ColorGen, XCAFDoc_ColorCurv}) {
            if (XCAFDoc_ColorTool::GetColor(l, t, c)) {
                double r, g, b;
                c.GetRGB().Values(r, g, b, Quantity_TOC_sRGB);
                return Color{static_cast<float>(r), static_cast<float>(g), static_cast<float>(b), c.Alpha()};
            }
        }
        return std::nullopt;
    }

    std::string layerOf(const TDF_Label& l) const {
        if (!opt.readLayers || layers.IsNull()) return {};
        auto names = layers->GetLayers(l);
        if (names.IsNull() || names->Length() < 1) return {};
        return toUtf8(names->Value(1));
    }

    std::optional<std::uint32_t> shapeColor(const TopoDS_Shape& s) const {
        Quantity_ColorRGBA c;
        for (XCAFDoc_ColorType t : {XCAFDoc_ColorSurf, XCAFDoc_ColorGen, XCAFDoc_ColorCurv}) {
            if (colors->GetColor(s, t, c)) {
                double r, g, b;
                c.GetRGB().Values(r, g, b, Quantity_TOC_sRGB);
                auto q = [](double v) { return static_cast<std::uint32_t>(std::lround(std::clamp(v, 0.0, 1.0) * 255.0)); };
                return (q(r) << 24) | (q(g) << 16) | (q(b) << 8) | 0xFFu;
            }
        }
        return std::nullopt;
    }

    // Face colours of a part as STEP stores them (styled solids and faces, XC-01): a face's own colour, else its solid's, else none.
    std::vector<std::uint32_t> faceColorsOf(const TopoDS_Shape& raw) const {
        std::vector<std::uint32_t> out;
        if (!opt.readColors || colors.IsNull()) return out;
        geom::ShapeIndexedMap faces;
        TopExp::MapShapes(raw, TopAbs_FACE, faces);
        out.assign(static_cast<std::size_t>(faces.Extent()), 0u);
        bool any = false;
        for (TopExp_Explorer ex(raw, TopAbs_SOLID); ex.More(); ex.Next()) {
            const auto sc = shapeColor(ex.Current());
            if (!sc) continue;
            geom::ShapeIndexedMap sf;
            TopExp::MapShapes(ex.Current(), TopAbs_FACE, sf);
            for (int i = 1; i <= sf.Extent(); ++i) {
                const int k = faces.FindIndex(sf.FindKey(i));
                if (k > 0) { out[static_cast<std::size_t>(k - 1)] = *sc; any = true; }
            }
        }
        for (int i = 1; i <= faces.Extent(); ++i)
            if (const auto fc = shapeColor(faces.FindKey(i))) { out[static_cast<std::size_t>(i - 1)] = *fc; any = true; }
        if (!any) out.clear();
        return out;
    }

    // Builds (or fetches) the geometry + IDs for a simple-shape label.
    const Part* partFor(const TDF_Label& l) {
        TCollection_AsciiString entry;
        TDF_Tool::Entry(l, entry);
        const std::string key = entry.ToCString();
        if (auto it = parts.find(key); it != parts.end()) return &it->second;
        if (failedParts.contains(key)) return nullptr;

        TopoDS_Shape raw = XCAFDoc_ShapeTool::GetShape(l);
        if (raw.IsNull()) {
            failedParts.insert(key);
            model.warnings.push_back("a part has no geometry and was skipped");
            return nullptr;
        }
        std::vector<std::uint32_t> rawFaceColors = faceColorsOf(raw);
        geom::Shape shape = geom::fromOcct(raw);
        if (opt.healing.enabled) {
            HealingOptions ho = opt.healing;
            if (fmt == SourceFormat::Iges && shape.solidCount() == 0) ho.sew = true;  // XC-05
            auto healed = healShape(shape, ho, ctx);
            if (!healed) {
                cancelled = healed.error().code == ErrorCode::Cancelled;
                failedParts.insert(key);
                return nullptr;
            }
            shape = healed->shape;
            model.healing.merge(healed->report);
        }
        Part p;
        p.shape = shape;
        if (!rawFaceColors.empty()) {
            if (rawFaceColors.size() != shape.faceCount()) {  // healing renumbered the faces: keep the most frequent colour for all
                std::map<std::uint32_t, std::size_t> freq;
                for (std::uint32_t c : rawFaceColors) if (c) ++freq[c];
                std::uint32_t best = 0;
                std::size_t bestN = 0;
                for (const auto& [c, n] : freq) if (n > bestN) { best = c; bestN = n; }
                rawFaceColors.assign(shape.faceCount(), best);
            }
            p.faceColors = std::make_shared<const std::vector<std::uint32_t>>(std::move(rawFaceColors));
        }
        if (opt.generateIds) {
            auto ids = geom::computeIdMap(shape, ctx);
            if (!ids) {
                cancelled = ids.error().code == ErrorCode::Cancelled;
                if (!cancelled) model.warnings.push_back("persistent ID generation failed for a part");
                failedParts.insert(key);
                return nullptr;
            }
            p.ids = std::make_shared<const core::IdMap>(std::move(*ids));
        }
        ++partsDone;
        ctx.report(0.3 + 0.7 * static_cast<double>(partsDone) / static_cast<double>(std::max<std::size_t>(partsTotal, 1)), "parts");
        return &parts.emplace(key, std::move(p)).first->second;
    }

    bool build(const TDF_Label& l, ImportedNode& out, int depth) {
        if (depth > kMaxDepth || ++nodes > kMaxNodes) {
            model.warnings.push_back("product structure too deep or too large; truncated");
            return false;
        }
        if (ctx.cancelled()) {
            cancelled = true;
            return false;
        }
        TDF_Label target = l;
        if (XCAFDoc_ShapeTool::IsReference(l)) {
            TDF_Label referred;
            if (XCAFDoc_ShapeTool::GetReferredShape(l, referred)) target = referred;
            out.transform = toTransform(XCAFDoc_ShapeTool::GetLocation(l));
        }
        out.name = nameOf(l);
        if (out.name.empty()) out.name = nameOf(target);
        out.color = colorOf(l);
        if (!out.color) out.color = colorOf(target);
        out.layer = layerOf(l);
        if (out.layer.empty()) out.layer = layerOf(target);

        if (XCAFDoc_ShapeTool::IsAssembly(target)) {
            NCollection_Sequence<TDF_Label> comps;
            XCAFDoc_ShapeTool::GetComponents(target, comps);
            for (int i = 1; i <= comps.Length(); ++i) {
                ImportedNode child;
                if (build(comps.Value(i), child, depth + 1)) out.children.push_back(std::move(child));
                else if (cancelled) return false;
            }
        } else {
            const Part* p = partFor(target);
            if (!p) return !cancelled;
            out.shape = p->shape;
            out.ids = p->ids;
            out.faceColors = p->faceColors;
        }
        return true;
    }

    static geom::Transform toTransform(const TopLoc_Location& loc) {
        geom::Transform t;
        const gp_Trsf trsf = loc.Transformation();
        for (int r = 1; r <= 3; ++r)
            for (int c = 1; c <= 4; ++c) t.m[static_cast<std::size_t>((r - 1) * 4 + (c - 1))] = trsf.Value(r, c);
        return t;
    }

    std::size_t countSimple(const TDF_Label& l, int depth) const {
        if (depth > kMaxDepth) return 0;
        TDF_Label target = l;
        if (XCAFDoc_ShapeTool::IsReference(l)) XCAFDoc_ShapeTool::GetReferredShape(l, target);
        if (!XCAFDoc_ShapeTool::IsAssembly(target)) return 1;
        NCollection_Sequence<TDF_Label> comps;
        XCAFDoc_ShapeTool::GetComponents(target, comps);
        std::size_t n = 0;
        for (int i = 1; i <= comps.Length(); ++i) n += countSimple(comps.Value(i), depth + 1);
        return n;
    }
};

void collectUnique(const ImportedNode& n, std::set<const void*>& set) {
    if (n.shape) set.insert(n.shape->identity());
    for (const auto& c : n.children) collectUnique(c, set);
}
std::size_t countParts(const ImportedNode& n) {
    std::size_t k = n.shape ? 1 : 0;
    for (const auto& c : n.children) k += countParts(c);
    return k;
}

}  // namespace

std::size_t ImportedModel::partCount() const { return countParts(root); }
std::size_t ImportedModel::uniqueShapeCount() const {
    std::set<const void*> s;
    collectUnique(root, s);
    return s.size();
}

core::Result<ImportedModel> importFile(const fs::path& file, const ImportOptions& opt, const core::OpContext& ctx) {
    std::error_code ec;
    if (!fs::is_regular_file(file, ec)) return fail(ErrorCode::NotFound, "input file does not exist");
    const std::uint64_t size = fs::file_size(file, ec);
    if (ec) return fail(ErrorCode::Io, "cannot determine input file size");
    if (size == 0) return fail(ErrorCode::InvalidFormat, "input file is empty");
    if (size > opt.maxFileBytes) return fail(ErrorCode::Unsupported, "input file exceeds the size limit");
    if (ctx.cancelled()) return fail(ErrorCode::Cancelled, "import cancelled");

    const auto fmt = sniff(file);
    if (!fmt) return fail(ErrorCode::InvalidFormat, "unrecognised file type (neither STEP nor IGES)");
    if (auto pc = precheck(file, *fmt, size); !pc) return std::unexpected(pc.error());

    ImportedModel model;
    model.format = *fmt;
    {
        const fs::path docDir = opt.documentDir.empty() ? file.parent_path() : opt.documentDir;
        auto src = makeLinkedSource(file, docDir.empty() ? fs::path(".") : docDir);
        if (!src) return std::unexpected(src.error());
        model.source = std::move(*src);
    }
    ctx.report(0.02, "hash");
    LVD_LOG_INFO(kLog, "importing {} file ({} bytes)", *fmt == SourceFormat::Step ? "STEP" : "IGES", size);

    geom::ensureKernelLogging();
    try {
        occ::handle<TDocStd_Application> app = XCAFApp_Application::GetApplication();
        ensureFormats(app);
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

        std::ifstream in(file, std::ios::binary);
        if (!in) return fail(ErrorCode::Io, "cannot open input file");
        occ::handle<geom::ProgressBridge> ind = new geom::ProgressBridge(ctx, "transfer");

        if (*fmt == SourceFormat::Step) {
            STEPCAFControl_Reader reader;
            reader.SetColorMode(opt.readColors);
            reader.SetNameMode(opt.readNames);
            reader.SetLayerMode(opt.readLayers);
            reader.SetPropsMode(false);
            if (reader.ReadStream("input.step", in) != IFSelect_RetDone)
                return fail(ErrorCode::InvalidFormat, "STEP reader rejected the file");
            ctx.report(0.1, "read");
            if (reader.NbRootsForTransfer() < 1)
                return fail(ErrorCode::InvalidFormat, "STEP file contains no transferable product");
            if (ctx.cancelled()) return fail(ErrorCode::Cancelled, "import cancelled");
            if (!reader.Transfer(doc, ind->Start()))
                return fail(ctx.cancelled() ? ErrorCode::Cancelled : ErrorCode::InvalidFormat,
                            ctx.cancelled() ? "import cancelled" : "STEP transfer produced no geometry");
        } else {
            IGESCAFControl_Reader reader;
            reader.SetColorMode(opt.readColors);
            reader.SetNameMode(opt.readNames);
            reader.SetLayerMode(opt.readLayers);
            ScopedAsciiPath asciiSrc(file);
            if (!asciiSrc.ok() || reader.ReadFile(asciiSrc.path().string().c_str()) != IFSelect_RetDone)
                return fail(ErrorCode::InvalidFormat, "IGES reader rejected the file");
            ctx.report(0.1, "read");
            if (ctx.cancelled()) return fail(ErrorCode::Cancelled, "import cancelled");
            if (!reader.Transfer(doc, ind->Start()))
                return fail(ctx.cancelled() ? ErrorCode::Cancelled : ErrorCode::InvalidFormat,
                            ctx.cancelled() ? "import cancelled" : "IGES transfer produced no geometry");
        }
        ctx.report(0.3, "transfer");

        Walker w{opt, ctx, XCAFDoc_DocumentTool::ShapeTool(doc->Main()), XCAFDoc_DocumentTool::ColorTool(doc->Main()),
                 XCAFDoc_DocumentTool::LayerTool(doc->Main()), *fmt, model, {}, {}, 0, 0, 0, false};
        NCollection_Sequence<TDF_Label> free;
        w.shapes->GetFreeShapes(free);
        if (free.Length() < 1) return fail(ErrorCode::InvalidFormat, "file contains no shapes");
        for (int i = 1; i <= free.Length(); ++i) w.partsTotal += w.countSimple(free.Value(i), 0);

        std::vector<ImportedNode> roots;
        for (int i = 1; i <= free.Length(); ++i) {
            ImportedNode n;
            if (w.build(free.Value(i), n, 0)) roots.push_back(std::move(n));
            if (w.cancelled) return fail(ErrorCode::Cancelled, "import cancelled");
        }
        if (roots.empty()) return fail(ErrorCode::InvalidFormat, "file contains no usable geometry");
        if (roots.size() == 1) {
            model.root = std::move(roots.front());
        } else {
            model.root.name = pathToUtf8(file.stem());
            model.root.children = std::move(roots);
        }
        if (model.root.name.empty()) model.root.name = pathToUtf8(file.stem());
    } catch (const Standard_Failure& e) {
        LVD_LOG_WARN(kLog, "import failed in kernel: {}", e.what());
        return fail(ErrorCode::InvalidFormat, "the file could not be interpreted by the STEP/IGES reader");
    } catch (const std::exception&) {
        return fail(ErrorCode::Internal, "unexpected error during import");
    }
    ctx.report(1.0, "done");
    LVD_LOG_INFO(kLog, "import done: {} parts ({} unique)", model.partCount(), model.uniqueShapeCount());
    return model;
}

}  // namespace lvd::io::step_iges
