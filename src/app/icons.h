// SPDX-License-Identifier: Apache-2.0
#pragma once
// Application icons (UI-01): line icons drawn in code on a 24-unit grid, so they need no image files or licences,
// stay sharp at any size and screen scale, and take their colours from the palette (light and dark themes).
// Strokes use the window text colour; the "add" badge and accents use the highlight colour.

#include <QIcon>
#include <QToolButton>

namespace lvd::app {

enum class Icon {
    // Netlist toolbar
    AddWire,
    AddSplice,
    AddTerminal,
    AddComponent,
    Delete,
    ZoomFit,
    TidyWires,
    MakeCable,
    // Stage bar
    StageNetlist,
    StageLayout,
    StageRoute3d,
    StageFormboard,
    StageLabels,
    StageDrawings,
    StageBom,
    // Layout page
    CreateNodes,
    AddBranchPoint,
    DrawSegments,
    AddCovering,
    AddHeatShrink,
    AddTie,
    LengthsFromTopology,
    FixedLengths,
    // Output and export buttons
    ExportPdf,
    ExportTiledPdf,
    ExportDxf,
    ExportCsv,
    ExportExcel,
    ExportJson,
    Print,
    PegList,
    PrinterData,
    LabelSheet,
    AddIdLabel,
    AddLabel,
    ArrangeSheet,
    // 3D stage
    ImportContext,
    RemoveContext,
    ViewIso,
    ViewTop,
    ViewFront,
    ViewRight,
    PlaceFromLayout,
    FourViews,
    ExportStep,
    AddClamp,
    Interference,
};

QIcon icon(Icon id);

// A flat icon-only button for a page bar: `text` stays as its text (accessibility, tests) and heads the tooltip,
// followed by `tip` when given.
QToolButton* iconButton(QWidget* parent, Icon id, const QString& text, const QString& tip = {});

}  // namespace lvd::app
