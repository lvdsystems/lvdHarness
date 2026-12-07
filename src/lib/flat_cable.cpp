// SPDX-License-Identifier: Apache-2.0
#include "lib/flat_cable.h"

#include <cmath>

namespace lvd::lib {

bool isFlatCable(const Part& p) {
    return p.kind == PartKind::Cable && p.attributes.boolean("flat", false);
}

std::vector<std::string> conductorMap(const Part& p) {
    std::vector<std::string> out;
    const core::Json* m = p.attributes.find("conductor_map");
    if (!m || !m->isArray() || m->items().size() > 1000) return out;  // IO-07
    for (const core::Json& e : m->items()) {
        if (!e.isString() || e.str().empty()) return {};
        out.push_back(e.str());
    }
    return out;
}

core::Result<core::ops::FlatCableSpec> flatCableSpec(const core::Harness& h, const Library& library, const core::PartRef& cablePart,
                                                     const std::vector<core::Id>& stops, const core::Id& cable, const std::string& name) {
    auto part = library.resolve(cablePart);
    if (!part) return std::unexpected(part.error());
    if (!isFlatCable(*part)) return core::fail(core::ErrorCode::InvalidFormat, part->mpn + " is not a flat cable");
    const double count = part->attributes.num("conductors", 0.0);
    if (!(count >= 1 && count <= 200 && count == std::floor(count)))
        return core::fail(core::ErrorCode::InvalidFormat, part->mpn + " gives no number of conductors");
    const auto n = static_cast<std::size_t>(count);
    if (stops.size() < 2) return core::fail(core::ErrorCode::InvalidFormat, "a flat cable needs at least two connectors");
    core::ops::FlatCableSpec spec;
    spec.cable = cable;
    spec.name = name;
    spec.part = refOf(*part);
    spec.stops = stops;
    for (const core::Id& id : stops) {
        const core::Connector* c = core::findById(h.connectors, id);
        if (!c) return core::fail(core::ErrorCode::NotFound, "a connector of the flat cable is missing");
        if (c->part.empty()) return core::fail(core::ErrorCode::InvalidFormat, "connector " + c->refdes + " has no part");
        auto cp = library.resolve(c->part);
        if (!cp) return core::fail(cp.error().code, "connector " + c->refdes + ": " + cp.error().message);
        const std::vector<std::string> map = conductorMap(*cp);
        if (map.empty())
            return core::fail(core::ErrorCode::InvalidFormat,
                              "connector " + c->refdes + " (" + cp->mpn + ") is not a flat cable connector (no conductor map)");
        if (map.size() < n)
            return core::fail(core::ErrorCode::InvalidFormat, "connector " + c->refdes + " (" + cp->mpn + ") takes " + std::to_string(map.size()) +
                                                                  " conductors; " + part->mpn + " has " + std::to_string(n));
        spec.cavities.emplace_back(map.begin(), map.begin() + static_cast<std::ptrdiff_t>(n));
    }
    if (const core::Json* colors = part->attributes.find("core_colors"); colors && colors->isArray())
        for (const core::Json& e : colors->items())
            if (spec.colors.size() < n) spec.colors.push_back(e.isString() ? e.str() : std::string());
    if (const double awg = part->attributes.num("awg", -100.0); awg >= core::kGaugeMin && awg <= core::kGaugeMax) spec.gauge = awg;
    return spec;
}

}  // namespace lvd::lib
