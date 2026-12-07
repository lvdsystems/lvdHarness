// SPDX-License-Identifier: Apache-2.0
#pragma once
// Library part definitions (SPEC LIB-02, LIB-03). A Part comes either from a JSON record file or from a Lua
// generator; both use the same JSON schema, documented in docs/formats/library.md.

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "core/error.h"
#include "core/json.h"

namespace lvd::lib {

enum class PartKind {
    Connector,
    Contact,
    Wire,
    Cable,
    Backshell,
    Accessory,
    Splice,
    Terminal,
    Covering,
    Label,
    Consumable,
    Other
};
std::string_view toString(PartKind k);
std::optional<PartKind> partKindFromString(std::string_view s);

enum class Layer { Builtin, Company, Project };  // later layers override earlier ones (LIB-01)
std::string_view toString(Layer l);

// One contact position of a connector insert. Coordinates are millimetres in the mating-face view of this
// connector, origin at the insert centre, x to the right, y up (the master key or the key way is up).
struct Cavity {
    std::string name;         // "1", "A", "12a"
    double x = 0.0;
    double y = 0.0;
    std::string contactSize;  // "22D", "20", "16", "8 coax"...
    double awgMin = 0.0;      // accepted wire range in AWG (awgMin <= awgMax numerically; 0 = unknown)
    double awgMax = 0.0;

    bool operator==(const Cavity&) const = default;
};

struct FaceOutline {
    std::string shape;  // "dsub", "circular", "rectangular"
    double width = 0.0;  // mm; circular: diameter
    double height = 0.0;

    bool operator==(const FaceOutline&) const = default;
};

// One solid of the simplified 3D body of a connector (LIB-03, LIB-06): connector frame in mm, origin at the centre
// of the mating face, x and y as in the face view, z towards the rear (where the cable leaves).
//   box:      centre (x, y, z), sizes w (along x), h (along y), d (along z)
//   cylinder: axis along z from (x, y, z) for `length`, `diameter`
// `axis` (optional, unit vector) turns the solid: its own z runs along it instead of the connector z (an angled
// backshell exit), its own y stays as close to the connector y as it can.
struct BodySolid {
    std::string type;  // "box" or "cylinder"
    double x = 0.0, y = 0.0, z = 0.0;
    double w = 0.0, h = 0.0, d = 0.0;
    double diameter = 0.0, length = 0.0;
    double ax = 0.0, ay = 0.0, az = 1.0;

    bool operator==(const BodySolid&) const = default;
};

struct ConnectorDef {
    std::string gender;  // "pin" or "socket" (contact gender of the insert)
    std::string shell;   // shell size code
    FaceOutline face;
    std::vector<Cavity> cavities;
    std::vector<BodySolid> body;  // envelope model; empty = a box from the face size (the STEP file `step` wins)

    const Cavity* cavity(std::string_view name) const {
        for (const Cavity& c : cavities)
            if (c.name == name) return &c;
        return nullptr;
    }
    bool operator==(const ConnectorDef&) const = default;
};

// A further manufacturer part number for the same library part (an approved alternate, BOM-04).
struct ManufacturerPn {
    std::string manufacturer;
    std::string mpn;

    bool operator==(const ManufacturerPn&) const = default;
};

struct Part {
    PartKind kind = PartKind::Other;
    // Company (internal) part number, free format (BOM-04, LIB-12). When set it is the lookup key and the part
    // number harnesses refer to; the manufacturer part numbers then find the part too.
    std::string internalPn;
    std::string mpn;  // manufacturer part number: the lookup key when there is no internal one; may then be empty
    std::vector<ManufacturerPn> otherMpns;  // further approved manufacturer part numbers
    std::string manufacturer;
    std::string description;
    std::string family;
    std::string datasheet;  // URL, opened only on user request (NFR-04)
    std::string stepModel;  // path relative to the defining file (LIB-06)
    core::Json attributes = core::Json::object();  // kind-specific data (wire: awg, color...)
    std::optional<ConnectorDef> connector;          // kind == Connector
    // Backshells and accessories: their 3D body in the frame of the connector they go on (LIB-06).
    std::vector<BodySolid> body;

    // Where it came from (not part of the JSON schema).
    std::string generator;  // generator id when generated
    std::string source;     // file that defines it
    Layer layer = Layer::Builtin;

    // The part number the library knows it by: the internal one, else the manufacturer one.
    const std::string& key() const { return internalPn.empty() ? mpn : internalPn; }
};

// Parses and checks one part object. `path` prefixes error messages ("parts[3]").
core::Result<Part> partFromJson(const core::Json& j, const std::string& path);
core::Json toJson(const Part& p);

}  // namespace lvd::lib
