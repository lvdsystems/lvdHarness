// SPDX-License-Identifier: Apache-2.0
#include "app/main_window.h"
#include "app/assistant.h"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QCheckBox>
#include <QDate>
#include <QDir>
#include <QPointer>
#include <QStyle>
#include <QTime>
#include <QFileInfo>
#include <QMenu>
#include <QSpinBox>
#include <QTableWidget>
#include <QTimer>
#include <QToolButton>
#include <QCloseEvent>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDockWidget>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenuBar>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QSplitter>
#include <QStackedWidget>
#include <QStatusBar>
#include <QTabWidget>
#include <QTableView>
#include <QToolBar>
#include <QVBoxLayout>

#include "app/color_picker.h"
#include "app/gauge_delegate.h"
#include "app/drawing.h"
#include "app/formboard_page.h"
#include "app/command_palette.h"
#include "app/harness_dialog.h"
#include "app/help.h"
#include "app/undo_texts.h"
#include "app/viewport3d.h"
#include "app/label_page.h"
#include "app/system_view.h"
#include "app/layout_page.h"
#include "app/route3d_page.h"
#include "formboard/formboard.h"
#include "label/label.h"
#include "layout/layout.h"
#include "lib/flat_cable.h"
#include "route3d/harness3d.h"
#include "app/library_dock.h"
#include "app/output_pages.h"
#include "core/harness_io.h"
#include "exchange/wirelist.h"
#include "table/table.h"
#include "app/netlist_scene.h"
#include "app/selection.h"
#include "app/session.h"
#include "app/units.h"
#include "app/table_models.h"
#include "app/table_view.h"
#include "app/icons.h"
#include "app/pin_dialog.h"
#include "checks/checks.h"
#include "core/ops.h"
#include "lvd/version.h"

namespace lvd::app {

namespace {
// Version of the saved dock and toolbar layouts (QMainWindow::saveState). Bumped when the set of docks changes: a
// layout saved with other docks is not restored (restoring one saved before the Assistant dock existed together
// with a newer stage layout crashed in Qt's dock layout).
constexpr int kWindowStateVersion = 2;
}  // namespace

namespace fs = std::filesystem;

namespace {

QString qs(const std::string& s) {
    return QString::fromStdString(s);
}

fs::path toPath(const QString& s) {
    return fs::path(s.toStdWString());
}

}  // namespace

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent) {
    m_session = new Session(this);
    m_selection = new Selection(this);
    QSettings settings;
    m_session->setCompanyLibrary(settings.value("library/company").toString());

    createActions();
    createMenus();
    createCentral();
    createDocks();

    connect(m_session, &Session::sessionChanged, this, [this] {
        refreshHarnessList();
        updateTitle();
        updateActions();
        if (m_session->isOpen() && welcomeShown()) showStage(m_stageBar->current());  // leave the welcome page
    });
    connect(m_session, &Session::currentChanged, this, [this] {
        m_selection->clear(nullptr);
        refreshHarnessList();
        updateTitle();
        updateActions();
        updateStageStatus();
        QMetaObject::invokeMethod(m_view, &NetlistView::zoomToFit, Qt::QueuedConnection);
        // Another harness of the project: the stage on screen shows all of it (its scene is rebuilt by a queued call
        // posted before this one, so the fit sees the new harness).
        if (!welcomeShown() && static_cast<Stage>(m_stages->currentIndex()) != Stage::Netlist)
            QMetaObject::invokeMethod(this, &MainWindow::zoomToFitCurrent, Qt::QueuedConnection);
    });
    connect(m_session, &Session::harnessChanged, this, [this] {
        updateActions();
        updateStageStatus();
        refreshHarnessList();
    });
    connect(m_session, &Session::modifiedChanged, this, [this] { updateTitle(); });
    connect(m_selection, &Selection::changed, this, [this] { updateActions(); });

    // PRJ-09: autosave of the unsaved changes every few minutes (setting "autosave/minutes", 0 = off).
    if (const int minutes = settings.value("autosave/minutes", 2).toInt(); minutes > 0) {
        auto* autosave = new QTimer(this);
        autosave->setInterval(minutes * 60 * 1000);
        connect(autosave, &QTimer::timeout, this, [this] {
            if (!m_session->isOpen()) return;
            if (auto r = m_session->autosave(); !r) statusBar()->showMessage(tr("Autosave failed: %1").arg(qs(r.error().message)), 8000);
        });
        autosave->start();
    }

    restoreGeometry(settings.value("window/geometry").toByteArray());
    // Only the geometry here: each stage restores its own dock and toolbar layout (showStage). Restoring a window layout
    // here as well and then a stage layout into a maximized window crashed Qt's dock layout.
    m_assistantWanted = settings.value("window/assistant", false).toBool();  // AI-06: open again if it was open at exit
    createStatusBar();
    statusBar()->showMessage(tr("Open a project (Ctrl+O) or create one (Ctrl+N)."));
    updateTitle();
    updateActions();
    showWelcome();
}

void MainWindow::createStatusBar() {
    // UI-06: messages stay readable after they leave the status bar, and the problem count is always one click away.
    m_problemButton = new QToolButton(this);
    m_problemButton->setObjectName("problemButton");
    m_problemButton->setAutoRaise(true);
    m_problemButton->setToolTip(tr("Errors and warnings of the checks: click to see the list"));
    m_problemButton->hide();
    connect(m_problemButton, &QToolButton::clicked, this, &MainWindow::showProblems);
    m_messageButton = new QToolButton(this);
    m_messageButton->setObjectName("messageButton");
    m_messageButton->setAutoRaise(true);
    m_messageButton->setText(tr("Messages"));
    m_messageButton->setToolTip(tr("The last messages of the status bar"));
    m_messageButton->setEnabled(false);
    connect(m_messageButton, &QToolButton::clicked, this, &MainWindow::showMessageLog);
    statusBar()->addPermanentWidget(m_problemButton);
    statusBar()->addPermanentWidget(m_messageButton);
}

bool MainWindow::welcomeShown() const {
    return m_stages->currentWidget() == m_welcome;
}

void MainWindow::showWelcome() {
    // UI-01: leaving a stage for the welcome page (Help > Welcome Page) keeps what the user arranged there.
    if (m_session->isOpen() && !welcomeShown() && m_stages->currentIndex() >= 0)
        QSettings().setValue(QString("window/v2/stage%1").arg(m_stages->currentIndex()), saveState(kWindowStateVersion));
    m_welcome->refresh();
    m_stages->setCurrentWidget(m_welcome);
    m_netlistTools->setVisible(false);
    for (QDockWidget* d : m_netlistDocks) d->setVisible(false);
    m_propertiesDock->setVisible(false);
    m_problemsDock->setVisible(false);
    m_stageSwitching = true;
    m_assistantDock->setVisible(false);
    m_stageSwitching = false;
}

void MainWindow::showMessageLog() {
    QDialog dlg(this);
    dlg.setWindowTitle(tr("Messages"));
    auto* layout = new QVBoxLayout(&dlg);
    auto* list = new QListWidget(&dlg);
    list->setObjectName("messageLog");
    list->setWordWrap(true);
    for (auto it = m_messageLog.crbegin(); it != m_messageLog.crend(); ++it) list->addItem(*it);  // newest first
    layout->addWidget(list);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dlg);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    layout->addWidget(buttons);
    dlg.resize(720, 360);
    dlg.exec();
}

void MainWindow::showManual(const QString& section) {
    auto* dlg = new ManualDialog(this);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    if (!section.isEmpty()) dlg->showSection(section);
    dlg->show();
}

void MainWindow::zoomToFitCurrent() {
    switch (static_cast<Stage>(m_stages->currentIndex())) {
        case Stage::Netlist: m_view->zoomToFit(); break;
        case Stage::Layout: m_layout->zoomToFit(); break;
        case Stage::Route3d:
            for (auto v : {Route3dPage::Top, Route3dPage::Front, Route3dPage::Right, Route3dPage::Free}) m_route3d->viewport(v)->zoomToFit();
            break;
        case Stage::Formboard: m_formboard->zoomToFit(); break;
        default: break;
    }
}

namespace {

// The push and tool buttons of a stage page that have a text and are shown, with the menu of a tool button.
QList<QAbstractButton*> pageButtons(QWidget* page) {
    QList<QAbstractButton*> out;
    for (QAbstractButton* b : page->findChildren<QAbstractButton*>()) {
        if (!qobject_cast<QToolButton*>(b) && !qobject_cast<QPushButton*>(b)) continue;
        if (b->text().isEmpty() || !b->isVisibleTo(page)) continue;
        out << b;
    }
    return out;
}

QMenu* buttonMenu(QAbstractButton* b) {
    if (auto* t = qobject_cast<QToolButton*>(b)) return t->menu();
    if (auto* p = qobject_cast<QPushButton*>(b)) return p->menu();
    return nullptr;
}

}  // namespace

void MainWindow::fillStageCommands(QMenu* menu, Stage stage) {
    if (stage == Stage::Netlist) {
        for (QAction* a : m_netlistTools->actions()) menu->addAction(a);
        return;
    }
    QWidget* page = m_stages->widget(static_cast<int>(stage));
    for (QAbstractButton* b : pageButtons(page)) {
        QString text = b->text();
        if (QMenu* sub = buttonMenu(b)) {
            QMenu* m = menu->addMenu(b->icon(), text);
            for (QAction* a : sub->actions()) m->addAction(a);
            continue;
        }
        QAction* a = menu->addAction(b->icon(), text, b, &QAbstractButton::click);
        a->setProperty(CommandPalette::kSkipProperty, true);
        a->setEnabled(b->isEnabled());
        a->setCheckable(b->isCheckable());
        a->setChecked(b->isChecked());
        a->setToolTip(b->toolTip());
    }
}

QList<QAction*> MainWindow::stageCommands(QObject* owner) {
    QList<QAction*> out;
    for (int i = 1; i < static_cast<int>(Stage::Count); ++i) {
        const Stage stage = static_cast<Stage>(i);
        QString stageName = m_stageActions[i]->text();
        stageName.remove(QLatin1Char('&'));
        QWidget* page = m_stages->widget(i);
        auto add = [&](const QString& text, const QIcon& icon, bool enabled, auto run) {
            auto* a = new QAction(icon, QStringLiteral("%1: %2").arg(stageName, text), owner);
            a->setEnabled(enabled);
            connect(a, &QAction::triggered, this, [this, stage, run] {
                selectStage(stage);
                run();
            });
            out << a;
        };
        for (QAbstractButton* b : pageButtons(page)) {
            QString text = b->text();
            text.remove(QLatin1Char('&'));
            if (QMenu* sub = buttonMenu(b)) {
                for (QAction* a : sub->actions()) {
                    if (a->isSeparator() || a->text().isEmpty()) continue;
                    a->setProperty(CommandPalette::kSkipProperty, true);  // listed with its stage below
                    QString item = a->text();
                    item.remove(QLatin1Char('&'));
                    QPointer<QAction> target(a);
                    add(QStringLiteral("%1 > %2").arg(text, item), b->icon(), a->isEnabled(), [target] {
                        if (target) target->trigger();
                    });
                }
                continue;
            }
            QPointer<QAbstractButton> target(b);
            add(text, b->icon(), b->isEnabled(), [target] {
                if (target) target->click();
            });
        }
    }
    return out;
}

