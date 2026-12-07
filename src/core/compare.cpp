// SPDX-License-Identifier: Apache-2.0
#include "core/compare.h"

#include <charconv>
#include <cmath>

#include "core/naming.h"

namespace lvd::core {

namespace {

std::string num(double v) {
    char buf[32];
    const double r = std::round(v * 100.0) / 100.0;
    const auto res = std::to_chars(buf, buf + sizeof buf, r == 0 ? 0.0 : r);
    return std::string(buf, res.ptr);
}

std::string shown(const std::string& s) {
    return s.empty() ? "(none)" : s;
}

// Collects "field a -> b" parts of one changed object.
class Detail {
public:
    void text(const char* field, const std::string& a, const std::string& b) {
        if (a != b) add(std::string(field) + " " + shown(a) + " -> " + shown(b));
    }
    void length(const char* field, double a, double b) {
        if (std::fabs(a - b) > 0.05) add(std::string(field) + " " + num(a) + " -> " + num(b));
    }
    void flag(const char* what, bool changed) {
        if (changed) add(what);
    }
    bool empty() const { return m_s.empty(); }
    const std::string& str() const { return m_s; }

private:
    void add(const std::string& s) { m_s += (m_s.empty() ? "" : "; ") + s; }
    std::string m_s;
};

std::string cavitySummary(const Connector& c) {
    std::string s;
    for (const CavityUse& u : c.cavities) s += u.cavity + ":" + u.contact.mpn + ":" + std::to_string(static_cast<int>(u.treatment)) + " ";
    return s;
}

std::string pinSummary(const Connector& c) {  // NET-04 pin names and directions
    std::string s;
    for (const CavityUse& u : c.cavities) s += u.cavity + ":" + u.name + ":" + std::to_string(static_cast<int>(u.direction)) + "\n";
    return s;
}

template <typename T, typename Name, typename Fill>
void diffList(const std::vector<T>& older, const std::vector<T>& newer, const char* object, Name&& nameOf, Fill&& fill,
              std::vector<Difference>& out) {
    for (const T& n : newer) {
        const T* o = findById(older, n.id);
        if (!o) {
            out.push_back({Difference::Kind::Added, object, nameOf(n, true), {}});
            continue;
        }
        if (*o == n) continue;
        Detail d;
        fill(*o, n, d);
        // Equal on the compared fields but different elsewhere (diagram position, notes order...): not reported.
        if (!d.empty()) out.push_back({Difference::Kind::Changed, object, nameOf(n, true), d.str()});
    }
    for (const T& o : older)
        if (!findById(newer, o.id)) out.push_back({Difference::Kind::Removed, object, nameOf(o, false), {}});
}

}  // namespace

std::string_view toString(Difference::Kind k) {
    switch (k) {
        case Difference::Kind::Added: return "added";
        case Difference::Kind::Removed: return "removed";
        case Difference::Kind::Changed: return "changed";
    }
    return "?";
}

std::vector<Difference> compare(const Harness& a, const Harness& b) {
    std::vector<Difference> out;
    {
        Detail d;
        d.text("part number", a.info.partNumber, b.info.partNumber);
        d.text("revision", a.info.revision, b.info.revision);
        d.text("title", a.info.title, b.info.title);
        d.text("status", a.info.status == HarnessStatus::Released ? "released" : "draft",
               b.info.status == HarnessStatus::Released ? "released" : "draft");
        d.text("mechanical context", a.context ? a.context->file : std::string("none"), b.context ? b.context->file : std::string("none"));
        if (!d.empty()) out.push_back({Difference::Kind::Changed, "harness", b.info.partNumber, d.str()});
    }
    diffList(a.connectors, b.connectors, "connector", [](const Connector& c, bool) { return c.refdes; },
             [&](const Connector& o, const Connector& n, Detail& d) {
                 d.text("refdes", o.refdes, n.refdes);
                 d.text("part", o.part.mpn, n.part.mpn);
                 d.flag("cavity contacts or treatments", cavitySummary(o) != cavitySummary(n));
                 d.flag("pin names or directions", pinSummary(o) != pinSummary(n));
                 d.flag("accessories", o.accessories != n.accessories);
                 d.flag("mate", o.mate != n.mate);
                 d.length("allowance", o.allowance, n.allowance);
             },
             out);
    diffList(a.splices, b.splices, "splice", [](const Splice& s, bool) { return s.name; },
             [](const Splice& o, const Splice& n, Detail& d) {
                 d.text("name", o.name, n.name);
                 d.text("part", o.part.mpn, n.part.mpn);
             },
             out);
    diffList(a.terminals, b.terminals, "terminal", [](const Terminal& t, bool) { return t.name; },
             [](const Terminal& o, const Terminal& n, Detail& d) {
                 d.text("name", o.name, n.name);
                 d.text("part", o.part.mpn, n.part.mpn);
                 d.flag("kind", o.kind != n.kind);
             },
             out);
    diffList(a.components, b.components, "component", [](const Component& c, bool) { return c.name; },
             [](const Component& o, const Component& n, Detail& d) {
                 d.text("name", o.name, n.name);
                 d.text("part", o.part.mpn, n.part.mpn);
                 d.text("value", o.value, n.value);
                 d.flag("kind", o.kind != n.kind);
             },
             out);
    diffList(a.cables, b.cables, "cable", [](const Cable& c, bool) { return c.name; },
             [](const Cable& o, const Cable& n, Detail& d) {
                 d.text("name", o.name, n.name);
                 d.text("part", o.part.mpn, n.part.mpn);
                 d.flag("cores", o.cores != n.cores);
                 d.flag("shield", o.shield != n.shield);
             },
             out);
    diffList(a.wires, b.wires, "wire", [](const Wire& w, bool) { return w.name; },
             [&](const Wire& o, const Wire& n, Detail& d) {
                 d.text("name", o.name, n.name);
                 d.text("from", endpointText(a, o.from), endpointText(b, n.from));
                 d.text("to", endpointText(a, o.to), endpointText(b, n.to));
                 d.text("part", o.part.mpn, n.part.mpn);
                 d.text("colour", o.color, n.color);
                 d.text("signal", o.signal, n.signal);
                 d.length("length", o.length, n.length);
             },
             out);
    diffList(a.segments, b.segments, "segment", [](const Segment& s, bool) { return s.name; },
             [](const Segment& o, const Segment& n, Detail& d) {
                 d.text("name", o.name, n.name);
                 d.length("length", o.length, n.length);
                 d.flag("ends", o.a != n.a || o.b != n.b);
                 d.text("length", o.fixed ? "fixed" : "free", n.fixed ? "fixed" : "free");
             },
             out);
    diffList(a.coverings, b.coverings, "covering", [](const Covering& c, bool) { return c.part.mpn.empty() ? c.notes : c.part.mpn; },
             [](const Covering& o, const Covering& n, Detail& d) {
                 d.text("part", o.part.mpn, n.part.mpn);
                 d.length("start", o.start, n.start);
                 d.length("end", o.end, n.end);
                 d.flag("segment", o.segment != n.segment);
             },
             out);
    diffList(a.ties, b.ties, "tie", [](const Tie& t, bool) { return t.part.mpn.empty() ? t.notes : t.part.mpn; },
             [](const Tie& o, const Tie& n, Detail& d) {
                 d.text("part", o.part.mpn, n.part.mpn);
                 d.length("position", o.position, n.position);
                 d.flag("segment", o.segment != n.segment);
             },
             out);
    diffList(a.aids, b.aids, "routing aid", [](const RoutingAid& x, bool) { return x.part.mpn.empty() ? x.notes : x.part.mpn; },
             [](const RoutingAid& o, const RoutingAid& n, Detail& d) {
                 d.text("part", o.part.mpn, n.part.mpn);
                 d.flag("position", o.position != n.position);
                 d.flag("segment", o.segment != n.segment);
             },
             out);
    diffList(a.labels, b.labels, "label", [](const Label& l, bool) { return l.text; },
             [](const Label& o, const Label& n, Detail& d) {
                 d.text("text", o.text, n.text);
                 d.text("stock", o.stock.mpn, n.stock.mpn);
                 d.length("position", o.position, n.position);
                 d.flag("segment", o.segment != n.segment);
             },
             out);
    diffList(a.items, b.items, "BOM item", [](const Item& i, bool) { return i.part.mpn; },
             [](const Item& o, const Item& n, Detail& d) {
                 d.text("part", o.part.mpn, n.part.mpn);
                 d.length("quantity", o.quantity, n.quantity);
                 d.text("unit", o.unit, n.unit);
             },
             out);
    return out;
}

}  // namespace lvd::core
