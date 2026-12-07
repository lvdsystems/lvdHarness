// SPDX-License-Identifier: Apache-2.0
#include "core/naming.h"

#include <cctype>

namespace lvd::core {

namespace {

std::string_view trim(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    return s;
}

bool isDigit(char c) {
    return c >= '0' && c <= '9';
}

}  // namespace

std::string endpointText(const Harness& h, const Endpoint& e) {
    switch (e.kind) {
        case Endpoint::Kind::Open: return {};
        case Endpoint::Kind::Cavity:
            if (const Connector* c = findById(h.connectors, e.target)) return c->refdes + "." + e.cavity;
            return "?." + e.cavity;
        case Endpoint::Kind::Splice:
            if (const Splice* s = findById(h.splices, e.target)) return s->name;
            return "?";
        case Endpoint::Kind::Terminal:
            if (const Terminal* t = findById(h.terminals, e.target)) return t->name;
            return "?";
        case Endpoint::Kind::Component:
            if (const Component* c = findById(h.components, e.target)) return c->name + "." + e.cavity;
            return "?." + e.cavity;
    }
    return {};
}

Result<Endpoint> parseEndpoint(const Harness& h, std::string_view text) {
    text = trim(text);
    if (text.empty()) return Endpoint::open();
    if (const auto dot = text.find('.'); dot != std::string_view::npos) {
        const std::string_view ref = trim(text.substr(0, dot));
        const std::string_view cav = trim(text.substr(dot + 1));
        for (const Connector& c : h.connectors)
            if (c.refdes == ref) {
                if (cav.empty()) return fail(ErrorCode::InvalidFormat, "missing cavity after \"" + std::string(ref) + ".\"");
                return Endpoint::atCavity(c.id, std::string(cav));
            }
        for (const Component& c : h.components)
            if (c.name == ref) {
                const std::string a = componentPin(c.kind, 0), b = componentPin(c.kind, 1);
                if (cav != a && cav != b)
                    return fail(ErrorCode::InvalidFormat, c.name + " has pins " + a + " and " + b + ", not \"" + std::string(cav) + "\"");
                return Endpoint::atComponent(c.id, std::string(cav));
            }
    }
    for (const Splice& s : h.splices)
        if (s.name == text) return Endpoint::atSplice(s.id);
    for (const Terminal& t : h.terminals)
        if (t.name == text) return Endpoint::atTerminal(t.id);
    for (const Connector& c : h.connectors)
        if (c.refdes == text) return fail(ErrorCode::InvalidFormat, "give the cavity too, e.g. " + c.refdes + ".1");
    for (const Component& c : h.components)
        if (c.name == text) return fail(ErrorCode::InvalidFormat, "give the pin too, e.g. " + c.name + "." + componentPin(c.kind, 0));
    return fail(ErrorCode::NotFound, "\"" + std::string(text) + "\" is not a connector cavity, splice, terminal or component pin");
}

bool naturalLess(std::string_view a, std::string_view b) {
    std::size_t i = 0, j = 0;
    while (i < a.size() && j < b.size()) {
        if (isDigit(a[i]) && isDigit(b[j])) {
            std::size_t ie = i, je = j;
            while (ie < a.size() && isDigit(a[ie])) ++ie;
            while (je < b.size() && isDigit(b[je])) ++je;
            std::string_view da = a.substr(i, ie - i), db = b.substr(j, je - j);
            while (da.size() > 1 && da.front() == '0') da.remove_prefix(1);
            while (db.size() > 1 && db.front() == '0') db.remove_prefix(1);
            if (da.size() != db.size()) return da.size() < db.size();
            if (da != db) return da < db;
            i = ie;
            j = je;
            continue;
        }
        const int ca = std::tolower(static_cast<unsigned char>(a[i]));
        const int cb = std::tolower(static_cast<unsigned char>(b[j]));
        if (ca != cb) return ca < cb;
        ++i;
        ++j;
    }
    if ((a.size() - i) != (b.size() - j)) return (a.size() - i) < (b.size() - j);
    return a < b;  // tie-break (case, leading zeros) for a strict weak order
}

}  // namespace lvd::core
