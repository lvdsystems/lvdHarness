// SPDX-License-Identifier: Apache-2.0
#pragma once
// The harness in 3D (R3D-02..R3D-08). A node placed in the 3D stage keeps its own position (Node::position3d); one
// not placed yet is shown where the 2D layout puts it, on the plane Z = 0 (layout Y down becomes 3D Y up), so the
// topology is visible from the start. A segment runs from node a through its control points (Segment::path3d) to
// node b in straight lines.
//
// R3D-08: when both ends of a segment are placed, its 3D length is the length of that path. A free segment
// (Segment::fixed false) takes it as its length, in the same undo step as the 3D edit, and the Auto wire lengths
// follow; a fixed segment keeps its typed length and is reported when the path is longer than it, or much shorter.

#include <map>
#include <memory>
#include <optional>
#include <set>
#include <utility>
#include <vector>

#include "core/document.h"
#include "core/harness.h"
#include "layout/layout.h"
#include "lib/library.h"
#include "render/scene.h"

namespace lvd::route3d {

// R3D-05: a segment path with its corners rounded. At every control point the bundle bends on an arc of the
// segment's minimum bend radius (layout::minBendRadius, at least the bundle diameter); when the straight runs on
// either side are too short for it (half a run between two bends, a whole run next to a node), the arc is made
// as large as fits and the corner is listed in `tight` (CHK-07). See segmentPath for connectors and clamps.
struct PathPiece {
    bool arc = false;
    core::Point3 a, b;        // ends
    core::Point3 centre;      // arc: centre, normal of its plane, radius and turning angle (radians)
    core::Point3 normal;
    double radius = 0.0;
    double angle = 0.0;
    int point = -1;      // arc: the control point it rounds (Segment::path3d index)
    bool tight = false;  // arc: smaller than the radius asked for (CHK-07)
    double length() const;
    core::Point3 arcPoint(double phi) const;  // arc: the point at angle `phi` from its start
    core::Point3 at(double t) const;          // the point at fraction `t` (0..1) of the piece
};
struct TightBend {
    int point = 0;        // control point index (Segment::path3d); -1 for the bend behind a connector
    double radius = 0.0;  // what fits
    core::Id node;        // the connector node, for the bend behind it (R3D-11)
};
struct BentPath {
    std::vector<PathPiece> pieces;
    std::vector<core::Point3> samples;  // polyline through the pieces, arcs every 10 degrees at most
    double length = 0.0;
    double radius = 0.0;                // radius asked for
    std::vector<TightBend> tight;
};
BentPath bendPath(const std::vector<core::Point3>& pts, double radius);

// The general form: corners of a polyline where only some vertices bend, and where the first `straightNext` mm of
// the run after a vertex must stay straight (behind a connector, through a clamp).
struct BendVertex {
    core::Point3 at;
    int point = -1;             // control point it belongs to (Segment::path3d index), -1 for none
    bool bend = true;           // an interior vertex that may be rounded
    double straightNext = 0.0;  // mm of the run to the next vertex kept straight
    core::Id node;              // the connector node of a bend behind it
};
BentPath bendVertices(const std::vector<BendVertex>& v, double radius);

// R3D-05, R3D-07, R3D-11: the path of a segment as the bundle takes it. `pts` runs from node a through the control
// points to node b. Behind a connector node the bundle runs straight along the rear axis (Node::axis3d, else
// towards the first point) for the depth of its body (library solids, 15 mm without them) plus the part attribute
// `straight_exit_mm` of the connector or its accessories, then bends. A control point carrying a routing aid is a
// through point: the bundle passes it along the direction it has there (the mean of the runs on either side),
// straight for the aid's `width_mm`, with tangent arcs before and after. Otherwise as bendPath.
// `sharp`: control points that stay sharp corners (the folds of a flat cable band).
BentPath segmentPath(const core::Harness& h, const core::Segment& s, const std::vector<core::Point3>& pts, double radius,
                     const lib::Library* library, const std::set<int>* sharp = nullptr);
// Where the bundle leaves a connector node, in its frame (R3D-11): the rear of its body along its axis, or the
// cable exit of its backshell or its own cable outlet (part attributes `exit_point` and `exit_dir`, [x, y, z]; the
// backshell's wins); then straight for
// `straight` mm before the first bend (body depth plus `straight_exit_mm` without a backshell, the backshell's
// or connector's `straight_exit_mm` with one).
struct ConnectorExit {
    core::Point3 point{0, 0, 0};
    core::Point3 dir{0, 0, 1};
    double straight = 0.0;
    bool backshell = false;    // an explicit exit (a backshell's, or the connector's own outlet)
    bool passThrough = false;  // an IDC connector: a flat cable may pass straight through it (NET-24)
};
ConnectorExit connectorExit(const core::Harness& h, const core::Node& n, const lib::Library* library);
// The straight run behind a connector node (R3D-11), 0 for other nodes.
double straightExit(const core::Harness& h, const core::Node& n, const lib::Library* library);

// One solid of a connector body in world coordinates (LIB-03): a box (centre `origin`, sizes w x h x d along ux, uy,
// uz) or a cylinder (axis from `origin` along uz for `length`).
struct Solid3d {
    bool cylinder = false;
    core::Point3 origin;
    core::Point3 ux{1, 0, 0}, uy{0, 1, 0}, uz{0, 0, 1};
    double w = 0.0, h = 0.0, d = 0.0;
    double diameter = 0.0, length = 0.0;
};
// The body of a connector node: its frame (origin at the mating face, uz towards the rear: Node::axis3d, or away
// from the first point of its segment) and the solids of its library part, or a box from the face size (20 mm when
// unknown). `stepFile`: the vendor STEP model of the part (LIB-06), used instead of the solids by the STEP export.
struct NodeBody {
    core::Point3 origin, ux{1, 0, 0}, uy{0, 1, 0}, uz{0, 0, 1};
    std::vector<Solid3d> solids;  // the connector's, then from `accessoryFrom` on those of its backshell and accessories
    std::size_t accessoryFrom = 0;
    std::string stepFile;  // absolute path, empty when none (replaces the connector's solids only)
    bool fromLibrary = false;
};

// NET-22: a segment that carries one flat cable and nothing else is a flat band (part attributes `width_mm`,
// `thickness_mm`) instead of a round bundle.
// A flat cable bends only across its flat side. A turn in its own plane is a fold (a crease): the band is mirrored
// about the crease line and turns over; the corner stays sharp and has no minimum radius (NET-22).
struct BandFold {
    int point = -1;        // control point (Segment::path3d index)
    double angle = 0.0;    // degrees the path turns there
    core::Point3 at;       // the corner
    double distance = 0.0; // mm from node a of the segment along the path
};
struct FlatBand {
    double width = 0.0, thickness = 0.0;
    core::Point3 across{};         // width direction where the band starts (node a); zero: chosen by bandBoxes
    std::vector<BandFold> folds;
};
// The width direction at the start of a band through `pts` (node a, control points, node b) and its folds: `start`
// is the width direction wanted at node a (the contact rows of an IDC connector), zero for none; then the first
// turn is made a bend across the flat side where possible.
FlatBand bandCourse(const std::vector<core::Point3>& pts, core::Point3 start, double width, double thickness);
// The band as boxes along a polyline (centre, frame: ux across the band, uy its normal, uz along it; length): it
// starts with width direction `across` (zero: flat to world Z), carried along the bends without twist and mirrored
// at the `folds` (points of the polyline).
struct BandBox {
    core::Point3 centre, ux, uy, uz;
    double length = 0.0;
};
std::vector<BandBox> bandBoxes(const std::vector<core::Point3>& samples, core::Point3 across = {}, const std::vector<core::Point3>& folds = {});
// The band as a continuous strip: cross-sections (edges and normal of its mid-plane) along the samples, joined
// smoothly at the bends. At a fold the strip is cut along the crease and goes on mirrored, one thickness up: the two
// layers overlap in the corner triangle, as a folded strip of paper does.
struct BandSection {
    core::Point3 left, right, normal;
};
std::vector<BandSection> bandSections(const std::vector<core::Point3>& samples, core::Point3 across, const std::vector<core::Point3>& folds,
                                      double width, double thickness);
// The strip as a solid mesh (faces, sides and end caps), world coordinates.
std::shared_ptr<core::Mesh> bandMesh(const std::vector<BandSection>& sections, double thickness);

struct Placement {
    std::map<core::Id, core::Point3> node;                  // every node of the harness
    std::map<core::Id, bool> placed;                        // the node has its own 3D position
    std::map<core::Id, std::vector<core::Point3>> path;     // every segment: node a, control points, node b
    std::map<core::Id, BentPath> bent;                      // every segment: the path with its bends
    std::map<core::Id, double> length3d;                    // segments with both ends placed: length along the bends
    std::map<core::Id, core::Point3> axis;                  // connector nodes: unit axis towards the rear
    std::map<core::Id, NodeBody> bodies;                    // connector nodes
    std::map<core::Id, FlatBand> bands;                     // segments that are a flat cable alone (NET-22)
};
// `library` resolves the wire and cable parts for the bend radius (diameters are estimated without it).
Placement place(const core::Harness& h, const lib::Library* library = nullptr);
Placement place(const core::Harness& h, const layout::Analysis& a, const lib::Library* library);

double pathLength(const std::vector<core::Point3>& pts);

// Fixed segments whose 3D path disagrees with the typed length: longer (the bundle cannot reach) or more than
// `slack` shorter (the bundle would hang loose).
struct LengthNote {
    core::Id segment;
    double length = 0.0;    // typed
    double length3d = 0.0;  // of the path
};
std::vector<LengthNote> fixedLengthNotes(const core::Harness& h, const lib::Library* library = nullptr, double slack = 50.0);

// ---- edits: one undo step each; free segment lengths and Auto wire lengths updated in the same step ---------

// Positions rounded to 0.1 mm.
void moveNodes3d(core::HarnessDocument& doc, const std::vector<std::pair<core::Id, core::Point3>>& moves,
                 const lib::Library* library = nullptr);
core::Result<void> setSegmentPath3d(core::HarnessDocument& doc, const core::Id& segment, std::vector<core::Point3> points,
                                    const lib::Library* library = nullptr);
// Gives every node without a 3D position the one it is shown at (layout plane, Z = `z`; once some nodes are placed,
// beside its placed neighbour at the layout offset, see place()). Returns how many.
std::size_t placeFromLayout(core::HarnessDocument& doc, double z = 0.0, const lib::Library* library = nullptr);
// Free segment lengths from 3D (for use inside a group).
core::CommandList lengthCommands(const core::Harness& h, const lib::Library* library = nullptr);
// Brings the free segment lengths (and the Auto wire lengths) in line with the 3D paths as they are computed now,
// e.g. after opening a file saved by a version that drew bends differently. One undo step; returns the names of
// the segments whose length changed (empty: nothing done).
std::vector<std::string> updateLengthsFrom3d(core::HarnessDocument& doc, const lib::Library* library = nullptr);

// R3D-08 with NET-17: a move of one node in 3D, as a drag in the layout. Its side of the tree (layout::dragSide)
// follows rigidly, with the control points of the segments inside it (placed nodes only). When `keepFixed`, the
// segment to the anchor has a fixed length and the anchor is placed, the node goes from the point before it (the
// last control point, or the anchor) towards `target`, at the distance where the bent 3D path has the fixed length:
// it turns about the anchor and cannot be pulled further. Otherwise it goes to `target`.
struct NodeMove3d {
    std::map<core::Id, core::Point3> nodes;               // new positions
    std::map<core::Id, std::vector<core::Point3>> paths;  // new control points
    std::map<core::Id, core::Point3> aids;                // routing aids on the carried segments
    core::Id segment;     // to the anchor; empty when none
    double length = 0.0;  // its 3D length afterwards
    bool fixed = false;   // that segment has a fixed length
    bool held = false;    // ... and it was kept
};
NodeMove3d planNodeMove3d(const core::Harness& h, const layout::Analysis& an, const lib::Library* library, const core::Id& node,
                          core::Point3 target, bool keepFixed = true);
// The harness with the move applied (preview while dragging).
core::Harness withMove(core::Harness h, const NodeMove3d& m);
// Stores the move (positions rounded to 0.1 mm). One undo step.
void applyNodeMove3d(core::HarnessDocument& doc, const NodeMove3d& m, const lib::Library* library = nullptr);
// Where control point `index` of a fixed segment with both ends placed may go on the way from `from` to `target`:
// the furthest point that keeps the bent path no longer than the fixed length (a shorter path leaves slack). Free
// segments, and paths already too long at `from`, take `target`.
core::Point3 limitControlPoint(const core::Harness& h, const layout::Analysis& an, const lib::Library* library,
                               const core::Id& segment, int index, core::Point3 from, core::Point3 target);

// R3D-02: sets (or clears, back to automatic) the orientation of a connector node. One undo step.
core::Result<void> setNodeAxis3d(core::HarnessDocument& doc, const core::Id& node, std::optional<core::Point3> axis);
// R3D-02: the connector's roll about its axis in degrees (normalised to [0, 360), 0.01 degree; 0 clears it). The
// key ("up" of the face view, library y) is turned by it from the reference: world +Z across the axis (+Y for a
// vertical axis). One undo step.
core::Result<void> setNodeRoll3d(core::HarnessDocument& doc, const core::Id& node, double degrees);
// The roll that turns the key of a connector with `axis` towards `keyDirection` (projected across the axis).
double rollToward(const core::Point3& axis, const core::Point3& keyDirection);

// R3D-07: puts a routing aid (clamp, tie base, grommet) on `segment` at the point of its 3D path nearest to `at`; a
// control point is added there unless one is within 1 mm, and the aid takes its position. Moving that control point
// moves the aid. One undo step.
core::Result<core::Id> addRoutingAid(core::HarnessDocument& doc, const core::Id& segment, core::Point3 at, const core::PartRef& part,
                                     const lib::Library* library = nullptr);
// Distance from an aid to the path of its segment through its control points (0 when on it); -1 when not placed.
double aidOffPath(const core::Harness& h, const Placement& p, const core::RoutingAid& aid);

// ---- drawing ---------------------------------------------------------------------------------------------

// What a scene instance of the harness stands for.
struct HarnessPick {
    enum class Kind { Node, Segment, ControlPoint, Aid };
    Kind kind = Kind::Node;
    core::Id id;      // node, segment or routing aid
    int point = -1;   // ControlPoint: index in Segment::path3d
};

constexpr std::uint32_t kHarnessUserBit = 0x80000000u;  // userId of harness instances; context parts use small ids

// Instances of the harness in a render::Scene: a tube of the bundle diameter for every straight run of a segment,
// a ball at every bend, the body of every connector (its library solids, blue), a ball for every other node (dark;
// not yet placed nodes translucent), a ring for every routing aid (green). Rebuilt on every change; unit meshes are
// added to a scene once.
class HarnessLayer {
public:
    void build(render::Scene& scene, const core::Harness& h, const Placement& p, const layout::Analysis& a,
               const std::vector<core::Id>& selected = {}, const std::optional<core::Id>& showPointsOf = {});
    void clear(render::Scene& scene);
    std::optional<HarnessPick> pick(std::uint32_t userId) const;
    const std::vector<render::InstanceId>& instances() const { return m_instances; }

private:
    const render::Scene* m_scene = nullptr;
    std::uint64_t m_epoch = 0;
    render::MeshHandle m_cylinder = 0, m_sphere = 0, m_cube = 0;
    std::vector<render::MeshHandle> m_bands;  // NET-22: flat cable strips, reused from build to build
    std::vector<render::InstanceId> m_instances;
    std::vector<HarnessPick> m_picks;
};

// Unit meshes: a cylinder of diameter 1 from z = 0 to z = 1, a ball and a cube of size 1 centred on the origin.
std::shared_ptr<const core::Mesh> unitCylinder(int sides = 18);
std::shared_ptr<const core::Mesh> unitSphere(int rings = 10, int sides = 16);
std::shared_ptr<const core::Mesh> unitCube();

}  // namespace lvd::route3d
