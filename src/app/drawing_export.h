// SPDX-License-Identifier: Apache-2.0
#pragma once
// Drawing sheets without the application window (SPEC DRW-11, AI-07): opens a harness or a project in its own
// session, builds the netlist scene and paints the same sheets as the Drawings stage. Needs a QApplication (the
// command line creates one, on the "offscreen" platform where there is no display).

#include <QImage>
#include <QPageSize>
#include <QString>
#include <QStringList>

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "core/error.h"
#include "mcp/drawing_tools.h"

namespace lvd::mcp {
class FileWorkspace;
}

namespace lvd::app {

class Session;

struct DrawingExportOptions {
    std::filesystem::path input;  // .lvdhp or .lvdhw
    // A file with the extension .pdf, .svg, .dxf or .png when one harness is exported (svg, dxf and png get "-<sheet>"
    // added); otherwise a folder (created), with one "<harness file name>.<format>" set per harness.
    std::filesystem::path out;
    std::string format;       // "pdf", "svg", "dxf" or "png"; empty: from the extension of `out`, else pdf
    std::vector<int> sheets;  // numbered from 1; empty: all
    QPageSize size{QPageSize::A3};
    int dpi = 150;                 // png only
    std::string harness;           // project: only the harness with this file name (without extension) or part number
    std::filesystem::path company; // company library folder (else $LVDHARNESS_COMPANY_LIBRARY)
};

// The files written, in order.
core::Result<QStringList> exportDrawings(const DrawingExportOptions& options);

// The sheets of harness `index` of `session` (made current) in `format` ("pdf", "svg", "dxf", "png") to `out`.
core::Result<QStringList> exportSessionSheets(Session& session, int index, const std::string& format, const std::filesystem::path& out,
                                              const std::vector<int>& sheets, const QPageSize& size, int dpi);
// One sheet (from 1) of harness `index` as an image, with the titles of every sheet of the set.
struct RenderedSheet {
    QImage image;
    std::vector<std::string> titles;
};
core::Result<RenderedSheet> renderSessionSheet(Session& session, int index, int sheet, const QPageSize& size, int dpi);

// A sheet size by name: A4..A0, Letter, Tabloid, ANSI-C, ANSI-D, ANSI-E (case ignored; "ANSI-A"/"ANSI-B" are Letter and
// Tabloid). nullopt for an unknown name.
std::optional<QPageSize> sheetSizeByName(const std::string& name);
// The names accepted by sheetSizeByName, for messages.
std::string sheetSizeNames();

// AI-07 renderers. On the files of `lvdharness-cli mcp` (saved after every change): each call reads them in a session
// of its own. `startQt` runs before the first painting (the command line creates its QApplication there).
std::unique_ptr<mcp::DrawingRenderer> fileDrawingRenderer(const mcp::FileWorkspace& workspace, std::filesystem::path company,
                                                          std::function<void()> startQt = {});
// On the documents open in the application (AI-06), unsaved changes included. A harness that is not the current one
// becomes current, as if the user had picked it.
std::unique_ptr<mcp::DrawingRenderer> sessionDrawingRenderer(Session& session);

}  // namespace lvd::app
