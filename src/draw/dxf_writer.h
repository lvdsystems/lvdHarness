// SPDX-License-Identifier: Apache-2.0
#pragma once
// AutoCAD R12 ASCII DXF writer (SPEC DRW-08, FRM-07). Millimetres, y upwards, entities LINE, POLYLINE, CIRCLE and
// TEXT on named layers. Deterministic output with '.' decimals. Text is UTF-8 in and Windows-1252 out (R12 has no
// Unicode): characters outside Latin-1 become '?', control characters become spaces.

#include <string>
#include <utility>
#include <vector>

namespace lvd::draw {

struct Pt {
    double x = 0.0;
    double y = 0.0;
};

class DxfWriter {
public:
    // A layer is declared on first use; `colour` is the AutoCAD colour index (7 = black/white).
    void layer(const std::string& name, int colour = 7);
    void line(const std::string& layer, Pt a, Pt b);
    void polyline(const std::string& layer, const std::vector<Pt>& pts, bool closed);
    void circle(const std::string& layer, Pt centre, double radius);
    // `at` is the left end of the baseline; rotation in degrees, counter-clockwise.
    void text(const std::string& layer, Pt at, double height, const std::string& utf8, double rotationDeg = 0.0);

    std::size_t entityCount() const { return m_count; }
    std::string finish() const;  // the whole file

private:
    void g(int code, const std::string& v);
    void ensure(const std::string& layer);

    std::vector<std::pair<std::string, int>> m_layers;
    std::string m_entities;
    std::size_t m_count = 0;
};

// Number as written in DXF: fixed, at most 4 decimals, no trailing zeros, no "-0".
std::string dxfNumber(double v);
// UTF-8 to Windows-1252 bytes as R12 expects (see above).
std::string toCp1252(const std::string& utf8);

}  // namespace lvd::draw
