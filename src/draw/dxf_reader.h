// SPDX-License-Identifier: Apache-2.0
#pragma once
// DXF reader (ASCII DXF, any version from R12): the 2D geometry of a drawing, for a company title block imported as
// a sheet template (DRW-01). Read: LINE, LWPOLYLINE, POLYLINE/VERTEX, CIRCLE, ARC, TEXT, MTEXT (plain text, with
// its line breaks) and INSERT of blocks (nested up to 8 levels, scale and rotation). Coordinates are converted to
// millimetres from $INSUNITS (inches, feet, cm, m; unitless = mm), y up as in the file. Hatches, dimensions,
// images and 3D entities are skipped. Every input is hostile (IO-07): sizes and counts are bounded, and a binary
// DXF or a DWG file is refused with a message.

#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "core/error.h"

namespace lvd::draw {

struct DxfPoint {
    double x = 0.0, y = 0.0;
};

struct DxfPolyline {
    std::vector<DxfPoint> points;
    bool closed = false;
};

struct DxfArc {
    DxfPoint centre;
    double radius = 0.0;
    double startDeg = 0.0, endDeg = 360.0;  // counter-clockwise from start to end; a circle is 0..360
};

struct DxfText {
    DxfPoint at;           // insertion point (alignment point when aligned)
    double height = 2.5;   // mm
    double rotationDeg = 0.0;
    std::string text;      // UTF-8; lines separated by '\n'
    int hAlign = 0;        // 0 left, 1 centre, 2 right
    int vAlign = 0;        // 0 baseline, 1 bottom, 2 middle, 3 top
};

struct DxfDrawing {
    std::vector<DxfPolyline> lines;  // lines and polylines (a line is a 2-point polyline)
    std::vector<DxfArc> arcs;        // arcs and circles
    std::vector<DxfText> texts;
    DxfPoint min{1e300, 1e300}, max{-1e300, -1e300};  // extent of everything read
    std::size_t skipped = 0;                          // entities of kinds not read

    bool empty() const { return lines.empty() && arcs.empty() && texts.empty(); }
    double width() const { return empty() ? 0.0 : max.x - min.x; }
    double height() const { return empty() ? 0.0 : max.y - min.y; }
};

// Parses DXF text (at most 32 MiB, 500 000 entities after block expansion).
core::Result<DxfDrawing> readDxf(std::string_view text);
core::Result<DxfDrawing> readDxfFile(const std::filesystem::path& file);

}  // namespace lvd::draw
