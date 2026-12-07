// SPDX-License-Identifier: Apache-2.0
#include "exchange/connection_list.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <set>

#include "checks/checks.h"
#include "core/naming.h"

namespace lvd::exchange {

namespace {

using table::Cell;
using table::CellStyle;
using Align = CellStyle::Align;
using Border = CellStyle::Border;

const CellStyle kBox{.border = Border::All};
const CellStyle kBoxCentre{.border = Border::All, .align = Align::Center};
const CellStyle kHead{.bold = true, .border = Border::All, .align = Align::Center};
const CellStyle kLabel{.bold = true, .fill = 0xD9D9D9, .border = Border::All, .align = Align::Left};
const CellStyle kValue{.size = 9, .border = Border::All, .align = Align::Left};
const CellStyle kPin{.bold = true, .size = 10, .fill = 0xDDEBF7, .border = Border::All, .align = Align::Center};
const CellStyle kNet{.fill = 0xDDEBF7, .border = Border::All, .align = Align::Center};

Cell text(const std::string& s, const CellStyle& st = {}) {
    return Cell::of(s).styled(st);
}

// A row of `n` cells with style `st` (borders on the empty ones too).
std::vector<Cell> boxed(std::size_t n, const CellStyle& st) {
    return std::vector<Cell>(n, Cell::empty().styled(st));
}

std::string gaugeText(double awg, const core::Units& u) {
    if (u.mm2) {
        const double mm2 = u.gauge(awg);
        std::string s = std::to_string(mm2);
        s.erase(s.find_last_not_of('0') + 1);
        if (!s.empty() && s.back() == '.') s.pop_back();
        return s + " mm\xC2\xB2";
    }
    const int g = static_cast<int>(std::lround(awg));
    if (g <= 0) return "AWG" + std::to_string(1 - g) + "/0";
    return "AWG" + std::to_string(g);
}

// The text of an end for the list: reference and pin.
struct EndText {
    std::string ref, pin;
    bool connector = false;
};

EndText endText(const core::Harness& h, const core::Endpoint& e) {
    switch (e.kind) {
        case core::Endpoint::Kind::Cavity:
            if (const auto* c = core::findById(h.connectors, e.target)) return {c->refdes, e.cavity, true};
            break;
        case core::Endpoint::Kind::Splice:
            if (const auto* s = core::findById(h.splices, e.target)) return {s->name, "-", false};
            break;
        case core::Endpoint::Kind::Terminal:
            if (const auto* t = core::findById(h.terminals, e.target)) return {t->name, "-", false};
            break;
        case core::Endpoint::Kind::Component:
            if (const auto* k = core::findById(h.components, e.target)) return {k->name, e.cavity, false};
            break;
        case core::Endpoint::Kind::Open: break;
    }
    return {};
}

bool endLess(const EndText& a, const EndText& b) {
    if (a.ref.empty() != b.ref.empty()) return !a.ref.empty();  // an open end goes last
    if (a.connector != b.connector) return a.connector;          // connectors before splices and terminals
    if (a.ref != b.ref) return core::naturalLess(a.ref, b.ref);
    return core::naturalLess(a.pin, b.pin);
}

std::optional<lib::Part> partOf(const lib::Library* library, const core::PartRef& ref) {
    if (!library || ref.empty()) return std::nullopt;
    auto p = library->resolve(ref);
    return p ? std::optional<lib::Part>(*p) : std::nullopt;
}

struct Row {
    EndText from, to;
    std::string wire, type, fromPol, toPol, note, net;
    bool spare = false;
};

}  // namespace

std::vector<table::Sheet> connectionListSheets(const core::Harness& h, const lib::Library* library, const core::Units& u,
                                               const ConnectionListInfo& info, const ConnectionListText& t) {
    const core::HarnessInfo& hi = h.info;

    // ---- HEADER ---------------------------------------------------------------------------------------------------
    table::Sheet head;
    head.name = t.headerSheet;
    head.widths = {3, 21.7, 21.2, 19, 16, 15.5, 17.8};
    auto headRow = [&](std::size_t r) -> std::vector<Cell>& {
        if (head.rows.size() <= r) head.rows.resize(r + 1);
        auto& row = head.rows[r];
        if (row.size() < 7) row.resize(7);
        return row;
    };
    std::string title = info.title;
    if (title.empty()) title = hi.title.empty() ? hi.partNumber : (hi.partNumber.empty() ? hi.title : hi.partNumber + " - " + hi.title);
    headRow(2)[1] = text(title, {.bold = true, .size = 16, .fill = 0xBFBFBF, .border = Border::All, .align = Align::Center});
    headRow(2)[2] = Cell::empty().styled({.border = Border::All});
    headRow(2)[3] = Cell::empty().styled({.border = Border::All});
    head.merges.push_back({2, 1, 2, 3});
    std::string date;
    for (const core::RevisionEntry& e : hi.history)
        if (e.revision == hi.revision && !e.date.empty()) date = e.date;
    if (date.empty() && !hi.history.empty()) date = hi.history.back().date;
    const std::vector<std::pair<std::size_t, std::pair<std::string, std::string>>> fields = {
        {4, {t.documentNameLabel, t.documentName}},
        {5, {t.documentCode, info.documentCode}},
        {7, {t.version, hi.revision}},
        {8, {t.revision, ""}},
        {9, {t.status, hi.status == core::HarnessStatus::Released ? t.released : t.draft}},
        {10, {t.date, date}},
        {11, {t.projectRef, info.projectRef}},
        {13, {t.project, info.project}},
        {14, {t.customer, info.customer}},
        {15, {t.customerRef, info.customerRef}},
    };
    for (const auto& [r, f] : fields) {
        headRow(r)[1] = text(f.first, kLabel);
        headRow(r)[2] = Cell::of(f.second).styled(kValue);
    }
    headRow(17)[1] = text(t.changeHistory, {.bold = true, .size = 14, .fill = 0xBFBFBF, .border = Border::All, .align = Align::Left});
    for (std::size_t c = 2; c < 7; ++c) headRow(17)[c] = Cell::empty().styled({.border = Border::All});
    head.merges.push_back({17, 1, 17, 6});
    const std::vector<std::string> hist = {t.hVersion, t.hRevision, t.hDate, t.hAuthor, t.hApproved, t.hDescription};
    for (std::size_t c = 0; c < hist.size(); ++c) headRow(18)[c + 1] = text(hist[c], kLabel);
    std::size_t r = 19;
    for (const core::RevisionEntry& e : hi.history) {
        auto& row = headRow(r++);
        row[1] = Cell::of(e.revision).styled({.bold = true, .size = 12, .border = Border::All, .align = Align::Left});
        row[2] = Cell::empty().styled({.border = Border::All});
        row[3] = Cell::of(e.date).styled({.bold = true, .size = 12, .border = Border::All, .align = Align::Left});
        row[4] = Cell::of(e.author).styled({.border = Border::All, .align = Align::Left, .wrap = true});
        row[5] = Cell::empty().styled({.border = Border::All});
        row[6] = Cell::of(e.description).styled({.border = Border::All, .align = Align::Left, .wrap = true});
    }
    for (std::size_t extra = 0; extra < 2; ++extra) {  // room for the next revisions, as in the paper form
        auto& row = headRow(r++);
        for (std::size_t c = 1; c < 7; ++c) row[c] = Cell::empty().styled({.border = Border::All});
    }

    // ---- connections ----------------------------------------------------------------------------------------------
    table::Sheet sh;
    sh.name = t.connectionsSheet;
    sh.widths = {6, 9, 14, 8, 7, 7, 3, 7, 8, 7, 35, 18};
    constexpr std::size_t kCols = 12;
    auto add = [&](std::vector<Cell> row) {
        row.resize(kCols);
        sh.rows.push_back(std::move(row));
        return static_cast<int>(sh.rows.size() - 1);
    };
    auto blank = [&] { add({}); };

    // Connector list: connectors, then terminals and splices with a part, then cables with a part.
    add({text(t.connectorList, {.bold = true})});
    {
        std::vector<Cell> hr = boxed(8, kHead);
        hr[0] = Cell::empty();
        hr[1] = text(t.name, kHead);
        hr[2] = text(t.partNumber, kHead);
        hr[4] = text(t.manufacturer, kHead);
        hr[6] = text(t.backshell, kHead);
        const int rr = add(hr);
        for (int c : {2, 4, 6}) sh.merges.push_back({rr, c, rr, c + 1});
    }
    auto listRow = [&](const std::string& name, const core::PartRef& ref, const std::string& backshell) {
        const auto part = partOf(library, ref);
        std::string pn = ref.mpn, manufacturer;
        if (part) {
            if (!part->mpn.empty()) pn = part->mpn;
            manufacturer = part->manufacturer;
        }
        std::vector<Cell> row = boxed(8, kBoxCentre);
        row[0] = Cell::empty();
        row[1] = text(name, kBox);
        row[2] = Cell::of(pn).styled(kBoxCentre);
        row[4] = Cell::of(manufacturer).styled(kBoxCentre);
        row[6] = Cell::of(backshell).styled(kBoxCentre);
        const int rr = add(row);
        for (int c : {2, 4, 6}) sh.merges.push_back({rr, c, rr, c + 1});
    };
    std::vector<const core::Connector*> conns;
    for (const core::Connector& c : h.connectors) conns.push_back(&c);
    std::sort(conns.begin(), conns.end(), [](auto* a, auto* b) { return core::naturalLess(a->refdes, b->refdes); });
    for (const core::Connector* c : conns) {
        std::string backshells;
        for (const core::PartRef& a : c->accessories) {
            const auto p = partOf(library, a);
            if (p && p->kind != lib::PartKind::Backshell) continue;
            if (!backshells.empty()) backshells += ", ";
            backshells += p && !p->mpn.empty() ? p->mpn : a.mpn;
        }
        listRow(c->refdes, c->part, backshells);
    }
    for (const core::Terminal& x : h.terminals)
        if (!x.part.empty()) listRow(x.name, x.part, {});
    for (const core::Splice& x : h.splices)
        if (!x.part.empty()) listRow(x.name, x.part, {});
    for (const core::Cable& x : h.cables)
        if (!x.part.empty() && x.in.empty()) listRow(x.name, x.part, {});
    blank();

    // Notes: one numbered row per line of the harness notes.
    std::vector<std::string> notes;
    {
        std::string line;
        for (char ch : hi.notes + "\n") {
            if (ch == '\n') {
                const auto a = line.find_first_not_of(" \t\r");
                if (a != std::string::npos) notes.push_back(line.substr(a, line.find_last_not_of(" \t\r") - a + 1));
                line.clear();
            } else {
                line += ch;
            }
        }
    }
    if (!notes.empty()) {
        add({text(t.notes, {.bold = true})});
        for (std::size_t i = 0; i < notes.size(); ++i) add({Cell::empty(), Cell::num(static_cast<double>(i + 1)), Cell::of(notes[i])});
        blank();
    }

    // The rows of the list.
    std::vector<Row> rows;
    std::map<core::Id, std::set<std::string>> used;  // connector -> cavities with a wire or a drain
    auto use = [&](const core::Endpoint& e) {
        if (e.kind == core::Endpoint::Kind::Cavity) used[e.target].insert(e.cavity);
    };
    for (const core::Cable& c : h.cables) {
        use(c.shield.a.to);
        use(c.shield.b.to);
    }
    for (const core::Wire& w : h.wires) {
        use(w.from);
        use(w.to);
        Row row;
        row.from = endText(h, w.from);
        row.to = endText(h, w.to);
        // The direction of the wire, except that a connector end comes first and an open end last.
        if ((row.to.connector && !row.from.connector) || (row.from.ref.empty() && !row.to.ref.empty())) std::swap(row.from, row.to);
        row.wire = w.name;
        row.net = w.signal;
        const core::Cable* cab = core::findById(h.cables, w.cable);
        std::optional<double> awg;
        if (library) awg = checks::wireAwg(h, w, *library);
        else if (w.gauge) awg = w.gauge;
        row.type = awg ? gaugeText(*awg, u) : std::string{};
        row.note = w.notes;
        if (cab && cab->kind == core::CableKind::Flat) {
            if (row.note.empty()) row.note = t.flatCable;
        } else if (cab && cab->kind == core::CableKind::TwistedPair && cab->cores.size() == 2) {
            row.type += (row.type.empty() ? "" : " ") + t.twisted;
            const core::Wire* a = core::findById(h.wires, cab->cores[0]);
            const core::Wire* b = core::findById(h.wires, cab->cores[1]);
            // The positive core: the one whose signal has '+' as its last sign ("CH1+", "CH61+ (TEST1+)") or the other
            // one's '-', else the first core.
            auto sign = [](const core::Wire* x) {
                const auto at = x ? x->signal.find_last_of("+-") : std::string::npos;
                return at == std::string::npos ? '\0' : x->signal[at];
            };
            const core::Wire* pos = a;
            if (a && b && (sign(b) == '+' || sign(a) == '-')) pos = b;
            const core::Wire* neg = pos == a ? b : a;
            const std::string& pol = &w == pos ? t.positive : t.negative;
            row.fromPol = row.toPol = pol;
            if (row.note.empty() && pos && neg && !pos->color.empty() && !neg->color.empty())
                row.note = pos->color + " (+) / " + neg->color + " (-)";
        }
        rows.push_back(std::move(row));
    }
    // Unused cavities of the connectors the list starts from: N.C. rows, as on the paper form.
    std::set<std::string> fromRefs;
    for (const Row& row : rows)
        if (row.from.connector) fromRefs.insert(row.from.ref);
    for (const core::Connector* c : conns) {
        if (!info.unusedPins || !fromRefs.contains(c->refdes)) continue;
        const auto part = partOf(library, c->part);
        if (!part || !part->connector) continue;
        for (const lib::Cavity& cav : part->connector->cavities) {
            if (used[c->id].contains(cav.name)) continue;
            Row row;
            row.from = {c->refdes, cav.name, true};
            row.net = t.notConnected;
            row.spare = true;
            rows.push_back(std::move(row));
        }
    }
    std::stable_sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) {
        if (a.from.ref != b.from.ref || a.from.pin != b.from.pin) return endLess(a.from, b.from);
        return endLess(a.to, b.to);
    });

    {
        std::vector<Cell> top = boxed(kCols, kHead);
        top[0] = text(t.connectionList, kHead);
        const int rr = add(top);
        sh.merges.push_back({rr, 0, rr, static_cast<int>(kCols) - 1});
        std::vector<Cell> groups = boxed(kCols, kHead);
        groups[0] = text(t.cableType, kHead);
        groups[3] = text(t.fromConnector, kHead);
        groups[7] = text(t.toConnector, kHead);
        const int gr = add(groups);
        sh.merges.push_back({gr, 0, gr, 2});
        sh.merges.push_back({gr, 3, gr, 6});
        sh.merges.push_back({gr, 7, gr, 9});
        const CellStyle hl{.bold = true, .border = Border::All};
        add({text(t.id, hl), text(t.wire, hl), text(t.awg, hl), text(t.ref, hl), Cell::empty().styled(hl), text(t.pin, hl),
             Cell::empty().styled(hl), text(t.pin, hl), text(t.ref, hl), Cell::empty().styled(hl), text(t.note, hl), text(t.net, hl)});
    }
    int id = 0;
    for (const Row& row : rows) {
        add({Cell::num(++id).styled(kBox), Cell::of(row.wire).styled(kBox), Cell::of(row.type).styled(kBox), Cell::of(row.from.ref).styled(kBox),
             Cell::of(row.fromPol).styled(kBox), Cell::of(row.from.pin).styled(kPin), Cell::empty().styled(kBox),
             Cell::of(row.to.pin).styled(row.spare ? kBox : kPin), Cell::of(row.to.ref).styled(kBox), Cell::of(row.toPol).styled(kBox),
             Cell::of(row.note).styled({.bold = !row.fromPol.empty(), .border = Border::All}), Cell::of(row.net).styled(kNet)});
    }
    return {head, sh};
}

}  // namespace lvd::exchange
