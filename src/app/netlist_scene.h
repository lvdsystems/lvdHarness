// SPDX-License-Identifier: Apache-2.0
#pragma once
// Netlist canvas (NET-01, NET-02, NET-21). Connectors are blocks with one row per cavity; splices are dots;
// terminals are small tags; wires are orthogonal lines between pins, drawn in their colour.
//
// Every cavity row has a pin on each side (filled when wired, a cross when the cavity is empty or plugged).
// By default a press on a block selects and moves it. With the wire tool on, a press on a pin or on the outer
// half of a row starts a wire: drag to the second pin, or click it. The end snaps to the nearest pin within 20
// screen pixels; Esc cancels the wire, a second Esc leaves the wire tool. Ctrl+drag from a wired pin moves its wire
// ends, Alt+drag or the title moves the block, right-click on a wire sets its colour.
//
// Splices (NET-06): releasing a wire on another wire cuts that wire with a new splice and connects to it (Shift
// prevents it); releasing on a cavity whose contact takes no more wires offers a splice on the wire already there.
//
// Cables (NET-06, NET-07) have a symbol at both ends: an ellipse around the cores and, for a shield, the
// termination of that end below it. A click on the termination mark (or right-click on the symbol) changes it; a
// drag from the mark to a pin draws the drain wire. A multicore cable whose cores run between the same two blocks
// is drawn compact from a number of cores (View menu, default 5): one jacket line with the cores fanning out to
// their pins at each end. A double-click on the cable toggles it, and that choice is saved with the cable.
//
// Several wires at once: Shift+drag over the pins of a connector picks them, then dragging one of them to a pin
// connects them in order and asks whether they are single wires, a cable or twisted pairs. Right-click on
// selected wires groups them the same way. Wires whose signals look like a differential pair (CAN_H/CAN_L, X_P/X_N,
// X+/X-) get a "twist?" badge: a click twists them, or rejects the suggestion with a waiver (NET-09).
//
// Routing: dragging an inner segment of a wire moves it across and saves the bends with the wire; right-click ->
// Automatic Route forgets them; Tidy Wires lays every wire out on lanes. A wire can also be drawn as destination
// references (stubs with "▸ P2.10" tags) for the whole view, one block or one wire, without changing the file.
//
// The scene is a view of the current harness: it is rebuilt from the document after every change, and every
// user action (move, connect, delete) goes through core::ops as an undoable step. Objects without a saved
// diagram position are laid out automatically and keep that place until the user moves them.

#include <QGraphicsScene>
#include <QGraphicsView>
#include <QHash>
#include <QPointer>
#include <QSet>

#include <functional>
#include <optional>

#include "core/harness.h"

namespace lvd::core {
class HarnessDocument;
}

class QGraphicsEllipseItem;
class QGraphicsPathItem;
class QGraphicsSimpleTextItem;

namespace lvd::app {

class Session;
class Selection;
class BlockItem;
class WireItem;
class CableMark;
class CableJacket;
class PairBadge;
class RefTag;
class JunctionDots;

class NetlistScene final : public QGraphicsScene {
    Q_OBJECT

public:
    NetlistScene(Session& session, Selection& selection, QObject* parent = nullptr);
    ~NetlistScene() override;

    // Rebuilds every item from the current harness.
    void rebuild();
    // Queues one rebuild for the next event-loop turn (several requests coalesce). Document notifications use
    // this, so items are never deleted inside the scene's own event handlers.
    void scheduleRebuild();
    // Runs a pending rebuild now (before printing).
    void ensureUpToDate() {
        if (m_rebuildPending) rebuild();
    }
    // Print mode: white background without grid, no selection highlight.
    void setPrintMode(bool on);
    bool printing() const { return m_printing; }

    // Where the user may put a new object near `hint` (scene coordinates), snapped to the grid.
    core::Point2 placeNear(QPointF hint) const;

    // Endpoint under a scene position: a cavity row, a splice or a terminal.
    std::optional<core::Endpoint> endpointAt(QPointF scenePos) const;

