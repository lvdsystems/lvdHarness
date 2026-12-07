// SPDX-License-Identifier: Apache-2.0
#include "app/units.h"

#include <QLocale>
#include <QRegularExpression>

#include <cmath>

#include "app/session.h"
#include "core/units.h"
#include "lib/library.h"

namespace lvd::app {

namespace {

std::optional<double> number(QString t) {
    t = t.trimmed();
    if (t.isEmpty()) return std::nullopt;
    bool ok = false;
    double v = QLocale().toDouble(t, &ok);
    if (!ok) v = QLocale::c().toDouble(t, &ok);
    if (!ok || !std::isfinite(v)) return std::nullopt;
    return v;
}

}  // namespace

double awgToMm2(double awg) {
    return core::awgToMm2(awg);
}

double mm2ToAwg(double mm2) {
    return core::mm2ToAwg(mm2);
}

DisplayUnits DisplayUnits::of(const Session& session) {
    DisplayUnits u;
    if (const core::Project* p = session.project()) {
        u.inches = p->settings.lengthUnit == "in";
        u.mm2 = p->settings.gaugeDisplay == "mm2";
    }
    return u;
}

core::Units DisplayUnits::coreUnits(const Session& session) {
    const DisplayUnits u = of(session);
    return {u.inches, u.mm2};
}

QString DisplayUnits::length(double mm) const {
    if (inches) return QLocale().toString(mm / 25.4, 'f', 2);
    return QLocale().toString(mm, 'g', 12);
}

std::optional<double> DisplayUnits::parseLength(const QString& text) const {
    QString t = text.trimmed();
    bool in = inches;
    static const QRegularExpression suffix(R"(\s*(mm|in|")\s*$)", QRegularExpression::CaseInsensitiveOption);
    if (const auto m = suffix.match(t); m.hasMatch()) {
        in = m.captured(1).toLower() != "mm";
        t.chop(m.capturedLength(0));
    }
    const auto v = number(t);
    if (!v) return std::nullopt;
    const double mm = in ? *v * 25.4 : *v;
    if (mm < 0 || mm >= 1e7) return std::nullopt;
    return mm;
}

QString DisplayUnits::gauge(double awg) const {
    if (mm2) return QLocale().toString(awgToMm2(awg), 'f', 2);
    const double r = std::round(awg);
    if (std::fabs(awg - r) < 1e-9 && r <= 0) return QString("%1/0").arg(static_cast<int>(1 - r));
    return QLocale().toString(awg, 'g', 4);
}

std::optional<double> DisplayUnits::parseGauge(const QString& text) const {
    QString t = text.trimmed();
    static const QRegularExpression awgSuffix(R"(\s*awg\s*$)", QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression mm2Suffix(R"(\s*(mm2|mm²|mmq)\s*$)", QRegularExpression::CaseInsensitiveOption);
    bool asAwg = !mm2;
    if (const auto m = awgSuffix.match(t); m.hasMatch()) {
        asAwg = true;
        t.chop(m.capturedLength(0));
    } else if (const auto m2 = mm2Suffix.match(t); m2.hasMatch()) {
        asAwg = false;
        t.chop(m2.capturedLength(0));
    }
    if (t.contains('/')) asAwg = true;  // 1/0 .. 4/0
    if (asAwg) return lib::parseAwg(t.toStdString());
    const auto v = number(t);
    if (!v || *v <= 0 || *v > 1000) return std::nullopt;
    return mm2ToAwg(*v);
}

}  // namespace lvd::app