MainWindow::~MainWindow() = default;

// ---- construction --------------------------------------------------------------------------------------------

void MainWindow::createActions() {
    auto make = [this](const QString& text, const QKeySequence& key, auto slot) {
        auto* a = new QAction(text, this);
        if (!key.isEmpty()) a->setShortcut(key);
        connect(a, &QAction::triggered, this, slot);
        return a;
    };
    m_actNew = make(tr("&New Project..."), QKeySequence::New, &MainWindow::newProject);
    m_actOpen = make(tr("&Open..."), QKeySequence::Open, &MainWindow::openDialog);
    m_actSave = make(tr("&Save"), QKeySequence::Save, [this] { save(); });
    m_actQuit = make(tr("E&xit"), QKeySequence::Quit, &QWidget::close);
    m_actUndo = make(tr("&Undo"), QKeySequence::Undo, [this] {
        if (auto* d = m_session->current()) d->undo();
    });
    m_actRedo = make(tr("&Redo"), QKeySequence::Redo, [this] {
        if (auto* d = m_session->current()) d->redo();
    });
    m_actDelete = make(tr("&Delete"), QKeySequence::Delete, &MainWindow::deleteSelection);
    m_actDelete->setShortcutContext(Qt::WidgetWithChildrenShortcut);  // set on the editing pages below
    m_actAddWire = make(tr("Add &Wire"), QKeySequence(tr("Ctrl+Shift+W")), &MainWindow::addWire);
    m_actAddWire->setToolTip(tr("Add a wire row to the table (or drag from a pin on the canvas)"));
    m_actAddSplice = make(tr("Add &Splice"), QKeySequence(), &MainWindow::addSplice);
    m_actAddTerminal = make(tr("Add &Terminal"), QKeySequence(), &MainWindow::addTerminal);
    m_actAddComponent = new QAction(tr("Add &Component"), this);
    m_actAddComponent->setToolTip(tr("Add an inline component (diode, resistor, fuse) to put in a wire"));
    auto* components = new QMenu(this);
    for (const auto& [kind, text] : {std::pair{core::ComponentKind::Diode, tr("&Diode")}, std::pair{core::ComponentKind::Resistor, tr("&Resistor")},
                                     std::pair{core::ComponentKind::Fuse, tr("&Fuse")}, std::pair{core::ComponentKind::Other, tr("&Other")}}) {
        const core::ComponentKind k = kind;
        connect(components->addAction(text), &QAction::triggered, this, [this, k] { addComponent(k); });
    }
    m_actAddComponent->setMenu(components);
    m_actUnits = make(tr("&Units..."), QKeySequence(), &MainWindow::editUnits);
    m_actUnits->setToolTip(tr("Boxes and racks of the system with their fixed connectors (PRJ-04)"));
    m_actDisplayUnits = make(tr("&Display Units..."), QKeySequence(), [this] {
        if (!m_session->hasProject()) {
            showMessage(tr("Display units belong to a project: open or create a project."));
            return;
        }
        core::ProjectSettings s = m_session->project()->settings;
        QDialog dlg(this);
        dlg.setWindowTitle(tr("Display Units"));
        auto* form = new QFormLayout(&dlg);
        auto* length = new QComboBox(&dlg);
        length->addItem(tr("Millimetres"), QString("mm"));
        length->addItem(tr("Inches"), QString("in"));
        length->setCurrentIndex(s.lengthUnit == "in" ? 1 : 0);
        auto* gauge = new QComboBox(&dlg);
        gauge->addItem(tr("AWG"), QString("awg"));
        gauge->addItem(tr("Cross-section (mm²)"), QString("mm2"));
        gauge->setCurrentIndex(s.gaugeDisplay == "mm2" ? 1 : 0);
        form->addRow(tr("Lengths:"), length);
        form->addRow(tr("Wire sizes:"), gauge);
        form->addRow(new QLabel(tr("Only what the editors show and accept changes: files always keep millimetres and AWG."), &dlg));
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
        connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
        form->addRow(buttons);
        if (dlg.exec() != QDialog::Accepted) return;
        s.lengthUnit = length->currentData().toString().toStdString();
        s.gaugeDisplay = gauge->currentData().toString().toStdString();
        if (auto r = m_session->setProjectSettings(s); !r) showMessage(qs(r.error().message));
    });
    m_actDisplayUnits->setToolTip(tr("Lengths in millimetres or inches, wire sizes in AWG or mm² (PRJ-10)"));
    m_actSystemView = make(tr("&System View..."), QKeySequence(), &MainWindow::showSystemView);
    m_actSystemView->setToolTip(tr("Which harness connector plugs into which unit connector (PRJ-05)"));
    m_actCompare = make(tr("&Compare with File..."), QKeySequence(), &MainWindow::compareWithFile);
    m_actCompare->setToolTip(tr("List what changed from another revision of this harness (PRJ-07)"));
    m_actNamingRules = make(tr("&Naming Rules..."), QKeySequence(), &MainWindow::editNamingRules);
    m_actPinNames = make(tr("&Pin Names and Directions..."), QKeySequence(), [this] { editPinNames(); });
    m_actPinNames->setToolTip(tr("Name each pin of the selected connector and set its direction (IN, OUT, IN/OUT, passive); "
                                 "import them from an Excel sheet (NET-04)"));
    m_actNamingRules->setToolTip(tr("Renumber wires with a pattern and colour them by signal name (NET-20)"));
    m_actAddHarness = make(tr("Add &Harness..."), QKeySequence(), &MainWindow::addHarness);
    m_actHarnessProps = make(tr("Harness &Properties..."), QKeySequence(), &MainWindow::editHarnessProperties);
    m_actZoomFit = make(tr("Zoom to &Fit"), QKeySequence(tr("F")), [this] { zoomToFitCurrent(); });
    m_actZoomFit->setShortcutContext(Qt::WidgetWithChildrenShortcut);  // on the canvas of each stage, not in the tables
    m_actTidy = make(tr("&Tidy Wires"), QKeySequence(), [this] {
        if (m_scene) m_scene->tidyWires();
    });
    m_actMakeCable = make(tr("Make &Cable / Twisted Pair..."), QKeySequence(tr("Ctrl+Shift+T")), [this] {
        if (m_scene) m_scene->groupSelectedWires();
    });
    m_actMakeFlatCable = make(tr("Make &Flat Cable..."), QKeySequence(), &MainWindow::makeFlatCableDialog);
    m_actMakeFlatCable->setToolTip(tr("Terminate a flat cable on the selected IDC connectors, in the order you selected them "
                                      "(Ctrl+click): end A first, then the connectors along the cable"));
    m_actTidy->setToolTip(tr("Lay the wires out on lanes between the blocks, clear of other blocks and with fewer "
                             "crossings (NET-01). Undo restores the previous routes."));
    m_actReferences = make(tr("Wires as &References"), QKeySequence(), [this] {
        QSettings().setValue("netlist/references", m_actReferences->isChecked());
        if (m_scene) m_scene->setReferencesAll(m_actReferences->isChecked());
    });
    m_actReferences->setCheckable(true);
    m_actReferences->setChecked(QSettings().value("netlist/references", false).toBool());
    m_actReferences->setToolTip(tr("Draw each wire as a short stub with the name of the pin at the other end"));
    m_actReloadLib = make(tr("&Reload Libraries"), QKeySequence(), [this] {
        m_session->reloadLibrary();
        const auto& issues = m_session->library().issues();
        showMessage(issues.empty() ? tr("Libraries reloaded.") : tr("Libraries reloaded with %n problem(s).", nullptr, static_cast<int>(issues.size())));
    });
    m_actCompanyLib = make(tr("&Company Library Folder..."), QKeySequence(), &MainWindow::chooseCompanyLibrary);
    m_actSelfTest = make(tr("Library &Self Test"), QKeySequence(), &MainWindow::runLibrarySelfTest);
    m_actAbout = make(tr("&About lvdHarness"), QKeySequence(), &MainWindow::about);
    m_actPalette = make(tr("Command &Palette..."), QKeySequence(tr("Ctrl+Shift+P")), [this] {
        QObject owner;
        CommandPalette palette(this, stageCommands(&owner));
        palette.exec();
    });
    // UI-01: one shortcut per stage, in the order of the stage bar.
    const QString stageNames[] = {tr("&Netlist"), tr("&Layout"), tr("&3D Route"), tr("&Formboard"), tr("La&bels"), tr("&Drawings"), tr("B&OM")};
    for (int i = 0; i < static_cast<int>(Stage::Count); ++i) {
        const Stage stage = static_cast<Stage>(i);
        QAction* a = make(stageNames[i], QKeySequence(QStringLiteral("Ctrl+%1").arg(i + 1)), [this, stage] { selectStage(stage); });
        a->setToolTip(tr("Go to this stage"));
        m_stageActions << a;
    }
    m_actManual = make(tr("User &Manual"), QKeySequence::HelpContents, [this] { showManual(); });
    m_actManual->setToolTip(tr("The user manual, with a find field"));
    m_actPalette->setToolTip(tr("Find and run any command by typing part of its name (UI-03)"));
    m_actImportList = make(tr("&Import Wire List..."), QKeySequence(), &MainWindow::importWireList);
    m_actExportList = make(tr("&Export Wire List..."), QKeySequence(), &MainWindow::exportWireList);
    m_actExportConnections = make(tr("Export &Connection List..."), QKeySequence(), &MainWindow::exportConnectionListDialog);
    m_actExportConnections->setObjectName("actExportConnections");
    m_actExportConnections->setToolTip(tr("Excel workbook for the customer: header with the change history, connector list, "
                                          "notes and the connections pin to pin (IO-08)"));
}

void MainWindow::importWireList() {
    core::HarnessDocument* d = m_session->current();
    if (!d) return;
    const QString file = QFileDialog::getOpenFileName(this, tr("Import Wire List"), QString(),
                                                      tr("Wire lists (*.xlsx *.csv *.txt *.tsv)"));
    if (file.isEmpty()) return;
    auto rows = table::readRowsFile(toPath(file));
    if (!rows || rows->size() < 2) {
        QMessageBox::warning(this, tr("Import Wire List"),
                             rows ? tr("The file has no data rows.") : tr("Cannot read the file:\n%1").arg(qs(rows.error().message)));
        return;
    }
    ImportWireListDialog dlg(*m_session, std::move(*rows), this);
    if (dlg.exec() != QDialog::Accepted) return;
    exchange::applyImport(*d, dlg.plan());
    showMessage(tr("Imported: %1 added, %2 changed.").arg(dlg.plan().added.size()).arg(dlg.plan().changed.size()));
}

