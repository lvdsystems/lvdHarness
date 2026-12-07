// SPDX-License-Identifier: Apache-2.0
#pragma once
// Screen colours for wire colour codes ("RD", "WH/BU" = white with blue stripe). IEC 60757 codes plus the
// common English abbreviations.

#include <QColor>
#include <QRegularExpression>
#include <QString>
#include <QStringList>
#include <QtGlobal>

#include <array>

namespace lvd::app {

// The standard colours offered by the colour picker (NET-05): IEC 60757 code, English name (translated in the
// UI) and the MIL-STD-681 digit used in MIL wire part numbers (M22759/16-20-96 = white with blue stripe), -1 if none.
struct ColorCode {
    const char* code;
    const char* name;
    int digit;
};
inline constexpr std::array<ColorCode, 12> kStandardColors{{
    {"BK", QT_TRANSLATE_NOOP("WireColors", "black"), 0},
    {"BN", QT_TRANSLATE_NOOP("WireColors", "brown"), 1},
    {"RD", QT_TRANSLATE_NOOP("WireColors", "red"), 2},
    {"OG", QT_TRANSLATE_NOOP("WireColors", "orange"), 3},
    {"YE", QT_TRANSLATE_NOOP("WireColors", "yellow"), 4},
    {"GN", QT_TRANSLATE_NOOP("WireColors", "green"), 5},
    {"BU", QT_TRANSLATE_NOOP("WireColors", "blue"), 6},
    {"VT", QT_TRANSLATE_NOOP("WireColors", "violet"), 7},
    {"GY", QT_TRANSLATE_NOOP("WireColors", "grey"), 8},
    {"WH", QT_TRANSLATE_NOOP("WireColors", "white"), 9},
    {"PK", QT_TRANSLATE_NOOP("WireColors", "pink"), -1},
    {"TQ", QT_TRANSLATE_NOOP("WireColors", "turquoise"), -1},
}};

// IEC 60757 code for one token: the code itself, a three-letter English abbreviation (BLK, RED...) or a
// MIL-STD-681 digit. Empty when unknown.
inline QString iecCode(const QString& token) {
    static const char* const kAliases[][2] = {{"BLK", "BK"}, {"BRN", "BN"}, {"RED", "RD"}, {"ORN", "OG"},
                                              {"YEL", "YE"}, {"GRN", "GN"}, {"BLU", "BU"}, {"VIO", "VT"},
                                              {"GRY", "GY"}, {"WHT", "WH"}, {"PNK", "PK"}};
    const QString t = token.trimmed().toUpper();
    if (t == "GNYE") return t;
    for (const ColorCode& c : kStandardColors) {
        if (t == QLatin1String(c.code)) return t;
        if (t.size() == 1 && c.digit >= 0 && t[0] == QChar('0' + c.digit)) return QString::fromLatin1(c.code);
    }
    for (const auto& a : kAliases)
        if (t == QLatin1String(a[0])) return QString::fromLatin1(a[1]);
    return {};
}

// Canonical colour text from what the user typed: "wh-bu", "WH BU", "whbu", "9/6" and "96" all give "WH/BU".
// Unknown words are kept, upper-cased, so a company-specific code still works.
inline QString normalizeColorCode(const QString& text) {
    const QString t = text.trimmed().toUpper();
    if (t.isEmpty()) return {};
    QStringList tokens = t.split(QRegularExpression("[/\\-,.;:+_\\s]+"), Qt::SkipEmptyParts);
    if (tokens.size() == 1) {
        const QString one = tokens[0];  // a copy: tokens is rebuilt below
        static const QRegularExpression digits("^[0-9]{2,3}$");
        if (digits.match(one).hasMatch()) {  // MIL digits written together: 96 = WH/BU
            tokens.clear();
            for (QChar ch : one) tokens << QString(ch);
        } else if (iecCode(one).isEmpty() && (one.size() == 4 || one.size() == 6)) {  // WHBU, WHBURD
            QStringList pairs;
            for (qsizetype i = 0; i < one.size(); i += 2) pairs << one.mid(i, 2);
            bool all = true;
            for (const QString& p : pairs) all = all && !iecCode(p).isEmpty();
            if (all) tokens = pairs;
        }
    }
    for (QString& tok : tokens)
        if (const QString c = iecCode(tok); !c.isEmpty()) tok = c;
    return tokens.join('/');
}

// Colour of one code; invalid QColor when unknown.
inline QColor colorOfCode(const QString& code) {
    const QString c = code.trimmed().toUpper();
    if (c == "BK" || c == "BLK") return QColor(0x20, 0x20, 0x20);
    if (c == "BN" || c == "BRN") return QColor(0x8b, 0x45, 0x13);
    if (c == "RD" || c == "RED") return QColor(0xd1, 0x24, 0x2f);
    if (c == "OG" || c == "ORN") return QColor(0xf0, 0x80, 0x10);
    if (c == "YE" || c == "YEL") return QColor(0xd4, 0xb0, 0x00);
    if (c == "GN" || c == "GRN") return QColor(0x1a, 0x8f, 0x3c);
    if (c == "BU" || c == "BLU") return QColor(0x1f, 0x6f, 0xeb);
    if (c == "VT" || c == "VIO") return QColor(0x80, 0x3f, 0xc0);
    if (c == "GY" || c == "GRY") return QColor(0x8b, 0x94, 0x9e);
    if (c == "WH" || c == "WHT") return QColor(0xc8, 0xc8, 0xc8);  // visible on a white sheet
    if (c == "PK" || c == "PNK") return QColor(0xe8, 0x7e, 0xa1);
    if (c == "TQ") return QColor(0x30, 0xb0, 0xb0);
    if (c == "GNYE") return QColor(0x1a, 0x8f, 0x3c);
    return {};
}

struct WireColors {
    QColor base;
    QColor stripe;  // invalid when plain
};

inline WireColors wireColors(const QString& text, const QColor& fallback) {
    const QStringList parts = text.split('/', Qt::SkipEmptyParts);
    WireColors w{fallback, {}};
    if (!parts.isEmpty()) {
        const QColor b = colorOfCode(parts[0]);
        if (b.isValid()) w.base = b;
    }
    if (parts.size() > 1) w.stripe = colorOfCode(parts[1]);
    return w;
}

}  // namespace lvd::app