    // A connection point (NET-02): the endpoint and the pin position in scene coordinates.
    struct Pin {
        core::Endpoint endpoint;
        QPointF pos;
        bool wired = false;
    };
    // Every pin that accepts a wire (empty and plugged cavities have none).
    std::vector<Pin> pins() const;
    // The pin nearest to `scenePos` within `radius` scene units, otherwise the endpoint under the position.
    std::optional<Pin> snapTarget(QPointF scenePos, double radius) const;
    // Scene position of the pin of an endpoint, on the side facing `towards`.
    QPointF pinPos(const core::Endpoint& e, QPointF towards) const { return portPos(e, towards); }

    // Wire drawing state, for tests and the status bar.
    enum class WireMode { None, Pending, Dragging, Clicking, SelectingPins };
    WireMode wireMode() const { return m_wireMode; }
    // The wire tool: off (the default), a press on a block selects and moves it; on, a press on a pin draws a wire
    // and Shift+drag picks pins. Ctrl+drag on a wired pin moves its wire ends either way.
    void setWireTool(bool on);
    bool wireTool() const { return m_wireTool; }
    void cancelWire();
    // Pins picked with Shift+drag for a multi-wire drag (NET-02); 0 when none.
    int pickedPinCount() const { return m_picked ? static_cast<int>(m_picked->rows.size()) : 0; }
    // NET-09: position of the "twist?" badge of a suggested differential pair, by its positive wire.
    std::optional<QPointF> pairBadgePos(const core::Id& positiveWire) const;

    // NET-06, NET-08: makes the selected single wires (two or more) a cable, a twisted pair (differential signal),
    // shielded or not, after asking which (Chooser). One undo step.
    void groupSelectedWires();

    // Asks the user to pick one of `options` (text, enabled); returns its index or -1. A menu at the mouse by
    // default; tests replace it.
    using Chooser = std::function<int(const QString& title, const QList<QPair<QString, bool>>& options)>;
    void setChooser(Chooser c) { m_chooser = std::move(c); }

    BlockItem* block(const core::Id& id) const { return m_blocks.value(QString::fromStdString(id), nullptr); }
    // Scene position of the block of a connector, splice or terminal.
    std::optional<QPointF> blockPosition(const core::Id& id) const;
    // Scene rectangle of a block with its pins.
    std::optional<QRectF> blockRect(const core::Id& id) const;
    // A point on the drawn wire at `percent` (0..1) of its length; nullopt when the wire is not drawn.
    std::optional<QPointF> wirePoint(const core::Id& wire, double percent) const;
    // Scene position of the shield termination mark of a cable end (0: end "a", 1: end "b"); nullopt when not drawn.
    std::optional<QPointF> shieldMarkPos(const core::Id& cable, int end) const;
    // NET-01: where junction dots are drawn (wires joined at one end that branch).
    std::vector<QPointF> junctionDots() const;
    // The drawn drain line of a pigtail shield end, from its mark to the pin; empty when not drawn.
    std::vector<QPointF> drainPolyline(const core::Id& cable, int end) const;

    // NET-21: compact multicore cables. Cables with at least `cores` cores are drawn compact unless the user chose
    // otherwise for that cable; 0 never.
    static constexpr int kCompactFromDefault = 5;
    void setCompactFrom(int cores);
    int compactFrom() const { return m_compactFrom; }
    bool isCompact(const core::Id& cable) const { return m_compact.contains(QString::fromStdString(cable)); }
    // Scene position of the middle of a compact cable's jacket line.
    std::optional<QPointF> jacketPoint(const core::Id& cable) const;
    // Switches one cable between compact and one line per core, saved with the cable (undoable).
    void toggleCompact(const core::Id& cable);

    // NET-01 manual routing: "Tidy Wires" spreads the wires between facing blocks on grid lanes clear of other
    // blocks, ordered to reduce crossings, and saves them as bends (one undo step). Returns the wires changed.
    int tidyWires();
    // The drawn polyline of a wire (pins and bends), for tests; empty when it is not drawn as a line.
    std::vector<QPointF> wirePolyline(const core::Id& wire) const;

    // Destination references (view only, never saved in the file): a wire drawn as a short stub at each pin with
    // a tag "▸ P2.10" naming the other end; a double-click on the tag goes there. For every wire, for the wires of
    // one block, or for one wire (that choice wins).
    void setReferencesAll(bool on);
    bool referencesAll() const { return m_refAll; }
    void setBlockReferences(const core::Id& block, bool on);
    void setWireReference(const core::Id& wire, bool on);
    bool isReference(const core::Id& wire) const;
    // Scene position of the reference tag at one end of a wire (0: its "from" end), when drawn.
    std::optional<QPointF> referenceTagPos(const core::Id& wire, int end) const;