void MainWindow::exportWireList() {
    core::HarnessDocument* d = m_session->current();
    if (!d) return;
    QString selected;
    const QString file = QFileDialog::getSaveFileName(this, tr("Export Wire List"), "wirelist.xlsx",
                                                      tr("Excel workbook (*.xlsx);;CSV (*.csv)"), &selected);
    if (file.isEmpty()) return;
    const table::Sheet s = exchange::wireListSheet(d->harness(), &m_session->library(), DisplayUnits::coreUnits(*m_session));
    core::Result<void> r;
    if (file.endsWith(".xlsx", Qt::CaseInsensitive)) {
        auto bytes = table::toXlsx({s});
        r = bytes ? table::writeBinaryFileAtomic(file.toStdString(), *bytes) : core::Result<void>(std::unexpected(bytes.error()));
    } else {
        r = core::writeTextFileAtomic(toPath(file), table::toCsv(s));
    }
    showMessage(r ? tr("Wire list written to %1").arg(file) : tr("Export failed: %1").arg(qs(r.error().message)));
}

exchange::ConnectionListText MainWindow::connectionListText() {
    exchange::ConnectionListText t;
    auto s = [](const QString& q) { return q.toStdString(); };
    t.headerSheet = s(tr("HEADER"));
    t.connectionsSheet = s(tr("CONNECTIONS"));
    t.documentNameLabel = s(tr("Document Name:"));
    t.documentName = s(tr("Connection list"));
    t.documentCode = s(tr("Document code"));
    t.version = s(tr("Version:"));
    t.revision = s(tr("Revision:"));
    t.status = s(tr("Status:"));
    t.date = s(tr("Date:"));
    t.projectRef = s(tr("Project Ref"));
    t.project = s(tr("Project:"));
    t.customer = s(tr("Customer"));
    t.customerRef = s(tr("Customer Reference"));
    t.changeHistory = s(tr("Change history"));
    t.hVersion = s(tr("VERSION"));
    t.hRevision = s(tr("REVISION"));
    t.hDate = s(tr("DATE"));
    t.hAuthor = s(tr("Author"));
    t.hApproved = s(tr("Approved by"));
    t.hDescription = s(tr("Description"));
    t.released = s(tr("Released"));
    t.draft = s(tr("Draft"));
    t.connectorList = s(tr("Connector list"));
    t.name = s(tr("Name"));
    t.partNumber = s(tr("Part Number"));
    t.manufacturer = s(tr("Manuf."));
    t.backshell = s(tr("Backshell"));
    t.notes = s(tr("Notes"));
    t.connectionList = s(tr("Connection list"));
    t.cableType = s(tr("Cable type"));
    t.fromConnector = s(tr("From connector"));
    t.toConnector = s(tr("To connector"));
    t.id = s(tr("ID"));
    t.wire = s(tr("Wire"));
    t.awg = s(DisplayUnits::coreUnits(*m_session).mm2 ? tr("Size") : tr("AWG"));
    t.ref = s(tr("Ref"));
    t.pin = s(tr("Pin"));
    t.note = s(tr("Note"));
    t.net = s(tr("Net"));
    t.positive = s(tr("Pos."));
    t.negative = s(tr("Neg."));
    t.notConnected = s(tr("N.C."));
    t.flatCable = s(tr("Flat cable"));
    t.twisted = s(tr("TW", "twisted pair, in the cable type column"));
    return t;
}

core::Result<void> MainWindow::exportConnectionList(const QString& file) {
    core::HarnessDocument* d = m_session->current();
    if (!d) return core::fail(core::ErrorCode::NotFound, "no harness is open");
    exchange::ConnectionListInfo info;
    if (const core::Project* p = m_session->project()) info.project = p->name;
    const auto sheets = exchange::connectionListSheets(d->harness(), &m_session->library(), DisplayUnits::coreUnits(*m_session), info,
                                                       connectionListText());
    if (file.endsWith(".csv", Qt::CaseInsensitive)) return core::writeTextFileAtomic(toPath(file), table::toCsv(sheets.back()));
    auto bytes = table::toXlsx(sheets, {.title = d->harness().info.partNumber});
    return bytes ? table::writeBinaryFileAtomic(file.toStdString(), *bytes) : core::Result<void>(std::unexpected(bytes.error()));
}

void MainWindow::exportConnectionListDialog() {
    core::HarnessDocument* d = m_session->current();
    if (!d) return;
    QString base = qs(d->harness().info.partNumber);
    base.replace(QRegularExpression("[^A-Za-z0-9._-]"), "_");
    const QString file = QFileDialog::getSaveFileName(this, tr("Export Connection List"),
                                                      (base.isEmpty() ? QStringLiteral("connections") : base + "_connections") + ".xlsx",
                                                      tr("Excel workbook (*.xlsx);;CSV (*.csv)"));
    if (file.isEmpty()) return;
    const core::Result<void> r = exportConnectionList(file);
    showMessage(r ? tr("Connection list written to %1").arg(file) : tr("Export failed: %1").arg(qs(r.error().message)));
}

void MainWindow::createMenus() {
    QMenu* file = menuBar()->addMenu(tr("&File"));
    file->addAction(m_actNew);
    file->addAction(m_actOpen);
    // UI-05: recent files and the example projects.
    m_recentMenu = file->addMenu(tr("Open &Recent"));
    m_recentMenu->setObjectName("recentMenu");
    connect(m_recentMenu, &QMenu::aboutToShow, this, [this] {
        m_recentMenu->clear();
        const QStringList files = recentFiles();
        for (int i = 0; i < files.size(); ++i) {
            const QString f = files[i];
            // "&1 demo.lvdhp   (C:\...\folder)": the name first, a digit to pick it from the keyboard.
            const QFileInfo info(f);
            const QString label = QStringLiteral("&%1 %2   (%3)")
                                      .arg(QString::number(i + 1), QString(info.fileName()).replace('&', "&&"),
                                           QDir::toNativeSeparators(info.absolutePath()).replace('&', "&&"));
            QAction* a = m_recentMenu->addAction(label, this, [this, f] {
                if (!QFileInfo::exists(f)) {
                    removeRecentFile(f);
                    showMessage(tr("%1 no longer exists.").arg(f));
                    return;
                }
                openFile(f);
            });
            a->setProperty(CommandPalette::kSkipProperty, true);
            a->setData(f);
            a->setToolTip(QDir::toNativeSeparators(f));
            a->setEnabled(info.exists());  // a moved or deleted file is shown greyed until the list is cleared
        }
        if (m_recentMenu->isEmpty()) {
            m_recentMenu->addAction(tr("(none yet)"))->setEnabled(false);
        } else {
            m_recentMenu->addSeparator();
            QAction* clear = m_recentMenu->addAction(tr("&Clear List"), this, [this] {
                clearRecentFiles();
                if (welcomeShown()) m_welcome->refresh();
            });
            clear->setObjectName("actClearRecent");
            clear->setProperty(CommandPalette::kSkipProperty, true);
        }
    });
    QMenu* examples = file->addMenu(tr("Open E&xample"));
    for (const auto& [name, path] : exampleProjects()) {
        const QString f = QString::fromStdWString(path.wstring());
        examples->addAction(tr("Example %1").arg(name), this, [this, f] { openFile(f); });
    }
    if (examples->isEmpty()) examples->addAction(tr("(no examples installed)"))->setEnabled(false);
    file->addAction(m_actSave);
    file->addSeparator();
    file->addAction(m_actImportList);
    file->addAction(m_actExportList);
    file->addAction(m_actExportConnections);
    file->addSeparator();
    file->addAction(m_actCompare);
    file->addSeparator();
    file->addAction(m_actQuit);
    QMenu* edit = menuBar()->addMenu(tr("&Edit"));
    edit->addAction(m_actUndo);
    edit->addAction(m_actRedo);
    edit->addSeparator();
    edit->addAction(m_actDelete);
    QMenu* harness = menuBar()->addMenu(tr("&Harness"));
    harness->addAction(m_actAddWire);
    harness->addAction(m_actAddSplice);
    harness->addAction(m_actAddTerminal);
    harness->addAction(m_actAddComponent);
    harness->addAction(m_actMakeCable);
    harness->addAction(m_actMakeFlatCable);
    harness->addSeparator();
    harness->addAction(m_actPinNames);
    harness->addAction(m_actNamingRules);
    harness->addSeparator();
    harness->addAction(m_actAddHarness);
    harness->addAction(m_actHarnessProps);
    QMenu* project = menuBar()->addMenu(tr("&Project"));
    project->addAction(m_actUnits);
    project->addAction(m_actSystemView);
    project->addSeparator();
    project->addAction(m_actDisplayUnits);
    QMenu* view = menuBar()->addMenu(tr("&View"));
    view->addAction(m_actPalette);
    view->addSeparator();
    QMenu* stages = view->addMenu(tr("&Stage"));
    for (QAction* a : m_stageActions) stages->addAction(a);
    m_panelsMenu = view->addMenu(tr("&Panels"));  // filled in createDocks
    QAction* assistant = view->addAction(tr("AI &Assistant"), this, &MainWindow::showAssistant);
    assistant->setObjectName("actAssistant");
    assistant->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_I));
    view->addSeparator();
    view->addAction(m_actZoomFit);
    view->addAction(m_actReferences);
    view->addSeparator();
    // NET-21: from how many cores a multicore cable is drawn compact in the netlist (a double-click overrides it).
    QMenu* compact = view->addMenu(tr("&Compact Cables"));
    compact->setObjectName("compactCablesMenu");
    auto* compactGroup = new QActionGroup(this);
    const int compactFrom = QSettings().value("netlist/compactFrom", NetlistScene::kCompactFromDefault).toInt();
    for (int n : {3, 4, 5, 6, 8, 12, 0}) {
        QAction* a = compact->addAction(n == 0 ? tr("Never") : tr("From %1 cores").arg(n));
        a->setCheckable(true);
        a->setChecked(n == compactFrom);
        a->setData(n);
        compactGroup->addAction(a);
        connect(a, &QAction::triggered, this, [this, n] {
            QSettings().setValue("netlist/compactFrom", n);
            if (m_scene) m_scene->setCompactFrom(n);
        });
    }
    QMenu* language = view->addMenu(tr("&Language"));
    auto* langGroup = new QActionGroup(this);
    const QString current = QSettings().value("ui/language", "system").toString();
    for (const auto& [code, name] : {std::pair<QString, QString>{"system", tr("System default")},
                                     std::pair<QString, QString>{"en", QStringLiteral("English")},
                                     std::pair<QString, QString>{"it", QStringLiteral("Italiano")}}) {
        QAction* a = language->addAction(name);
        a->setCheckable(true);
        a->setChecked(code == current);
        langGroup->addAction(a);
        connect(a, &QAction::triggered, this, [this, code] {
            QSettings().setValue("ui/language", code);
            QMessageBox::information(this, tr("Language"), tr("The language changes the next time lvdHarness starts."));
        });
    }
    // UI-03: the commands of the stage on screen (its toolbar), so that every button also has a menu entry.
    m_toolsMenu = menuBar()->addMenu(tr("&Tools"));
    m_toolsMenu->setObjectName("toolsMenu");
    m_toolsMenu->setToolTipsVisible(true);
    connect(m_toolsMenu, &QMenu::aboutToShow, this, [this] {
        for (QMenu* m : m_toolsMenu->findChildren<QMenu*>(Qt::FindDirectChildrenOnly)) m->deleteLater();
        m_toolsMenu->clear();
        if (welcomeShown()) {
            m_toolsMenu->addAction(tr("(open a project first)"))->setEnabled(false);
            return;
        }
        fillStageCommands(m_toolsMenu, static_cast<Stage>(m_stages->currentIndex()));
    });
    QMenu* lib = menuBar()->addMenu(tr("&Library"));
    lib->addAction(m_actReloadLib);
    lib->addAction(m_actCompanyLib);
    lib->addAction(m_actSelfTest);
    QMenu* help = menuBar()->addMenu(tr("&Help"));
    help->addAction(m_actManual);
    help->addAction(tr("&Keyboard and Mouse"), this, [this] { showManual(QStringLiteral("Mouse and keyboard reference")); });
    help->addAction(tr("&Welcome Page"), this, [this] { showWelcome(); });
    help->addSeparator();
    help->addAction(m_actAbout);
}

