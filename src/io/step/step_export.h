// SPDX-License-Identifier: Apache-2.0
#pragma once
// STEP AP242 export with product structure, names, colours and layers (XC-01). Semantic PMI
// (threads, holes) is a later phase. Synchronous: call from a worker (INF-08).

#include <filesystem>

#include "core/error.h"
#include "core/progress.h"
#include "io/step/model.h"

namespace lvd::io::step_iges {

enum class StepSchema { Ap203, Ap214, Ap242 };

struct ExportOptions {
    StepSchema schema = StepSchema::Ap242;
    bool writeColors = true;
    bool writeNames = true;
    bool writeLayers = true;
};

// Instances that share the same geom::Shape are written once and referenced (proper STEP reuse).
core::Result<void> exportStep(const ImportedNode& root, const std::filesystem::path& file,
                              const ExportOptions& opt = {}, const core::OpContext& ctx = {});

// Single-part convenience.
core::Result<void> exportStep(const geom::Shape& shape, const std::filesystem::path& file,
                              const ExportOptions& opt = {}, const core::OpContext& ctx = {});

// IGES 5.3 geometry-only export (no product structure / colours). Mainly for interoperability tests.
core::Result<void> exportIges(const geom::Shape& shape, const std::filesystem::path& file,
                              const core::OpContext& ctx = {});

}  // namespace lvd::io::step_iges
