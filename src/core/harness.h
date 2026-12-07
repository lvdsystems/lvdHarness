// SPDX-License-Identifier: Apache-2.0
#pragma once
// Harness data model (SPEC PRJ-01..06, NET-05..19). Plain value types: no Qt, no OCCT, no behaviour beyond
// lookups. Every object carries a persistent UUID (PRJ-02); names such as "W1" or "P2" are attributes.
// Lengths are millimetres (PRJ-10). Editing goes through core::HarnessDocument (document.h), which records
// undo steps and notifies observers.

#include <algorithm>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace lvd::core {

using Id = std::string;  // canonical lower-case UUID text

// Reference to a library part: a static record (library empty or the record's file) or a part number
// decoded by a generator (library = generator id, e.g. "dsub").
struct PartRef {
    std::string library;
    std::string mpn;

    bool empty() const { return mpn.empty(); }
    bool operator==(const PartRef&) const = default;
};

// Position of an object on the netlist diagram (NET-01), in diagram units (1 unit = 1 mm on a 1:1 sheet).
// Absent until the user places the object; the editor lays out unplaced objects automatically.
struct Point2 {
    double x = 0.0;
    double y = 0.0;

    bool operator==(const Point2&) const = default;
};

// Point in the mechanical (3D) coordinate system: millimetres, Z up, the frame of the STEP context (R3D-xx).
struct Point3 {
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;

    bool operator==(const Point3&) const = default;
};

// ---- connectors -------------------------------------------------------------------------------------------

enum class CavityTreatment { Wired, Empty, Plug, UnwiredContact };  // NET-14

// Direction of the signal at a pin, seen from the equipment the connector belongs to (NET-04). Passive is the
// default: wiring, power returns, shields.
enum class PinDirection { Passive, In, Out, InOut };

// Per-cavity settings of a connector instance. Only cavities with a non-default setting are listed.
struct CavityUse {
    std::string cavity;  // cavity name in the part definition ("1", "A", "12a")
    PartRef contact;     // contact, terminus or coax contact part
    CavityTreatment treatment = CavityTreatment::Wired;
    std::string notes;
    std::string name{};  // pin name or function ("CAN_H", "28V_IN"), set by hand or imported from a spreadsheet
    PinDirection direction = PinDirection::Passive;

    bool operator==(const CavityUse&) const = default;
};

// The fixed connector of a project unit that a harness connector plugs into (PRJ-04, CHK-05).
struct MateRef {
    Id unit;
    Id connector;

    bool empty() const { return connector.empty(); }
    bool operator==(const MateRef&) const = default;
};

struct Connector {
    Id id;
    std::string refdes;  // "P1", "J3"
    PartRef part;
    MateRef mate;
    std::vector<CavityUse> cavities;
    std::vector<PartRef> accessories;  // backshell, boot, dust cap, jackposts... (NET-16)
    std::optional<Point2> diagram;
    double allowance = 0.0;  // mm added to every wire ending here: inside the backshell, service loop (NET-18)
    std::string notes;

    bool operator==(const Connector&) const = default;
};

// ---- other terminations ------------------------------------------------------------------------------------

enum class SpliceKind { Inline, End };  // NET-10

struct Splice {
    Id id;
    std::string name;  // "SP1"
    PartRef part;
    SpliceKind kind = SpliceKind::Inline;
    std::optional<Point2> diagram;
    std::string notes;

    bool operator==(const Splice&) const = default;
};

enum class TerminalKind { Ring, Spade, Ferrule, Lug, FlyingLead, Other };  // NET-11

struct Terminal {
    Id id;
    std::string name;  // "T1", "E1"
    PartRef part;
    TerminalKind kind = TerminalKind::Ring;
    std::optional<Point2> diagram;
    std::string notes;

    bool operator==(const Terminal&) const = default;
};

enum class ComponentKind { Diode, Resistor, Fuse, Other };  // NET-12

// Inline component in a wire (diode, resistor, fuse...): two pins, wires end on them like on cavities. Pins are
// "A" (anode) and "K" (cathode) for a diode, "1" and "2" otherwise.
struct Component {
    Id id;
    std::string name;   // "D1", "R1", "F1"
    ComponentKind kind = ComponentKind::Diode;
    PartRef part;
    std::string value;  // "1N4148", "10k", "5 A"
    std::optional<Point2> diagram;
    std::string notes;

    bool operator==(const Component&) const = default;
};

inline const char* componentPin(ComponentKind k, int index) {
    if (k == ComponentKind::Diode) return index == 0 ? "A" : "K";
    return index == 0 ? "1" : "2";
}