void MainWindow::createCentral() {
    // The stage bar spans the whole window under the menu (layout B), so it lives in its own toolbar row.
    auto* stageRow = new QToolBar(tr("Stages"), this);
    stageRow->setObjectName("stageBar");
    stageRow->setMovable(false);
    stageRow->setFloatable(false);
    stageRow->toggleViewAction()->setEnabled(false);
    m_stageBar = new StageBar(stageRow);
    stageRow->addWidget(m_stageBar);
    addToolBar(Qt::TopToolBarArea, stageRow);
    addToolBarBreak(Qt::TopToolBarArea);
    m_stages = new QStackedWidget(this);
    setCentralWidget(m_stages);

    // Stage 1: netlist canvas over the tables.
    auto* netlist = new QSplitter(Qt::Vertical, m_stages);
    m_scene = new NetlistScene(*m_session, *m_selection, this);
    m_view = new NetlistView(m_scene, netlist);
    m_view->addAction(m_actZoomFit);
    connect(m_view, &NetlistView::partDropped, this, [this](const QString& pn, QPointF at) {
        m_dropAt = at;
        placePart(pn);
        m_dropAt.reset();
    });
    netlist->addWidget(m_view);
    m_tabs = new QTabWidget(netlist);
    m_wireModel = new WireTableModel(*m_session, this);
    m_connectorModel = new ConnectorTableModel(*m_session, this);
    m_problemsModel = new ProblemsModel(*m_session, this);
    m_wireTable = new HarnessTableView(*m_session, *m_selection, m_wireModel, m_tabs);
    m_wireTable->setItemDelegateForColumn(WireTableModel::Color, new ColorDelegate(m_wireTable));  // NET-05
    m_wireTable->setItemDelegateForColumn(WireTableModel::Awg, new GaugeDelegate(m_wireTable));
    m_wireTable->setRowAdder([this] {
        if (!m_session->current()) return false;
        core::ops::addWire(*m_session->current(), {});
        return true;
    });
    m_connectorTable = new HarnessTableView(*m_session, *m_selection, m_connectorModel, m_tabs);
    m_wireTable->setPlaceholder(tr("No wires yet. Drag from the pin symbol of a connector to another pin (or turn on the "
                                   "Wire Tool, key W), type rows here with Ctrl+Shift+W, paste them from a spreadsheet, or "
                                   "use File > Import Wire List."));
    m_connectorTable->setPlaceholder(tr("No connectors yet. Find one in the Library panel (type a part number such as DE-9S) "
                                        "and press Use, or drag it onto the canvas."));
    m_tabs->addTab(m_wireTable, tr("Wires"));
    m_tabs->addTab(m_connectorTable, tr("Connectors"));
    m_tabs->addTab(makeProblemsView(m_tabs), tr("Problems"));
    netlist->addWidget(m_tabs);
    netlist->setStretchFactor(0, 3);
    netlist->setStretchFactor(1, 2);
    netlist->setSizes({600, 260});
    netlist->addAction(m_actDelete);
    m_stages->addWidget(netlist);
    createStagePages();
}

QTableView* MainWindow::makeProblemsView(QWidget* parent) {
    auto* problems = new QTableView(parent);
    problems->setModel(m_problemsModel);
    problems->setSelectionBehavior(QAbstractItemView::SelectRows);
    problems->setEditTriggers(QAbstractItemView::NoEditTriggers);
    problems->verticalHeader()->setVisible(false);
    problems->horizontalHeader()->setStretchLastSection(true);
    connect(problems, &QTableView::activated, this, [this](const QModelIndex& idx) {
        if (const core::Issue* i = m_problemsModel->issue(idx.row()); i && !i->object.empty())
            m_selection->set({i->object}, nullptr);
    });
    // CHK-11: waive a check for one object, or remove the waiver.
    problems->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(problems, &QTableView::customContextMenuRequested, this, [this, problems](const QPoint& pos) {
        const core::Issue* i = m_problemsModel->issue(problems->indexAt(pos).row());
        if (!i || i->code.empty() || i->object.empty()) return;
        const core::Issue issue = *i;  // the model resets when the harness changes
        QMenu menu(this);
        if (issue.code == "NET-09" && issue.waived.empty()) {  // suggested differential pair: twist it
            menu.addAction(tr("Twist as a Pair"), this, [this, issue] {
                core::HarnessDocument* d = m_session->current();
                if (!d) return;
                for (const checks::PairSuggestion& s : checks::differentialPairs(d->harness()))
                    if (s.positive == issue.object) {
                        core::Cable c;
                        c.kind = core::CableKind::TwistedPair;
                        if (auto r = core::ops::groupIntoCable(*d, c, {s.positive, s.negative})) m_selection->set({*r}, nullptr);
                        else showMessage(qs(r.error().message));
                        return;
                    }
            });
            menu.addSeparator();
        }
        if (issue.waived.empty()) {
            menu.addAction(tr("Waive %1 for This Object...").arg(qs(issue.code)), this, [this, issue] {
                bool ok = false;
                const QString reason = QInputDialog::getMultiLineText(this, tr("Waive %1").arg(qs(issue.code)),
                                                                      tr("%1\n\nReason (required):").arg(qs(issue.message)), QString(), &ok);
                if (ok) waiveProblem(issue, reason);
            });
        } else {
            menu.addAction(tr("Remove Waiver"), this, [this, issue] {
                if (core::HarnessDocument* d = m_session->current())
                    if (auto r = core::ops::removeWaiver(*d, issue.object, issue.code); !r) showMessage(qs(r.error().message));
            });
        }
        menu.exec(problems->viewport()->mapToGlobal(pos));
    });
    return problems;
}

void MainWindow::createStagePages() {
    m_layout =new LayoutPage(*m_session, *m_selection, m_stages);
    m_stages->addWidget(m_layout);
    connect(m_layout, &LayoutPage::message, this, &MainWindow::showMessage);
    m_route3d = new Route3dPage(*m_session, *m_selection, m_stages);
    m_stages->addWidget(m_route3d);
    connect(m_route3d, &Route3dPage::message, this, &MainWindow::showMessage);
    m_formboard = new FormboardPage(*m_session, m_stages);
    m_stages->addWidget(m_formboard);
    connect(m_formboard, &FormboardPage::message, this, &MainWindow::showMessage);
    m_labels = new LabelsPage(*m_session, *m_selection, m_stages);
    m_stages->addWidget(m_labels);
    connect(m_labels, &LabelsPage::message, this, &MainWindow::showMessage);
    // Delete works on every editing stage (each page decides what it removes).
    for (QWidget* page : {static_cast<QWidget*>(m_layout), static_cast<QWidget*>(m_route3d), static_cast<QWidget*>(m_labels)})
        page->addAction(m_actDelete);
    m_drawings = new DrawingsPage(*m_session, *m_scene, m_stages);
    m_stages->addWidget(m_drawings);
    m_bom = new BomPage(*m_session, m_stages);
    m_stages->addWidget(m_bom);
    // UI-05: shown while no project is open (after the stage pages, so that a page's index is its stage).
    m_welcome = new WelcomePage(m_stages);
    m_stages->addWidget(m_welcome);
    connect(m_welcome, &WelcomePage::newProjectRequested, this, &MainWindow::newProject);
    connect(m_welcome, &WelcomePage::openRequested, this, &MainWindow::openDialog);
    connect(m_welcome, &WelcomePage::manualRequested, this, [this] { showManual(); });
    connect(m_welcome, &WelcomePage::openFileRequested, this, [this](const QString& f) { openFile(f); });
    // F fits the canvas of the stage on screen.
    for (QWidget* page : {static_cast<QWidget*>(m_layout), static_cast<QWidget*>(m_route3d), static_cast<QWidget*>(m_formboard)})
        page->addAction(m_actZoomFit);
    connect(m_drawings, &DrawingsPage::message, this, &MainWindow::showMessage);
    connect(m_bom, &BomPage::message, this, &MainWindow::showMessage);
    connect(m_drawings, &DrawingsPage::pagesChanged, this, [this](int n) {
        m_stageBar->setStatus(Stage::Drawings, n > 0 ? tr("%n sheet(s)", nullptr, n) : QString());
    });
    connect(m_bom, &BomPage::linesChanged, this, [this](int n) {
        m_stageBar->setStatus(Stage::Bom, n > 0 ? tr("%n line(s)", nullptr, n) : QString());
    });

    connect(m_stageBar, &StageBar::stageSelected, this, &MainWindow::showStage);
    for (HarnessTableModel* m : {static_cast<HarnessTableModel*>(m_wireModel), static_cast<HarnessTableModel*>(m_connectorModel)})
        connect(m, &HarnessTableModel::editRejected, this, &MainWindow::showMessage);
    connect(m_scene, &NetlistScene::message, this, &MainWindow::showMessage);
    connect(m_scene, &NetlistScene::pinNamesRequested, this, [this](const core::Id& id) { editPinNames(id); });
    connect(m_problemsModel, &ProblemsModel::countsChanged, this, [this](int e, int w) {
        m_tabs->setTabText(2, e + w > 0 ? tr("Problems (%1)").arg(e + w) : tr("Problems"));
        updateStageStatus();
        // UI-06: the count on every stage, in the status bar.
        if (!m_problemButton) return;
        m_problemButton->setVisible(e + w > 0);
        m_problemButton->setText(e > 0 ? tr("%n error(s)", nullptr, e) + (w > 0 ? tr(", %n warning(s)", nullptr, w) : QString())
                                       : tr("%n warning(s)", nullptr, w));
        m_problemButton->setIcon(style()->standardIcon(e > 0 ? QStyle::SP_MessageBoxCritical : QStyle::SP_MessageBoxWarning));
    });

    // Icons only on the toolbar; the name, shortcut and description are in the tooltip, the text in the menus.
    m_actWireTool = new QAction(icon(Icon::AddWire), tr("&Wire Tool"), this);
    m_actWireTool->setCheckable(true);
    m_actWireTool->setShortcut(QKeySequence(tr("W")));
    m_actWireTool->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    m_view->addAction(m_actWireTool);
    connect(m_actWireTool, &QAction::toggled, m_scene, &NetlistScene::setWireTool);
    connect(m_scene, &NetlistScene::wireToolChanged, m_actWireTool, &QAction::setChecked);
    m_actAddSplice->setIcon(icon(Icon::AddSplice));
    m_actAddTerminal->setIcon(icon(Icon::AddTerminal));
    m_actAddComponent->setIcon(icon(Icon::AddComponent));
    m_actDelete->setIcon(icon(Icon::Delete));
    m_actZoomFit->setIcon(icon(Icon::ZoomFit));
    m_actTidy->setIcon(icon(Icon::TidyWires));
    m_actMakeCable->setIcon(icon(Icon::MakeCable));
    auto tip = [](QAction* a, const QString& what) {
        QString name = a->text();
        name.remove(QLatin1Char('&'));
        QString head = QStringLiteral("<b>%1</b>").arg(name.toHtmlEscaped());
        if (!a->shortcut().isEmpty()) head += QStringLiteral("  (%1)").arg(a->shortcut().toString(QKeySequence::NativeText).toHtmlEscaped());
        a->setToolTip(what.isEmpty() ? head : head + QStringLiteral("<br>") + what.toHtmlEscaped());
    };
    tip(m_actWireTool, tr("On: drag from a pin to another pin (or click both) to draw a wire; Shift+drag picks several pins. "
                          "Off: blocks are selected and moved, and only a drag from the pin symbol itself draws a wire. "
                          "Esc leaves the tool."));
    tip(m_actAddSplice, tr("Add a splice to the diagram; or drop a wire on another wire with the wire tool"));
    tip(m_actAddTerminal, tr("Add a terminal (ring, spade, pin) to the diagram"));
    tip(m_actAddComponent, tr("Add an inline component (diode, resistor, fuse) to put in a wire"));
    tip(m_actMakeCable, tr("Make the selected single wires a cable: a twisted pair for a differential signal, shielded or not, "
                           "a twisted triple or quad, or a multicore cable. Type, impedance and shield ends are then in Properties."));
    tip(m_actDelete, tr("Delete the selected objects; a splice between two wires joins them again"));
    tip(m_actZoomFit, tr("Show the whole diagram"));
    tip(m_actTidy, tr("Lay the wires out on lanes between the blocks, clear of other blocks and with fewer crossings. "
                      "Undo restores the previous routes."));
    m_netlistTools = addToolBar(tr("Netlist"));
    m_netlistTools->setObjectName("netlistTools");
    m_netlistTools->setToolButtonStyle(Qt::ToolButtonIconOnly);
    m_netlistTools->setIconSize(QSize(24, 24));
    m_netlistTools->addAction(m_actWireTool);
    m_netlistTools->addSeparator();
    m_netlistTools->addAction(m_actAddSplice);
    m_netlistTools->addAction(m_actAddTerminal);
    m_netlistTools->addAction(m_actAddComponent);
    if (auto* b = qobject_cast<QToolButton*>(m_netlistTools->widgetForAction(m_actAddComponent)))
        b->setPopupMode(QToolButton::InstantPopup);
    m_netlistTools->addAction(m_actMakeCable);
    m_netlistTools->addSeparator();
    m_netlistTools->addAction(m_actDelete);
    m_netlistTools->addSeparator();
    m_netlistTools->addAction(m_actZoomFit);
    m_netlistTools->addAction(m_actTidy);
}

