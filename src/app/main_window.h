// SPDX-License-Identifier: Apache-2.0
#pragma once
// Main window, layout B (SPEC D-12, UI-01..03): stage bar under the menu, per-stage central page and
// toolbar, docks for harnesses, library and properties.

#include <QMainWindow>

#include "app/panels.h"
#include "core/compare.h"
#include "core/harness.h"
#include "exchange/connection_list.h"
#include "exchange/pin_names.h"

#include <filesystem>
#include <optional>
#include "lib/part.h"

class QAction;
class QListWidget;
class QMenu;
class QToolButton;
class QStackedWidget;
class QTabWidget;
class QTableView;
class QToolBar;

namespace lvd::app {

class Session;
class Selection;
class NetlistScene;
class NetlistView;
class WireTableModel;
class ConnectorTableModel;
class HarnessTableView;
class LibraryPanel;
class PropertiesPanel;
class BomPage;
class DrawingsPage;
class LayoutPage;
class Route3dPage;
class FormboardPage;
class LabelsPage;
class WelcomePage;
class AssistantPanel;

class MainWindow final : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow() override;

    // Opens a project or harness file; `interactive` shows errors in a message box.
    bool openFile(const QString& path, bool interactive = true);

    Session& session() { return *m_session; }
    Selection& selection() { return *m_selection; }
    NetlistScene* netlistScene() { return m_scene; }
    WireTableModel* wireModel() { return m_wireModel; }
    ConnectorTableModel* connectorModel() { return m_connectorModel; }
    ProblemsModel* problemsModel() { return m_problemsModel; }
    AssistantPanel* assistant() { return m_assistant; }
    // AI-06: shows the assistant panel (on every stage until closed).
    void showAssistant();

    // Actions also used by tests.
    void placePart(const QString& partNumber);
    void placeCable(const lib::Part& part);
    void addSplice();
    void addTerminal();
    void addComponent(core::ComponentKind kind);
    void editNamingRules();
    // NET-04: the pin names and directions of a connector (the selected one when `connector` is empty).
    void editPinNames(const core::Id& connector = {});
    // Applies pin names to a connector as one undo step; false with a message when refused.
    bool applyPinNames(const core::Id& connector, const std::vector<exchange::PinName>& pins);
    // Adds a waiver for the issue's check on its object (CHK-11); false with a message when refused.
    bool waiveProblem(const core::Issue& issue, const QString& reason);
    void editUnits();
    void showSystemView();
    void compareWithFile();
    // PRJ-07: differences from `olderFile` to the open harness.
    core::Result<std::vector<core::Difference>> compareWith(const std::filesystem::path& olderFile);
    void addWire();
    // IO-08: the connection list workbook of the current harness (.xlsx, or the connections sheet as .csv).
    core::Result<void> exportConnectionList(const QString& file);
    exchange::ConnectionListText connectionListText();
    // NET-22..24: a flat cable of part `cablePart` on the connectors `stops` (from end A), or terminated again when
    // `cable` names an existing flat cable. One undo step; false with a message when refused.
    bool makeFlatCable(const std::vector<core::Id>& stops, const QString& cablePart, const core::Id& cable = {});
    // The flat cable part a connector suggests: GEN-FC-<its cable pitch>-<its positions>, empty when none.
    QString suggestedFlatCable(const core::Id& connector);
    void deleteSelection();
    bool save();
    // UI-01: the Problems list: the netlist tab on the Netlist stage, the Problems panel elsewhere.
    void showProblems();

protected:
    void closeEvent(QCloseEvent* event) override;

private:
    void createActions();
    void createMenus();
    void createCentral();
    void createDocks();
    void createStagePages();
    QTableView* makeProblemsView(QWidget* parent);
    void createStatusBar();
    void showStage(Stage stage);
    void updateTitle();
    void updateActions();
    void updateStageStatus();
    void refreshHarnessList();
    bool maybeSave();
    void newProject();
    void openDialog();
    void addHarness();
    void editHarnessProperties();
    void chooseCompanyLibrary();
    void runLibrarySelfTest();
    void about();
    void importWireList();
    void exportWireList();
    void showMessage(const QString& text);
    QPointF viewCentre() const;
    // UI-03: the commands of a stage page (its toolbar buttons and their menus) as actions in `menu`.
    void fillStageCommands(QMenu* menu, Stage stage);
    void showWelcome();
    void showMessageLog();
    void zoomToFitCurrent();

