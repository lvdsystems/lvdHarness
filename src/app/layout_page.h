// SPDX-License-Identifier: Apache-2.0
#pragma once
// Layout stage (SPEC NET-17..19, UI-02): harness topology editor. Nodes are connectors, splices, terminals and
// branch points; segments join them with a length. Coverings (heat-shrink, braid, tube...) and cable ties are drawn
// on their segment: they are selected, dragged along it (a covering also by either end) and deleted like the rest;
// the right-click menu of a segment adds them where it was clicked, sized for the bundle there from the library.
// Every edit goes through layout:: functions (one undo step, Auto wire lengths updated with it).

#include <QGraphicsScene>
#include <QHash>
#include <QWidget>

#include <optional>

#include "core/harness.h"
#include "layout/layout.h"

class QGraphicsLineItem;
class QTableWidget;
class QTabWidget;
class QToolButton;
class QLabel;

namespace lvd::app {

class Session;
class Selection;
class LayoutNodeItem;
class LayoutSegmentItem;
class LayoutBundlePartItem;

class LayoutScene final : public QGraphicsScene {
    Q_OBJECT

public:
    LayoutScene(Session& session, Selection& selection, QObject* parent = nullptr);
    ~LayoutScene() override;
    void rebuild();
    void scheduleRebuild();
    void setDrawSegments(bool on) { m_drawSegments = on; }
    bool drawSegments() const { return m_drawSegments; }
    int nodeCount() const { return static_cast<int>(m_nodes.size()); }
    int segmentCount() const { return static_cast<int>(m_segments.size()); }
    void nodeMoved(LayoutNodeItem* node);
    // Position for a node being moved: grid snap; a single dragged node keeps a fixed segment length about its
    // anchor or stretches a free one (NET-17), see layout::dragTarget.
    QPointF constrainNode(LayoutNodeItem* node, QPointF p);
    void setSegmentsFixed(const std::vector<core::Id>& segments, bool fixed);
    // NET-19: puts a part of `type` on `segment`, sized for the bundle there (layout::suggestBundlePart, coverings
    // under it included): a cable tie at `at` mm from node a (default the middle), a heat-shrink sleeve of
    // kHeatShrinkLength centred there, any other covering over the whole segment. Returns the new id.
    std::optional<core::Id> addBundlePart(layout::BundlePart type, const core::Id& segment, std::optional<double> at = {});
    // Bundle diameter over [start, end] of a segment: the wires plus twice the wall of the coverings already there.
    double diameterAt(const core::Id& segment, double start, double end) const;
    int bundlePartCount() const { return static_cast<int>(m_parts.size()); }
    LayoutBundlePartItem* bundlePartItem(const core::Id& id) const { return m_parts.value(QString::fromStdString(id), nullptr); }
    // Context menu of a covering or tie: other sizes of its type, the whole segment, remove.
    void bundlePartMenu(LayoutBundlePartItem* item, QPoint screenPos);
    Session& session() { return m_session; }
    // Scale of the node boxes and texts: 1 on a harness of 700 mm or more, down to 0.2 on a small one.
    double symbolScale() const { return m_symbol; }

    static constexpr double kHeatShrinkLength = 40.0;  // mm

signals:
    void message(const QString& text);

protected:
    void drawBackground(QPainter* painter, const QRectF& rect) override;
    void mousePressEvent(QGraphicsSceneMouseEvent* event) override;
    void mouseMoveEvent(QGraphicsSceneMouseEvent* event) override;
    void mouseReleaseEvent(QGraphicsSceneMouseEvent* event) override;
    void contextMenuEvent(QGraphicsSceneContextMenuEvent* event) override;

private:
    struct SingleDrag {
        core::Id node;
        layout::DragSide side;
        std::map<core::Id, core::Point2> pos;  // flattened positions at the press
    };
    LayoutNodeItem* nodeAt(QPointF pos) const;
    void syncFromHub(QObject* source);
    void syncToHub();

    Session& m_session;
    Selection& m_selection;
    QHash<QString, LayoutNodeItem*> m_nodes;
    QHash<QString, LayoutSegmentItem*> m_segments;
    QHash<QString, LayoutBundlePartItem*> m_parts;  // coverings and ties
    bool m_rebuilding = false;
    double m_symbol = 1.0;
    bool m_pending = false;
    bool m_drawSegments = false;
    std::optional<core::Id> m_dragFrom;
    QGraphicsLineItem* m_dragLine = nullptr;
    QHash<QString, QPointF> m_pressPositions;
    std::optional<SingleDrag> m_drag;
    bool m_carrying = false;  // moving the nodes that follow the dragged one
};

class LayoutPage final : public QWidget {
    Q_OBJECT

public:
    LayoutPage(Session& session, Selection& selection, QWidget* parent = nullptr);
    LayoutScene* scene() { return m_scene; }
    void refreshTables();
    void deleteSelection();
    void zoomToFit();
    // Adds a covering over the whole of every selected segment (NET-19); the part number can be typed afterwards.
    void addCoveringToSelection(const QString& partNumber = {});
    QTableWidget* coveringTable() { return m_coverings; }
    QTableWidget* tieTable() { return m_ties; }
    // Toolbar: a part of `type` on every selected segment (LayoutScene::addBundlePart). One undo step.
    void addBundlePartToSelection(layout::BundlePart type);

signals:
    void message(const QString& text);

private:
    void editCovering(const core::Id& id, int column, const QString& text);
    void editTie(const core::Id& id, int column, const QString& text);

    Session& m_session;
    Selection& m_selection;
    LayoutScene* m_scene = nullptr;
    class NetlistView* m_view = nullptr;
    QTableWidget* m_segments = nullptr;
    QTableWidget* m_ends = nullptr;
    QTableWidget* m_coverings = nullptr;
    QTableWidget* m_ties = nullptr;
    QTabWidget* m_tabs = nullptr;
    QToolButton* m_draw = nullptr;
    QLabel* m_summary = nullptr;
    bool m_filling = false;
};

}  // namespace lvd::app
