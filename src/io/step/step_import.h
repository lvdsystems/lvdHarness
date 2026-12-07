// SPDX-License-Identifier: Apache-2.0
#pragma once
// STEP (AP203/AP214/AP242) and IGES import through the OCCT XDE readers (XC-01), with names,
// colours, layers and product structure; persistent IDs (XC-03); healing (XC-05); linked source
// (XC-02). Runs synchronously: call from a worker thread (INF-08) and use ctx for cancel/progress.

#include <filesystem>

#include "core/error.h"
#include "core/progress.h"
#include "io/step/healing.h"
#include "io/step/model.h"

namespace lvd::io::step_iges {

struct ImportOptions {
    HealingOptions healing;
    bool generateIds = true;       // XC-03
    bool readColors = true;
    bool readNames = true;
    bool readLayers = true;
    // Directory of the native document that will own the link; empty => the file's own directory.
    std::filesystem::path documentDir;
    std::uint64_t maxFileBytes = 2ull << 30;  // refuse absurd inputs (hostile input rule)
};

// Detects STEP vs IGES from the file extension and, failing that, the first bytes.
core::Result<ImportedModel> importFile(const std::filesystem::path& file, const ImportOptions& opt = {},
                                       const core::OpContext& ctx = {});

}  // namespace lvd::io::step_iges
