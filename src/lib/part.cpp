// SPDX-License-Identifier: Apache-2.0
#include "lib/part.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <utility>

namespace lvd::lib {

namespace {

constexpr std::pair<PartKind, std::string_view> kKinds[] = {
    {PartKind::Connector, "connector"}, {PartKind::Contact, "contact"},     {PartKind::Wire, "wire"},
    {PartKind::Cable, "cable"},         {PartKind::Backshell, "backshell"}, {PartKind::Accessory, "accessory"},
    {PartKind::Splice, "splice"},       {PartKind::Terminal, "terminal"},   {PartKind::Covering, "covering"},
    {PartKind::Label, "label"},         {PartKind::Consumable, "consumable"}, {PartKind::Other, "other"}};

constexpr std::size_t kMaxCavities = 1000;
constexpr std::size_t kMaxBodySolids = 64;
constexpr double kMaxCoordinate = 1000.0;  // mm

core::Error bad(const std::string& path, const std::string& msg) {
    return core::Error{core::ErrorCode::InvalidFormat, path + ": " + msg};
}

bool optString(const core::Json& o, const char* key, std::string& out) {
    const core::Json* v = o.find(key);
    if (!v || v->isNull()) return true;
    if (!v->isString()) return false;
    out = v->str();
    return true;
}

// A part number: no control characters, no spaces at the ends (they would make look-alike keys).
bool partNumberText(const std::string& s) {
    if (s.empty() || s.front() == ' ' || s.back() == ' ') return false;
    return std::none_of(s.begin(), s.end(), [](char c) { return static_cast<unsigned char>(c) < 0x20 || c == 0x7f; });
}

bool optNumber(const core::Json& o, const char* key, double& out) {
    const core::Json* v = o.find(key);
    if (!v || v->isNull()) return true;
    if (!v->isNumber() || !std::isfinite(v->num())) return false;
    out = v->num();
    return true;
}

// The "body" array of `j` (absent: empty), LIB-03/06.
core::Result<std::vector<BodySolid>> bodyFromJson(const core::Json& j, const std::string& path) {
    std::vector<BodySolid> out;
    const core::Json* b = j.find("body");
    if (!b || b->isNull()) return out;
    if (!b->isArray() || b->items().size() > kMaxBodySolids)
        return std::unexpected(bad(path + ".body", "expected an array of at most 64 solids"));
    for (std::size_t i = 0; i < b->items().size(); ++i) {
        const core::Json& e = b->items()[i];
        const std::string bp = path + ".body[" + std::to_string(i) + "]";
        BodySolid s;
        if (!e.isObject() || !optString(e, "type", s.type) || !optNumber(e, "x", s.x) || !optNumber(e, "y", s.y) ||
            !optNumber(e, "z", s.z) || !optNumber(e, "w", s.w) || !optNumber(e, "h", s.h) || !optNumber(e, "d", s.d) ||
            !optNumber(e, "diameter", s.diameter) || !optNumber(e, "length", s.length))
            return std::unexpected(bad(bp, "expected {type, x, y, z, w, h, d} or {type, x, y, z, diameter, length} with numbers"));
        const bool box = s.type == "box", cyl = s.type == "cylinder";
        if (!box && !cyl) return std::unexpected(bad(bp + ".type", "expected \"box\" or \"cylinder\""));
        auto size = [](double v) { return v > 0 && v <= kMaxCoordinate; };
        if (box && !(size(s.w) && size(s.h) && size(s.d)))
            return std::unexpected(bad(bp, "a box needs w, h and d between 0 and 1000 mm"));
        if (cyl && !(size(s.diameter) && size(s.length)))
            return std::unexpected(bad(bp, "a cylinder needs diameter and length between 0 and 1000 mm"));
        if (std::fabs(s.x) > kMaxCoordinate || std::fabs(s.y) > kMaxCoordinate || std::fabs(s.z) > kMaxCoordinate)
            return std::unexpected(bad(bp, "x, y and z must be within +/-1000 mm"));
        if (const core::Json* a = e.find("axis"); a && !a->isNull()) {
            if (!a->isArray() || a->items().size() != 3 || !a->items()[0].isNumber() || !a->items()[1].isNumber() || !a->items()[2].isNumber())
                return std::unexpected(bad(bp + ".axis", "expected [x, y, z]"));
            const double x = a->items()[0].num(), y = a->items()[1].num(), z = a->items()[2].num();
            const double n = std::sqrt(x * x + y * y + z * z);
            if (!std::isfinite(n) || n < 1e-9) return std::unexpected(bad(bp + ".axis", "expected a direction (not zero)"));
            s.ax = x / n, s.ay = y / n, s.az = z / n;
        }
        out.push_back(std::move(s));
    }
    return out;
}

core::Json bodyToJson(const std::vector<BodySolid>& body) {
    core::Json out = core::Json::array();
    for (const BodySolid& s : body) {
        core::Json e = core::Json::object();
        e.set("type", s.type);
        e.set("x", s.x);
        e.set("y", s.y);
        e.set("z", s.z);
        if (s.type == "box") {
            e.set("w", s.w);
            e.set("h", s.h);
            e.set("d", s.d);
        } else {
            e.set("diameter", s.diameter);
            e.set("length", s.length);
        }
        if (s.ax != 0.0 || s.ay != 0.0 || s.az != 1.0) {
            core::Json a = core::Json::array();
            a.push(s.ax);
            a.push(s.ay);
            a.push(s.az);
            e.set("axis", std::move(a));
        }
        out.push(std::move(e));
    }
    return out;
}

core::Result<ConnectorDef> connectorFromJson(const core::Json& j, const std::string& path) {
    if (!j.isObject()) return std::unexpected(bad(path, "expected an object"));
    ConnectorDef d;
    if (!optString(j, "gender", d.gender) || !optString(j, "shell", d.shell))
        return std::unexpected(bad(path, "gender and shell must be strings"));
    if (!d.gender.empty() && d.gender != "pin" && d.gender != "socket")
        return std::unexpected(bad(path + ".gender", "expected \"pin\" or \"socket\""));
    if (const core::Json* f = j.find("face"); f && !f->isNull()) {
        if (!f->isObject() || !optString(*f, "shape", d.face.shape) || !optNumber(*f, "width", d.face.width) ||
            !optNumber(*f, "height", d.face.height) || d.face.width < 0 || d.face.height < 0)
            return std::unexpected(bad(path + ".face", "expected {shape, width, height} with sizes >= 0"));
    }
    if (auto body = bodyFromJson(j, path); !body) return std::unexpected(body.error());
    else d.body = std::move(*body);
    const core::Json* cav = j.find("cavities");
    if (!cav || !cav->isArray()) return std::unexpected(bad(path + ".cavities", "missing or not an array"));
    if (cav->items().empty()) return std::unexpected(bad(path + ".cavities", "a connector needs cavities"));
    if (cav->items().size() > kMaxCavities) return std::unexpected(bad(path + ".cavities", "too many cavities"));
    std::set<std::string> names;
    for (std::size_t i = 0; i < cav->items().size(); ++i) {
        const core::Json& c = cav->items()[i];
        const std::string cp = path + ".cavities[" + std::to_string(i) + "]";
        if (!c.isObject()) return std::unexpected(bad(cp, "expected an object"));
        Cavity k;
        if (!optString(c, "name", k.name) || k.name.empty())
            return std::unexpected(bad(cp + ".name", "missing cavity name"));
        if (!names.insert(k.name).second) return std::unexpected(bad(cp + ".name", "duplicate cavity " + k.name));
        if (!optNumber(c, "x", k.x) || !optNumber(c, "y", k.y) || std::fabs(k.x) > kMaxCoordinate ||
            std::fabs(k.y) > kMaxCoordinate)
            return std::unexpected(bad(cp, "x and y must be numbers within +/-1000 mm"));
        if (!optString(c, "size", k.contactSize)) return std::unexpected(bad(cp + ".size", "expected a string"));
        if (const core::Json* a = c.find("awg"); a && !a->isNull()) {
            if (!a->isArray() || a->items().size() != 2 || !a->items()[0].isNumber() || !a->items()[1].isNumber())
                return std::unexpected(bad(cp + ".awg", "expected [awg, awg]"));
            const double a0 = a->items()[0].num(), a1 = a->items()[1].num();
            if (a0 < 0 || a1 < 0 || a0 > 60 || a1 > 60) return std::unexpected(bad(cp + ".awg", "AWG out of range"));
            k.awgMin = std::min(a0, a1);
            k.awgMax = std::max(a0, a1);
        }
        d.cavities.push_back(std::move(k));
    }
    return d;
}

}  // namespace

std::string_view toString(PartKind k) {
    for (const auto& [e, n] : kKinds)
        if (e == k) return n;
    return "other";
}

std::optional<PartKind> partKindFromString(std::string_view s) {
    for (const auto& [e, n] : kKinds)
        if (n == s) return e;
    return std::nullopt;
}

std::string_view toString(Layer l) {
    switch (l) {
        case Layer::Builtin: return "builtin";
        case Layer::Company: return "company";
        case Layer::Project: return "project";
    }
    return "?";
}

core::Result<Part> partFromJson(const core::Json& j, const std::string& path) {
    if (!j.isObject()) return std::unexpected(bad(path, "expected an object"));
    Part p;
    std::string kind;
    if (!optString(j, "kind", kind)) return std::unexpected(bad(path + ".kind", "expected a string"));
    const auto k = partKindFromString(kind);
    if (!k) return std::unexpected(bad(path + ".kind", "unknown part kind \"" + kind + "\""));
    p.kind = *k;
    if (!optString(j, "internal_pn", p.internalPn)) return std::unexpected(bad(path + ".internal_pn", "expected a string"));
    if (!optString(j, "mpn", p.mpn)) return std::unexpected(bad(path + ".mpn", "expected a string"));
    if (p.mpn.empty() && p.internalPn.empty()) return std::unexpected(bad(path + ".mpn", "missing (an internal_pn or an mpn is needed)"));
    for (const auto& [key, value] : {std::pair<const char*, const std::string*>{"internal_pn", &p.internalPn}, {"mpn", &p.mpn}}) {
        if (value->size() > 128) return std::unexpected(bad(path + "." + key, "too long"));
        if (!value->empty() && !partNumberText(*value))
            return std::unexpected(bad(path + "." + key, "leading or trailing spaces or control characters"));
    }
    if (const core::Json* m = j.find("manufacturer_pns"); m && !m->isNull()) {
        if (!m->isArray()) return std::unexpected(bad(path + ".manufacturer_pns", "expected an array"));
        if (m->items().size() > 32) return std::unexpected(bad(path + ".manufacturer_pns", "more than 32 entries"));
        for (std::size_t i = 0; i < m->items().size(); ++i) {
            const core::Json& e = m->items()[i];
            const std::string mp = path + ".manufacturer_pns[" + std::to_string(i) + "]";
            ManufacturerPn x;
            if (!e.isObject() || !optString(e, "manufacturer", x.manufacturer) || !optString(e, "mpn", x.mpn))
                return std::unexpected(bad(mp, "expected {manufacturer, mpn} with strings"));
            if (x.mpn.empty() || x.mpn.size() > 128 || !partNumberText(x.mpn))
                return std::unexpected(bad(mp + ".mpn", "missing, too long or with control characters"));
            p.otherMpns.push_back(std::move(x));
        }
    }
    if (!optString(j, "manufacturer", p.manufacturer) || !optString(j, "description", p.description) ||
        !optString(j, "family", p.family) || !optString(j, "datasheet", p.datasheet) ||
        !optString(j, "step", p.stepModel))
        return std::unexpected(bad(path, "manufacturer, description, family, datasheet and step must be strings"));
    if (const core::Json* a = j.find("attributes"); a && !a->isNull()) {
        if (!a->isObject()) return std::unexpected(bad(path + ".attributes", "expected an object"));
        p.attributes = *a;
    }
    const core::Json* c = j.find("connector");
    if (p.kind == PartKind::Connector) {
        if (!c) return std::unexpected(bad(path + ".connector", "a connector part needs a connector definition"));
        auto def = connectorFromJson(*c, path + ".connector");
        if (!def) return std::unexpected(def.error());
        p.connector = std::move(*def);
    } else if (c && !c->isNull()) {
        return std::unexpected(bad(path + ".connector", "only allowed for kind \"connector\""));
    }
    if (p.kind == PartKind::Backshell || p.kind == PartKind::Accessory) {
        auto body = bodyFromJson(j, path);
        if (!body) return std::unexpected(body.error());
        p.body = std::move(*body);
    }
    return p;
}

core::Json toJson(const Part& p) {
    core::Json o = core::Json::object();
    o.set("kind", std::string(toString(p.kind)));
    if (!p.internalPn.empty()) o.set("internal_pn", p.internalPn);
    if (!p.mpn.empty() || p.internalPn.empty()) o.set("mpn", p.mpn);
    if (!p.manufacturer.empty()) o.set("manufacturer", p.manufacturer);
    if (!p.otherMpns.empty()) {
        core::Json a = core::Json::array();
        for (const ManufacturerPn& m : p.otherMpns) {
            core::Json e = core::Json::object();
            if (!m.manufacturer.empty()) e.set("manufacturer", m.manufacturer);
            e.set("mpn", m.mpn);
            a.push(std::move(e));
        }
        o.set("manufacturer_pns", std::move(a));
    }
    if (!p.description.empty()) o.set("description", p.description);
    if (!p.family.empty()) o.set("family", p.family);
    if (!p.datasheet.empty()) o.set("datasheet", p.datasheet);
    if (!p.stepModel.empty()) o.set("step", p.stepModel);
    if (!p.attributes.members().empty()) o.set("attributes", p.attributes);
    if (p.connector) {
        const ConnectorDef& d = *p.connector;
        core::Json c = core::Json::object();
        if (!d.gender.empty()) c.set("gender", d.gender);
        if (!d.shell.empty()) c.set("shell", d.shell);
        if (!d.face.shape.empty() || d.face.width > 0 || d.face.height > 0) {
            core::Json f = core::Json::object();
            f.set("shape", d.face.shape);
            f.set("width", d.face.width);
            f.set("height", d.face.height);
            c.set("face", std::move(f));
        }
        core::Json cav = core::Json::array();
        for (const Cavity& k : d.cavities) {
            core::Json e = core::Json::object();
            e.set("name", k.name);
            e.set("x", k.x);
            e.set("y", k.y);
            if (!k.contactSize.empty()) e.set("size", k.contactSize);
            if (k.awgMin > 0 || k.awgMax > 0) {
                core::Json a = core::Json::array();
                a.push(k.awgMin);
                a.push(k.awgMax);
                e.set("awg", std::move(a));
            }
            cav.push(std::move(e));
        }
        c.set("cavities", std::move(cav));
        if (!d.body.empty()) c.set("body", bodyToJson(d.body));
        o.set("connector", std::move(c));
    }
    if (!p.body.empty()) o.set("body", bodyToJson(p.body));
    return o;
}

}  // namespace lvd::lib