void MainWindow::createDocks() {
    setCorner(Qt::BottomLeftCorner, Qt::LeftDockWidgetArea);
    setCorner(Qt::BottomRightCorner, Qt::RightDockWidgetArea);

    auto* harnessDock = new QDockWidget(tr("Harnesses"), this);
    harnessDock->setObjectName("harnessDock");
    auto* hw = new QWidget(harnessDock);
    auto* hl = new QVBoxLayout(hw);
    hl->setContentsMargins(4, 4, 4, 4);
    m_harnessList = new QListWidget(hw);
    hl->addWidget(m_harnessList);
    auto* addBtn = new QPushButton(tr("Add Harness..."), hw);
    connect(addBtn, &QPushButton::clicked, this, &MainWindow::addHarness);
    hl->addWidget(addBtn);
    harnessDock->setWidget(hw);
    connect(m_harnessList, &QListWidget::currentRowChanged, this, [this](int row) {
        if (row >= 0) m_session->setCurrentIndex(row);
    });
    addDockWidget(Qt::LeftDockWidgetArea, harnessDock);

    auto* libDock = new QDockWidget(tr("Library"), this);
    libDock->setObjectName("libraryDock");
    m_library = new LibraryPanel(*m_session, libDock);
    libDock->setWidget(m_library);
    connect(m_library, &LibraryPanel::partActivated, this, &MainWindow::placePart);
    connect(m_library, &LibraryPanel::message, this, &MainWindow::showMessage);
    addDockWidget(Qt::LeftDockWidgetArea, libDock);

    auto* propDock = new QDockWidget(tr("Properties"), this);
    propDock->setObjectName("propertiesDock");
    m_properties = new PropertiesPanel(*m_session, *m_selection, propDock);
    propDock->setWidget(m_properties);
    connect(m_properties, &PropertiesPanel::message, this, &MainWindow::showMessage);
    addDockWidget(Qt::RightDockWidgetArea, propDock);
    m_propertiesDock = propDock;

    // UI-01: the Problems list on every stage; the netlist shows it in its tab instead.
    m_problemsDock = new QDockWidget(tr("Problems"), this);
    m_problemsDock->setObjectName("problemsDock");
    m_problemsDock->setWidget(makeProblemsView(m_problemsDock));
    addDockWidget(Qt::BottomDockWidgetArea, m_problemsDock);
    m_problemsDock->hide();

    // AI-06: the assistant chat, beside the Properties.
    m_assistantDock = new QDockWidget(tr("Assistant"), this);
    m_assistantDock->setObjectName("assistantDock");
    m_assistant = new AssistantPanel(*m_session, *m_selection, m_assistantDock);
    connect(m_assistant, &AssistantPanel::message, this, &MainWindow::showMessage);
    m_assistantDock->setWidget(m_assistant);
    addDockWidget(Qt::RightDockWidgetArea, m_assistantDock);
    m_assistantDock->hide();
    // Opened or closed by the user (menu, title-bar button): the same on the other stages.
    // isHidden, not isVisible: a tab behind another panel or a minimised window still counts as open.
    connect(m_assistantDock, &QDockWidget::visibilityChanged, this, [this](bool) {
        if (!m_stageSwitching) m_assistantWanted = !m_assistantDock->isHidden();
    });

    m_netlistDocks = {libDock};
    for (QDockWidget* d : {harnessDock, libDock, propDock, m_problemsDock, m_assistantDock}) m_panelsMenu->addAction(d->toggleViewAction());
    m_panelsMenu->addAction(m_netlistTools->toggleViewAction());
    resizeDocks({harnessDock, libDock}, {140, 420}, Qt::Vertical);
    resizeDocks({libDock, propDock}, {280, 260}, Qt::Horizontal);
}

// ---- state ---------------------------------------------------------------------------------------------------

void MainWindow::showStage(Stage stage) {
    // NET-17: once a layout exists, connectors, splices, terminals and components added in the netlist since then
    // get their topology node when a topology stage opens (one undo step), so the layout and the 3D view show them.
    if (stage == Stage::Layout || stage == Stage::Route3d || stage == Stage::Formboard)
        if (core::HarnessDocument* doc = m_session->current(); doc && !doc->harness().nodes.empty())
            if (const std::size_t n = layout::ensureTerminationNodes(*doc))
                statusBar()->showMessage(tr("%n new node(s) from the netlist, beside the layout: connect them with segments.", nullptr,
                                            static_cast<int>(n)),
                                         8000);
    const int previous = welcomeShown() ? -1 : m_stages->currentIndex();
    m_stages->setCurrentIndex(static_cast<int>(stage));
    if (stage == Stage::Bom) m_bom->refresh();
    if (stage == Stage::Drawings) m_drawings->refresh();
    if (stage == Stage::Labels) m_labels->refresh();
    if (stage == Stage::Layout) {
        m_layout->refreshTables();
        QMetaObject::invokeMethod(m_layout, &LayoutPage::zoomToFit, Qt::QueuedConnection);
    }
    if (stage == Stage::Formboard) {
        m_formboard->refresh();
        QMetaObject::invokeMethod(m_formboard, &FormboardPage::zoomToFit, Qt::QueuedConnection);
    }
    // UI-01: each stage keeps its own arrangement of docks and toolbars.
    // ("v2": since the Properties and Problems panels are on every stage.)
    QSettings settings;
    if (previous != static_cast<int>(stage) && previous >= 0)
        settings.setValue(QString("window/v2/stage%1").arg(previous), saveState(kWindowStateVersion));
    const QByteArray state = settings.value(QString("window/v2/stage%1").arg(static_cast<int>(stage))).toByteArray();
    m_stageSwitching = true;  // the docks change with the stage, not because the user asked
    const bool restored = !state.isEmpty() && restoreState(state, kWindowStateVersion);
    applyStageDocks(stage, restored);
}

// The docks of a stage after its layout is restored (`restored`) or not: a state saved by a version with other docks
// is not restored (kWindowStateVersion) and the stage starts fresh.
void MainWindow::applyStageDocks(Stage stage, bool restored) {
    m_stageSwitching = true;
    const bool netlist = stage == Stage::Netlist;
    m_netlistTools->setVisible(netlist);
    for (QDockWidget* d : m_netlistDocks) d->setVisible(netlist);
    if (netlist) m_problemsDock->setVisible(false);  // the netlist has the Problems tab
    // First visit of a stage: Properties beside the editing stages, not beside the drawings and the BOM.
    if (!restored) m_propertiesDock->setVisible(stage != Stage::Drawings && stage != Stage::Bom);
    m_assistantDock->setVisible(m_assistantWanted);  // AI-06: follows the user, not the stage
    m_stageSwitching = false;
}

void MainWindow::showAssistant() {
    if (welcomeShown()) return;
    m_assistantWanted = true;
    m_assistantDock->show();
    m_assistantDock->raise();
}

void MainWindow::showProblems() {
    if (welcomeShown()) return;
    if (m_stages->currentIndex() == static_cast<int>(Stage::Netlist)) {
        m_tabs->setCurrentIndex(2);
        return;
    }
    m_problemsDock->show();
    m_problemsDock->raise();
}

