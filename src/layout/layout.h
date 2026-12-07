// SPDX-License-Identifier: Apache-2.0
#pragma once
// Harness topology (SPEC NET-17, NET-18, NET-19): nodes (connector, splice, terminal, branch point) joined by
// segments with a length. Every wire is routed through the segments between the nodes of its two ends (shortest
// path, or the wire's own path when the user set one); its length can follow the route (LengthMode::Auto):
// route length + the allowance of the connectors at its ends. Each segment gets the wires it carries and an
// estimated bundle diameter.
//
// Edits of the topology go through the functions below: each is one undo step that also updates the lengths of the
// Auto wires, so lengths are never stale.

#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "core/document.h"
#include "core/validate.h"
#include "lib/library.h"

namespace lvd::layout {

struct WireRoute {
    std::vector<core::Id> segments;  // in order from the "from" end
    double routeLength = 0.0;        // sum of the segment lengths (mm)
    double length = 0.0;             // routeLength + end allowances (mm)
    bool routed = false;
    std::string problem;             // why it could not be routed (English)
};

struct SegmentLoad {
    std::vector<core::Id> wires;  // wires and cable cores through the segment
    int conductors = 0;
    double diameter = 0.0;        // estimated bundle diameter (mm), without coverings
    bool estimated = false;       // at least one outer diameter was estimated from the gauge
};

struct Analysis {
    std::map<core::Id, WireRoute> routes;
    std::map<core::Id, SegmentLoad> segments;
    std::vector<core::Issue> issues;  // unroutable wires, disconnected nodes, loops (warnings)
};

// Flattened topology (FRM-01): every segment at its true length, in the direction from its parent node to the child
// as given by the stored node positions; nodes without a position get a default direction (children spread around
// their parent). Each connected part is a tree grown from a root (its first connector node in file order);
// a segment that closes a loop is not followed and is listed in `cut` (drawn from its two placed ends).
struct Flat {
    std::map<core::Id, core::Point2> pos;
    std::map<core::Id, core::Id> parent;  // node -> parent node (roots absent)
    std::vector<core::Id> cut;
};
Flat flatten(const core::Harness& h);

// Node that represents the end of a wire (connector, splice or terminal node); empty when there is none.
core::Id nodeOf(const core::Harness& h, const core::Endpoint& e);

Analysis analyze(const core::Harness& h, const lib::Library* library = nullptr);

// Outer diameter of a wire or cable (mm): part attribute "od_mm" when present, otherwise an estimate from the
// gauge; `estimated` tells which. Cables: MIL-DTL-27500H Table IV factor A times the core diameter, plus
// 0.5 mm for a shield and 0.5 mm for a jacket.
double wireOd(const core::Harness& h, const core::Wire& w, const lib::Library* library, bool& estimated);
double cableOd(const core::Harness& h, const core::Cable& c, const lib::Library* library, bool& estimated);

// NET-22: width and thickness (mm) of the flat cable that is alone on a segment (part attributes `width_mm`,
// `thickness_mm`); nullopt when the segment carries anything else, or the part does not give them.
std::optional<std::pair<double, double>> flatBand(const core::Harness& h, const SegmentLoad& load, const lib::Library* library);

// Minimum bend radius of a segment (R3D-05, CHK-07): the largest over the wires and cables it carries of
// ratio x outer diameter. The ratio is the part attribute "min_bend_ratio", by default kDefaultBendRatio
// (TO VERIFY against the standard that applies to the harness, e.g. SAE AS50881 or the cable data sheet). A cable
// counts once, with its own diameter and part. 0 when the segment carries nothing.
constexpr double kDefaultBendRatio = 10.0;
struct BendRadius {
    double radius = 0.0;    // mm, of the bundle centre line
    std::string governing;  // name of the wire or cable that sets it
    bool estimated = false; // a diameter was estimated from the gauge
};
BendRadius minBendRadius(const core::Harness& h, const core::Id& segment, const Analysis& a, const lib::Library* library);

// Library parts that go on a bundle (NET-19, LIB-10): coverings by their attribute `covering_type` (heat_shrink,
// braid, tube, tape, other), cable ties (consumables with `consumable_type` = cable_tie) and the routing aids of the
// 3D stage (R3D-07: accessories with `routing_aid` = clamp, tie_base or grommet, with bundle_min_mm/bundle_max_mm).
enum class BundlePart { HeatShrink, Braid, Tube, Tape, OtherCovering, Tie, Clamp, TieBase, Grommet };
std::optional<BundlePart> bundlePartOf(const lib::Part& p);
// Library records of that type, smallest first (by id_max_mm, or bundle_max_mm for ties).
std::vector<const lib::Part*> bundleParts(const lib::Library& library, BundlePart type);
// The part of that type for a bundle of `diameter` mm: the smallest that fits over it (id_max_mm or bundle_max_mm >=
// diameter) and still closes on it (id_min_mm or bundle_min_mm <= diameter) when there is one; otherwise the
// smallest that fits over it; nullptr when none fits or the diameter is unknown and the type has several sizes.
const lib::Part* suggestBundlePart(const lib::Library& library, BundlePart type, double diameter);

// ---- edits (each one undo step, Auto wire lengths updated in the same step) ------------------------------------

// Creates a node for every connector, splice, terminal and component that has none: placed from its netlist diagram
// position on a new layout, in a column right of the existing one otherwise. One undo step.
std::size_t ensureTerminationNodes(core::HarnessDocument& doc);
core::Id addBranchPoint(core::HarnessDocument& doc, core::Point2 position);
// A segment drawn with the mouse is created free (its length is the drawn distance), a typed one fixed.
core::Result<core::Id> addSegment(core::HarnessDocument& doc, const core::Id& a, const core::Id& b, double length, bool fixed = true);
core::Result<void> updateSegment(core::HarnessDocument& doc, const core::Segment& s);
// nodes, segments (with their coverings, ties and labels), coverings, ties and labels
core::Result<void> removeTopologyObjects(core::HarnessDocument& doc, const std::vector<core::Id>& ids);
// Coverings (NET-19): start/end in mm from node a of the segment; default the whole segment. Nested coverings are
// separate records on the same segment.
core::Result<core::Id> addCovering(core::HarnessDocument& doc, const core::Id& segment, const core::PartRef& part,
                                   std::optional<double> start = {}, std::optional<double> end = {});
core::Result<void> updateCovering(core::HarnessDocument& doc, const core::Covering& c);
// Cable ties (NET-19, FRM-06): at `position` mm from node a of the segment (0 <= position <= length).
core::Result<core::Id> addTie(core::HarnessDocument& doc, const core::Id& segment, double position, const core::PartRef& part);
core::Result<void> updateTie(core::HarnessDocument& doc, const core::Tie& t);
void moveNodes(core::HarnessDocument& doc, const std::vector<std::pair<core::Id, core::Point2>>& moves);
// What moves when `node` is dragged together with the nodes in `moving` (FRM-02, NET-17): the neighbour that stays
// (`anchor`: of the neighbours not dragged, the one whose side of the tree has the most nodes, the parent on a tie;
// so a connector at the end of a branch moves alone), the segment to it, and the nodes on the dragged side (`node`
// first). Without an anchor (no segment, or every neighbour dragged too) only `node` moves.
struct DragSide {
    core::Id anchor;
    core::Id segment;
    std::vector<core::Id> nodes;
};
DragSide dragSide(const core::Harness& h, const Flat& f, const core::Id& node, const std::set<core::Id>& moving);
// Where `node` lands when dropped at `target` (positions `pos`, normally Flat::pos): on the circle of the segment
// length around the anchor for a fixed segment, at the drop point rounded to whole millimetres of length for a
// free one (when `stretchFree`). `length` receives the segment length that results.
core::Point2 dragTarget(const core::Harness& h, const std::map<core::Id, core::Point2>& pos, const DragSide& side,
                        const core::Id& node, core::Point2 target, bool stretchFree, double* length);
// Interactive move on the flattened layout: each dragged node goes to its dragTarget() and its side of the tree
// follows rigidly; a free segment to the anchor takes the new distance as its length (Auto wire lengths follow).
// The formboard passes stretchFree = false: there a drag only turns branches. All node positions are stored, so the
// picture is stable afterwards. One undo step.
void dragNodes(core::HarnessDocument& doc, const std::vector<std::pair<core::Id, core::Point2>>& moves, bool stretchFree = true);
// NET-17: marks segment lengths fixed (kept when dragging) or free (follow the drawing). One undo step.
core::Result<void> setSegmentsFixed(core::HarnessDocument& doc, const std::vector<core::Id>& segments, bool fixed);
core::Result<void> setAllowance(core::HarnessDocument& doc, const core::Id& connector, double mm);
// Sets every wire to LengthMode::Auto (or Fixed) and updates the lengths.
void setAllWireLengthMode(core::HarnessDocument& doc, core::LengthMode mode);

// Commands that bring the Auto wire lengths up to date with `h` (for use inside a group).
core::CommandList syncLengthCommands(const core::Harness& h);

}  // namespace lvd::layout
