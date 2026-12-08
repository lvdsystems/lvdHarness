// SPDX-License-Identifier: Apache-2.0
#pragma once
// Drawing tools of the MCP server (SPEC AI-07): export the drawing sheets (DRW-11) and show one sheet as an image,
// so the agent sees what it made. Painting needs Qt, so the host gives a DrawingRenderer (the command line one works
// on the saved files, the application one on its open documents); this module stays Qt-free.

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include "core/document.h"
#include "core/error.h"
#include "mcp/harness_tools.h"
#include "mcp/server.h"

namespace lvd::mcp {

class DrawingRenderer {
public:
    virtual ~DrawingRenderer() = default;

    struct Export {
        std::string format = "pdf";  // pdf, svg, dxf, png
        std::filesystem::path out;   // absolute; svg, dxf and png get "-<sheet>" added
        std::vector<int> sheets;     // from 1; empty: all
        std::string size = "A3";     // a sheet size name (A4..A0, Letter, Tabloid, ANSI-C..E)
        int dpi = 150;
    };
    // Writes the sheets of `doc`; the files written.
    virtual core::Result<std::vector<std::string>> exportSheets(core::HarnessDocument& doc, const Export& request) = 0;

    struct Sheet {
        std::string png;                  // the image
        std::vector<std::string> titles;  // every sheet of the set, in order ("wiring diagram", "assembly"...)
        std::string note;                 // anything the agent should know (e.g. the application switched harness)
    };
    virtual core::Result<Sheet> renderSheet(core::HarnessDocument& doc, int sheet, const std::string& size, int dpi) = 0;
};

// Registers export_drawing and render_preview. Files are written only inside the folder `outputRoot` gives at the
// call (the project folder; empty: no export): the agent gives a relative path. Workspace and renderer must outlive
// the server.
void addDrawingTools(Server& server, Workspace& workspace, DrawingRenderer& renderer, std::function<std::filesystem::path()> outputRoot);

}  // namespace lvd::mcp