void MainWindow::updateTitle() {
    QString title = "lvdHarness";
    if (m_session->isOpen()) {
        title = m_session->displayName();
        if (core::HarnessDocument* d = m_session->current()) {
            const core::HarnessInfo& i = d->harness().info;
            title += " / " + (i.title.empty() ? QString::fromStdWString(m_session->harnessFile(m_session->currentIndex()).stem().wstring()) : qs(i.title));
            if (!i.revision.empty()) title += tr(" (rev %1)").arg(qs(i.revision));
        }
        title += "[*] - lvdHarness";
    }
    setWindowTitle(title);
    setWindowModified(m_session->modified());
}

void MainWindow::updateActions() {
    core::HarnessDocument* d = m_session->current();
    m_actSave->setEnabled(m_session->isOpen());
    m_actUndo->setEnabled(d && d->canUndo());
    m_actRedo->setEnabled(d && d->canRedo());
    m_actUndo->setText(d && d->canUndo() ? tr("&Undo %1").arg(undoText(d->undoText())) : tr("&Undo"));
    m_actRedo->setText(d && d->canRedo() ? tr("&Redo %1").arg(undoText(d->redoText())) : tr("&Redo"));
    m_actDelete->setEnabled(d && !m_selection->isEmpty());
    for (QAction* a : {m_actAddWire, m_actAddSplice, m_actAddTerminal, m_actAddComponent, m_actMakeCable, m_actMakeFlatCable, m_actNamingRules, m_actHarnessProps, m_actImportList, m_actExportList, m_actExportConnections})
        a->setEnabled(d != nullptr);
    m_actAddHarness->setEnabled(m_session->hasProject());
}

void MainWindow::updateStageStatus() {
    core::HarnessDocument* d = m_session->current();
    if (!d) {
        for (int i = 0; i < static_cast<int>(Stage::Count); ++i) m_stageBar->setStatus(static_cast<Stage>(i), {});
        return;
    }
    const core::Harness& h = d->harness();
    QString s = tr("%n wire(s)", nullptr, static_cast<int>(h.wires.size()));
    const int e = m_problemsModel->errors(), w = m_problemsModel->warnings();
    if (e > 0) s += tr(" - %n error(s)", nullptr, e);
    else if (w > 0) s += tr(" - %n warning(s)", nullptr, w);
    m_stageBar->setStatus(Stage::Netlist, s);
    if (h.segments.empty()) {
        m_stageBar->setStatus(Stage::Layout, h.nodes.empty() ? tr("no topology") : tr("%n node(s)", nullptr, static_cast<int>(h.nodes.size())));
    } else {
        const layout::Analysis a = layout::analyze(h);
        int routed = 0;
        for (const auto& [id, r] : a.routes) routed += r.routed ? 1 : 0;
        m_stageBar->setStatus(Stage::Layout, tr("%1 of %2 wires routed").arg(routed).arg(h.wires.size()));
    }
    const formboard::Board fb = formboard::build(h);
    m_stageBar->setStatus(Stage::Formboard, h.segments.empty() ? tr("needs a layout")
                                            : fb.fits ? tr("fits %1 x %2").arg(h.board.width).arg(h.board.height)
                                                      : tr("does not fit"));
    const std::size_t labels = label::derive(h).size();
    m_stageBar->setStatus(Stage::Labels, labels ? tr("%n label(s)", nullptr, static_cast<int>(labels)) : QString());
}

void MainWindow::refreshHarnessList() {
    const QSignalBlocker block(m_harnessList);
    m_harnessList->clear();
    for (int i = 0; i < m_session->harnessCount(); ++i) {
        const core::HarnessInfo& info = m_session->harness(i)->harness().info;
        QString text = QString::fromStdWString(m_session->harnessFile(i).stem().wstring());
        if (!info.title.empty() && qs(info.title) != text) text += "  -  " + qs(info.title);
        if (m_session->harness(i)->modified()) text += " *";
        m_harnessList->addItem(text);
    }
    m_harnessList->setCurrentRow(m_session->currentIndex());
}

void MainWindow::showMessage(const QString& text) {
    statusBar()->showMessage(text, 8000);
    if (text.isEmpty()) return;
    m_messageLog << QStringLiteral("%1  %2").arg(QTime::currentTime().toString("HH:mm:ss"), text);
    while (m_messageLog.size() > 100) m_messageLog.removeFirst();
    if (!m_messageButton) return;
    m_messageButton->setEnabled(true);
    m_messageButton->setToolTip(tr("The last messages of the status bar; the latest:\n%1").arg(text));
}

QPointF MainWindow::viewCentre() const {
    if (m_dropAt) return *m_dropAt;
    return m_view->mapToScene(m_view->viewport()->rect().center());
}

// ---- file ----------------------------------------------------------------------------------------------------

bool MainWindow::openFile(const QString& path, bool interactive) {
    if (!maybeSave()) return false;
    auto r = m_session->open(toPath(path));
    if (!r) {
        if (interactive)
            QMessageBox::warning(this, tr("Open"), tr("Cannot open %1:\n%2").arg(path, qs(r.error().message)));
        return false;
    }
    showMessage(tr("Opened %1").arg(path));
    addRecentFile(path);
    // PRJ-09: work left in autosave files when the program stopped without saving.
    if (const auto files = m_session->recoverableFiles(); !files.empty() && interactive) {
        QStringList names;
        for (const auto& f : files) names << QString::fromStdWString(f.filename().wstring());
        const auto answer = QMessageBox::question(
            this, tr("Recover Unsaved Changes"),
            tr("lvdHarness was not closed normally. Unsaved changes of %1 were kept in autosave files.\n\n"
               "Recover them? (They are not saved until you save.)")
                .arg(names.join(", ")),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes);
        if (answer == QMessageBox::Yes) {
            auto recovered = m_session->recoverAutosaves();
            showMessage(recovered ? tr("%n file(s) recovered from autosave: save to keep them.", nullptr, *recovered)
                                  : qs(recovered.error().message));
        } else {
            m_session->discardAutosaves();
        }
    }
    // R3D-11, R3D-07: the 3D paths are drawn as this version draws them (straight behind connectors, through the
    // clamps); free segment lengths saved by an earlier version are brought in line, one undo step per harness.
    for (int i = 0; i < m_session->harnessCount(); ++i) {
        core::HarnessDocument* doc = m_session->harness(i);
        if (!doc) continue;
        const std::vector<std::string> names = route3d::updateLengthsFrom3d(*doc, &m_session->library());
        if (names.empty()) continue;
        QStringList list;
        for (const std::string& n : names) list << qs(n);
        showMessage(tr("%1: lengths of %2 updated from the 3D paths (bends behind connectors and through clamps). "
                       "Undo (Ctrl+Z) or close without saving to keep the saved lengths.")
                        .arg(QString::fromStdWString(m_session->harnessFile(i).stem().wstring()), list.join(", ")));
    }
    return true;
}

bool MainWindow::save() {
    auto r = m_session->save();
    if (!r) {
        QMessageBox::warning(this, tr("Save"), tr("Saving failed:\n%1").arg(qs(r.error().message)));
        return false;
    }
    refreshHarnessList();
    showMessage(tr("Saved."));
    return true;
}

bool MainWindow::maybeSave() {
    if (!m_session->modified()) return true;
    const auto answer = QMessageBox::question(this, tr("Unsaved changes"), tr("Save the changes to %1?").arg(m_session->displayName()),
                                              QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);
    if (answer == QMessageBox::Cancel) return false;
    if (answer == QMessageBox::Save) return save();
    m_session->discardAutosaves();  // the changes are given up: nothing to recover later
    return true;
}

void MainWindow::newProject() {
    if (!maybeSave()) return;
    const QString file = QFileDialog::getSaveFileName(this, tr("New Project"), QString(), tr("lvdHarness project (*.lvdhp)"));
    if (file.isEmpty()) return;
    auto r = m_session->newProject(toPath(file));
    if (!r) QMessageBox::warning(this, tr("New Project"), qs(r.error().message));
    else addRecentFile(file);
}

void MainWindow::openDialog() {
    const QString file = QFileDialog::getOpenFileName(this, tr("Open"), QString(),
                                                      tr("lvdHarness files (*.lvdhp *.lvdhw);;Projects (*.lvdhp);;Harnesses (*.lvdhw)"));
    if (!file.isEmpty()) openFile(file);
}


void MainWindow::closeEvent(QCloseEvent* event) {
    if (!maybeSave()) {
        event->ignore();
        return;
    }
    QSettings settings;
    settings.setValue("window/geometry", saveGeometry());
    settings.setValue("window/assistant", m_assistantWanted);
    if (!welcomeShown()) settings.setValue(QString("window/v2/stage%1").arg(m_stages->currentIndex()), saveState(kWindowStateVersion));  // UI-01
    event->accept();
}

// ---- editing -------------------------------------------------------------------------------------------------

QString MainWindow::suggestedFlatCable(const core::Id& connector) {
    core::HarnessDocument* doc = m_session->current();
    const core::Connector* c = doc ? core::findById(doc->harness().connectors, connector) : nullptr;
    if (!c || c->part.empty()) return {};
    auto p = m_session->library().resolve(c->part);
    if (!p) return {};
    const double pitch = p->attributes.num("cable_pitch_mm", 0.0);
    const std::size_t n = lib::conductorMap(*p).size();
    if (pitch <= 0 || n < 2) return {};
    const QString text = std::fabs(pitch - 0.635) < 1e-3 ? QStringLiteral("0.635") : QString::number(pitch, 'f', 2);
    return QStringLiteral("GEN-FC-%1-%2").arg(text).arg(n);
}

bool MainWindow::makeFlatCable(const std::vector<core::Id>& stops, const QString& cablePart, const core::Id& cable) {
    core::HarnessDocument* doc = m_session->current();
    if (!doc) return false;
    auto part = m_session->library().find(cablePart.trimmed().toStdString());
    if (!part) {
        showMessage(tr("%1 is not in the library.").arg(cablePart.trimmed()));
        return false;
    }
    auto spec = lib::flatCableSpec(doc->harness(), m_session->library(), lib::refOf(*part), stops, cable);
    if (!spec) {
        showMessage(qs(spec.error().message));
        return false;
    }
    auto r = core::ops::setFlatCable(*doc, *spec);
    if (!r) {
        showMessage(qs(r.error().message));
        return false;
    }
    const core::Cable* made = core::findById(doc->harness().cables, *r);
    QStringList names;
    for (const core::Id& id : stops)
        if (const core::Connector* c = core::findById(doc->harness().connectors, id)) names << qs(c->refdes);
    showMessage(tr("Flat cable %1 (%2) on %3.").arg(made ? qs(made->name) : QString(), qs(part->mpn), names.join(QStringLiteral(" - "))));
    return true;
}

