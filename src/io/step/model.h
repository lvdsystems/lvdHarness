// SPDX-License-Identifier: Apache-2.0
#pragma once
// Result of a STEP / IGES import: a simple product-structure tree (XC-06 groundwork), per-part
// persistent ID maps (XC-03), the linked-source record (XC-02) and the healing report (XC-05).

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "core/id_map.h"
#include "geom/shape.h"
#include "io/step/healing.h"
#include "io/step/linked_source.h"

namespace lvd::io::step_iges {

struct Color {
    float r = 0.7f, g = 0.7f, b = 0.7f, a = 1.0f;
};

struct ImportedNode {
    std::string name;
    std::string partName;                      // export: name of the shared prototype (part definition); `name` when empty
    geom::Transform transform;               // placement relative to the parent
    std::optional<geom::Shape> shape;          // set on leaf parts; shared between instances
    std::shared_ptr<const core::IdMap> ids;    // IDs of `shape` (shared between instances)
    std::optional<Color> color;
    // Per-face colours of `shape` (0xRRGGBBAA, 0 = none), indexed like the shape's face enumeration (geom/topology.h); shared between instances.
    std::shared_ptr<const std::vector<std::uint32_t>> faceColors;
    std::string layer;                         // first layer name, empty if none
    std::vector<ImportedNode> children;        // assembly components
};

enum class SourceFormat { Step, Iges };

struct ImportedModel {
    ImportedNode root;                         // synthetic root when the file has several roots
    LinkedSource source;
    SourceFormat format = SourceFormat::Step;
    HealingReport healing;                     // merged over all parts
    std::vector<std::string> warnings;         // English, no document content beyond names

    std::size_t partCount() const;             // leaf nodes carrying a shape
    std::size_t uniqueShapeCount() const;      // distinct shapes (instances share them)
};

}  // namespace lvd::io::step_iges
