// SPDX-License-Identifier: Apache-2.0
#pragma once
// XC-05: configurable, logged healing (ShapeFix; sewing for IGES) with a report of what changed.

#include <string>
#include <vector>

#include "core/error.h"
#include "core/progress.h"
#include "geom/shape.h"

namespace lvd::io::step_iges {

struct HealingOptions {
    bool enabled = true;
    double precision = 1e-6;       // mm; working precision of ShapeFix
    double minTolerance = 0.0;     // mm; 0 = leave unchanged
    double maxTolerance = 1e-2;    // mm; tolerances above are reduced/limited
    bool fixSolid = true;
    bool fixShell = true;
    bool fixFace = true;
    bool fixWire = true;
    bool fixSameParameter = true;
    bool fixVertexPosition = false;
    bool sew = false;              // sewing of loose faces (default on for IGES by the importer)
    double sewingTolerance = 1e-4; // mm
    bool checkValidity = true;     // run BRepCheck before/after (adds time on large models)
};

struct HealingReport {
    bool performed = false;        // false when disabled or the shape was skipped
    bool changed = false;          // true when anything was modified
    bool sewingPerformed = false;
    bool validBefore = true;
    bool validAfter = true;
    bool validityChecked = false;
    std::size_t facesBefore = 0, facesAfter = 0;
    std::size_t edgesBefore = 0, edgesAfter = 0;
    std::size_t verticesBefore = 0, verticesAfter = 0;
    double maxToleranceBefore = 0; // mm
    double maxToleranceAfter = 0;  // mm
    std::size_t sewFreeEdges = 0, sewMultipleEdges = 0;
    std::vector<std::string> actions;  // short English descriptions, e.g. "ShapeFix modified the shape"

    // Accumulates another report (used when a document holds several parts).
    void merge(const HealingReport& o);
};

struct HealResult {
    geom::Shape shape;
    HealingReport report;
};

// Never throws; on kernel failure the original shape is returned unchanged with an action noting it.
core::Result<HealResult> healShape(const geom::Shape& s, const HealingOptions& opt,
                                   const core::OpContext& ctx = {});

}  // namespace lvd::io::step_iges