void MainWindow::makeFlatCableDialog() {
    core::HarnessDocument* doc = m_session->current();
    if (!doc) return;
    std::vector<core::Id> stops;
    for (const core::Id& id : m_selection->ids())
        if (core::findById(doc->harness().connectors, id)) stops.push_back(id);
    if (stops.size() < 2) {
        showMessage(tr("Select the connectors of the flat cable in order (Ctrl+click): end A first, then the connectors along "
                       "the cable, then Make Flat Cable."));
        return;
    }
    QDialog dlg(this);
    dlg.setWindowTitle(tr("Make Flat Cable"));
    auto* layout = new QVBoxLayout(&dlg);
    layout->addWidget(new QLabel(tr("Connectors along the cable, from end A:"), &dlg));
    auto* list = new QListWidget(&dlg);
    list->setObjectName("flatCableStops");
    for (const core::Id& id : stops) {
        const core::Connector* c = core::findById(doc->harness().connectors, id);
        auto* it = new QListWidgetItem(qs(c->refdes) + "   " + qs(c->part.mpn), list);
        it->setData(Qt::UserRole, qs(id));
    }
    list->setCurrentRow(0);
    layout->addWidget(list);
    auto* moves = new QHBoxLayout;
    auto* up = new QPushButton(tr("Up"), &dlg);
    auto* down = new QPushButton(tr("Down"), &dlg);
    moves->addWidget(up);
    moves->addWidget(down);
    moves->addStretch(1);
    layout->addLayout(moves);
    auto move = [list](int by) {
        const int row = list->currentRow(), to = row + by;
        if (row < 0 || to < 0 || to >= list->count()) return;
        QListWidgetItem* it = list->takeItem(row);
        list->insertItem(to, it);
        list->setCurrentRow(to);
    };
    connect(up, &QPushButton::clicked, &dlg, [move] { move(-1); });
    connect(down, &QPushButton::clicked, &dlg, [move] { move(1); });
    layout->addWidget(new QLabel(tr("Flat cable part number:"), &dlg));
    auto* part = new QLineEdit(suggestedFlatCable(stops.front()), &dlg);
    part->setObjectName("flatCablePart");
    part->setPlaceholderText(QStringLiteral("GEN-FC-1.27-40"));
    layout->addWidget(part);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    layout->addWidget(buttons);
    if (dlg.exec() != QDialog::Accepted) return;
    std::vector<core::Id> ordered;
    for (int i = 0; i < list->count(); ++i) ordered.push_back(list->item(i)->data(Qt::UserRole).toString().toStdString());
    makeFlatCable(ordered, part->text());
}

void MainWindow::placePart(const QString& partNumber) {
    core::HarnessDocument* doc = m_session->current();
    if (!doc) {
        showMessage(tr("Open or create a harness first."));
        return;
    }
    auto p = m_session->library().find(partNumber.toStdString());
    if (!p) {
        showMessage(qs(p.error().message));
        return;
    }
    switch (p->kind) {
        case lib::PartKind::Connector: {
            core::Connector c;
            c.part = lib::refOf(*p);
            c.diagram = m_scene->placeNear(viewCentre());
            const core::Id id = core::ops::addConnector(*doc, c);
            m_selection->set({id}, nullptr);
            showMessage(tr("Placed %1. Drag from a pin symbol to another pin to draw a wire (W turns the wire tool on); drag the block to move it.").arg(qs(p->key())));
            break;
        }
        case lib::PartKind::Cable: {
            placeCable(*p);
            break;
        }
        case lib::PartKind::Wire: {
            std::vector<core::Wire> targets;
            for (const core::Id& id : m_selection->ids())
                if (const core::Wire* w = core::findById(doc->harness().wires, id)) targets.push_back(*w);
            if (targets.empty()) {
                showMessage(tr("Select the wires that should use %1 first.").arg(qs(p->key())));
                return;
            }
            doc->beginGroup("Set wire part");
            for (core::Wire w : targets) {
                w.part = lib::refOf(*p);
                if (const std::string c = p->attributes.str("color"); !c.empty()) w.color = c;
                (void)core::ops::updateWire(*doc, w);
            }
            doc->endGroup();
            showMessage(tr("%1 assigned to %n wire(s).", nullptr, static_cast<int>(targets.size())).arg(qs(p->key())));
            break;
        }
        case lib::PartKind::Contact:
            m_properties->assignContact(*p);  // reports through its message signal
            break;
        case lib::PartKind::Backshell:
        case lib::PartKind::Accessory:
        case lib::PartKind::Consumable:
        case lib::PartKind::Other:
            m_properties->addAccessory(*p);  // NET-16, to the selected connector
            break;
        default:
            showMessage(tr("%1 is a %2: coverings go on segments in the Layout stage, labels in the Labels stage, splices "
                           "and terminals in their properties.")
                            .arg(qs(p->key()), qs(std::string(lib::toString(p->kind)))));
    }
}

void MainWindow::placeCable(const lib::Part& p) {
    core::HarnessDocument* doc = m_session->current();
    if (!doc) return;
    const int n = static_cast<int>(p.attributes.num("conductors", 0));
    std::vector<std::string> colors;
    if (const core::Json* cc = p.attributes.find("core_colors"); cc && cc->isArray())
        for (const core::Json& c : cc->items()) colors.push_back(c.isString() ? c.str() : std::string{});
    core::Cable cable;
    cable.part = lib::refOf(p);
    cable.kind = n == 2 ? core::CableKind::TwistedPair
               : n == 3 ? core::CableKind::TwistedTriple
               : n == 4 ? core::CableKind::TwistedQuad
                        : core::CableKind::Multicore;
    cable.shield.present = p.attributes.boolean("shield", false);

    // Selected single wires become the cores, in table order.
    std::vector<core::Id> wires;
    for (const core::Wire& w : doc->harness().wires)
        if (m_selection->contains(w.id) && w.cable.empty()) wires.push_back(w.id);
    if (!wires.empty()) {
        if (n > 0 && static_cast<int>(wires.size()) != n) {
            showMessage(tr("%1 has %2 conductors but %3 wires are selected.").arg(qs(p.key())).arg(n).arg(wires.size()));
            return;
        }
        auto id = core::ops::groupIntoCable(*doc, cable, wires, colors);
        if (!id) {
            showMessage(qs(id.error().message));
            return;
        }
        m_selection->set({*id}, nullptr);
        showMessage(tr("Cable %1 made from %n wire(s).", nullptr, static_cast<int>(wires.size()))
                        .arg(qs(core::findById(doc->harness().cables, *id)->name)));
        return;
    }
    if (n <= 0) {
        showMessage(tr("%1 does not state its number of conductors; select the wires to group instead.").arg(qs(p.key())));
        return;
    }
    std::vector<core::Wire> cores(static_cast<std::size_t>(n));
    for (int i = 0; i < n && i < static_cast<int>(colors.size()); ++i) cores[static_cast<std::size_t>(i)].color = colors[static_cast<std::size_t>(i)];
    const core::Id id = core::ops::addCable(*doc, cable, cores);
    m_tabs->setCurrentIndex(0);
    m_selection->set({doc->harness().cables.back().cores.front()}, nullptr);
    showMessage(tr("Cable %1 added with %n core(s): type their ends in the From and To columns.", nullptr, n)
                    .arg(qs(core::findById(doc->harness().cables, id)->name)));
}

void MainWindow::addSplice() {
    if (core::HarnessDocument* d = m_session->current()) {
        core::Splice s;
        s.diagram = m_scene->placeNear(viewCentre());
        m_selection->set({core::ops::addSplice(*d, s)}, nullptr);
    }
}

void MainWindow::addTerminal() {
    if (core::HarnessDocument* d = m_session->current()) {
        core::Terminal t;
        t.diagram = m_scene->placeNear(viewCentre());
        m_selection->set({core::ops::addTerminal(*d, t)}, nullptr);
    }
}

void MainWindow::editUnits() {
    if (!m_session->hasProject()) {
        showMessage(tr("Units belong to a project: open or create a project first."));
        return;
    }
    UnitsDialog dlg(*m_session, this);
    if (dlg.exec() != QDialog::Accepted) return;
    if (auto r = m_session->setUnits(dlg.units()); !r) QMessageBox::warning(this, tr("Units"), tr("Units not changed: %1").arg(qs(r.error().message)));
}

void MainWindow::showSystemView() {
    SystemViewDialog dlg(*m_session, this);
    dlg.exec();
}

core::Result<std::vector<core::Difference>> MainWindow::compareWith(const std::filesystem::path& olderFile) {
    core::HarnessDocument* d = m_session->current();
    if (!d) return core::fail(core::ErrorCode::NotFound, "no harness open");
    auto older = core::loadHarnessFile(olderFile);
    if (!older) return std::unexpected(older.error());
    return core::compare(*older, d->harness());
}

void MainWindow::compareWithFile() {
    if (!m_session->current()) return;
    const QString file = QFileDialog::getOpenFileName(this, tr("Compare with an Older Revision"), QString(), tr("Harness files (*.lvdhw)"));
    if (file.isEmpty()) return;
    auto diffs = compareWith(toPath(file));
    if (!diffs) {
        QMessageBox::warning(this, tr("Compare"), tr("Cannot read the file:\n%1").arg(qs(diffs.error().message)));
        return;
    }
    QDialog dlg(this);
    dlg.setWindowTitle(tr("Changes from %1").arg(QFileInfo(file).fileName()));
    dlg.resize(900, 520);
    auto* layout = new QVBoxLayout(&dlg);
    layout->addWidget(new QLabel(diffs->empty() ? tr("No differences.") : tr("%n change(s), from the file to the open harness.", nullptr, static_cast<int>(diffs->size())), &dlg));
    auto* t = new QTableWidget(static_cast<int>(diffs->size()), 4, &dlg);
    t->setHorizontalHeaderLabels({tr("Change"), tr("Object"), tr("Name"), tr("Details")});
    t->verticalHeader()->setVisible(false);
    t->horizontalHeader()->setStretchLastSection(true);
    t->setEditTriggers(QAbstractItemView::NoEditTriggers);
    for (int r = 0; r < static_cast<int>(diffs->size()); ++r) {
        const core::Difference& x = (*diffs)[static_cast<std::size_t>(r)];
        const QString kind = x.kind == core::Difference::Kind::Added ? tr("added") : x.kind == core::Difference::Kind::Removed ? tr("removed") : tr("changed");
        auto* k = new QTableWidgetItem(kind);
        k->setForeground(x.kind == core::Difference::Kind::Added ? QColor(0x15, 0x80, 0x3d) : x.kind == core::Difference::Kind::Removed ? QColor(0xb9, 0x1c, 0x1c) : QColor(0xb4, 0x53, 0x09));
        t->setItem(r, 0, k);
        t->setItem(r, 1, new QTableWidgetItem(qs(x.object)));
        t->setItem(r, 2, new QTableWidgetItem(qs(x.name)));
        t->setItem(r, 3, new QTableWidgetItem(qs(x.detail)));
    }
    t->resizeColumnsToContents();
    layout->addWidget(t, 1);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dlg);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    layout->addWidget(buttons);
    dlg.exec();
}

