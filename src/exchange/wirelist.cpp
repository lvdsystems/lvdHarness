// SPDX-License-Identifier: Apache-2.0
#include "exchange/wirelist.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <map>

#include "checks/checks.h"
#include "core/naming.h"
#include "core/ops.h"
#include "core/uuid.h"

namespace lvd::exchange {

namespace {

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string trim(const std::string& s) {
    std::size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

bool startsWithAny(const std::string& h, std::initializer_list<const char*> words) {
    for (const char* w : words)
        if (h.rfind(w, 0) == 0) return true;
    return false;
}

// Accepts "450", "450.5" and "450,5".
std::optional<double> parseNumber(std::string s) {
    s = trim(s);
    if (s.empty()) return std::nullopt;
    std::replace(s.begin(), s.end(), ',', '.');
    double v = 0;
    const auto r = std::from_chars(s.data(), s.data() + s.size(), v);
    if (r.ec != std::errc() || r.ptr != s.data() + s.size() || !std::isfinite(v) || v < 0) return std::nullopt;
    return v;
}

const std::string& cell(const std::vector<std::string>& row, int col) {
    static const std::string kEmpty;
    return col >= 0 && static_cast<std::size_t>(col) < row.size() ? row[static_cast<std::size_t>(col)] : kEmpty;
}

}  // namespace

table::Sheet wireListSheet(const core::Harness& h, const lib::Library* library, const core::Units& u) {
    table::Sheet s;
    s.name = "Wire list";
    s.headers = {"Wire", "From", "To", "Part number", u.gaugeTitle(), "Colour", u.titled("Length"), "Signal", "Cable", "Notes"};
    for (const core::Wire& w : h.wires) {
        const core::Cable* cab = core::findById(h.cables, w.cable);
        std::optional<double> awg;
        if (library) awg = checks::wireAwg(h, w, *library);
        const std::string part = !w.part.empty() ? w.part.mpn : (cab ? cab->part.mpn : std::string{});
        s.rows.push_back({table::Cell::of(w.name), table::Cell::of(core::endpointText(h, w.from)),
                          table::Cell::of(core::endpointText(h, w.to)), table::Cell::of(part),
                          awg ? table::Cell::num(u.gauge(*awg), u.gaugeDecimals()) : table::Cell::empty(), table::Cell::of(w.color),
                          w.length > 0 ? table::Cell::num(u.length(w.length), u.lengthDecimals()) : table::Cell::empty(), table::Cell::of(w.signal),
                          table::Cell::of(cab ? cab->name : std::string{}), table::Cell::of(w.notes)});
    }
    return s;
}

ColumnMap guessColumns(const std::vector<std::string>& headers) {
    ColumnMap m;
    for (int i = 0; i < static_cast<int>(headers.size()); ++i) {
        const std::string h = lower(trim(headers[static_cast<std::size_t>(i)]));
        auto take = [&](int& slot) {
            if (slot < 0) slot = i;
        };
        if (startsWithAny(h, {"from", "da", "source", "src", "end a", "side a"})) take(m.from);
        else if (startsWithAny(h, {"to", "a ", "dest", "end b", "side b"}) || h == "a") take(m.to);
        else if (startsWithAny(h, {"wire", "name", "id", "filo", "cavo"})) take(m.name);
        else if (startsWithAny(h, {"part", "p/n", "pn", "codice", "type"})) take(m.part);
        else if (startsWithAny(h, {"colo", "col"})) take(m.color);
        else if (startsWithAny(h, {"len", "lungh", "cut"})) take(m.length);
        else if (startsWithAny(h, {"signal", "segnale", "net", "function"})) take(m.signal);
        else if (startsWithAny(h, {"note", "remark", "comment"})) take(m.notes);
    }
    return m;
}

ImportPlan planImport(const core::Harness& original, const std::vector<std::vector<std::string>>& rows, const ColumnMap& map,
                      const lib::Library* library, const ImportOptions& options) {
    ImportPlan plan;
    if (!map.valid()) {
        plan.errors.push_back({0, "the From and To columns must be assigned"});
        return plan;
    }
    // Work on a copy so that endpoints can refer to connectors created by earlier rows.
    core::Harness h = original;
    auto ensureConnector = [&](const std::string& text, int row) -> bool {
        const auto dot = text.find('.');
        if (dot == std::string::npos) return true;
        const std::string ref = trim(text.substr(0, dot));
        if (ref.empty()) return true;
        for (const core::Connector& c : h.connectors)
            if (c.refdes == ref) return true;
        for (const core::Splice& s : h.splices)
            if (s.name == text) return true;
        for (const core::Component& k : h.components)
            if (k.name == ref) return true;  // "D1.A": a component pin, checked by parseEndpoint
        if (!options.createConnectors) {
            plan.errors.push_back({row, "connector " + ref + " does not exist"});
            return false;
        }
        core::Connector c;
        c.id = core::newUuid();
        c.refdes = ref;
        h.connectors.push_back(c);
        plan.newConnectors.push_back(c);
        return true;
    };

    std::map<std::string, std::size_t> seen;  // wire names in this import
    for (std::size_t r = 0; r < rows.size(); ++r) {
        const auto& row = rows[r];
        const int rn = static_cast<int>(r) + 1;
        if (std::all_of(row.begin(), row.end(), [](const std::string& c) { return trim(c).empty(); })) continue;
        const std::string fromText = trim(cell(row, map.from)), toText = trim(cell(row, map.to));
        if (!ensureConnector(fromText, rn) || !ensureConnector(toText, rn)) continue;
        auto from = core::parseEndpoint(h, fromText);
        auto to = core::parseEndpoint(h, toText);
        if (!from || !to) {
            plan.errors.push_back({rn, (!from ? from.error() : to.error()).message});
            continue;
        }
        std::string name = trim(cell(row, map.name));
        if (!name.empty() && seen.contains(name)) {
            plan.errors.push_back({rn, "wire " + name + " appears twice in the file"});
            continue;
        }
        const core::Wire* existing = nullptr;
        if (!name.empty())
            for (const core::Wire& w : h.wires)
                if (w.name == name) existing = &w;
        core::Wire w = existing ? *existing : core::Wire{};
        w.from = *from;
        w.to = *to;
        if (map.part >= 0) {
            const std::string pn = trim(cell(row, map.part));
            if (pn.empty()) {
                if (w.cable.empty()) w.part = {};
            } else if (pn != w.part.mpn) {
                auto p = library ? library->find(pn) : core::Result<lib::Part>(std::unexpected(core::Error{}));
                w.part = (p ? lib::refOf(*p) : core::PartRef{std::string{}, pn});
            }
        }
        if (map.color >= 0) {
            std::string c = trim(cell(row, map.color));
            for (char& ch : c) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
            w.color = c;
        }
        if (map.length >= 0) {
            const std::string t = trim(cell(row, map.length));
            if (t.empty()) {
                w.length = 0;
            } else if (auto v = parseNumber(t)) {
                w.length = *v * options.lengthFactor;
            } else {
                plan.errors.push_back({rn, "length \"" + t + "\" is not a number"});
                continue;
            }
        }
        if (map.signal >= 0) w.signal = trim(cell(row, map.signal));
        if (map.notes >= 0) w.notes = trim(cell(row, map.notes));
        if (existing) {
            seen[name] = r;
            if (w == *existing) ++plan.unchanged;
            else plan.changed.emplace_back(*existing, w);
        } else {
            w.id = core::newUuid();
            if (name.empty()) name = core::ops::nextName(h, core::EntityKind::Wire, "W");
            w.name = name;
            seen[name] = r;
            h.wires.push_back(w);  // later rows see the name as taken
            plan.added.push_back(w);
        }
    }
    return plan;
}

void applyImport(core::HarnessDocument& doc, const ImportPlan& plan) {
    if (plan.empty()) return;
    core::CommandList cmds;
    for (const core::Connector& c : plan.newConnectors) cmds.push_back(core::makeAdd(c));
    for (const auto& [before, after] : plan.changed) cmds.push_back(core::makeUpdate(after));
    for (const core::Wire& w : plan.added) cmds.push_back(core::makeAdd(w));
    doc.execute("Import wire list", std::move(cmds));
}

}  // namespace lvd::exchange