// One end of a wire or of a shield drain.
struct Endpoint {
    enum class Kind { Open, Cavity, Splice, Terminal, Component };
    Kind kind = Kind::Open;
    Id target;           // connector, splice or terminal id (empty for Open)
    std::string cavity;  // Kind::Cavity: cavity name; Kind::Component: pin name

    static Endpoint open() { return {}; }
    static Endpoint atCavity(Id connector, std::string cavity) {
        return {Kind::Cavity, std::move(connector), std::move(cavity)};
    }
    static Endpoint atSplice(Id splice) { return {Kind::Splice, std::move(splice), {}}; }
    static Endpoint atTerminal(Id terminal) { return {Kind::Terminal, std::move(terminal), {}}; }
    static Endpoint atComponent(Id component, std::string pin) { return {Kind::Component, std::move(component), std::move(pin)}; }

    bool isOpen() const { return kind == Kind::Open; }
    bool operator==(const Endpoint&) const = default;
};

// ---- wires and cables --------------------------------------------------------------------------------------

enum class WireKind { Copper, Fibre };  // NET-15
enum class LengthMode { Fixed, Auto };  // Auto: from the segment path and allowances (NET-18, from M2)

inline constexpr double kGaugeMin = -3.0;  // 4/0 AWG
inline constexpr double kGaugeMax = 40.0;

struct Wire {
    Id id;
    std::string name;  // "W1", or "C1.1" for a cable core
    WireKind kind = WireKind::Copper;
    Endpoint from;
    Endpoint to;
    PartRef part;         // wire part; empty for a cable core (the cable's part applies)
    // Gauge in AWG (1/0 = 0, 2/0 = -1 ... 4/0 = -3) for a wire chosen by gauge only, before the part (NET-05).
    // With a part as well, CHK-02 reports a disagreement.
    std::optional<double> gauge;
    std::string color;    // "RD", "WH/BU" (base/stripe)
    std::string signal;   // "28V", "RS422_TX+"
    double length = 0.0;  // mm
    LengthMode lengthMode = LengthMode::Fixed;
    Id cable;                // owning cable when this wire is a core of it
    std::vector<Id> path;    // segment ids, when the automatic path is overridden (NET-17)
    std::string notes;
    // Bend points of the wire in the netlist diagram (NET-01), set by hand or by "Tidy Wires"; empty: automatic.
    // The diagram joins its pins to the first and last point orthogonally, so moving a block keeps the bends.
    std::vector<Point2> diagramPath{};

    bool operator==(const Wire&) const = default;
};

enum class ShieldTermination { Floating, Pigtail, SolderSleeve, Band };  // NET-07

struct ShieldEnd {
    ShieldTermination termination = ShieldTermination::Floating;
    Endpoint to;  // Pigtail: the cavity, splice or terminal the drain goes to
    // Pigtail: manual bends of the drain line in the netlist diagram (NET-01, NET-07); empty: automatic route.
    std::vector<Point2> diagramPath{};

    bool operator==(const ShieldEnd&) const = default;
};

struct Shield {
    bool present = false;
    ShieldEnd a;  // end at the "from" side of the cable
    ShieldEnd b;

    bool operator==(const Shield&) const = default;
};

// Flat: a flat (ribbon) cable on mass-termination (IDC) connectors, possibly with connectors along it (NET-22..24).
enum class CableKind { Multicore, TwistedPair, TwistedTriple, TwistedQuad, Coax, Twinax, Quadrax, Fibre, Flat };

struct Cable {
    Id id;
    std::string name;  // "C1"
    CableKind kind = CableKind::Multicore;
    PartRef part;
    std::vector<Id> cores;  // wire ids, in core order
    Shield shield;
    double impedance = 0.0;  // ohm; 0 = not specified (NET-08)
    std::string notes;
    // Netlist drawing chosen by the user (NET-21): true compact (one jacket line with a fan-out at each end), false
    // one line per core; nullopt follows the core-count threshold of the view. Last, after the aggregate fields.
    std::optional<bool> diagramCompact{};
    // Outer cable this cable runs inside (NET-06), e.g. a pair inside a shielded multi-pair jacket; empty when none.
    // With a part on an outer cable, the BOM lists only that outer cable and the bundle counts its diameter only.
    Id in{};
    // Flat cable (NET-22..24): the connectors it is terminated on, in order from end A (at least two). Its cores are
    // one wire per conductor and span between consecutive stops, hop by hop: cores[hop * conductors + k] is
    // conductor k + 1 from stops[hop] to stops[hop + 1]. Empty for any other cable.
    std::vector<Id> stops{};