    int blockCount() const { return static_cast<int>(m_blocks.size()); }
    int wireCount() const { return static_cast<int>(m_wires.size()); }

    // Re-routes the wires attached to a block (while it is dragged).
    void blockMoved(BlockItem* block);

    static constexpr double kGrid = 10.0;

signals:
    void message(const QString& text);
    void wireToolChanged(bool on);
    void pinNamesRequested(const lvd::core::Id& connector);  // NET-04: right-click -> Pin Names on a connector

protected:
    void drawBackground(QPainter* painter, const QRectF& rect) override;
    void mousePressEvent(QGraphicsSceneMouseEvent* event) override;
    void mouseMoveEvent(QGraphicsSceneMouseEvent* event) override;
    void mouseReleaseEvent(QGraphicsSceneMouseEvent* event) override;
    void mouseDoubleClickEvent(QGraphicsSceneMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void contextMenuEvent(QGraphicsSceneContextMenuEvent* event) override;

private:
    // A cable drawn compact: its cores all run between blocks A (the first core's "from") and B.
    struct Compact {
        core::Id blockA;
        core::Id blockB;
        std::vector<core::Id> cores;
    };
    std::optional<Compact> compactLayout(const core::Harness& h, const core::Cable& c) const;
    // Fan-out points of a compact cable next to blocks A and B, and the side each leaves on (+1 right, -1 left).
    struct Fan {
        QPointF a, b;
        double dirA = 1, dirB = 1;
    };
    std::optional<Fan> fan(const Compact& c) const;
    void routeJacket(CableJacket* j);

    // NET-02 multi-wire drag: Shift+drag over the pins of one connector picks them; dragging one of them to a pin
    // connects them in order to consecutive cavities from there.
    struct PickedPins {
        core::Id block;
        bool right = false;
        int anchor = 0;
        std::vector<int> rows;
    };
    void showPickedPins();
    void clearPickedPins();
    void finishMultiWire(const PickedPins& picked, const Pin& from, const Pin& target);
    // How a group of wires becomes cables: kind, shield, wires per cable (0: all in one).
    struct CableForm {
        core::CableKind kind = core::CableKind::Multicore;
        bool shield = false;
        int perCable = 0;
    };
    // nullopt: cancelled; a form with perCable < 0: single wires.
    std::optional<CableForm> chooseCableForm(const QString& title, int wires);
    void makeCables(core::HarnessDocument& doc, const std::vector<core::Id>& wires, const CableForm& form);
    // NET-09 suggested differential pairs.
    void addPairBadges(const core::Harness& h);
    void positionPairBadges();
    void pairBadgeClicked(PairBadge* badge);
    void startWire(const Pin& from, bool moveEnds, QPointF screenPos);
    void updateWirePreview(QPointF scenePos, Qt::KeyboardModifiers mods);
    void finishWire(QPointF scenePos, Qt::KeyboardModifiers mods);
    // NET-06: a wire under the mouse that a released wire would be spliced into (none over a pin).
    struct WireDrop {
        core::Id wire;
        QPointF pos;  // nearest point on the wire
    };
    std::optional<WireDrop> wireDropAt(QPointF scenePos) const;
    // The wire to splice into at `scenePos` given the pin target found there (cleared when the wire wins).
    std::optional<WireDrop> dropTarget(QPointF scenePos, std::optional<Pin>& target) const;
    // Cuts `wire` with a splice at `pos`; a core keeps the longer piece, the piece towards the nearer end becomes a
    // single wire with the cable's gauge. Call inside an undo group.
    std::optional<core::Id> spliceAt(core::HarnessDocument& doc, const core::Id& wire, QPointF pos);
    // Where a splice goes on `wire` next to its end at `pin`: a little way along the drawn wire.
    QPointF besidePin(const core::Id& wire, const core::Endpoint& pin) const;
    int choose(const QString& title, const QList<QPair<QString, bool>>& options);
    // NET-07: shield termination of one cable end.
    CableMark* shieldMarkAt(QPointF scenePos) const;
    CableMark* cableMark(const core::Id& cable, int end) const;
    std::vector<QPointF> drainRoute(const CableMark& m) const;
    void editShieldEnd(const core::Id& cable, int end);
    void setShieldEnd(const core::Id& cable, int end, const core::ShieldEnd& value);
    std::string drainCableName(const core::Harness& h) const;
    double snapRadius() const;
    void syncSelectionFromHub(QObject* source);
    void syncSelectionToHub();
    void routeWire(WireItem* w);
    void computeTrunks();
    void addCableMarks(const core::Harness& h);
    void positionCableMarks();
    void updateJunctions();
    QPointF portPos(const core::Endpoint& e, QPointF towards) const;

    Session& m_session;
    Selection& m_selection;
    QHash<QString, BlockItem*> m_blocks;
    QHash<QString, WireItem*> m_wires;
    QList<CableMark*> m_cableMarks;
    bool m_rebuilding = false;
    bool m_rebuildPending = false;
    bool m_printing = false;

    // Interaction state. A press on a pin starts a wire: dragging draws it (Pending -> Dragging), a click
    // without moving waits for a click on the second pin (Clicking). Ctrl moves the existing wire ends instead.
    WireMode m_wireMode = WireMode::None;
    std::optional<Pin> m_dragFrom;
    bool m_moveEnds = false;
    QPointF m_pressScreen;
    QGraphicsPathItem* m_preview = nullptr;
    QGraphicsEllipseItem* m_snapRing = nullptr;
    QGraphicsSimpleTextItem* m_hint = nullptr;
    QHash<QString, QPointF> m_pressPositions;
    Chooser m_chooser;
    // Set while the wire being drawn is the drain of a shield end.
    struct DrainEnd {
        core::Id cable;
        int end = 0;
    };
    std::optional<DrainEnd> m_drainFor;
    int m_compactFrom = kCompactFromDefault;
    bool m_wireTool = false;
    QHash<QString, Compact> m_compact;     // by cable id
    QHash<QString, QString> m_coreCable;   // core wire id -> compact cable id
    QSet<QString> m_absorbed;              // cables drawn inside a compact outer cable (NET-06)
    QList<CableJacket*> m_jackets;
    std::optional<PickedPins> m_picked;
    bool m_multiDrag = false;
    QList<QGraphicsEllipseItem*> m_pickedMarks;
    QList<PairBadge*> m_pairBadges;
    // Segment drag on a wire (manual bends): the polyline when pressed and the inner segment being moved.
    struct SegmentDrag {
        core::Id wire;  // the wire, or the cable whose drain line it is (drainEnd >= 0)
        int drainEnd = -1;
        std::vector<QPointF> points;
        int segment = 0;
        QPointF press;
        bool active = false;
        std::vector<QPointF> current;  // the polyline as dragged so far
    };
    std::optional<SegmentDrag> m_segDrag;
    std::optional<SegmentDrag> segmentAt(QPointF scenePos) const;
    // References.
    bool referenceWanted(const core::Wire& w) const;
    bool m_refAll = false;
    QSet<QString> m_refBlocks;
    QHash<QString, bool> m_refWires;  // per-wire choice: true reference, false line
    QHash<QString, RefTag*> m_refTags;  // key: wire id + "/0" or "/1"
    JunctionDots* m_junctions = nullptr;
    // Automatic wires joined at one end that share their vertical leg, so they branch from one line (NET-01).
    QHash<QString, double> m_trunkX;  // wire id -> x of the vertical leg
};

class NetlistView final : public QGraphicsView {
    Q_OBJECT

public:
    explicit NetlistView(QGraphicsScene* scene, QWidget* parent = nullptr);  // zoom and pan for any canvas
    void zoomToFit();
    // Zoom to Fit: margin around the items (scene units) and largest scale. The netlist keeps 40 and 1.5; the
    // Layout stage (1 unit = 1 mm) lets a small harness fill the view.
    void setFit(double margin, double maxScale) {
        m_fitMargin = margin;
        m_fitMax = maxScale;
    }

signals:
    // A part dragged from the library panel was dropped at `scenePos` (UI-05).
    void partDropped(const QString& partNumber, QPointF scenePos);

protected:
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dragMoveEvent(QDragMoveEvent* event) override;
    void dropEvent(QDropEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;

private:
    bool m_panning = false;
    QPoint m_panStart;
    double m_fitMargin = 40.0;
    double m_fitMax = 1.5;
};

}  // namespace lvd::app
