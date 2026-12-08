// SPDX-License-Identifier: Apache-2.0
#include "app/drawing_export.h"

#include <QBuffer>
#include <QDir>

#include <algorithm>
#include <cctype>
#include <functional>
#include <system_error>

#include "app/drawing.h"
#include "app/netlist_scene.h"
#include "app/selection.h"
#include "app/session.h"
#include "core/document.h"
#include "mcp/harness_tools.h"
#include "route3d/harness3d.h"

namespace lvd::app {

namespace fs = std::filesystem;

namespace {

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

QString qpath(const fs::path& p) {
    return QString::fromStdWString(p.wstring());
}

struct SizeName {
    const char* name;
    QPageSize::PageSizeId id;
};
constexpr SizeName kSizes[] = {{"a4", QPageSize::A4},         {"a3", QPageSize::A3},         {"a2", QPageSize::A2},
                               {"a1", QPageSize::A1},         {"a0", QPageSize::A0},         {"letter", QPageSize::Letter},
                               {"ansi-a", QPageSize::Letter}, {"tabloid", QPageSize::Tabloid}, {"ansi-b", QPageSize::Tabloid},
                               {"ansi-c", QPageSize::AnsiC},  {"ansi-d", QPageSize::AnsiD},  {"ansi-e", QPageSize::AnsiE}};

const char* titleOf(SheetKind k) {
    switch (k) {
    case SheetKind::Diagram: return "wiring diagram";
    case SheetKind::WireList: return "wire list";
    case SheetKind::Assembly: return "assembly drawing";
    case SheetKind::CutList: return "cut list";
    case SheetKind::Pinout: return "pin-out";
    }
    return "sheet";
}

// The netlist scene and drawing set of harness `index`, made current; lengths from 3D as on open (R3D-11).
struct Painter {
    Selection selection;
    NetlistScene scene;
    DrawingSet drawing;
    Painter(Session& s) : scene(s, selection), drawing(s, scene) {}
};

core::Result<void> makeCurrent(Session& session, int index) {
    if (index < 0 || index >= session.harnessCount()) return core::fail(core::ErrorCode::NotFound, "no such harness");
    session.setCurrentIndex(index);
    if (!session.current()) return core::fail(core::ErrorCode::NotFound, "no harness open");
    return {};
}

std::string normalFormat(std::string format) {
    format = lower(std::move(format));
    return format.empty() ? "pdf" : format;
}

}  // namespace

std::optional<QPageSize> sheetSizeByName(const std::string& name) {
    const std::string n = lower(name);
    for (const SizeName& s : kSizes)
        if (n == s.name) return QPageSize(s.id);
    return std::nullopt;
}

std::string sheetSizeNames() {
    return "A4, A3, A2, A1, A0, Letter (ANSI-A), Tabloid (ANSI-B), ANSI-C, ANSI-D, ANSI-E";
}

core::Result<QStringList> exportSessionSheets(Session& session, int index, const std::string& fmt, const fs::path& out,
                                              const std::vector<int>& sheets, const QPageSize& size, int dpi) {
    const std::string format = normalFormat(fmt);
    if (format != "pdf" && format != "svg" && format != "dxf" && format != "png")
        return core::fail(core::ErrorCode::InvalidFormat, "unknown drawing format \"" + format + "\": use pdf, svg, dxf or png");
    if (auto r = makeCurrent(session, index); !r) return std::unexpected(r.error());
    if (out.has_parent_path()) {
        std::error_code ec;
        fs::create_directories(out.parent_path(), ec);
        if (ec) return core::fail(core::ErrorCode::Io, "cannot create the folder " + out.parent_path().string() + ": " + ec.message());
    }
    Painter p(session);
    p.scene.rebuild();
    const QString file = qpath(out);
    if (format == "pdf") {
        auto r = p.drawing.exportPdf(file, size, sheets);
        if (!r) return std::unexpected(r.error());
        return QStringList{file};
    }
    return format == "svg"   ? p.drawing.exportSvg(file, size, sheets)
           : format == "dxf" ? p.drawing.exportDxf(file, size, sheets)
                             : p.drawing.exportPng(file, size, dpi, sheets);
}

core::Result<RenderedSheet> renderSessionSheet(Session& session, int index, int sheet, const QPageSize& size, int dpi) {
    if (auto r = makeCurrent(session, index); !r) return std::unexpected(r.error());
    Painter p(session);
    p.scene.rebuild();
    auto img = p.drawing.renderSheet(sheet, size, dpi);
    if (!img) return std::unexpected(img.error());
    RenderedSheet out;
    out.image = std::move(*img);
    for (const DrawingSet::Page& page : p.drawing.plan(size).pages) out.titles.emplace_back(titleOf(page.kind));
    return out;
}

core::Result<QStringList> exportDrawings(const DrawingExportOptions& o) {
    // Where the files go: a file of a known format, or a folder.
    std::string format = lower(o.format);
    const std::string ext = lower(o.out.extension().string());
    const bool toFile = ext == ".pdf" || ext == ".svg" || ext == ".dxf" || ext == ".png";
    if (o.out.empty()) return core::fail(core::ErrorCode::InvalidFormat, "no output given: --out <file.pdf|.svg|.dxf|.png or folder>");
    if (toFile) {
        if (!format.empty() && "." + format != ext)
            return core::fail(core::ErrorCode::InvalidFormat, "the format " + format + " does not match the output file " + o.out.string());
        format = ext.substr(1);
    }
    format = normalFormat(format);
    if (format != "pdf" && format != "svg" && format != "dxf" && format != "png")
        return core::fail(core::ErrorCode::InvalidFormat, "unknown drawing format \"" + format + "\": use pdf, svg, dxf or png");

    Session session;
    if (!o.company.empty()) session.setCompanyLibrary(qpath(o.company));
    if (auto r = session.open(o.input); !r) return std::unexpected(r.error());

    // The harnesses to draw.
    std::vector<int> which;
    for (int i = 0; i < session.harnessCount(); ++i) {
        if (!o.harness.empty()) {
            const core::HarnessDocument* d = session.harness(i);
            const std::string stem = session.harnessFile(i).stem().string();
            if (lower(stem) != lower(o.harness) && (!d || d->harness().info.partNumber != o.harness)) continue;
        }
        which.push_back(i);
    }
    if (which.empty()) {
        std::string names;
        for (int i = 0; i < session.harnessCount(); ++i) names += (names.empty() ? "" : ", ") + session.harnessFile(i).stem().string();
        return core::fail(core::ErrorCode::NotFound, "no harness \"" + o.harness + "\" in " + o.input.string() + ": the harnesses are " + names);
    }
    if (toFile && which.size() > 1)
        return core::fail(core::ErrorCode::InvalidFormat,
                          "the project has " + std::to_string(which.size()) +
                              " harnesses: give a folder as output, or choose one harness with --harness");

    QStringList files;
    for (const int i : which) {
        // As the application does on open (R3D-11): free segment lengths from the 3D paths, in memory only.
        if (core::HarnessDocument* doc = session.harness(i)) route3d::updateLengthsFrom3d(*doc, &session.library());
        const fs::path target = toFile ? o.out : o.out / (session.harnessFile(i).stem().wstring() + L"." + fs::path(format).wstring());
        auto r = exportSessionSheets(session, i, format, target, o.sheets, o.size, o.dpi);
        if (!r) return std::unexpected(r.error());
        files << *r;
    }
    return files;
}

// ---- AI-07 renderers ----------------------------------------------------------------------------------------------

namespace {

core::Result<QPageSize> sizeOf(const std::string& name) {
    auto s = sheetSizeByName(name);
    if (!s) return core::fail(core::ErrorCode::InvalidFormat, "unknown sheet size \"" + name + "\": use " + sheetSizeNames());
    return *s;
}

std::string pngBytes(const QImage& img) {
    QByteArray bytes;
    QBuffer buf(&bytes);
    buf.open(QIODevice::WriteOnly);
    img.save(&buf, "PNG");
    return bytes.toStdString();
}

std::vector<std::string> toStd(const QStringList& l) {
    std::vector<std::string> out;
    for (const QString& s : l) out.push_back(QDir::fromNativeSeparators(s).toStdString());
    return out;
}

// The saved files, read in a session of its own for each call.
class FileRenderer final : public mcp::DrawingRenderer {
public:
    FileRenderer(const mcp::FileWorkspace& w, fs::path company, std::function<void()> startQt)
        : m_ws(w), m_company(std::move(company)), m_startQt(std::move(startQt)) {}