    bool operator==(const Cable&) const = default;
};

// ---- topology (edited from milestone M2) --------------------------------------------------------------------

enum class NodeKind { Connector, Splice, Terminal, Branch, Component };

struct Node {
    Id id;
    std::string name;
    NodeKind kind = NodeKind::Branch;
    Id ref;  // connector, splice, terminal or component id; empty for a branch point
    // Position in the layout plane (mm). Directions between nodes drive the formboard; segment lengths are the
    // segments' own, not the distance between these points.
    std::optional<Point2> position;
    // Position in 3D (R3D-02, R3D-04); unset until the node is placed in the 3D stage. Key "position_3d".
    std::optional<Point3> position3d{};
    // Connector orientation in 3D (R3D-02): direction from its mating face to its rear, where the cable leaves (not
    // necessarily unit length; never zero). Unset: away from the first point of its segment. Key "axis_3d".
    std::optional<Point3> axis3d{};
    // Connector roll about that axis (R3D-02): degrees in [0, 360), counter-clockwise seen from the rear, from the
    // reference frame (key up = towards world +Z, or +Y for a vertical axis). Unset: 0. Key "roll_3d".
    std::optional<double> roll3d{};

    bool operator==(const Node&) const = default;
};

struct Segment {
    Id id;
    std::string name;  // "B1"
    Id a;              // node ids
    Id b;
    double length = 0.0;  // mm
    // NET-17: a fixed length is kept when nodes are dragged (the segment turns about its node); a free length
    // follows the drawing (and, from M3, the 3D route, R3D-08). Key "fixed", written only when false.
    bool fixed = true;
    // 3D path between the two nodes (R3D-03..05): control points from node a to node b, ends excluded; straight
    // runs between them. Key "path_3d".
    std::vector<Point3> path3d{};

    bool operator==(const Segment&) const = default;
};

// Sleeve, braid, tube, tape or boot on part of a segment (NET-19). Positions are measured from node a.
struct Covering {
    Id id;
    Id segment;
    PartRef part;
    double start = 0.0;
    double end = 0.0;
    std::string notes;

    bool operator==(const Covering&) const = default;
};

// A cable tie (or lacing knot, spot tie) put by hand on a segment, at `position` mm from node a (NET-19, FRM-06).
// Key "ties", written only when there are any.
struct Tie {
    Id id;
    Id segment;
    double position = 0.0;
    PartRef part;
    std::string notes;

    bool operator==(const Tie&) const = default;
};

// A routing aid fixed in the mechanical context (R3D-07): clamp, tie base or grommet from the library, at `position`
// (context coordinates) on `segment`. The 3D path of the segment goes through it (a control point there); its part
// gives the largest bundle it takes (CHK-06). Key "aids_3d", written only when there are any.
struct RoutingAid {
    Id id;
    Id segment;
    Point3 position;
    PartRef part;
    std::string notes;

    bool operator==(const RoutingAid&) const = default;
};

// ---- labels (LBL-01..07) ----------------------------------------------------------------------------------------

enum class BarcodeKind { None, Code128, QrCode, DataMatrix };  // LBL-03

// Labels generated for every wire end or every connector. The text is a template with fields in braces
// ("{wire}", "{from}", "{refdes}"...; see docs/formats/native.md).
struct LabelRule {
    bool enabled = false;
    std::string text;
    PartRef stock;          // label stock part (LBL-04): size, counted in the BOM
    double offset = 0.0;    // mm along the bundle from the wire end or the connector (LBL-05)
    BarcodeKind barcode = BarcodeKind::None;

    bool operator==(const LabelRule&) const = default;
};

struct LabelSettings {
    LabelRule wireMarker{false, "{wire}", {}, 25.0, BarcodeKind::None};
    LabelRule connectorFlag{false, "{refdes}", {}, 80.0, BarcodeKind::None};
    std::string cage;  // CAGE code, field {cage}

    bool operator==(const LabelSettings&) const = default;
};

enum class LabelKind { Identification, Custom };  // LBL-02 harness identification label; any other label

// A label placed by hand on a segment, at `position` mm from node a (as coverings).
struct Label {
    Id id;
    LabelKind kind = LabelKind::Identification;
    Id segment;
    double position = 0.0;
    std::string text;         // template, as LabelRule::text
    PartRef stock;
    BarcodeKind barcode = BarcodeKind::None;
    std::string barcodeData;  // template; empty = the text
    std::string notes;

    bool operator==(const Label&) const = default;
};

