// SPDX-License-Identifier: Apache-2.0
#pragma once
// 3D stage (R3D-01..R3D-08): the mechanical context from STEP with its component tree (visible and transparent
// components are kept in the harness file) and the harness in 3D, in a four-view route editor (top, front, right,
// free 3D view):
//   - nodes and the control points of the selected segment are dragged in the orthogonal views, two axes at a time
//     (1 mm steps), or typed in the coordinate fields (R3D-04);
//   - a double click on a segment in an orthogonal view adds a control point there; Delete removes the selected one
//     (R3D-03, R3D-05: straight runs between the points);
//   - Ctrl+click on the context in the 3D view puts the selected node there (R3D-02): on the axis of a hole or a
//     round boss, or on a face, a connector turned to it; Place at Mate puts a connector on the context component
//     named after its mating unit connector; the orientation of a connector can also be chosen from the axes;
//   - clamps, tie bases and grommets from the library are put on the selected segment, sized for its bundle, at the
//     selected control point (R3D-07); Check Interference lists where bundles go into the context (R3D-09);
//   - free segments take their length from the 3D path (R3D-08); a dragged node keeps the fixed length of the segment
//     to the rest of the harness (it turns about the node there) and its side of the tree follows, as in the layout;
//     a control point cannot pull a fixed segment longer; fixed lengths the path disagrees with are listed.
// Every change is one undo step. Files are read on a worker thread, only while the stage is shown (UI-06).

#include <QPointer>
#include <QWidget>

#include <array>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>

#include "app/viewport3d.h"
#include "core/harness.h"
#include "core/progress.h"
#include "layout/layout.h"
#include "route3d/harness3d.h"

class QComboBox;
class QDoubleSpinBox;
class QListWidget;
class QGridLayout;
class QLabel;
class QPushButton;
class QThread;
class QToolButton;
class QTreeWidget;
class QTreeWidgetItem;

namespace lvd::route3d {
struct LoadedContext;
}

namespace lvd::app {

class Session;
class Selection;

class Route3dPage final : public QWidget, public Viewport3dTool {
    Q_OBJECT

public:
    enum View { Top, Front, Right, Free, ViewCount };

    Route3dPage(Session& session, Selection& selection, QWidget* parent = nullptr);
    ~Route3dPage() override;

    // Links a STEP file as the context of the current harness (one undo step) and loads it.
    void importContext(const QString& file);
    void removeContext();
    // Gives every node not placed in 3D the position it is shown at (layout plane, Z = 0).
    void placeFromLayout();
    // STP-01..04: writes the harness in 3D as STEP AP242, with the mechanical context when `withContext`, on a
    // worker thread; `exported` follows with the outcome.
    void exportStep(const QString& file, bool withContext, bool individualWires = false);
    // R3D-07: a routing aid of `type` (clamp, tie base, grommet) on the active segment, at its active control point or
    // in the middle of its path, the library part sized for the bundle.
    void addRoutingAid(layout::BundlePart type);
    // R3D-02: the selected connector on the context component named after its mating unit connector.
    void placeAtMate();
    // R3D-09: runs the interference check on a worker thread; `interferenceChecked` follows.
    void checkInterference();
    QListWidget* interferenceList() { return m_interference; }
    QComboBox* axisCombo() { return m_axis; }
    // Removes the selected control point (Delete on this stage).
    void deleteSelection();
    void setFourViews(bool on);

    Viewport3d* viewport(View v = Free) { return m_views[static_cast<std::size_t>(v)]; }
    QTreeWidget* tree() { return m_tree; }
    bool isLoading() const { return m_thread != nullptr; }
    const route3d::LoadedContext* loaded() const { return m_loaded.get(); }
    const route3d::Placement& placement() const { return m_placement; }
    std::optional<core::Id> activeSegment() const { return m_activeSegment; }
    int activePoint() const { return m_activePoint; }
    QLabel* lengthNotes() { return m_notes; }

