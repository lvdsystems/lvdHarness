// SPDX-License-Identifier: Apache-2.0
#include "label/label.h"

#include <algorithm>
#include <cmath>
#include <optional>

#include "core/harness_io.h"
#include "core/naming.h"
#include "core/uuid.h"
#include "layout/layout.h"

namespace lvd::label {

namespace {

using Fields = std::vector<std::pair<std::string, std::string>>;

// Default label sizes (mm) when the stock part has none: typical sleeve marker, flag, identification label.
struct Size {
    double w, h;
};
Size defaultSize(Kind k) {
    switch (k) {
        case Kind::WireMarker: return {25.0, 6.0};
        case Kind::ConnectorFlag: return {40.0, 12.0};
        case Kind::Identification: return {60.0, 20.0};
        case Kind::Custom: return {40.0, 12.0};
    }
    return {40.0, 12.0};
}


}  // namespace

std::string_view toString(Kind k) {
    switch (k) {
        case Kind::WireMarker: return "wire marker";
        case Kind::ConnectorFlag: return "connector flag";
        case Kind::Identification: return "identification";
        case Kind::Custom: return "custom";
    }
    return "?";
}

std::string expand(const std::string& text, const Fields& fields, std::vector<std::string>* unknown) {
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if ((c == '{' || c == '}') && i + 1 < text.size() && text[i + 1] == c) {  // "{{" or "}}"
            out += c;
            ++i;
            continue;
        }
        if (c != '{') {
            out += c;
            continue;
        }
        const std::size_t close = text.find('}', i + 1);
        if (close == std::string::npos) {
            out += text.substr(i);
            break;
        }
        const std::string name = text.substr(i + 1, close - i - 1);
        const auto it = std::find_if(fields.begin(), fields.end(), [&](const auto& f) { return f.first == name; });
        if (it != fields.end()) {
            out += it->second;
        } else {
            out += text.substr(i, close - i + 1);
            if (unknown && std::find(unknown->begin(), unknown->end(), name) == unknown->end()) unknown->push_back(name);
        }
        i = close;
    }
    return out;
}

