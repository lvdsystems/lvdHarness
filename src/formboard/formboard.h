// SPDX-License-Identifier: Apache-2.0
#pragma once
// Formboard / needle bed (SPEC FRM-01..07): the flattened harness (layout::flatten, exact lengths) placed on a board
// of the harness' BoardSettings, with pegs, connector holders, covering extents and the wires of each run.
// Board coordinates are mm from the top-left corner of the board, y downwards; the peg CSV and the DXF use the
// bottom-left corner with y upwards, as drilling machines and CAD do.

#include <optional>
#include <string>
#include <vector>

#include "core/document.h"
#include "core/harness.h"
#include "core/units.h"
#include "lib/library.h"

namespace lvd::formboard {

struct Peg {
    core::Point2 at;
    std::string reason;  // "branch", "connector", "run"; "manual" for a peg placed by hand (FRM-04)
};

struct Holder {
    core::Id connector;
    std::string refdes;
    std::string part;
    core::Point2 at;      // connector node position
    double angle = 0.0;   // radians: direction from the connector into the harness
    // FRM-05: the connector face as the operator sees it on the board, from the wire side (the mating face mirrored
    // left to right), key up (towards the top of the board); drawn upright in a box of `faceSize` mm centred on
    // `faceAt`, beyond the holder. Unset when the part is not in the library.
    std::optional<lib::ConnectorDef> face;
    core::Point2 faceAt;
    double faceSize = 0.0;
};

// FRM-05: the face view of a holder in board mm (y down): outline, cavities with their names, and the key mark (a
// triangle at the top of the outline). Shared by the formboard page, the PDF and the DXF.
struct FaceGeometry {
    std::string outline;  // "rectangular", "circular", "dsub" (drawn as a trapezoid)
    std::vector<core::Point2> polygon;  // outline corners (rectangular, dsub)
    core::Point2 centre;
    double radius = 0.0;                // circular outline
    struct Hole {
        core::Point2 at;
        std::string name;
    };
    std::vector<Hole> cavities;
    double cavityRadius = 0.0;
    std::vector<core::Point2> key;      // triangle
};
FaceGeometry faceGeometry(const Holder& h);

struct Run {
    core::Id segment;
    std::string name;
    core::Point2 a, b;
    double length = 0.0;
    double diameter = 0.0;  // drawn width: the bundle diameter, or the width of a flat cable band (NET-22)
    bool flat = false;      // a flat cable alone on the run, laid flat on the board
    bool loopCut = false;  // closes a loop: drawn between its ends, not at its length
    std::vector<std::string> wires;
};

struct CoverMark {
    core::Point2 a, b;  // extent on the run
    std::string part;
    std::string runName;
    double start = 0.0, end = 0.0;  // mm from node a of the segment, printed at the end marks (FRM-06)
    double angle = 0.0;             // run direction (radians), for the end marks across the bundle
    double width = 0.0;             // drawn width (mm): bundle diameter plus a margin
};

// Wires leaving a branch point (or splice) along one of its runs (FRM-06).
struct BranchExit {
    core::Point2 at;      // on the run, a short way from the node
    double angle = 0.0;   // run direction away from the node (radians)
    std::string node;     // node name
    std::string run;      // segment name
    double diameter = 0.0;  // drawn bundle width of the run (mm)
    std::vector<std::string> wires;
};

// Label position (FRM-06, LBL-05): the labels at one place of a run, e.g. the markers of all wires ending at a
// connector, are one mark.
struct LabelMark {
    core::Point2 at;
    double angle = 0.0;            // run direction (radians)
    std::string kind;              // "wire marker", "connector flag", "identification", "custom"
    std::vector<std::string> texts;
    double distance = 0.0;         // mm from node a of the segment
};

// Cable tie position (FRM-06): at each branch exit and at every run peg, and the ties placed by hand.
struct Tie {
    core::Point2 at;
    double angle = 0.0;  // run direction (radians); the tie is drawn across it
};

struct Board {
    core::BoardSettings settings;
    core::Units units;  // PRJ-10: units of the dimension texts (the drawing itself is 1:1 in mm)
    std::vector<Run> runs;
    std::vector<Peg> pegs;
    std::vector<Holder> holders;
    std::vector<CoverMark> coverings;
    std::vector<BranchExit> exits;
    std::vector<Tie> ties;
    std::vector<LabelMark> labels;
    std::vector<std::pair<core::Point2, std::string>> nodeLabels;  // branch and splice names
    core::Point2 min, max;  // extent of the harness on the board (holders included)
    core::Point2 offset;    // board position = flattened layout position + offset
    bool fits = true;
    std::string problem;  // empty when the board is usable
};

// Places the harness centred on the board. Returns a board with a problem when there is no topology. `units`: the
// project units for the texts (lengths of runs, covering marks).
Board build(const core::Harness& h, const lib::Library* library = nullptr, const core::Units& units = {});
// A length as the board texts show it: mm with no or 1 decimal, inches with 2.
std::string lengthText(const core::Units& u, double mm);

// FRM-04: the user's changes to the pegs of `b` (built from the document's harness), each one undo step. Positions
// are board mm (as Board::pegs). removePeg and movePeg take the peg nearest to the point within 6 mm: a peg placed by
// hand is deleted or moved, a proposed one is remembered as removed (moving it adds a peg by hand). resetPegs goes
// back to the proposed pegs.
core::Result<void> addPeg(core::HarnessDocument& doc, const Board& b, core::Point2 at);
core::Result<void> removePeg(core::HarnessDocument& doc, const Board& b, core::Point2 at);
core::Result<void> movePeg(core::HarnessDocument& doc, const Board& b, core::Point2 from, core::Point2 to);
void resetPegs(core::HarnessDocument& doc);

// FRM-03: a layout of the harness that fits its board, when the present one does not. Lengths never change: the
// whole harness is turned (steps of 15 degrees) and, when that is not enough, folded at a node of its longest path
// (the rest of the harness turned back by 90, 135 or 160 degrees, either way), the gentlest fold first. Returns the
// new node positions (layout coordinates) and a description, or nullopt when nothing fits.
struct FitProposal {
    std::vector<std::pair<core::Id, core::Point2>> positions;
    std::string description;  // e.g. "turned by 30 degrees", "folded at N3 by 135 degrees, turned by 90 degrees"
    double width = 0.0, height = 0.0;  // extent with holders
};
std::optional<FitProposal> fitToBoard(const core::Harness& h, const lib::Library* library = nullptr);
// Applies a proposal as one undo step.
void applyFit(core::HarnessDocument& doc, const FitProposal& proposal);

// Peg drilling list (FRM-07): "peg,x_mm,y_mm,reason" from the bottom-left corner of the board, '.' decimals.
std::string pegCsv(const Board& b);

// DXF (AutoCAD R12 ASCII): layers BOARD, BUNDLE, PEGS, HOLDERS, COVERINGS, TIES, LABELS, TEXT; millimetres; y upwards.
std::string dxf(const Board& b, const std::string& title);

}  // namespace lvd::formboard
