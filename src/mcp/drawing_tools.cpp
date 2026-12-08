// SPDX-License-Identifier: Apache-2.0
#include "mcp/drawing_tools.h"

#include <cctype>
#include <cmath>
#include <utility>

namespace lvd::mcp {

namespace fs = std::filesystem;
using core::Json;

namespace {

core::Json harnessArgument() {
    return schemaString("Harness name (title, part number or file name); may be left out when there is only one.");
}

core::Result<core::HarnessDocument*> documentOf(Workspace& w, const Json& a) {
    auto name = optString(a, "harness");
    if (!name) return std::unexpected(name.error());
    return w.document(name->value_or(""));
}

// A number argument that must be a whole number in [lo, hi]; `fallback` when absent.
core::Result<int> intArg(const Json& a, std::string_view key, int fallback, int lo, int hi) {
    auto v = optNumber(a, key);
    if (!v) return std::unexpected(v.error());
    if (!*v) return fallback;
    const double d = **v;
    if (d != std::floor(d) || d < lo || d > hi)
        return core::fail(core::ErrorCode::InvalidFormat,
                          "argument \"" + std::string(key) + "\" must be a whole number from " + std::to_string(lo) + " to " + std::to_string(hi));
    return static_cast<int>(d);
}

// The output path: relative, inside the project folder, no "..", no drive or root (the agent writes only there).
core::Result<fs::path> outputPath(const fs::path& root, const std::string& out) {
    const fs::path rel = fs::path(out).lexically_normal();
    if (out.empty() || rel.empty()) return core::fail(core::ErrorCode::InvalidFormat, "argument \"out\" is required, e.g. \"output/W1.pdf\"");
    if (rel.is_absolute() || rel.has_root_name() || rel.has_root_directory())
        return core::fail(core::ErrorCode::InvalidFormat,
                          "argument \"out\" must be a path relative to the project folder, e.g. \"output/W1.pdf\"; got " + out);
    for (const fs::path& part : rel)
        if (part == "..")
            return core::fail(core::ErrorCode::InvalidFormat, "argument \"out\" must stay inside the project folder (no \"..\"); got " + out);
    return root / rel;
}

}  // namespace

void addDrawingTools(Server& server, Workspace& workspace, DrawingRenderer& renderer, std::function<fs::path()> outputRoot) {
    Workspace* w = &workspace;
    DrawingRenderer* r = &renderer;
    const std::function<fs::path()> root = std::move(outputRoot);

    Tool exportTool;
    exportTool.name = "export_drawing";
    exportTool.description =
        "Writes the drawing sheets of a harness, as in the Drawings stage: wiring diagram, wire list, assembly drawing, cut list, "
        "pin-outs. PDF puts every sheet in one file; SVG, DXF and PNG write one file per sheet, named <out>-<sheet>. The file goes "
        "in the project folder.";
    exportTool.inputSchema = schemaObject(
        {{"harness", harnessArgument()},
         {"out", schemaString("Output file relative to the project folder, e.g. output/W1.pdf. Its extension gives the format.")},
         {"sheets", schemaArray("Sheets to write, numbered from 1; all when left out.", schemaNumber("Sheet number."))},
         {"size", schemaString("Sheet size; default A3.", {"A4", "A3", "A2", "A1", "A0", "Letter", "Tabloid", "ANSI-C", "ANSI-D", "ANSI-E"})},
         {"dpi", schemaNumber("PNG resolution, 20 to 600; default 150.")}},
        {"out"});
    exportTool.readOnly = false;  // writes files, never the harness
    exportTool.run = [w, r, root](const Json& a) -> core::Result<std::string> {
        auto doc = documentOf(*w, a);
        if (!doc) return std::unexpected(doc.error());
        auto out = reqString(a, "out");
        if (!out) return std::unexpected(out.error());
        const fs::path folder = root ? root() : fs::path{};
        if (folder.empty()) return core::fail(core::ErrorCode::NotFound, "no project folder to write into: save the project first");
        auto path = outputPath(folder, *out);
        if (!path) return std::unexpected(path.error());
        DrawingRenderer::Export e;
        e.out = *path;
        std::string ext = path->extension().string();
        for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (ext != ".pdf" && ext != ".svg" && ext != ".dxf" && ext != ".png")
            return core::fail(core::ErrorCode::InvalidFormat, "argument \"out\" must end in .pdf, .svg, .dxf or .png; got " + *out);
        e.format = ext.substr(1);
        auto sheets = optArray(a, "sheets", 200);
        if (!sheets) return std::unexpected(sheets.error());
        for (const Json& s : *sheets) {
            if (!s.isNumber() || s.num() != std::floor(s.num()) || s.num() < 1 || s.num() > 10000)
                return core::fail(core::ErrorCode::InvalidFormat, "argument \"sheets\" must list sheet numbers from 1");
            e.sheets.push_back(static_cast<int>(s.num()));
        }
        auto size = optString(a, "size");
        if (!size) return std::unexpected(size.error());
        if (*size) e.size = **size;
        auto dpi = intArg(a, "dpi", 150, 20, 600);
        if (!dpi) return std::unexpected(dpi.error());
        e.dpi = *dpi;
        auto files = r->exportSheets(**doc, e);
        if (!files) return std::unexpected(files.error());
        std::string text = "Wrote " + std::to_string(files->size()) + " file(s):";
        for (const std::string& f : *files) text += "\n" + f;
        return text;
    };
    server.addTool(std::move(exportTool));

    Tool preview;
    preview.name = "render_preview";
    preview.description =
        "Shows one drawing sheet of a harness as a PNG image, to check the result: sheet 1 is the wiring diagram (the netlist); the "
        "list of sheets is given with the image (the assembly sheet shows the harness layout with lengths, coverings and BOM).";
    preview.inputSchema = schemaObject({{"harness", harnessArgument()},
                                        {"sheet", schemaNumber("Sheet number from 1; default 1.")},
                                        {"size", schemaString("Sheet size; default A3.", {"A4", "A3", "A2", "A1", "A0", "Letter", "Tabloid",
                                                                                          "ANSI-C", "ANSI-D", "ANSI-E"})},
                                        {"dpi", schemaNumber("Resolution, 30 to 200; default 100 (an A3 sheet is then 1654 x 1169 pixels).")}});
    preview.readOnly = true;
    preview.runReply = [w, r](const Json& a) -> core::Result<ToolReply> {
        auto doc = documentOf(*w, a);
        if (!doc) return std::unexpected(doc.error());
        auto sheet = intArg(a, "sheet", 1, 1, 10000);
        if (!sheet) return std::unexpected(sheet.error());
        auto dpi = intArg(a, "dpi", 100, 30, 200);
        if (!dpi) return std::unexpected(dpi.error());
        auto size = optString(a, "size");
        if (!size) return std::unexpected(size.error());
        auto img = r->renderSheet(**doc, *sheet, size->value_or("A3"), *dpi);
        if (!img) return std::unexpected(img.error());
        ToolReply reply;
        reply.text = "Sheet " + std::to_string(*sheet) + " of " + std::to_string(img->titles.size()) + ". Sheets:";
        for (std::size_t i = 0; i < img->titles.size(); ++i) reply.text += " " + std::to_string(i + 1) + " " + img->titles[i] + (i + 1 < img->titles.size() ? "," : ".");
        if (!img->note.empty()) reply.text += " " + img->note;
        reply.images.push_back({"image/png", std::move(img->png)});
        return reply;
    };
    server.addTool(std::move(preview));
}

}  // namespace lvd::mcp