std::vector<Instance> derive(const core::Harness& h, const lib::Library* library, const Context& ctx) {
    const Fields common = {{"pn", h.info.partNumber}, {"rev", h.info.revision}, {"title", h.info.title},
                           {"serial", ctx.serial},    {"date", ctx.date},        {"cage", h.labelRules.cage}};
    auto withCommon = [&](Fields f) {
        f.insert(f.end(), common.begin(), common.end());
        return f;
    };
    // Stock size from the library, else the default of the kind.
    auto sized = [&](Instance& in) {
        const Size d = defaultSize(in.kind);
        in.width = d.w;
        in.height = d.h;
        if (!library || in.stock.empty()) return;
        if (auto p = library->resolve(in.stock)) {
            const double w = p->attributes.num("width_mm", 0.0), hh = p->attributes.num("height_mm", 0.0);
            if (w > 0 && w < 1000) in.width = w;
            if (hh > 0 && hh < 1000) in.height = hh;
        }
    };
    auto finish = [&](Instance in, const std::string& textTemplate, const std::string& dataTemplate, const Fields& f) {
        in.text = expand(textTemplate, f, &in.unknownFields);
        in.barcodeData = in.barcode == core::BarcodeKind::None ? std::string{}
                                                               : (dataTemplate.empty() ? in.text : expand(dataTemplate, f, &in.unknownFields));
        sized(in);
        return in;
    };

    std::vector<Instance> out;
    for (const core::Label& l : h.labels)
        if (l.kind == core::LabelKind::Identification) {
            Instance in;
            in.kind = Kind::Identification;
            in.source = l.id;
            const core::Segment* s = core::findById(h.segments, l.segment);
            in.target = s ? s->name : std::string{};
            in.barcode = l.barcode;
            in.stock = l.stock;
            if (s) {
                in.segment = s->id;
                in.position = std::clamp(l.position, 0.0, s->length);
            }
            out.push_back(finish(std::move(in), l.text, l.barcodeData, common));
        }

    // Connector flags: on the connector's first run, `offset` mm from it.
    const core::LabelRule& fr = h.labelRules.connectorFlag;
    if (fr.enabled) {
        std::vector<const core::Connector*> conns;
        for (const core::Connector& c : h.connectors) conns.push_back(&c);
        std::stable_sort(conns.begin(), conns.end(), [](const core::Connector* a, const core::Connector* b) { return core::naturalLess(a->refdes, b->refdes); });
        for (const core::Connector* c : conns) {
            Instance in;
            in.kind = Kind::ConnectorFlag;
            in.source = c->id;
            in.target = c->refdes;
            in.barcode = fr.barcode;
            in.stock = fr.stock;
            core::Id node;
            for (const core::Node& n : h.nodes)
                if (n.kind == core::NodeKind::Connector && n.ref == c->id) node = n.id;
            for (const core::Segment& s : h.segments)
                if (!node.empty() && (s.a == node || s.b == node)) {
                    in.segment = s.id;
                    in.position = std::clamp(s.a == node ? fr.offset : s.length - fr.offset, 0.0, s.length);
                    break;
                }
            out.push_back(finish(std::move(in), fr.text, {}, withCommon({{"refdes", c->refdes}, {"part", c->part.mpn}})));
        }
    }

    // Wire markers: at each connected end, `offset` mm along the wire's route from that end.
    const core::LabelRule& wr = h.labelRules.wireMarker;
    if (wr.enabled) {
        const layout::Analysis an = layout::analyze(h, library);
        for (const core::Wire& w : h.wires) {
            const core::Cable* cab = core::findById(h.cables, w.cable);
            const auto route = an.routes.find(w.id);
            for (int side = 0; side < 2; ++side) {
                const core::Endpoint& here = side ? w.to : w.from;
                const core::Endpoint& there = side ? w.from : w.to;
                if (here.isOpen()) continue;
                Instance in;
                in.kind = Kind::WireMarker;
                in.source = w.id;
                const std::string endText = core::endpointText(h, here);
                in.target = w.name + " at " + endText;
                in.barcode = wr.barcode;
                in.stock = wr.stock;
                if (route != an.routes.end() && route->second.routed && !route->second.segments.empty()) {
                    const core::Id segId = side ? route->second.segments.back() : route->second.segments.front();
                    const core::Id node = layout::nodeOf(h, here);
                    if (const core::Segment* s = core::findById(h.segments, segId)) {
                        in.segment = s->id;
                        in.position = std::clamp(s->a == node ? wr.offset : s->length - wr.offset, 0.0, s->length);
                    }
                }
                const Fields f = withCommon({{"wire", w.name},
                                             {"signal", w.signal},
                                             {"color", w.color},
                                             {"cable", cab ? cab->name : std::string{}},
                                             {"from", core::endpointText(h, w.from)},
                                             {"to", core::endpointText(h, w.to)},
                                             {"end", endText},
                                             {"other", core::endpointText(h, there)}});
                out.push_back(finish(std::move(in), wr.text, {}, f));
            }
        }
    }

    for (const core::Label& l : h.labels)
        if (l.kind == core::LabelKind::Custom) {
            Instance in;
            in.kind = Kind::Custom;
            in.source = l.id;
            const core::Segment* s = core::findById(h.segments, l.segment);
            in.target = s ? s->name : std::string{};
            in.barcode = l.barcode;
            in.stock = l.stock;
            if (s) {
                in.segment = s->id;
                in.position = std::clamp(l.position, 0.0, s->length);
            }
            out.push_back(finish(std::move(in), l.text, l.barcodeData, common));
        }
    return out;
}

core::Result<std::vector<std::string>> serialRange(const std::string& first, int count) {
    if (count < 1 || count > 10000) return core::fail(core::ErrorCode::InvalidFormat, "the quantity must be 1 to 10000");
    std::size_t digits = 0;
    while (digits < first.size() && digits < 18 && std::isdigit(static_cast<unsigned char>(first[first.size() - 1 - digits]))) ++digits;
    std::vector<std::string> out;
    if (digits == 0) {
        for (int i = 1; i <= count; ++i) out.push_back(first + (first.empty() ? "" : "-") + std::to_string(i));
        return out;
    }
    const std::string prefix = first.substr(0, first.size() - digits);
    const unsigned long long start = std::stoull(first.substr(first.size() - digits));
    for (int i = 0; i < count; ++i) {
        std::string n = std::to_string(start + static_cast<unsigned long long>(i));
        if (n.size() < digits) n.insert(0, digits - n.size(), '0');
        out.push_back(prefix + n);
    }
    return out;
}