// Manual position of a view on a drawing sheet (DRW-07), kept when the drawing regenerates. Millimetres from the
// top-left corner of the sheet. Views of the "assembly" sheet: "harness" (x, y, w, h), "bom", "notes" (x, y, and w
// when > 0) and "face:<connector id>" (x, y).
struct ViewPlacement {
    std::string sheet = "assembly";
    std::string view;
    double x = 0.0, y = 0.0;
    double w = 0.0, h = 0.0;  // 0 = automatic

    bool operator==(const ViewPlacement&) const = default;
};

// A design check accepted on purpose for one object (CHK-11): issues of `check` on `object` are shown as waived,
// with the reason, and do not count as errors or warnings.
struct Waiver {
    Id id;
    Id object;
    std::string check;   // "CHK-02", "LIB-02"...; structural problems cannot be waived
    std::string reason;  // required
    std::string author;
    std::string date;    // ISO 8601

    bool operator==(const Waiver&) const = default;
};

// Hand-added BOM line (glue, extra hardware), BOM-01.
struct Item {
    Id id;
    PartRef part;
    double quantity = 1.0;
    std::string unit = "pcs";
    std::string notes;

    bool operator==(const Item&) const = default;
};

// ---- harness -----------------------------------------------------------------------------------------------

enum class HarnessStatus { Draft, Released };

struct RevisionEntry {
    std::string revision;
    std::string date;  // ISO 8601 "2026-11-25"
    std::string author;
    std::string description;

    bool operator==(const RevisionEntry&) const = default;
};

// Title-block data of a harness (PRJ-06), edited as one unit.
struct HarnessInfo {
    std::string partNumber;
    std::string revision = "A";
    std::string title;
    std::string author;
    HarnessStatus status = HarnessStatus::Draft;
    std::vector<RevisionEntry> history;
    std::string notes;

    bool operator==(const HarnessInfo&) const = default;
};

// Formboard (needle bed) settings of a harness (FRM-03, FRM-04).
struct BoardSettings {
    double width = 1200.0;      // mm
    double height = 600.0;      // mm
    double pegSpacing = 150.0;  // maximum distance between pegs along a run (mm)
    // FRM-04: pegs placed by hand, and proposed pegs taken away, in layout coordinates (mm, as Node::position) so
    // they stay with the harness when it is centred again. Keys "extra_pegs" and "removed_pegs".
    std::vector<Point2> extraPegs{};
    std::vector<Point2> removedPegs{};

    bool operator==(const BoardSettings&) const = default;
};

// Mechanical context of the 3D stage (R3D-01): a STEP assembly linked by its path relative to the harness file and
// its content hash, with the components the user hid or made transparent, named by their path in the product tree
// ("Chassis/Bracket#2": component names, "#n" for the n-th of equally named siblings).
struct MechanicalContext {
    std::string file;    // relative to the harness file, '/' separators
    std::string sha256;  // lower-case hex of the file content when it was linked (relink by hash)
    std::vector<std::string> hidden;
    std::vector<std::string> transparent;

    bool operator==(const MechanicalContext&) const = default;
};

struct Harness {
    Id id;
    HarnessInfo info;
    BoardSettings board;
    LabelSettings labelRules;
    std::vector<Connector> connectors;
    std::vector<Splice> splices;
    std::vector<Terminal> terminals;
    std::vector<Component> components;
    std::vector<Cable> cables;
    std::vector<Wire> wires;
    std::vector<Node> nodes;
    std::vector<Segment> segments;
    std::vector<Covering> coverings;
    std::vector<Tie> ties;
    std::vector<RoutingAid> aids;
    std::vector<Label> labels;
    std::vector<Item> items;
    std::vector<Waiver> waivers;
    std::vector<ViewPlacement> sheetLayout;
    std::optional<MechanicalContext> context;  // R3D-01; key "context"

    bool operator==(const Harness&) const = default;
};

// Lookup by id; nullptr when absent. Linear: harnesses hold thousands of objects at most (NFR-02).
template <typename T>
const T* findById(const std::vector<T>& items, const Id& id) {
    for (const T& t : items)
        if (t.id == id) return &t;
    return nullptr;
}
template <typename T>
T* findById(std::vector<T>& items, const Id& id) {
    for (T& t : items)
        if (t.id == id) return &t;
    return nullptr;
}