    core::Result<std::vector<std::string>> exportSheets(core::HarnessDocument& doc, const Export& e) override {
        auto size = sizeOf(e.size);
        if (!size) return std::unexpected(size.error());
        auto s = open(doc);
        if (!s) return std::unexpected(s.error());
        auto files = exportSessionSheets(*s->session, s->index, e.format, e.out, e.sheets, *size, e.dpi);
        if (!files) return std::unexpected(files.error());
        return toStd(*files);
    }

    core::Result<Sheet> renderSheet(core::HarnessDocument& doc, int sheet, const std::string& sizeName, int dpi) override {
        auto size = sizeOf(sizeName);
        if (!size) return std::unexpected(size.error());
        auto s = open(doc);
        if (!s) return std::unexpected(s.error());
        auto r = renderSessionSheet(*s->session, s->index, sheet, *size, dpi);
        if (!r) return std::unexpected(r.error());
        return Sheet{pngBytes(r->image), std::move(r->titles), {}};
    }

private:
    struct Opened {
        std::unique_ptr<Session> session;
        int index = -1;
    };
    core::Result<Opened> open(const core::HarnessDocument& doc) {
        if (m_startQt) std::exchange(m_startQt, {})();
        const fs::path file = m_ws.fileOf(doc);
        if (file.empty()) return core::fail(core::ErrorCode::NotFound, "the harness is not one of the open files");
        Opened o;
        o.session = std::make_unique<Session>();
        if (!m_company.empty()) o.session->setCompanyLibrary(qpath(m_company));
        if (auto r = o.session->open(m_ws.inputFile()); !r) return std::unexpected(r.error());
        for (int i = 0; i < o.session->harnessCount(); ++i) {
            std::error_code ec;
            if (fs::equivalent(o.session->harnessFile(i), file, ec)) o.index = i;
        }
        if (o.index < 0) return core::fail(core::ErrorCode::NotFound, "the harness file " + file.string() + " is not in the project");
        if (core::HarnessDocument* d = o.session->harness(o.index)) route3d::updateLengthsFrom3d(*d, &o.session->library());
        return o;
    }

