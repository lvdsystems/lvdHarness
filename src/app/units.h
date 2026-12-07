// SPDX-License-Identifier: Apache-2.0
#pragma once
// Display units (PRJ-10): lengths in millimetres or inches, wire sizes in AWG or mm², from the project settings.
// Files always keep millimetres and AWG; only what the editors show and accept changes.

#include <QString>

#include <optional>

#include "core/units.h"

namespace lvd::app {

class Session;

struct DisplayUnits {
    bool inches = false;  // lengths in inches
    bool mm2 = false;     // wire sizes in mm²

    static DisplayUnits of(const Session& session);  // defaults (mm, AWG) without a project
    // The same for the Qt-free outputs (tables, BOM, formboard).
    static core::Units coreUnits(const Session& session);

    QString lengthUnit() const { return inches ? QStringLiteral("in") : QStringLiteral("mm"); }
    // A length in mm as shown (locale decimals; inches with 2 decimals, mm with up to 12 significant digits).
    QString length(double mm) const;
    // A typed length (locale or '.' decimals, optional unit suffix "mm" or "in" overriding the setting) in mm;
    // nullopt when not a length from 0 to 10 km.
    std::optional<double> parseLength(const QString& text) const;
    // A wire size: AWG text (22, 1/0) or the cross-section of that gauge in mm² (2 decimals).
    QString gauge(double awg) const;
    // A typed wire size in AWG: with mm² shown, a number is a cross-section (the nearest gauge), "22 AWG" or "1/0"
    // still an AWG; otherwise AWG text. nullopt when not a size.
    std::optional<double> parseGauge(const QString& text) const;
};

// The cross-section of an AWG gauge (ASTM B258: d = 0.127 mm x 92^((36 - AWG) / 39)) and the nearest whole gauge
// (-3 = 4/0 .. 40) to a cross-section.
double awgToMm2(double awg);
double mm2ToAwg(double mm2);

}  // namespace lvd::app