// NET-06 nested cables: the chain of cables that contain `c`, innermost first (without `c`). Stops at a missing
// outer cable or a loop (validate() reports both).
inline std::vector<const Cable*> outerCables(const Harness& h, const Cable& c) {
    std::vector<const Cable*> out;
    for (const Cable* cur = &c; !cur->in.empty();) {
        const Cable* next = findById(h.cables, cur->in);
        if (!next || next == &c || std::find(out.begin(), out.end(), next) != out.end()) break;
        out.push_back(next);
        cur = next;
    }
    return out;
}
// The outermost cable around `c`, or `c` itself.
inline const Cable& outermostCable(const Harness& h, const Cable& c) {
    const auto chain = outerCables(h, c);
    return chain.empty() ? c : *chain.back();
}

// NET-24, DRW-10: positions of the connectors of a flat cable from end A (mm, the first 0) and, last, its cut
// length: each span as long as its longest core. Empty when the cable is not a well-formed flat cable.
inline std::vector<double> flatCableStations(const Harness& h, const Cable& c) {
    if (c.kind != CableKind::Flat || c.stops.size() < 2 || c.cores.empty() || c.cores.size() % (c.stops.size() - 1) != 0) return {};
    const std::size_t n = c.cores.size() / (c.stops.size() - 1);
    std::vector<double> out{0.0};
    for (std::size_t hop = 0; hop + 1 < c.stops.size(); ++hop) {
        double span = 0.0;
        for (std::size_t k = 0; k < n; ++k)
            if (const Wire* w = findById(h.wires, c.cores[hop * n + k])) span = std::max(span, w->length);
        out.push_back(out.back() + span);
    }
    return out;
}

// Every part reference of the harness (connectors, contacts, accessories, splices, terminals, components, wires,
// cables, coverings, ties, routing aids, label stock, items), with the id of the object that holds it (empty for
// the label rules). Used to find where a library part is used (LIB-12).
inline std::vector<std::pair<Id, const PartRef*>> partRefs(const Harness& h) {
    std::vector<std::pair<Id, const PartRef*>> out;
    for (const Connector& c : h.connectors) {
        out.emplace_back(c.id, &c.part);
        for (const CavityUse& u : c.cavities) out.emplace_back(c.id, &u.contact);
        for (const PartRef& a : c.accessories) out.emplace_back(c.id, &a);
    }
    for (const Splice& s : h.splices) out.emplace_back(s.id, &s.part);
    for (const Terminal& t : h.terminals) out.emplace_back(t.id, &t.part);
    for (const Component& c : h.components) out.emplace_back(c.id, &c.part);
    for (const Wire& w : h.wires) out.emplace_back(w.id, &w.part);
    for (const Cable& c : h.cables) out.emplace_back(c.id, &c.part);
    for (const Covering& c : h.coverings) out.emplace_back(c.id, &c.part);
    for (const Tie& t : h.ties) out.emplace_back(t.id, &t.part);
    for (const RoutingAid& a : h.aids) out.emplace_back(a.id, &a.part);
    out.emplace_back(Id{}, &h.labelRules.wireMarker.stock);
    out.emplace_back(Id{}, &h.labelRules.connectorFlag.stock);
    for (const Label& l : h.labels) out.emplace_back(l.id, &l.stock);
    for (const Item& i : h.items) out.emplace_back(i.id, &i.part);
    return out;
}

// ---- project -----------------------------------------------------------------------------------------------

// A connector fixed on a unit (box, rack, LRU); harness connectors mate with it (PRJ-04).
// Signal on one pin of a unit connector (PRJ-04): what the box drives or expects there (CHK-05 signal check).
struct UnitPin {
    std::string cavity;
    std::string signal;

    bool operator==(const UnitPin&) const = default;
};

struct UnitConnector {
    Id id;
    std::string refdes;  // "J1"
    PartRef part;
    std::string notes;
    std::vector<UnitPin> pins;  // only pins with a signal

    bool operator==(const UnitConnector&) const = default;
};

struct Unit {
    Id id;
    std::string refdes;  // "A1"
    std::string name;    // "Power supply"
    std::vector<UnitConnector> connectors;
    std::string notes;

    bool operator==(const Unit&) const = default;
};

struct ProjectSettings {
    std::string lengthUnit = "mm";    // display only; files are always mm (PRJ-10)
    std::string gaugeDisplay = "awg";  // "awg" or "mm2"

    bool operator==(const ProjectSettings&) const = default;
};

struct Project {
    Id id;
    std::string name;
    std::string description;
    ProjectSettings settings;
    std::vector<std::string> libraries;  // project library folders, relative to the project file
    std::vector<Unit> units;
    std::vector<std::string> harnesses;  // harness files, relative to the project file

    bool operator==(const Project&) const = default;
};

}  // namespace lvd::core