    const mcp::FileWorkspace& m_ws;
    fs::path m_company;
    std::function<void()> m_startQt;
};

// The application's open documents.
class SessionRenderer final : public mcp::DrawingRenderer {
public:
    explicit SessionRenderer(Session& s) : m_session(s) {}

    core::Result<std::vector<std::string>> exportSheets(core::HarnessDocument& doc, const Export& e) override {
        auto size = sizeOf(e.size);
        if (!size) return std::unexpected(size.error());
        auto files = exportSessionSheets(m_session, indexOf(doc), e.format, e.out, e.sheets, *size, e.dpi);
        if (!files) return std::unexpected(files.error());
        return toStd(*files);
    }

    core::Result<Sheet> renderSheet(core::HarnessDocument& doc, int sheet, const std::string& sizeName, int dpi) override {
        auto size = sizeOf(sizeName);
        if (!size) return std::unexpected(size.error());
        const bool switched = m_session.current() != &doc;
        auto r = renderSessionSheet(m_session, indexOf(doc), sheet, *size, dpi);
        if (!r) return std::unexpected(r.error());
        return Sheet{pngBytes(r->image), std::move(r->titles),
                     switched ? "lvdHarness now shows this harness (it was not the current one)." : ""};
    }

private:
    int indexOf(const core::HarnessDocument& doc) const {
        for (int i = 0; i < m_session.harnessCount(); ++i)
            if (m_session.harness(i) == &doc) return i;
        return -1;
    }
    Session& m_session;
};

}  // namespace

std::unique_ptr<mcp::DrawingRenderer> fileDrawingRenderer(const mcp::FileWorkspace& workspace, fs::path company, std::function<void()> startQt) {
    return std::make_unique<FileRenderer>(workspace, std::move(company), std::move(startQt));
}

std::unique_ptr<mcp::DrawingRenderer> sessionDrawingRenderer(Session& session) {
    return std::make_unique<SessionRenderer>(session);
}

}  // namespace lvd::app