void MainWindow::editPinNames(const core::Id& connector) {
    core::HarnessDocument* d = m_session->current();
    if (!d) return;
    core::Id id = connector;
    if (id.empty())
        for (const core::Id& s : m_selection->ids())
            if (core::findById(d->harness().connectors, s)) {
                id = s;
                break;
            }
    if (id.empty()) {
        showMessage(tr("Select a connector first."));
        return;
    }
    PinNamesDialog dlg(*m_session, id, this);
    connect(&dlg, &PinNamesDialog::message, this, &MainWindow::showMessage);
    if (dlg.exec() == QDialog::Accepted) applyPinNames(id, dlg.pins());
}

bool MainWindow::applyPinNames(const core::Id& connector, const std::vector<exchange::PinName>& pins) {
    core::HarnessDocument* d = m_session->current();
    const core::Connector* c = d ? core::findById(d->harness().connectors, connector) : nullptr;
    if (!c) return false;
    core::Connector changed = *c;
    changed.cavities = exchange::withPinNames(c->cavities, pins);
    if (changed == *c) return true;
    if (auto r = core::ops::updateConnector(*d, changed); !r) {
        showMessage(qs(r.error().message));
        return false;
    }
    showMessage(tr("Pins of %1 updated.").arg(qs(c->refdes)));
    return true;
}

bool MainWindow::waiveProblem(const core::Issue& issue, const QString& reason) {
    core::HarnessDocument* d = m_session->current();
    if (!d) return false;
    QString author = qs(d->harness().info.author);
    if (author.isEmpty()) author = qEnvironmentVariable("USERNAME", qEnvironmentVariable("USER"));
    auto r = core::ops::addWaiver(*d, issue.object, issue.code, reason.toStdString(), author.toStdString(),
                                  QDate::currentDate().toString(Qt::ISODate).toStdString());
    if (!r) showMessage(tr("Not waived: %1").arg(qs(r.error().message)));
    return r.has_value();
}

void MainWindow::addComponent(core::ComponentKind kind) {
    if (core::HarnessDocument* d = m_session->current()) {
        core::Component c;
        c.kind = kind;
        c.diagram = m_scene->placeNear(viewCentre());
        m_selection->set({core::ops::addComponent(*d, c)}, nullptr);
    }
}

void MainWindow::editNamingRules() {
    core::HarnessDocument* d = m_session->current();
    if (!d) return;
    QSettings settings;
    QDialog dlg(this);
    dlg.setWindowTitle(tr("Naming Rules"));
    auto* layout = new QVBoxLayout(&dlg);
    auto* number = new QCheckBox(tr("Renumber wires"), &dlg);
    number->setChecked(settings.value("naming/renumber", true).toBool());
    auto* form = new QFormLayout;
    auto* pattern = new QLineEdit(settings.value("naming/pattern", "W{n}").toString(), &dlg);
    pattern->setToolTip(tr("{n} number, {from} and {to} wire ends, {signal} signal name"));
    auto spin = [&](int value, int min, int max) {
        auto* s = new QSpinBox(&dlg);
        s->setRange(min, max);
        s->setValue(value);
        return s;
    };
    QSpinBox* start = spin(settings.value("naming/start", 1).toInt(), 0, 999999);
    QSpinBox* step = spin(settings.value("naming/step", 1).toInt(), 1, 1000);
    QSpinBox* digits = spin(settings.value("naming/digits", 0).toInt(), 0, 9);
    auto* byFrom = new QCheckBox(tr("In order of the From end (P1.1, P1.2, P2.1...)"), &dlg);
    byFrom->setChecked(settings.value("naming/byFrom", true).toBool());
    auto* skipCores = new QCheckBox(tr("Keep the names of cable cores"), &dlg);
    skipCores->setChecked(settings.value("naming/skipCores", true).toBool());
    form->addRow(tr("Pattern:"), pattern);
    form->addRow(tr("First number:"), start);
    form->addRow(tr("Step:"), step);
    form->addRow(tr("Digits (zero padded):"), digits);
    form->addRow(QString(), byFrom);
    form->addRow(QString(), skipCores);
    layout->addWidget(number);
    layout->addLayout(form);
    layout->addWidget(new QLabel(tr("Colour by signal name (first match; * and ? as wildcards):"), &dlg));
    auto* colours = new QTableWidget(8, 2, &dlg);
    colours->setHorizontalHeaderLabels({tr("Signal pattern"), tr("Colour")});
    colours->horizontalHeader()->setStretchLastSection(true);
    colours->verticalHeader()->setVisible(false);
    const QStringList saved = settings.value("naming/colours", QStringList{"*RTN*", "BK", "*GND*", "BK", "28V*", "RD"}).toStringList();
    for (int i = 0; i + 1 < saved.size() && i / 2 < 8; i += 2) {
        colours->setItem(i / 2, 0, new QTableWidgetItem(saved[i]));
        colours->setItem(i / 2, 1, new QTableWidgetItem(saved[i + 1]));
    }
    layout->addWidget(colours);
    auto* overwrite = new QCheckBox(tr("Also change wires that already have a colour"), &dlg);
    overwrite->setChecked(settings.value("naming/overwrite", false).toBool());
    layout->addWidget(overwrite);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Apply | QDialogButtonBox::Cancel, &dlg);
    layout->addWidget(buttons);
    connect(buttons->button(QDialogButtonBox::Apply), &QPushButton::clicked, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    dlg.resize(460, 560);
    if (dlg.exec() != QDialog::Accepted) return;

    core::ops::NamingRules rules;
    rules.renumber = number->isChecked();
    rules.pattern = pattern->text().trimmed().toStdString();
    rules.start = start->value();
    rules.step = step->value();
    rules.digits = digits->value();
    rules.orderByFrom = byFrom->isChecked();
    rules.skipCableCores = skipCores->isChecked();
    rules.overwriteColours = overwrite->isChecked();
    QStringList keep;
    for (int r = 0; r < colours->rowCount(); ++r) {
        const QString pat = colours->item(r, 0) ? colours->item(r, 0)->text().trimmed() : QString();
        const QString col = colours->item(r, 1) ? colours->item(r, 1)->text().trimmed().toUpper() : QString();
        if (pat.isEmpty() || col.isEmpty()) continue;
        rules.colourBySignal.emplace_back(pat.toStdString(), col.toStdString());
        keep << pat << col;
    }
    settings.setValue("naming/renumber", rules.renumber);
    settings.setValue("naming/pattern", pattern->text().trimmed());
    settings.setValue("naming/start", rules.start);
    settings.setValue("naming/step", rules.step);
    settings.setValue("naming/digits", rules.digits);
    settings.setValue("naming/byFrom", rules.orderByFrom);
    settings.setValue("naming/skipCores", rules.skipCableCores);
    settings.setValue("naming/overwrite", rules.overwriteColours);
    settings.setValue("naming/colours", keep);
    auto r = core::ops::applyNamingRules(*d, rules);
    if (!r) showMessage(tr("Naming rules not applied: %1").arg(qs(r.error().message)));
    else showMessage(tr("%1 wire(s) renamed, %2 recoloured.").arg(r->renamed).arg(r->recoloured));
}

void MainWindow::addWire() {
    core::HarnessDocument* d = m_session->current();
    if (!d) return;
    const core::Id id = core::ops::addWire(*d, {});
    m_tabs->setCurrentIndex(0);
    m_selection->set({id}, nullptr);
    const int row = m_wireModel->rowOf(id);
    if (row >= 0) {
        m_wireTable->setCurrentIndex(m_wireModel->index(row, WireTableModel::From));
        m_wireTable->setFocus();
    }
}

void MainWindow::deleteSelection() {
    core::HarnessDocument* d = m_session->current();
    if (!d || m_selection->isEmpty()) return;
    if (m_stageBar->current() == Stage::Layout) {
        m_layout->deleteSelection();
        return;
    }
    if (m_stageBar->current() == Stage::Labels) {
        m_labels->deleteSelection();
        return;
    }
    if (m_stageBar->current() == Stage::Route3d) {  // removes a control point, never netlist objects
        m_route3d->deleteSelection();
        return;
    }
    const std::vector<core::Id> ids = m_selection->ids();
    // NET-06: deleting a splice that joins two wires makes them one wire again.
    if (ids.size() == 1)
        if (const core::Splice* s = core::findById(d->harness().splices, ids[0])) {
            const QString name = QString::fromStdString(s->name);
            if (auto merged = core::ops::mergeAtSplice(*d, ids[0])) {
                const core::Wire* w = core::findById(d->harness().wires, *merged);
                m_selection->set({*merged}, nullptr);
                showMessage(tr("Splice %1 removed: its two wires are one wire %2 again.").arg(name, w ? QString::fromStdString(w->name) : QString()));
                return;
            }
        }
    m_selection->clear(nullptr);
    const std::size_t n = core::ops::removeObjects(*d, ids);
    showMessage(tr("%n object(s) deleted.", nullptr, static_cast<int>(n)));
}

void MainWindow::addHarness() {
    bool ok = false;
    const QString name = QInputDialog::getText(this, tr("Add Harness"), tr("Name (also the file name):"), QLineEdit::Normal,
                                               QString("W%1").arg(m_session->harnessCount() + 1), &ok);
    if (!ok || name.trimmed().isEmpty()) return;
    if (auto r = m_session->addHarness(name); !r) QMessageBox::warning(this, tr("Add Harness"), qs(r.error().message));
}

void MainWindow::editHarnessProperties() {
    core::HarnessDocument* d = m_session->current();
    if (!d) return;
    HarnessPropertiesDialog dlg(d->harness().info, this);
    if (dlg.exec() != QDialog::Accepted) return;
    const core::HarnessInfo info = dlg.info();
    if (info == d->harness().info) return;
    if (auto r = core::ops::setInfo(*d, info); !r) showMessage(qs(r.error().message));
    updateTitle();
}

void MainWindow::chooseCompanyLibrary() {
    const QString dir = QFileDialog::getExistingDirectory(this, tr("Company Library Folder"), m_session->companyLibrary());
    if (dir.isNull()) return;
    QSettings().setValue("library/company", dir);
    m_session->setCompanyLibrary(dir);
    showMessage(tr("Company library: %1").arg(dir));
}

void MainWindow::runLibrarySelfTest() {
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const auto issues = m_session->library().selfTest();
    QApplication::restoreOverrideCursor();
    QString text;
    for (const auto& i : m_session->library().issues()) text += qs(i.file) + ": " + qs(i.message) + "\n";
    for (const auto& i : issues) text += qs(i.file) + ": " + qs(i.message) + "\n";
    if (text.isEmpty())
        QMessageBox::information(this, tr("Library Self Test"),
                                 tr("%1 generators and %2 part records checked: no problems.")
                                     .arg(m_session->library().generators().size())
                                     .arg(m_session->library().records().size()));
    else
        QMessageBox::warning(this, tr("Library Self Test"), text.left(4000));
}

void MainWindow::about() {
    QMessageBox::about(this, tr("About lvdHarness"),
                       tr("<h3>lvdHarness %1</h3><p>Open-source cable harness design.</p>"
                          "<p>Licensed under the Apache License 2.0. Uses Qt (LGPL-3.0) and Lua (MIT).</p>")
                           .arg(LVD_VERSION_FULL));
}

}  // namespace lvd::app
