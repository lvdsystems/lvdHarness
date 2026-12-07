// SPDX-License-Identifier: Apache-2.0
#pragma once
// STEP AP242 export of the harness (STP-01..04): one assembly named after the harness part number and revision,
// with
//   - a bundle per segment: true diameter, along the 3D path with its bends (cylinders and torus sections);
//   - a covering per covering record, over its range of the segment, the bundle plus its wall ("wall_mm", 0.5 mm
//     when unknown);
//   - a body per connector node: the vendor STEP model of its part when the library has one (LIB-06), otherwise the
//     simplified body from the library generator (LIB-03), oriented by the node axis; a ball per splice, terminal and
//     component node;
//   - a ring per routing aid (R3D-07), named after its part;
//   - optionally (STP-03) every bundle as its individual wires and cables: round strands packed in rings about the
//     centre line, each swept along the bends, named after the wire and coloured after its first colour;
//   - optionally the mechanical context, read again from its STEP file, in its own coordinates.
// Names, part numbers and colours are written (STP-02); coordinates are those of the mechanical context, so the
// file drops into the mechanical assembly in place (STP-04). Nodes not placed in 3D are exported where the 3D stage
// shows them (layout plane, Z = 0).

#include <array>
#include <filesystem>
#include <string>
#include <vector>

#include "core/error.h"
#include "core/harness.h"
#include "core/progress.h"
#include "lib/library.h"
#include "route3d/harness3d.h"

namespace lvd::route3d {

// What the export needs from the harness and the library, as plain data. Built on the thread that owns the library
// (its Lua generators are not thread-safe); the solids are then made and written on any thread.
struct StepModel {
    struct Strand {  // STP-03: one wire or cable of a bundle, offset (u, v) from the centre line in the start frame
        std::string name;
        double u = 0.0, v = 0.0, radius = 0.0;
        std::array<float, 3> color{};
    };
    struct Tube {
        std::string name, partName;
        std::vector<PathPiece> pieces;
        double radius = 0.0;
        double bandWidth = 0.0, bandThickness = 0.0;  // NET-22: a flat cable band instead of a round tube
        core::Point3 bandAcross{};                     // its width direction at the start
        std::vector<core::Point3> bandFolds;           // its folds (sharp corners of the path)
        std::array<float, 3> color{};
        bool covering = false;
        std::vector<Strand> strands;  // bundles only
    };
    struct Body {
        std::string name, partName;
        core::Point3 at;
        double size = 0.0;              // ball diameter (no solids)
        std::vector<Solid3d> solids;    // connector body, world coordinates
        std::string stepFile;           // vendor STEP replacing the solids (LIB-06)
        core::Point3 ux{1, 0, 0}, uy{0, 1, 0}, uz{0, 0, 1};  // frame of the vendor model, origin `at`
        std::array<float, 3> color{};
    };
    std::string name;
    std::vector<Tube> tubes;
    std::vector<Body> bodies;
};
StepModel harnessStepModel(const core::Harness& h, const lib::Library* library);

struct StepExportOptions {
    // Absolute path of the mechanical context STEP to include (STP-03); empty: the harness alone.
    std::filesystem::path context;
    bool individualWires = false;  // STP-03: bundles as their wires instead of one solid each
};

struct StepExportReport {
    std::size_t bundles = 0, coverings = 0, bodies = 0, wires = 0, vendorModels = 0;
    bool withContext = false;
};

// Makes the solids and writes the file. No library access: safe on a worker thread.
core::Result<StepExportReport> exportStepModel(const StepModel& model, const std::filesystem::path& file,
                                               const StepExportOptions& options = {}, const core::OpContext& ctx = {});
// Both steps on the calling thread.
core::Result<StepExportReport> exportHarnessStep(const core::Harness& h, const lib::Library* library, const std::filesystem::path& file,
                                                 const StepExportOptions& options = {}, const core::OpContext& ctx = {});

}  // namespace lvd::route3d