    Session* m_session = nullptr;
    Selection* m_selection = nullptr;
    StageBar* m_stageBar = nullptr;
    QStackedWidget* m_stages = nullptr;
    NetlistScene* m_scene = nullptr;
    NetlistView* m_view = nullptr;
    QTabWidget* m_tabs = nullptr;
    WireTableModel* m_wireModel = nullptr;
    ConnectorTableModel* m_connectorModel = nullptr;
    ProblemsModel* m_problemsModel = nullptr;
    HarnessTableView* m_wireTable = nullptr;
    HarnessTableView* m_connectorTable = nullptr;
    QListWidget* m_harnessList = nullptr;
    LibraryPanel* m_library = nullptr;
    PropertiesPanel* m_properties = nullptr;
    QToolBar* m_netlistTools = nullptr;
    QList<QDockWidget*> m_netlistDocks;
    QDockWidget* m_propertiesDock = nullptr;
    QDockWidget* m_problemsDock = nullptr;  // the Problems list on the stages other than the netlist (it has its tab)
    QDockWidget* m_assistantDock = nullptr;  // AI-06: the same on every stage, shown until the user closes it
    AssistantPanel* m_assistant = nullptr;
    bool m_assistantWanted = false;
    bool m_stageSwitching = false;  // the docks change because the stage does, not because the user asked
    void applyStageDocks(Stage stage, bool restored);
    WelcomePage* m_welcome = nullptr;
    QMenu* m_recentMenu = nullptr;
    QMenu* m_toolsMenu = nullptr;
    QMenu* m_panelsMenu = nullptr;
    QList<QAction*> m_stageActions;  // Ctrl+1..7
    std::optional<QPointF> m_dropAt;  // where a part dragged from the library was dropped
    QStringList m_messageLog;        // UI-06: the last messages of the status bar, newest last
    QToolButton* m_messageButton = nullptr;
    QToolButton* m_problemButton = nullptr;

    QAction* m_actNew = nullptr;
    QAction* m_actOpen = nullptr;
    QAction* m_actSave = nullptr;
    QAction* m_actQuit = nullptr;
    QAction* m_actUndo = nullptr;
    QAction* m_actRedo = nullptr;
    QAction* m_actDelete = nullptr;
    QAction* m_actAddWire = nullptr;
    QAction* m_actAddSplice = nullptr;
    QAction* m_actAddTerminal = nullptr;
    QAction* m_actAddComponent = nullptr;  // opens a menu of component kinds
    QAction* m_actNamingRules = nullptr;
    QAction* m_actUnits = nullptr;
    QAction* m_actSystemView = nullptr;
    QAction* m_actCompare = nullptr;
    QAction* m_actAddHarness = nullptr;
    QAction* m_actHarnessProps = nullptr;
    QAction* m_actZoomFit = nullptr;
    QAction* m_actTidy = nullptr;
    QAction* m_actMakeCable = nullptr;
    QAction* m_actMakeFlatCable = nullptr;
    void makeFlatCableDialog();
    QAction* m_actWireTool = nullptr;
    QAction* m_actPinNames = nullptr;
    QAction* m_actReferences = nullptr;
    QAction* m_actReloadLib = nullptr;
    QAction* m_actCompanyLib = nullptr;
    QAction* m_actSelfTest = nullptr;
    QAction* m_actAbout = nullptr;
    QAction* m_actImportList = nullptr;
    QAction* m_actPalette = nullptr;  // UI-03
    QAction* m_actDisplayUnits = nullptr;  // PRJ-10
    QAction* m_actExportList = nullptr;
    QAction* m_actExportConnections = nullptr;
    void exportConnectionListDialog();
    QAction* m_actManual = nullptr;  // UI-05
    BomPage* m_bom = nullptr;
    DrawingsPage* m_drawings = nullptr;
    LayoutPage* m_layout = nullptr;
    Route3dPage* m_route3d = nullptr;
    FormboardPage* m_formboard = nullptr;
    LabelsPage* m_labels = nullptr;

public:
    BomPage* bomPage() { return m_bom; }
    DrawingsPage* drawingsPage() { return m_drawings; }
    LayoutPage* layoutPage() { return m_layout; }
    Route3dPage* route3dPage() { return m_route3d; }
    FormboardPage* formboardPage() { return m_formboard; }
    LabelsPage* labelsPage() { return m_labels; }
    StageBar* stageBar() { return m_stageBar; }
    WelcomePage* welcomePage() { return m_welcome; }
    bool welcomeShown() const;
    // UI-03: commands of every stage page for the command palette, owned by `owner`.
    QList<QAction*> stageCommands(QObject* owner);
    const QStringList& messageLog() const { return m_messageLog; }
    QMenu* toolsMenu() { return m_toolsMenu; }
    void showManual(const QString& section = {});
    void selectStage(Stage s) {
        m_stageBar->setCurrent(s);
        showStage(s);
    }
};

}  // namespace lvd::app
