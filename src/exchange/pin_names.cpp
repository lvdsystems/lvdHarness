// SPDX-License-Identifier: Apache-2.0
#include "exchange/pin_names.h"

#include <algorithm>
#include <cctype>
#include <map>

namespace lvd::exchange {

namespace {

std::string trim(std::string_view s) {
    std::size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return std::string(s.substr(a, b - a));
}

std::string upper(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return out;
}

// A cavity as written in a spreadsheet: trimmed, and "12.0" (a number cell) as "12".
std::string cavityText(std::string_view s) {
    std::string t = trim(s);
    if (const auto dot = t.find('.'); dot != std::string::npos && dot > 0 &&
                                      std::all_of(t.begin(), t.begin() + static_cast<std::ptrdiff_t>(dot), [](char c) { return std::isdigit(static_cast<unsigned char>(c)); }) &&
                                      std::all_of(t.begin() + static_cast<std::ptrdiff_t>(dot) + 1, t.end(), [](char c) { return c == '0'; }))
        t.resize(dot);
    return t;
}

const std::string& cell(const std::vector<std::string>& row, int col) {
    static const std::string empty;
    return col >= 0 && static_cast<std::size_t>(col) < row.size() ? row[static_cast<std::size_t>(col)] : empty;
}

bool isDefault(const core::CavityUse& u) {
    return u.contact.empty() && u.treatment == core::CavityTreatment::Wired && u.notes.empty() && u.name.empty() &&
           u.direction == core::PinDirection::Passive;
}

}  // namespace

std::optional<core::PinDirection> parsePinDirection(std::string_view text) {
    std::string t = upper(trim(text));
    std::erase_if(t, [](char c) { return c == ' ' || c == '_' || c == '-'; });
    if (t.empty() || t == "P" || t == "PASSIVE" || t == "PAS" || t == "PWR" || t == "POWER" || t == "GND" || t == "NC")
        return core::PinDirection::Passive;
    if (t == "IN" || t == "I" || t == "INPUT") return core::PinDirection::In;
    if (t == "OUT" || t == "O" || t == "OUTPUT") return core::PinDirection::Out;
    if (t == "INOUT" || t == "I/O" || t == "IO" || t == "IN/OUT" || t == "BIDIR" || t == "BIDIRECTIONAL" || t == "B")
        return core::PinDirection::InOut;
    return std::nullopt;
}

std::string_view pinDirectionName(core::PinDirection d) {
    switch (d) {
        case core::PinDirection::In: return "in";
        case core::PinDirection::Out: return "out";
        case core::PinDirection::InOut: return "inout";
        case core::PinDirection::Passive: break;
    }
    return "passive";
}

PinColumns guessPinColumns(const std::vector<std::vector<std::string>>& rows) {
    PinColumns c;
    auto has = [](const std::string& h, std::initializer_list<const char*> words) {
        for (const char* w : words)
            if (h == w || h.starts_with(std::string(w) + " ") || h.ends_with(" " + std::string(w))) return true;
        return false;
    };
    // The first of the first 10 rows that names a cavity column is the header.
    for (std::size_t r = 0; r < rows.size() && r < 10 && c.headerRow < 0; ++r) {
        PinColumns g;
        for (std::size_t col = 0; col < rows[r].size(); ++col) {
            const std::string h = upper(trim(rows[r][col]));
            const int ci = static_cast<int>(col);
            // Direction words exactly, then names ("Pin Name" is a name), then cavities.
            if (g.direction < 0 && (h == "DIR" || h == "DIRECTION" || h == "I/O" || h == "IO" || h == "TYPE" || h == "DIREZIONE" || h == "TIPO"))
                g.direction = ci;
            else if (g.name < 0 && has(h, {"NAME", "SIGNAL", "FUNCTION", "NET", "DESCRIPTION", "SEGNALE", "NOME", "FUNZIONE"}))
                g.name = ci;
            else if (g.cavity < 0 && has(h, {"PIN", "CAVITY", "CONTACT", "POS", "POSITION", "PIN NO", "PIN#", "NR", "CAVITA", "CONTATTO"}))
                g.cavity = ci;
        }
        if (g.cavity >= 0) {
            g.headerRow = static_cast<int>(r);
            c = g;
        }
    }
    if (c.headerRow < 0) {  // no header: the first two columns
        c.cavity = 0;
        c.name = 1;
    }
    return c;
}

PinImport readPinNames(const std::vector<std::vector<std::string>>& rows, const PinColumns& columns, int firstRow,
                       const std::vector<std::string>& cavities) {
    PinImport out;
    std::map<std::string, std::string> known;  // upper-case -> the connector's spelling
    for (const std::string& c : cavities) known.emplace(upper(c), c);
    std::map<std::string, std::size_t> at;  // cavity -> index in out.pins
    for (std::size_t r = static_cast<std::size_t>(std::max(0, firstRow)); r < rows.size(); ++r) {
        std::string cav = cavityText(cell(rows[r], columns.cavity));
        if (cav.empty()) continue;
        if (!known.empty()) {
            const auto it = known.find(upper(cav));
            if (it == known.end()) {
                if (std::find(out.unknownCavities.begin(), out.unknownCavities.end(), cav) == out.unknownCavities.end())
                    out.unknownCavities.push_back(cav);
                continue;
            }
            cav = it->second;
        }
        PinName p;
        p.cavity = cav;
        p.name = trim(cell(rows[r], columns.name));
        if (columns.direction >= 0) {
            const std::string& d = cell(rows[r], columns.direction);
            if (auto dir = parsePinDirection(d)) p.direction = *dir;
            else out.badDirections.push_back("row " + std::to_string(r + 1) + ": " + trim(d));
        }
        if (const auto it = at.find(cav); it != at.end()) out.pins[it->second] = std::move(p);
        else {
            at.emplace(cav, out.pins.size());
            out.pins.push_back(std::move(p));
        }
    }
    return out;
}

std::vector<core::CavityUse> withPinNames(const std::vector<core::CavityUse>& uses, const std::vector<PinName>& pins) {
    std::vector<core::CavityUse> out = uses;
    for (const PinName& p : pins) {
        auto it = std::find_if(out.begin(), out.end(), [&](const core::CavityUse& u) { return u.cavity == p.cavity; });
        if (it == out.end()) {
            if (p.name.empty() && p.direction == core::PinDirection::Passive) continue;
            core::CavityUse u;
            u.cavity = p.cavity;
            out.push_back(std::move(u));
            it = out.end() - 1;
        }
        it->name = p.name;
        it->direction = p.direction;
    }
    std::erase_if(out, isDefault);
    return out;
}

}  // namespace lvd::exchange
