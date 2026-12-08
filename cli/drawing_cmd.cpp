// SPDX-License-Identifier: Apache-2.0
#include "drawing_cmd.h"

#include <QApplication>
#include <QDir>

#include <charconv>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <optional>
#include <vector>

#include "app/drawing_export.h"
#include "mcp/drawing_tools.h"
#include "mcp/harness_tools.h"

namespace {

constexpr int kOk = 0, kFailed = 1, kUsage = 2;

bool toInt(std::string_view s, int& out) {
    const auto r = std::from_chars(s.data(), s.data() + s.size(), out);
    return r.ec == std::errc() && r.ptr == s.data() + s.size();
}

// "1,3-4" -> {1, 3, 4}; nullopt with a message for anything else (IO-07: no crash on a bad argument).
std::optional<std::vector<int>> parseSheets(const std::string& text) {
    std::vector<int> out;
    if (text.empty()) return out;
    std::size_t start = 0;
    while (start <= text.size()) {
        const std::size_t comma = text.find(',', start);
        const std::string_view part = std::string_view(text).substr(start, comma == std::string::npos ? std::string::npos : comma - start);
        const std::size_t dash = part.find('-');
        int a = 0, b = 0;
        if (dash == std::string_view::npos) {
            if (!toInt(part, a)) return std::nullopt;
            b = a;
        } else if (!toInt(part.substr(0, dash), a) || !toInt(part.substr(dash + 1), b)) {
            return std::nullopt;
        }
        if (a < 1 || b < a || b - a > 1000) return std::nullopt;
        for (int i = a; i <= b; ++i) out.push_back(i);
        if (comma == std::string::npos) break;
        start = comma + 1;
    }
    return out;
}

// Qt needs a platform plugin even to paint into files. Without a display (Linux server, CI) the offscreen one;
// on Windows the native one works without showing anything and has the system fonts.
std::unique_ptr<QApplication> startQt(int argc, char** argv) {
#if !defined(_WIN32)
    if (!std::getenv("QT_QPA_PLATFORM") && !std::getenv("DISPLAY") && !std::getenv("WAYLAND_DISPLAY")) qputenv("QT_QPA_PLATFORM", "offscreen");
#endif
    static int qargc = 1;
    static char* qargv[] = {argc > 0 ? argv[0] : const_cast<char*>("lvdharness-cli"), nullptr};
    return std::make_unique<QApplication>(qargc, qargv);
}

std::unique_ptr<QApplication> g_app;
std::unique_ptr<lvd::mcp::DrawingRenderer> g_renderer;

}  // namespace

int runDrawing(const DrawingArgs& a, int argc, char** argv) {
    lvd::app::DrawingExportOptions o;
    o.input = std::filesystem::path(a.input);
    o.out = std::filesystem::path(a.out);
    o.format = a.format;
    o.harness = a.harness;
    if (!a.company.empty()) o.company = std::filesystem::path(a.company);
    if (a.out.empty()) {
        std::cout << "error: --out <file or folder> is required\n";
        return kUsage;
    }
    auto sheets = parseSheets(a.sheets);
    if (!sheets) {
        std::cout << "error: --sheet \"" << a.sheets << "\" is not a sheet list: use numbers from 1 and ranges, as 1,3-4\n";
        return kUsage;
    }
    o.sheets = *sheets;
    if (!a.size.empty()) {
        auto size = lvd::app::sheetSizeByName(a.size);
        if (!size) {
            std::cout << "error: unknown sheet size \"" << a.size << "\": use " << lvd::app::sheetSizeNames() << "\n";
            return kUsage;
        }
        o.size = *size;
    }
    if (!a.dpi.empty() && !toInt(a.dpi, o.dpi)) {
        std::cout << "error: --dpi \"" << a.dpi << "\" is not a number: use 20 to 600\n";
        return kUsage;
    }

    const auto app = startQt(argc, argv);
    auto r = lvd::app::exportDrawings(o);
    if (!r) {
        std::cout << "error: " << r.error().message << "\n";
        return kFailed;
    }
    for (const QString& f : *r) std::cout << "wrote " << QDir::fromNativeSeparators(f).toStdString() << "\n";
    return kOk;
}

void addCliDrawingTools(lvd::mcp::Server& server, lvd::mcp::FileWorkspace& workspace, const std::string& company, int argc, char** argv) {
    g_renderer = lvd::app::fileDrawingRenderer(workspace, std::filesystem::path(company), [argc, argv] {
        if (!g_app) g_app = startQt(argc, argv);
    });
    const std::filesystem::path root = std::filesystem::absolute(workspace.inputFile()).parent_path();
    lvd::mcp::addDrawingTools(server, workspace, *g_renderer, [root] { return root; });
}