    // Viewport3dTool
    bool press(Viewport3d& view, QMouseEvent* e) override;
    bool move(Viewport3d& view, QMouseEvent* e) override;
    bool release(Viewport3d& view, QMouseEvent* e) override;
    bool doubleClick(Viewport3d& view, QMouseEvent* e) override;
    bool key(Viewport3d& view, QKeyEvent* e) override;

signals:
    void message(const QString& text);
    void contextLoaded();  // also after a failed load (tests)
    void exported(bool ok);
    void interferenceChecked(int count);

protected:
    void showEvent(QShowEvent* event) override;

private:
    struct LoadOutcome;
    struct Drag {
        Viewport3d* view = nullptr;
        route3d::HarnessPick target;
        QPointF press;
        core::Point3 start;
        core::Point3 current;
        bool moved = false;
        std::optional<route3d::NodeMove3d> plan;  // a node: what moves with it (R3D-08)
    };

    std::filesystem::path harnessDir() const;
    void scheduleReload();
    void reloadIfNeeded();
    void startLoad(const std::filesystem::path& file);
    void finishLoad(const std::filesystem::path& file, const std::shared_ptr<LoadOutcome>& out);
    void useScene(std::shared_ptr<render::Scene> scene);
    void applyState();
    void fillTree();
    void treeItemChanged(QTreeWidgetItem* item, int column);
    void locate();
    void updateStatus(const QString& problem = {});
    void harnessChanged();
    void rebuildHarness(const core::Harness* preview = nullptr);
    void picked(std::uint32_t userId);
    void selectionChanged(QObject* source);
    void paintOverlay(QPainter& p, const Viewport3d& view) const;
    void updateCoordinates();
    void applyCoordinates();
    void axisChosen(int index);
    void setRoll(double degrees);  // R3D-02, the selected connector
    void activateAid(const core::Id& aid);
    std::optional<core::Id> selectedNode() const;
    core::Harness previewOf(const Drag& d);

    Session& m_session;
    Selection& m_selection;
    std::array<Viewport3d*, ViewCount> m_views{};
    QWidget* m_viewGrid = nullptr;
    QToolButton* m_fourViews = nullptr;
    QTreeWidget* m_tree = nullptr;
    QLabel* m_status = nullptr;
    QLabel* m_notes = nullptr;
    QToolButton* m_locate = nullptr;
    QToolButton* m_remove = nullptr;
    QLabel* m_coordTitle = nullptr;
    QLabel* m_bend = nullptr;  // R3D-12: radius of the bend at the selected control point
    void updateBend();
    std::array<QDoubleSpinBox*, 3> m_coords{};
    QPushButton* m_applyCoords = nullptr;
    QComboBox* m_axis = nullptr;
    QDoubleSpinBox* m_roll = nullptr;
    QPushButton* m_mate = nullptr;
    QListWidget* m_interference = nullptr;
    QAction* m_wiresOption = nullptr;
    QPointer<QThread> m_checkThread;

    std::unique_ptr<route3d::LoadedContext> m_loaded;
    std::filesystem::path m_loadedFile;  // absolute path of what m_loaded shows (or is being loaded)
    QPointer<QThread> m_thread;
    std::vector<QPointer<QThread>> m_exports;  // STEP exports still running
    core::CancelToken m_cancel;
    bool m_filling = false;
    QString m_problem;

    std::shared_ptr<render::Scene> m_scene;     // context scene, or m_ownScene without a context
    std::shared_ptr<render::Scene> m_ownScene;
    route3d::HarnessLayer m_layer;
    route3d::Placement m_placement;
    layout::Analysis m_analysis;
    std::map<core::Id, QString> m_nodeNames;
    std::map<core::Id, int> m_nodeRank;  // label priority: 0 connector, 1 splice/terminal/component, 2 branch point
    std::optional<core::Id> m_activeSegment;  // its control points are shown and can be dragged
    int m_activePoint = -1;
    std::optional<Drag> m_drag;
};

}  // namespace lvd::app
