// SPDX-License-Identifier: Apache-2.0
#pragma once
// Units of the project for what people read (PRJ-10): lengths in mm or inches, wire sizes in AWG or mm². Files and
// machine data (peg drilling list) keep millimetres and AWG; tables, drawings, BOM and wire list exports follow the
// project. Standard library only.

#include <cmath>
#include <string>

#include "core/harness.h"

namespace lvd::core {

// Cross-section of an AWG gauge (ASTM B258: d = 0.127 mm x 92^((36 - AWG) / 39)), and the nearest whole gauge
// (-3 = 4/0 .. 40) to a cross-section.
inline double awgToMm2(double awg) {
    const double d = 0.127 * std::pow(92.0, (36.0 - awg) / 39.0);
    return 3.14159265358979323846 * d * d / 4.0;
}
inline double mm2ToAwg(double mm2) {
    if (!(mm2 > 0)) return 40;
    const double d = std::sqrt(4.0 * mm2 / 3.14159265358979323846);
    const double awg = 36.0 - 39.0 * std::log(d / 0.127) / std::log(92.0);
    return std::fmax(-3.0, std::fmin(40.0, std::round(awg)));
}

struct Units {
    bool inches = false;  // lengths in inches (BOM lengths in feet)
    bool mm2 = false;     // wire sizes in mm²

    static Units of(const ProjectSettings& s) { return {s.lengthUnit == "in", s.gaugeDisplay == "mm2"}; }

    const char* lengthUnit() const { return inches ? "in" : "mm"; }
    // A length in mm in the display unit: inches to 0.01, millimetres as they are.
    double length(double mm) const { return inches ? std::round(mm / 25.4 * 100.0) / 100.0 : mm; }
    int lengthDecimals() const { return inches ? 2 : -1; }  // for table::Cell::num
    // Column title of a wire size and its value: AWG, or the cross-section of that gauge to 0.01 mm².
    const char* gaugeTitle() const { return mm2 ? "Size (mm\xC2\xB2)" : "AWG"; }
    double gauge(double awg) const { return mm2 ? std::round(awgToMm2(awg) * 100.0) / 100.0 : awg; }
    int gaugeDecimals() const { return mm2 ? 2 : -1; }
    // "Length (in)", "Cut length (mm)"...
    std::string titled(const std::string& name) const { return name + " (" + lengthUnit() + ")"; }
};

}  // namespace lvd::core
