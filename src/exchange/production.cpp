// SPDX-License-Identifier: Apache-2.0
#include "exchange/production.h"

#include <algorithm>
#include <map>
#include <optional>

#include "checks/checks.h"
#include "core/naming.h"

namespace lvd::exchange {

namespace {

std::optional<lib::Part> resolve(const core::PartRef& ref, const lib::Library* library) {
    if (!library || ref.empty()) return std::nullopt;
    auto p = library->resolve(ref);
    if (!p) return std::nullopt;
    return std::move(*p);
}

std::optional<double> awgOf(const core::Harness& h, const core::Wire& w, const lib::Library* library) {
    if (!library) return std::nullopt;
    return checks::wireAwg(h, w, *library);
}

}  // namespace

EndPrep endPrep(const core::Harness& h, const core::Endpoint& e, const lib::Library* library) {
    EndPrep p;
    p.end = core::endpointText(h, e);
    core::PartRef part;
    switch (e.kind) {
        case core::Endpoint::Kind::Cavity:
            if (const core::Connector* c = core::findById(h.connectors, e.target))
                for (const core::CavityUse& u : c->cavities)
                    if (u.cavity == e.cavity) part = u.contact;
            break;
        case core::Endpoint::Kind::Splice:
            if (const core::Splice* s = core::findById(h.splices, e.target)) part = s->part;
            break;
        case core::Endpoint::Kind::Terminal:
            if (const core::Terminal* t = core::findById(h.terminals, e.target)) part = t->part;
            break;
        case core::Endpoint::Kind::Component:
            if (const core::Component* c = core::findById(h.components, e.target)) part = c->part;
            break;
        case core::Endpoint::Kind::Open: break;
    }
    p.contact = part.mpn;
    if (auto lp = resolve(part, library)) {
        const core::Json& a = lp->attributes;
        if (const double s = a.num("strip_mm", 0.0); s > 0 && s < 1000) p.stripMm = s;
        std::string tool = a.str("crimp_tool");
        std::string pos = a.str("positioner");
        if (pos.empty()) pos = a.str("die");
        if (!pos.empty()) tool += (tool.empty() ? "" : " + ") + pos;
        p.tool = tool;
    }
    return p;
}

table::Sheet cutListSheet(const core::Harness& h, const lib::Library* library, const core::Units& u) {
    table::Sheet s;
    s.name = "Cut list";
    s.headers = {"Wire", "Part number", u.gaugeTitle(), "Colour", u.titled("Cut length"), "End A", u.titled("Strip A"), "Contact A",
                 "Tool A", "End B", u.titled("Strip B"), "Contact B", "Tool B"};
    auto len = [&](double mm) { return mm > 0 ? table::Cell::num(u.length(mm), u.lengthDecimals()) : table::Cell::empty(); };
    auto wireRow = [&](const core::Wire& w, const std::string& indent) {
        const EndPrep a = endPrep(h, w.from, library), b = endPrep(h, w.to, library);
        const auto awg = awgOf(h, w, library);
        s.rows.push_back({table::Cell::of(indent + w.name), table::Cell::of(w.part.mpn),
                          awg ? table::Cell::num(u.gauge(*awg), u.gaugeDecimals()) : table::Cell::empty(), table::Cell::of(w.color),
                          len(w.length), table::Cell::of(a.end), len(a.stripMm), table::Cell::of(a.contact), table::Cell::of(a.tool),
                          table::Cell::of(b.end), len(b.stripMm), table::Cell::of(b.contact), table::Cell::of(b.tool)});
    };
    // Items in natural order: cables and loose wires interleaved by name.
    struct Entry {
        std::string name;
        const core::Cable* cable = nullptr;
        const core::Wire* wire = nullptr;
    };
    std::vector<Entry> entries;
    for (const core::Cable& c : h.cables) entries.push_back({c.name, &c, nullptr});
    for (const core::Wire& w : h.wires)
        if (w.cable.empty() || !core::findById(h.cables, w.cable)) entries.push_back({w.name, nullptr, &w});
    std::stable_sort(entries.begin(), entries.end(), [](const Entry& x, const Entry& y) { return core::naturalLess(x.name, y.name); });
    for (const Entry& e : entries) {
        if (e.wire) {
            wireRow(*e.wire, {});
            continue;
        }
        // DRW-10: a flat cable is cut once and mass terminated: one line with its length and the place of each
        // connector from end A, no lines for its conductors.
        if (const auto st = core::flatCableStations(h, *e.cable); !st.empty()) {
            std::vector<table::Cell> row(s.headers.size(), table::Cell::empty());
            row[0] = table::Cell::of(e.cable->name);
            row[1] = table::Cell::of(e.cable->part.mpn);
            row[4] = len(st.back());
            std::string at = "IDC";
            for (std::size_t i = 0; i < e.cable->stops.size() && i < st.size(); ++i) {
                const core::Connector* k = core::findById(h.connectors, e.cable->stops[i]);
                char buf[64];
                std::snprintf(buf, sizeof buf, "%.*f", u.inches ? 2 : 0, u.length(st[i]));
                at += std::string(i == 0 ? " " : " / ") + (k ? k->refdes : std::string("?")) + " " + buf;
            }
            row[5] = table::Cell::of(at + " " + u.lengthUnit());
            s.rows.push_back(std::move(row));
            continue;
        }
        double jacket = 0;
        for (const core::Id& id : e.cable->cores)
            if (const core::Wire* w = core::findById(h.wires, id)) jacket = std::max(jacket, w->length);
        std::vector<table::Cell> row(s.headers.size(), table::Cell::empty());
        row[0] = table::Cell::of(e.cable->name);
        row[1] = table::Cell::of(e.cable->part.mpn);
        row[4] = len(jacket);
        s.rows.push_back(std::move(row));
        for (const core::Id& id : e.cable->cores)
            if (const core::Wire* w = core::findById(h.wires, id)) wireRow(*w, "  ");
    }
    return s;
}

std::vector<table::Sheet> pinoutSheets(const core::Harness& h, const lib::Library* library, const core::Units& u) {
    std::vector<const core::Connector*> conns;
    for (const core::Connector& c : h.connectors) conns.push_back(&c);
    std::stable_sort(conns.begin(), conns.end(), [](const core::Connector* a, const core::Connector* b) { return core::naturalLess(a->refdes, b->refdes); });

    std::vector<table::Sheet> out;
    for (const core::Connector* c : conns) {
        table::Sheet s;
        s.name = c->refdes + (c->part.empty() ? std::string{} : "  " + c->part.mpn);
        s.headers = {"Cavity", "Wire", "Signal", "Colour", u.gaugeTitle(), "Contact", "To", "Note"};
        // What arrives in each cavity: wire ends and shield drains.
        struct Arrival {
            std::string wire, signal, colour, to;
            std::optional<double> awg;
        };
        std::map<std::string, std::vector<Arrival>> at;
        for (const core::Wire& w : h.wires)
            for (int side = 0; side < 2; ++side) {
                const core::Endpoint& here = side ? w.to : w.from;
                const core::Endpoint& there = side ? w.from : w.to;
                if (here.kind == core::Endpoint::Kind::Cavity && here.target == c->id)
                    at[here.cavity].push_back({w.name, w.signal, w.color, core::endpointText(h, there), awgOf(h, w, library)});
            }
        for (const core::Cable& cab : h.cables)
            for (const core::ShieldEnd* se : {&cab.shield.a, &cab.shield.b})
                if (cab.shield.present && se->termination == core::ShieldTermination::Pigtail && se->to.kind == core::Endpoint::Kind::Cavity &&
                    se->to.target == c->id)
                    at[se->to.cavity].push_back({cab.name + " shield", {}, {}, {}, std::nullopt});

        std::vector<std::string> order;
        if (auto p = resolve(c->part, library); p && p->connector)
            for (const lib::Cavity& cv : p->connector->cavities) order.push_back(cv.name);
        std::vector<std::string> extra;
        for (const auto& [name, list] : at)
            if (std::find(order.begin(), order.end(), name) == order.end()) extra.push_back(name);
        for (const core::CavityUse& cu : c->cavities)
            if (std::find(order.begin(), order.end(), cu.cavity) == order.end() && std::find(extra.begin(), extra.end(), cu.cavity) == extra.end())
                extra.push_back(cu.cavity);
        std::sort(extra.begin(), extra.end(), [](const std::string& x, const std::string& y) { return core::naturalLess(x, y); });
        order.insert(order.end(), extra.begin(), extra.end());

        for (const std::string& cav : order) {
            const core::CavityUse* use = nullptr;
            for (const core::CavityUse& cu : c->cavities)
                if (cu.cavity == cav) use = &cu;
            const std::string contact = use ? use->contact.mpn : std::string{};
            std::string note = use ? use->notes : std::string{};
            const auto it = at.find(cav);
            if (it == at.end() || it->second.empty()) {
                std::string what = "spare";
                if (use) {
                    switch (use->treatment) {
                        case core::CavityTreatment::Plug: what = "plug"; break;
                        case core::CavityTreatment::Empty: what = "empty"; break;
                        case core::CavityTreatment::UnwiredContact: what = "unwired contact"; break;
                        case core::CavityTreatment::Wired: break;
                    }
                }
                s.rows.push_back({table::Cell::of(cav), table::Cell::empty(), table::Cell::empty(), table::Cell::empty(), table::Cell::empty(),
                                  table::Cell::of(contact), table::Cell::empty(), table::Cell::of(note.empty() ? what : what + "; " + note)});
                continue;
            }
            for (const Arrival& a : it->second)
                s.rows.push_back({table::Cell::of(cav), table::Cell::of(a.wire), table::Cell::of(a.signal), table::Cell::of(a.colour),
                                  a.awg ? table::Cell::num(u.gauge(*a.awg), u.gaugeDecimals()) : table::Cell::empty(), table::Cell::of(contact), table::Cell::of(a.to),
                                  table::Cell::of(note)});
        }
        out.push_back(std::move(s));
    }
    return out;
}

}  // namespace lvd::exchange
