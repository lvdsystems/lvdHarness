// SPDX-License-Identifier: Apache-2.0
#pragma once
// `lvdharness-cli drawing` (SPEC DRW-11): the drawing sheets without the application window. Kept apart from
// main.cpp because it is the only command that starts Qt (a QApplication, offscreen where there is no display).

#include <string>

namespace lvd::mcp {
class Server;
class FileWorkspace;
}  // namespace lvd::mcp

struct DrawingArgs {
    std::string input, out, format, sheets, size, dpi, harness, company;
};

// Exit code: 0 written, 1 failed, 2 bad command line.
int runDrawing(const DrawingArgs& args, int argc, char** argv);

// AI-07: export_drawing and render_preview on the files of `lvdharness-cli mcp`; Qt starts at the first call.
void addCliDrawingTools(lvd::mcp::Server& server, lvd::mcp::FileWorkspace& workspace, const std::string& company, int argc, char** argv);