namespace {

core::Result<void> checkText(const std::string& t, const char* what) {
    if (t.size() > 500) return core::fail(core::ErrorCode::InvalidFormat, std::string(what) + " is longer than 500 characters");
    return {};
}

core::Result<void> checkRule(const core::LabelRule& r, const char* what) {
    if (!std::isfinite(r.offset) || r.offset < 0 || r.offset > 10000)
        return core::fail(core::ErrorCode::InvalidFormat, std::string(what) + ": the offset must be 0 to 10000 mm");
    return checkText(r.text, what);
}

}  // namespace

core::Result<void> setRules(core::HarnessDocument& doc, const core::LabelSettings& rules) {
    if (auto r = checkRule(rules.wireMarker, "wire marker"); !r) return r;
    if (auto r = checkRule(rules.connectorFlag, "connector flag"); !r) return r;
    if (rules.cage.size() > 16) return core::fail(core::ErrorCode::InvalidFormat, "the CAGE code is longer than 16 characters");
    if (rules == doc.harness().labelRules) return {};
    core::CommandList cmds;
    cmds.push_back(std::make_unique<core::SetLabelRulesCommand>(rules));
    doc.execute("Label rules", std::move(cmds));
    return {};
}

core::Result<core::Id> addLabel(core::HarnessDocument& doc, core::LabelKind kind, const core::Id& segment, double position) {
    const core::Segment* s = core::findById(doc.harness().segments, segment);
    if (!s) return core::fail(core::ErrorCode::NotFound, "select a segment for the label");
    if (!std::isfinite(position)) return core::fail(core::ErrorCode::InvalidFormat, "invalid position");
    core::Label l;
    l.id = core::newUuid();
    l.kind = kind;
    l.segment = segment;
    l.position = std::clamp(position, 0.0, s->length);
    if (kind == core::LabelKind::Identification) {
        l.text = "{pn} REV {rev}\nS/N {serial}  {date}";
        l.barcode = core::BarcodeKind::DataMatrix;
        l.barcodeData = "{pn}|{rev}|{serial}";
    } else {
        l.text = "TEXT";
    }
    const core::Id id = l.id;
    core::CommandList cmds;
    cmds.push_back(core::makeAdd(std::move(l)));
    doc.execute(kind == core::LabelKind::Identification ? "Add identification label" : "Add label", std::move(cmds));
    return id;
}

core::Result<void> updateLabel(core::HarnessDocument& doc, const core::Label& l) {
    const core::Label* cur = core::findById(doc.harness().labels, l.id);
    if (!cur) return core::fail(core::ErrorCode::NotFound, "label not found");
    const core::Segment* s = core::findById(doc.harness().segments, l.segment);
    if (!s) return core::fail(core::ErrorCode::NotFound, "segment not found");
    if (!std::isfinite(l.position) || l.position < 0 || l.position > s->length + 1e-6)
        return core::fail(core::ErrorCode::InvalidFormat, "the position must be 0 to " + std::to_string(std::lround(s->length)) + " mm on segment " + s->name);
    if (auto r = checkText(l.text, "the label text"); !r) return r;
    if (auto r = checkText(l.barcodeData, "the barcode data"); !r) return r;
    if (*cur == l) return {};
    core::CommandList cmds;
    cmds.push_back(core::makeUpdate(l));
    doc.execute("Edit label", std::move(cmds));
    return {};
}

table::Sheet printerSheet(const core::Harness& h, const lib::Library* library, const std::vector<std::string>& serials,
                          const std::string& date) {
    table::Sheet s;
    s.name = "Labels";
    s.headers = {"Serial", "Kind", "Target", "Text", "Barcode", "Barcode data", "Stock", "Width (mm)", "Height (mm)"};
    const std::vector<std::string> list = serials.empty() ? std::vector<std::string>{std::string{}} : serials;
    for (const std::string& serial : list)
        for (const Instance& in : derive(h, library, {serial, date})) {
            s.rows.push_back({table::Cell::of(serial), table::Cell::of(std::string(toString(in.kind))), table::Cell::of(in.target),
                              table::Cell::of(in.text),
                              table::Cell::of(in.barcode == core::BarcodeKind::None ? std::string{} : std::string(core::toString(in.barcode))),
                              table::Cell::of(in.barcodeData), table::Cell::of(in.stock.mpn), table::Cell::num(in.width),
                              table::Cell::num(in.height)});
        }
    return s;
}

}  // namespace lvd::label
