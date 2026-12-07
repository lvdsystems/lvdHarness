// SPDX-License-Identifier: Apache-2.0
#include "app/route3d_page.h"

#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFontMetricsF>
#include <QListWidget>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QLocale>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QSplitter>
#include <QThread>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <set>
#include <vector>

#include "app/icons.h"
#include "app/label_layout.h"
#include "app/selection.h"
#include "app/session.h"
#include "core/ops.h"
#include "route3d/context.h"
#include "route3d/interference.h"
#include "route3d/step_export.h"

namespace lvd::app {

namespace fs = std::filesystem;

namespace {

QString qs(const std::string& s) {
    return QString::fromStdString(s);
}

fs::path toPath(const QString& s) {
    return fs::path(s.toStdU16String());
}

QString fromPath(const fs::path& p) {
    return QString::fromStdU16String(p.generic_u16string());
}

std::string utf8(const fs::path& p) {
    const std::u8string u = p.generic_u8string();
    return std::string(u.begin(), u.end());
}

fs::path fromUtf8(const std::string& s) {
    return fs::path(std::u8string(s.begin(), s.end()));
}

render::Vec3 vec(const core::Point3& p) {
    return {static_cast<float>(p.x), static_cast<float>(p.y), static_cast<float>(p.z)};
}

double pixelDistance(QPointF a, QPointF b) {
    return std::hypot(a.x() - b.x(), a.y() - b.y());
}

// Distance from `p` to the screen segment a-b and the parameter of the nearest point.
double toSegment(QPointF p, QPointF a, QPointF b, double& t) {
    const QPointF ab = b - a;
    const double len2 = ab.x() * ab.x() + ab.y() * ab.y();
    t = len2 > 1e-12 ? std::clamp(((p.x() - a.x()) * ab.x() + (p.y() - a.y()) * ab.y()) / len2, 0.0, 1.0) : 0.0;
    return pixelDistance(p, a + ab * t);
}

constexpr double kHandlePx = 9.0;   // grab distance of a node or control point
constexpr double kSegmentPx = 7.0;  // of a segment (double click)

}  // namespace

struct Route3dPage::LoadOutcome {
    std::optional<route3d::LoadedContext> context;
    std::string error;
};

Route3dPage::Route3dPage(Session& session, Selection& selection, QWidget* parent)
    : QWidget(parent), m_session(session), m_selection(selection), m_ownScene(std::make_shared<render::Scene>()) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    auto* bar = new QHBoxLayout;
    bar->setContentsMargins(6, 4, 6, 0);
    auto button = [&](Icon id, const QString& text, const QString& tip) {
        QToolButton* b = iconButton(this, id, text, tip);
        bar->addWidget(b);
        return b;
    };
    QToolButton* import = button(Icon::ImportContext, tr("Import Mechanical Context"),
                                 tr("Link a STEP assembly of the machine or chassis to this harness; it is shown, never changed"));
    m_remove = button(Icon::RemoveContext, tr("Remove Mechanical Context"), tr("Unlink the STEP assembly from this harness"));
    bar->addSpacing(8);
    QToolButton* placeBtn = button(Icon::PlaceFromLayout, tr("Place from Layout"),
                                   tr("Give every node not yet placed in 3D the position it is shown at (the layout, at Z = 0)"));
    m_fourViews = button(Icon::FourViews, tr("Four Views"), tr("Top, front and right views with the 3D view; nodes and points are dragged in the flat views"));
    m_fourViews->setCheckable(true);
    m_fourViews->setChecked(true);
    bar->addSpacing(8);
    QToolButton* stepOut = button(Icon::ExportStep, tr("Export STEP"),
                                  tr("Write the harness in 3D as a STEP AP242 assembly, in the coordinates of the mechanical context"));
    auto* stepMenu = new QMenu(stepOut);
    QAction* stepAlone = stepMenu->addAction(tr("Harness Only..."));
    QAction* stepWith = stepMenu->addAction(tr("With the Mechanical Context..."));
    stepOut->setMenu(stepMenu);
    stepOut->setPopupMode(QToolButton::InstantPopup);
    stepMenu->addSeparator();
    m_wiresOption = stepMenu->addAction(tr("Bundles as Individual Wires"));
    m_wiresOption->setCheckable(true);
    m_wiresOption->setToolTip(tr("Every wire and cable of a bundle as its own solid along the path, instead of one solid per bundle"));
    connect(stepMenu, &QMenu::aboutToShow, this, [this, stepWith] {
        core::HarnessDocument* d = m_session.current();
        stepWith->setEnabled(d && d->harness().context);
    });
    auto askStep = [this](bool withContext) {
        const QString file = QFileDialog::getSaveFileName(this, tr("Export STEP"), {}, tr("STEP files (*.step *.stp)"));
        if (!file.isEmpty()) exportStep(file, withContext, m_wiresOption->isChecked());
    };
    connect(stepAlone, &QAction::triggered, this, [askStep] { askStep(false); });
    connect(stepWith, &QAction::triggered, this, [askStep] { askStep(true); });
    bar->addSpacing(8);
    QToolButton* aid = button(Icon::AddClamp, tr("Add Routing Aid"),
                              tr("A clamp, tie base or grommet on the selected segment, at its selected control point (or in the "
                                 "middle), sized for the bundle; the path goes through it"));
    aid->setPopupMode(QToolButton::InstantPopup);
    auto* aidMenu = new QMenu(aid);
    for (const auto& [type, text] : {std::pair{layout::BundlePart::Clamp, tr("Clamp")}, std::pair{layout::BundlePart::TieBase, tr("Tie Base")},
                                     std::pair{layout::BundlePart::Grommet, tr("Grommet")}}) {
        const layout::BundlePart t = type;
        connect(aidMenu->addAction(text), &QAction::triggered, this, [this, t] { addRoutingAid(t); });
    }
    aid->setMenu(aidMenu);
    QToolButton* clash = button(Icon::Interference, tr("Check Interference"),
                                tr("List where the bundles go into the parts of the mechanical context (R3D-09)"));
    bar->addSpacing(8);
    QToolButton* fit = button(Icon::ZoomFit, tr("Zoom to Fit"), tr("Show everything"));
    QToolButton* iso = button(Icon::ViewIso, tr("Isometric View"), tr("View from a corner"));
    QToolButton* top = button(Icon::ViewTop, tr("Top View"), tr("View from above (looking down Z)"));
    QToolButton* front = button(Icon::ViewFront, tr("Front View"), tr("View from the front (looking along Y)"));
    QToolButton* right = button(Icon::ViewRight, tr("Right View"), tr("View from the right (looking along -X)"));
    bar->addSpacing(8);
    m_status = new QLabel(this);
    m_status->setTextInteractionFlags(Qt::TextSelectableByMouse);
    bar->addWidget(m_status, 1);
    m_locate = new QToolButton(this);
    m_locate->setText(tr("Locate..."));
    m_locate->setToolTip(tr("Find the STEP file again after it was moved or renamed"));
    m_locate->hide();
    bar->addWidget(m_locate);
    layout->addLayout(bar);

    auto* split = new QSplitter(Qt::Horizontal, this);
    auto* side = new QWidget(split);
    auto* sideLayout = new QVBoxLayout(side);
    sideLayout->setContentsMargins(0, 0, 0, 0);
    m_tree = new QTreeWidget(side);
    m_tree->setColumnCount(2);
    m_tree->setHeaderLabels({tr("Component"), tr("Transparent")});
    m_tree->header()->setStretchLastSection(false);
    m_tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_tree->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_tree->setToolTip(tr("Untick a component to hide it; tick Transparent to see through it"));
    sideLayout->addWidget(m_tree, 1);
    auto* coords = new QGroupBox(tr("Position (mm)"), side);
    auto* cl = new QGridLayout(coords);
    m_coordTitle = new QLabel(coords);
    cl->addWidget(m_coordTitle, 0, 0, 1, 2);
    const char* axes[] = {"X", "Y", "Z"};
    for (int i = 0; i < 3; ++i) {
        auto* sb = new QDoubleSpinBox(coords);
        sb->setRange(-1e6, 1e6);
        sb->setDecimals(1);
        sb->setObjectName(QString("coord%1").arg(axes[i]));
        cl->addWidget(new QLabel(axes[i], coords), i + 1, 0);
        cl->addWidget(sb, i + 1, 1);
        m_coords[static_cast<std::size_t>(i)] = sb;
    }
    m_applyCoords = new QPushButton(tr("Apply"), coords);
    m_applyCoords->setToolTip(tr("Move the selected node or control point to the typed position"));
    cl->addWidget(m_applyCoords, 4, 0, 1, 2);
    m_axis = new QComboBox(coords);
    m_axis->setObjectName("connectorAxis");
    m_axis->addItems({tr("Automatic"), "+X", "-X", "+Y", "-Y", "+Z", "-Z"});
    m_axis->setToolTip(tr("Direction from the mating face of the connector to its rear, where the cable leaves. Automatic: "
                          "towards its segment. Ctrl+click on a hole or a face of the context sets it too."));
    cl->addWidget(new QLabel(tr("Rear"), coords), 5, 0);
    cl->addWidget(m_axis, 5, 1);
    // R3D-02: roll about that axis, i.e. where the key of the connector points.
    auto* rollRow = new QWidget(coords);
    auto* rl = new QHBoxLayout(rollRow);
    rl->setContentsMargins(0, 0, 0, 0);
    m_roll = new QDoubleSpinBox(rollRow);
    m_roll->setObjectName("connectorRoll");
    m_roll->setRange(0, 359.99);
    m_roll->setDecimals(1);
    m_roll->setWrapping(true);
    m_roll->setSuffix(QString::fromUtf8("°"));
    m_roll->setKeyboardTracking(false);
    m_roll->setToolTip(tr("Turn of the connector about its axis: 0 has the key up (towards +Z, or +Y for a vertical "
                          "connector). Ctrl+Shift+click on the context points the key at that place (an edge, a second hole)."));
    auto* minus = new QPushButton(QString::fromUtf8("−90°"), rollRow);
    auto* plus = new QPushButton(QString::fromUtf8("+90°"), rollRow);
    minus->setObjectName("rollMinus90");
    plus->setObjectName("rollPlus90");
    for (QPushButton* b : {minus, plus}) b->setMaximumWidth(48);
    rl->addWidget(m_roll, 1);
    rl->addWidget(minus);
    rl->addWidget(plus);
    cl->addWidget(new QLabel(tr("Roll"), coords), 6, 0);
    cl->addWidget(rollRow, 6, 1);
    // R3D-12: the bend at the selected control point against the minimum bend radius, updated while dragging.
    m_bend = new QLabel(coords);
    m_bend->setObjectName("bendInfo");
    m_bend->setWordWrap(true);
    cl->addWidget(m_bend, 8, 0, 1, 2);
    connect(m_roll, &QDoubleSpinBox::valueChanged, this, [this](double v) { setRoll(v); });
    // From the roll in the model, not the field: two quick clicks must make a half turn.
    auto turn = [this](double delta) {
        core::HarnessDocument* doc = m_session.current();
        const auto node = selectedNode();
        const core::Node* n = doc && node ? core::findById(doc->harness().nodes, *node) : nullptr;
        if (n) setRoll(n->roll3d.value_or(0.0) + delta);
    };
    connect(minus, &QPushButton::clicked, this, [turn] { turn(-90); });
    connect(plus, &QPushButton::clicked, this, [turn] { turn(90); });
    m_mate = new QPushButton(tr("Place at Mate"), coords);
    m_mate->setToolTip(tr("Put the selected connector on the context component named after its mating unit connector "
                          "(e.g. J1 or A1-J1)"));
    cl->addWidget(m_mate, 7, 0, 1, 2);
    sideLayout->addWidget(coords);
    m_interference = new QListWidget(side);
    m_interference->setObjectName("interference");
    m_interference->setToolTip(tr("Click a line to select the segment"));
    m_interference->setMaximumHeight(140);
    m_interference->hide();
    sideLayout->addWidget(m_interference);
    m_notes = new QLabel(side);
    m_notes->setWordWrap(true);
    m_notes->setTextInteractionFlags(Qt::TextSelectableByMouse);
    sideLayout->addWidget(m_notes);

    m_viewGrid = new QWidget(split);
    auto* grid = new QGridLayout(m_viewGrid);
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setSpacing(2);
    const QString titles[] = {tr("Top"), tr("Front"), tr("Right"), tr("3D")};
    const std::optional<render::StandardView> dirs[] = {render::StandardView::Top, render::StandardView::Front,
                                                        render::StandardView::Right, std::nullopt};
    for (int i = 0; i < ViewCount; ++i) {
        auto* v = new Viewport3d(m_viewGrid);
        v->setLockedView(dirs[i], titles[i]);
        v->setTool(this);
        v->setOverlayPainter([this](QPainter& p, const Viewport3d& view) { paintOverlay(p, view); });
        m_views[static_cast<std::size_t>(i)] = v;
        connect(v, &Viewport3d::picked, this, [this](std::uint32_t id, bool) { picked(id); });
        connect(v, &Viewport3d::pickedNothing, this, [this] {
            m_activeSegment.reset();
            m_activePoint = -1;
            m_selection.clear(this);
            rebuildHarness();
        });
    }
    grid->addWidget(m_views[Top], 0, 0);
    grid->addWidget(m_views[Free], 0, 1);
    grid->addWidget(m_views[Front], 1, 0);
    grid->addWidget(m_views[Right], 1, 1);
    split->addWidget(side);
    split->addWidget(m_viewGrid);
    split->setStretchFactor(0, 1);
    split->setStretchFactor(1, 5);
    split->setSizes({260, 1100});
    layout->addWidget(split, 1);
    m_scene = m_ownScene;
    for (Viewport3d* v : m_views) v->setScene(m_scene);

    connect(import, &QToolButton::clicked, this, [this] {
        const QString file = QFileDialog::getOpenFileName(this, tr("Import Mechanical Context"), {},
                                                          tr("STEP files (*.step *.stp *.STEP *.STP);;All files (*)"));
        if (!file.isEmpty()) importContext(file);
    });
    connect(m_remove, &QToolButton::clicked, this, &Route3dPage::removeContext);
    connect(placeBtn, &QToolButton::clicked, this, &Route3dPage::placeFromLayout);
    connect(m_fourViews, &QToolButton::toggled, this, &Route3dPage::setFourViews);
    connect(m_locate, &QToolButton::clicked, this, &Route3dPage::locate);
    connect(fit, &QToolButton::clicked, this, [this] {
        for (Viewport3d* v : m_views) v->zoomToFit();
    });
    connect(iso, &QToolButton::clicked, this, [this] { m_views[Free]->setStandardView(render::StandardView::Isometric); });
    connect(top, &QToolButton::clicked, this, [this] { m_views[Free]->setStandardView(render::StandardView::Top); });
    connect(front, &QToolButton::clicked, this, [this] { m_views[Free]->setStandardView(render::StandardView::Front); });
    connect(right, &QToolButton::clicked, this, [this] { m_views[Free]->setStandardView(render::StandardView::Right); });
    connect(m_tree, &QTreeWidget::itemChanged, this, &Route3dPage::treeItemChanged);
    connect(m_applyCoords, &QPushButton::clicked, this, &Route3dPage::applyCoordinates);
    connect(m_axis, &QComboBox::activated, this, &Route3dPage::axisChosen);
    connect(m_mate, &QPushButton::clicked, this, &Route3dPage::placeAtMate);
    connect(clash, &QToolButton::clicked, this, &Route3dPage::checkInterference);
    connect(m_interference, &QListWidget::itemClicked, this, [this](QListWidgetItem* it) {
        const core::Id id = it->data(Qt::UserRole).toString().toStdString();
        if (!id.empty()) m_selection.set({id}, nullptr);
    });
    connect(&session, &Session::currentChanged, this, [this] {
        m_activeSegment.reset();
        m_activePoint = -1;
        scheduleReload();
    });
    connect(&session, &Session::sessionChanged, this, &Route3dPage::scheduleReload);
    connect(&session, &Session::harnessChanged, this, &Route3dPage::scheduleReload);
    connect(&session, &Session::libraryReloaded, this, &Route3dPage::scheduleReload);
    connect(&selection, &Selection::changed, this, &Route3dPage::selectionChanged);

    // UI-04: a right click (without a drag) selects what is under the mouse and offers what can be done with it.
    for (Viewport3d* v : m_views)
        connect(v, &Viewport3d::contextMenuWanted, this, [this, v, fit, iso, top, front, right, placeBtn, clash](QPointF pos, QPoint global) {
            if (const auto id = v->pick(pos)) picked(*id);
            QMenu menu(this);
            core::HarnessDocument* doc = m_session.current();
            const auto node = selectedNode();
            const core::Node* n = doc && node ? core::findById(doc->harness().nodes, *node) : nullptr;
            if (n && n->kind == core::NodeKind::Connector) {
                const double roll = n->roll3d.value_or(0.0);
                menu.addAction(tr("Roll %1").arg(QString::fromUtf8("−90°")), this, [this, roll] { setRoll(roll - 90); });
                menu.addAction(tr("Roll %1").arg(QString::fromUtf8("+90°")), this, [this, roll] { setRoll(roll + 90); });
                menu.addAction(m_mate->text(), this, &Route3dPage::placeAtMate)->setEnabled(m_mate->isEnabled());
                menu.addSeparator();
            }
            QMenu* aids = menu.addMenu(tr("Add Routing Aid"));
            for (const auto& [type, text] : {std::pair{layout::BundlePart::Clamp, tr("Clamp")}, std::pair{layout::BundlePart::TieBase, tr("Tie Base")},
                                             std::pair{layout::BundlePart::Grommet, tr("Grommet")}}) {
                const layout::BundlePart t = type;
                aids->addAction(text, this, [this, t] { addRoutingAid(t); });
            }
            menu.addAction(tr("Delete"), this, &Route3dPage::deleteSelection)->setEnabled(!m_selection.isEmpty() || m_activePoint >= 0);
            menu.addSeparator();
            for (QToolButton* b : {placeBtn, clash, fit, iso, top, front, right}) {
                if (b == fit) menu.addSeparator();
                QAction* a = menu.addAction(b->icon(), b->text(), b, &QToolButton::click);
                a->setEnabled(b->isEnabled());
            }
            menu.exec(global);
        });
    updateStatus();
    updateCoordinates();
}

Route3dPage::~Route3dPage() {
    m_cancel.cancel();
    if (m_thread) {
        m_thread->disconnect(this);
        m_thread->wait();
    }
    for (QThread* t : m_exports)
        if (t) {
            t->disconnect(this);
            t->wait();
        }
    if (m_checkThread) {
        m_checkThread->disconnect(this);
        m_checkThread->wait();
    }
    for (Viewport3d* v : m_views) v->setTool(nullptr);
}

fs::path Route3dPage::harnessDir() const {
    const int i = m_session.currentIndex();
    return i >= 0 ? m_session.harnessFile(i).parent_path() : fs::path();
}

void Route3dPage::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    reloadIfNeeded();
}

void Route3dPage::setFourViews(bool on) {
    if (m_fourViews->isChecked() != on) m_fourViews->setChecked(on);
    for (int i = 0; i < Free; ++i) m_views[static_cast<std::size_t>(i)]->setVisible(on);
}

void Route3dPage::scheduleReload() {
    QMetaObject::invokeMethod(this, &Route3dPage::reloadIfNeeded, Qt::QueuedConnection);
}

void Route3dPage::useScene(std::shared_ptr<render::Scene> scene) {
    if (m_scene == scene) return;
    if (m_scene) m_layer.clear(*m_scene);
    m_scene = std::move(scene);
    rebuildHarness();
    for (Viewport3d* v : m_views) v->setScene(m_scene, true);
}

void Route3dPage::reloadIfNeeded() {
    core::HarnessDocument* doc = m_session.current();
    const std::optional<core::MechanicalContext> ctx = doc ? doc->harness().context : std::nullopt;
    m_remove->setEnabled(ctx.has_value());
    if (!ctx) {
        m_cancel.cancel();
        m_loadedFile.clear();
        m_loaded.reset();
        m_problem.clear();
        m_tree->clear();
        useScene(m_ownScene);
        harnessChanged();
        return;
    }
    const fs::path file = (harnessDir() / fromUtf8(ctx->file)).lexically_normal();
    if (file == m_loadedFile) {  // same file: only the visible and transparent components or the harness changed
        applyState();
        harnessChanged();
        return;
    }
    harnessChanged();
    if (!isVisible()) return;  // loaded when the stage is shown (UI-06)
    startLoad(file);
}

void Route3dPage::startLoad(const fs::path& file) {
    m_cancel.cancel();
    m_cancel = core::CancelToken::create();
    m_loadedFile = file;
    m_loaded.reset();
    m_problem.clear();
    m_tree->clear();
    useScene(m_ownScene);
    m_locate->hide();
    if (!fs::exists(file)) {
        updateStatus(tr("File not found: %1").arg(fromPath(file)));
        m_locate->show();
        emit contextLoaded();
        return;
    }
    m_status->setText(tr("Reading %1...").arg(fromPath(file.filename())));
    auto out = std::make_shared<LoadOutcome>();
    const core::CancelToken token = m_cancel;
    QThread* thread = QThread::create([out, file, token] {
        core::OpContext ctx;
        ctx.cancel = token;
        auto r = route3d::loadContext(file, ctx);
        if (r) out->context = std::move(*r);
        else out->error = r.error().message;
    });
    m_thread = thread;
    connect(thread, &QThread::finished, this, [this, out, file, token, thread] {
        if (m_thread == thread) m_thread = nullptr;
        if (!token.cancelled()) finishLoad(file, out);
    });
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start(QThread::LowPriority);
}

void Route3dPage::finishLoad(const fs::path& file, const std::shared_ptr<LoadOutcome>& out) {
    if (file != m_loadedFile) return;
    if (!out->context) {
        updateStatus(tr("The STEP file could not be read: %1").arg(qs(out->error)));
        emit contextLoaded();
        return;
    }
    m_loaded = std::make_unique<route3d::LoadedContext>(std::move(*out->context));
    fillTree();
    applyState();
    useScene(m_loaded->scene);
    QString problem;
    core::HarnessDocument* doc = m_session.current();
    if (doc && doc->harness().context && !doc->harness().context->sha256.empty() && doc->harness().context->sha256 != m_loaded->sha256)
        problem = tr("The STEP file changed since it was linked.");
    updateStatus(problem);
    emit contextLoaded();
}

void Route3dPage::fillTree() {
    m_filling = true;
    m_tree->clear();
    std::vector<QTreeWidgetItem*> items;
    for (std::size_t i = 0; i < m_loaded->parts.size(); ++i) {
        const route3d::ContextPart& p = m_loaded->parts[i];
        QTreeWidgetItem* item = p.parent < 0 ? new QTreeWidgetItem(m_tree) : new QTreeWidgetItem(items[static_cast<std::size_t>(p.parent)]);
        item->setText(0, qs(p.name));
        item->setToolTip(0, qs(p.path));
        item->setData(0, Qt::UserRole, static_cast<int>(i));
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(0, Qt::Checked);
        item->setCheckState(1, Qt::Unchecked);
        items.push_back(item);
    }
    m_tree->expandToDepth(0);
    m_filling = false;
}

void Route3dPage::applyState() {
    core::HarnessDocument* doc = m_session.current();
    if (!m_loaded || !doc || !doc->harness().context) return;
    const core::MechanicalContext& state = *doc->harness().context;
    route3d::applyState(*m_loaded, state);
    const std::set<std::string> hidden(state.hidden.begin(), state.hidden.end()), ghost(state.transparent.begin(), state.transparent.end());
    m_filling = true;
    for (QTreeWidgetItemIterator it(m_tree); *it; ++it) {
        const int i = (*it)->data(0, Qt::UserRole).toInt();
        const std::string& path = m_loaded->parts[static_cast<std::size_t>(i)].path;
        (*it)->setCheckState(0, hidden.contains(path) ? Qt::Unchecked : Qt::Checked);
        (*it)->setCheckState(1, ghost.contains(path) ? Qt::Checked : Qt::Unchecked);
    }
    m_filling = false;
    for (Viewport3d* v : m_views) v->sceneChanged();
}

void Route3dPage::treeItemChanged(QTreeWidgetItem* item, int column) {
    if (m_filling || !m_loaded || column > 1) return;
    core::HarnessDocument* doc = m_session.current();
    if (!doc || !doc->harness().context) return;
    const int i = item->data(0, Qt::UserRole).toInt();
    const std::string path = m_loaded->parts[static_cast<std::size_t>(i)].path;
    const bool on = item->checkState(column) == Qt::Checked;
    core::MechanicalContext c = *doc->harness().context;
    std::vector<std::string>& list = column == 0 ? c.hidden : c.transparent;
    const bool add = column == 0 ? !on : on;
    std::erase(list, path);
    if (add) list.push_back(path);
    std::sort(list.begin(), list.end());  // canonical file content
    QMetaObject::invokeMethod(this, [this, c] {
        if (core::HarnessDocument* d = m_session.current())
            if (auto r = core::ops::setContext(*d, c); !r) emit message(qs(r.error().message));
    }, Qt::QueuedConnection);
}

void Route3dPage::importContext(const QString& fileName) {
    core::HarnessDocument* doc = m_session.current();
    if (!doc) return;
    const fs::path file = fs::absolute(toPath(fileName)).lexically_normal();
    std::error_code ec;
    const fs::path rel = fs::relative(file, harnessDir(), ec);
    if (ec || rel.empty() || rel.has_root_name()) {
        emit message(tr("The STEP file must be on the same drive as the harness file."));
        return;
    }
    core::MechanicalContext c;
    c.file = utf8(rel);
    c.sha256 = route3d::fileSha256(file);
    if (c.sha256.empty()) {
        emit message(tr("The STEP file could not be read."));
        return;
    }
    if (auto r = core::ops::setContext(*doc, c); !r) emit message(qs(r.error().message));
    m_loadedFile.clear();  // load again even when the same file is linked again
    reloadIfNeeded();
}

void Route3dPage::removeContext() {
    if (core::HarnessDocument* doc = m_session.current())
        if (auto r = core::ops::setContext(*doc, std::nullopt); !r) emit message(qs(r.error().message));
}

void Route3dPage::locate() {
    core::HarnessDocument* doc = m_session.current();
    if (!doc || !doc->harness().context) return;
    const QString file = QFileDialog::getOpenFileName(this, tr("Locate Mechanical Context"), fromPath(harnessDir()),
                                                      tr("STEP files (*.step *.stp *.STEP *.STP);;All files (*)"));
    if (file.isEmpty()) return;
    const fs::path abs = fs::absolute(toPath(file)).lexically_normal();
    std::error_code ec;
    const fs::path rel = fs::relative(abs, harnessDir(), ec);
    if (ec || rel.empty() || rel.has_root_name()) {
        emit message(tr("The STEP file must be on the same drive as the harness file."));
        return;
    }
    core::MechanicalContext c = *doc->harness().context;  // hidden and transparent components are kept
    const std::string hash = route3d::fileSha256(abs);
    if (!c.sha256.empty() && hash != c.sha256) emit message(tr("This file has a different content than the one linked before."));
    c.file = utf8(rel);
    c.sha256 = hash;
    if (auto r = core::ops::setContext(*doc, c); !r) emit message(qs(r.error().message));
}

void Route3dPage::updateStatus(const QString& problem) {
    m_problem = problem;
    core::HarnessDocument* doc = m_session.current();
    QString text;
    if (!doc || !doc->harness().context) {
        text = tr("No mechanical context: import a STEP assembly to route the harness in it.");
    } else {
        text = QFileInfo(qs(doc->harness().context->file)).fileName();
        if (m_loaded)
            text += tr(" - %n component(s)", nullptr, static_cast<int>(m_loaded->parts.size())) +
                    tr(", %1 triangles").arg(QLocale().toString(static_cast<qulonglong>(m_loaded->triangles)));
        if (!problem.isEmpty()) text += "  " + problem;
    }
    if (doc) {
        int placed = 0;
        for (const core::Node& n : doc->harness().nodes) placed += n.position3d ? 1 : 0;
        text += "  |  " + tr("%1 of %2 nodes placed in 3D").arg(placed).arg(doc->harness().nodes.size());
    }
    m_status->setText(text);
}

// ---- harness in 3D ---------------------------------------------------------------------------------------

void Route3dPage::harnessChanged() {
    core::HarnessDocument* doc = m_session.current();
    m_nodeNames.clear();
    m_nodeRank.clear();
    if (doc) {
        const core::Harness& h = doc->harness();
        m_analysis = layout::analyze(h, &m_session.library());
        for (const core::Node& n : h.nodes) {
            QString label = qs(n.name);
            if (const core::Connector* c = core::findById(h.connectors, n.ref)) label = qs(c->refdes);
            else if (const core::Splice* s = core::findById(h.splices, n.ref)) label = qs(s->name);
            else if (const core::Terminal* t = core::findById(h.terminals, n.ref)) label = qs(t->name);
            else if (const core::Component* k = core::findById(h.components, n.ref)) label = qs(k->name);
            m_nodeNames[n.id] = label;
            m_nodeRank[n.id] = n.kind == core::NodeKind::Connector ? 0 : n.kind == core::NodeKind::Branch ? 2 : 1;
        }
        if (m_activeSegment) {
            const core::Segment* s = core::findById(h.segments, *m_activeSegment);
            if (!s) m_activeSegment.reset();
            if (!s || m_activePoint >= static_cast<int>(s->path3d.size())) m_activePoint = -1;
        }
        // R3D-08: fixed segments whose 3D path disagrees with the typed length.
        QStringList notes;
        for (const route3d::LengthNote& n : route3d::fixedLengthNotes(h, &m_session.library())) {
            const core::Segment* s = core::findById(h.segments, n.segment);
            notes << tr("%1: 3D path %2 mm, fixed length %3 mm")
                         .arg(qs(s ? s->name : n.segment), QLocale().toString(n.length3d, 'f', 0), QLocale().toString(n.length, 'f', 0));
        }
        m_notes->setText(notes.isEmpty() ? QString() : tr("Fixed lengths that do not match the 3D path:") + "\n" + notes.join('\n'));
    } else {
        m_analysis = {};
        m_notes->clear();
    }
    rebuildHarness();
    // NET-22: where the flat cable bands fold, for the drawing and the person forming the cable.
    if (doc) {
        QStringList folds;
        for (const core::Segment& s : doc->harness().segments)
            if (const auto band = m_placement.bands.find(s.id); band != m_placement.bands.end())
                for (const route3d::BandFold& f : band->second.folds)
                    folds << tr("%1: fold of %2° at %3 mm from %4")
                                 .arg(qs(s.name), QLocale().toString(f.angle, 'f', 0), QLocale().toString(f.distance, 'f', 0),
                                      m_nodeNames.count(s.a) ? m_nodeNames.at(s.a) : QString());
        if (!folds.isEmpty())
            m_notes->setText((m_notes->text().isEmpty() ? QString() : m_notes->text() + "\n") + tr("Flat cable folds:") + "\n" + folds.join('\n'));
    }
    updateStatus(m_problem);
    updateCoordinates();
}

void Route3dPage::rebuildHarness(const core::Harness* preview) {
    core::HarnessDocument* doc = m_session.current();
    if (!doc) {
        m_layer.clear(*m_scene);
        m_placement = {};
    } else {
        const core::Harness& h = preview ? *preview : doc->harness();
        m_placement = route3d::place(h, m_analysis, &m_session.library());
        m_layer.build(*m_scene, h, m_placement, m_analysis, m_selection.ids(), m_activeSegment);
    }
    for (Viewport3d* v : m_views) v->sceneChanged();
}

void Route3dPage::picked(std::uint32_t userId) {
    if (const auto pick = m_layer.pick(userId)) {
        m_activePoint = -1;
        if (pick->kind == route3d::HarnessPick::Kind::Node) {
            m_activeSegment.reset();
            m_selection.set({pick->id}, this);
        } else if (pick->kind == route3d::HarnessPick::Kind::Aid) {
            m_selection.set({pick->id}, this);
            activateAid(pick->id);
        } else {
            m_activeSegment = pick->id;
            if (pick->kind == route3d::HarnessPick::Kind::ControlPoint) m_activePoint = pick->point;
            m_selection.set({pick->id}, this);
        }
        rebuildHarness();
        updateCoordinates();
        return;
    }
    if (!m_loaded || userId >= m_loaded->parts.size()) return;
    for (QTreeWidgetItemIterator it(m_tree); *it; ++it)
        if ((*it)->data(0, Qt::UserRole).toInt() == static_cast<int>(userId)) {
            m_tree->setCurrentItem(*it);
            m_tree->scrollToItem(*it);
            emit message(qs(m_loaded->parts[userId].path));
            return;
        }
}

void Route3dPage::selectionChanged(QObject* source) {
    if (source == this) return;
    core::HarnessDocument* doc = m_session.current();
    m_activeSegment.reset();
    m_activePoint = -1;
    if (doc && m_selection.ids().size() == 1 && core::findById(doc->harness().segments, m_selection.ids()[0]))
        m_activeSegment = m_selection.ids()[0];
    if (doc && m_selection.ids().size() == 1 && core::findById(doc->harness().aids, m_selection.ids()[0])) {
        activateAid(m_selection.ids()[0]);
        return;
    }
    rebuildHarness();
    updateCoordinates();
}

// An aid selects its segment and the control point it sits on, so that dragging the point moves it.
void Route3dPage::activateAid(const core::Id& id) {
    core::HarnessDocument* doc = m_session.current();
    const core::RoutingAid* a = doc ? core::findById(doc->harness().aids, id) : nullptr;
    if (!a) return;
    m_activeSegment = a->segment;
    m_activePoint = -1;
    if (const core::Segment* s = core::findById(doc->harness().segments, a->segment))
        for (std::size_t k = 0; k < s->path3d.size(); ++k)
            if (std::fabs(s->path3d[k].x - a->position.x) + std::fabs(s->path3d[k].y - a->position.y) + std::fabs(s->path3d[k].z - a->position.z) < 1e-3)
                m_activePoint = static_cast<int>(k);
    rebuildHarness();
    updateCoordinates();
}

std::optional<core::Id> Route3dPage::selectedNode() const {
    core::HarnessDocument* doc = m_session.current();
    if (!doc || m_selection.ids().size() != 1) return std::nullopt;
    const core::Id id = m_selection.ids()[0];
    for (const core::Node& n : doc->harness().nodes)
        if (n.id == id || (!n.ref.empty() && n.ref == id)) return n.id;
    return std::nullopt;
}

void Route3dPage::axisChosen(int index) {
    core::HarnessDocument* doc = m_session.current();
    const auto node = selectedNode();
    if (!doc || !node) return;
    static const core::Point3 axes[] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    if (index > 6) return;  // the direction set by a snap, kept
    std::optional<core::Point3> axis;
    if (index >= 1) axis = axes[index - 1];
    if (auto r = route3d::setNodeAxis3d(*doc, *node, axis); !r) emit message(qs(r.error().message));
}

void Route3dPage::setRoll(double degrees) {
    core::HarnessDocument* doc = m_session.current();
    const auto node = selectedNode();
    const core::Node* n = doc && node ? core::findById(doc->harness().nodes, *node) : nullptr;
    if (!n || n->kind != core::NodeKind::Connector) return;
    if (auto r = route3d::setNodeRoll3d(*doc, *node, degrees); !r) emit message(qs(r.error().message));
}

void Route3dPage::addRoutingAid(layout::BundlePart type) {
    core::HarnessDocument* doc = m_session.current();
    if (!doc) return;
    if (!m_activeSegment) {
        emit message(tr("Select a segment first (and one of its control points to put it there)."));
        return;
    }
    const core::Harness& h = doc->harness();
    const core::Segment* s = core::findById(h.segments, *m_activeSegment);
    if (!s) return;
    const route3d::Placement p = route3d::place(h, m_analysis, &m_session.library());
    core::Point3 at;
    if (m_activePoint >= 0 && m_activePoint < static_cast<int>(s->path3d.size())) {
        at = s->path3d[static_cast<std::size_t>(m_activePoint)];
    } else {  // the middle of the path
        const auto& pts = p.path.at(s->id);
        const double half = route3d::pathLength(pts) / 2;
        double run = 0;
        at = pts.front();
        for (std::size_t i = 1; i < pts.size(); ++i) {
            const double l = std::hypot(pts[i].x - pts[i - 1].x, pts[i].y - pts[i - 1].y, pts[i].z - pts[i - 1].z);
            if (run + l >= half && l > 0) {
                const double t = (half - run) / l;
                at = {pts[i - 1].x + (pts[i].x - pts[i - 1].x) * t, pts[i - 1].y + (pts[i].y - pts[i - 1].y) * t,
                      pts[i - 1].z + (pts[i].z - pts[i - 1].z) * t};
                break;
            }
            run += l;
        }
    }
    const auto load = m_analysis.segments.find(s->id);
    const double dia = load != m_analysis.segments.end() ? load->second.diameter : 0.0;
    const lib::Part* part = layout::suggestBundlePart(m_session.library(), type, dia);
    const core::PartRef ref = part ? lib::refOf(*part) : core::PartRef{};
    auto r = route3d::addRoutingAid(*doc, s->id, at, ref, &m_session.library());
    if (!r) {
        emit message(qs(r.error().message));
        return;
    }
    m_selection.set({*r}, this);
    activateAid(*r);
    emit message(part ? tr("%1 added on %2 (bundle %3 mm); drag its point to move it.").arg(qs(part->key()), qs(s->name), QLocale().toString(dia, 'f', 1))
                      : tr("Routing aid added on %1 without a part number: no size in the library fits the bundle (%2 mm).")
                            .arg(qs(s->name), QLocale().toString(dia, 'f', 1)));
}

void Route3dPage::placeAtMate() {
    core::HarnessDocument* doc = m_session.current();
    const auto node = selectedNode();
    if (!doc || !node) {
        emit message(tr("Select a connector first."));
        return;
    }
    const core::Node* n = core::findById(doc->harness().nodes, *node);
    const core::Connector* c = n ? core::findById(doc->harness().connectors, n->ref) : nullptr;
    if (!c || c->mate.empty()) {
        emit message(tr("This connector has no mating unit connector (Properties, Mates with)."));
        return;
    }
    if (!m_loaded) {
        emit message(tr("Import the mechanical context first."));
        return;
    }
    std::vector<std::string> names;
    if (const core::Project* prj = m_session.project())
        for (const core::Unit& u : prj->units)
            for (const core::UnitConnector& uc : u.connectors)
                if (uc.id == c->mate.connector) {
                    names.push_back(u.refdes + "-" + uc.refdes);
                    names.push_back(uc.refdes);
                }
    for (const std::string& name : names) {
        const int part = route3d::findPart(*m_loaded, name);
        if (part < 0) continue;
        const auto at = route3d::partCentre(*m_loaded, part);
        if (!at) continue;
        route3d::applyNodeMove3d(*doc, route3d::planNodeMove3d(doc->harness(), m_analysis, &m_session.library(), *node, *at, false),
                                 &m_session.library());
        emit message(tr("%1 placed on %2").arg(qs(c->refdes), qs(m_loaded->parts[static_cast<std::size_t>(part)].path)));
        return;
    }
    emit message(names.empty() ? tr("The mating unit connector of %1 is not in the project.").arg(qs(c->refdes))
                               : tr("No component of the context is named %1.").arg(qs(names.back())));
}

void Route3dPage::checkInterference() {
    core::HarnessDocument* doc = m_session.current();
    if (!doc) return;
    if (!m_loaded || m_scene != m_loaded->scene) {
        emit message(tr("Import the mechanical context first."));
        emit interferenceChecked(0);
        return;
    }
    if (m_checkThread) return;
    // Plain data for the worker: the context meshes (shared, never changed), the harness, its placement (UI-06).
    auto bodies = std::make_shared<std::vector<route3d::ContextBody>>(route3d::contextBodies(*m_scene));
    auto h = std::make_shared<core::Harness>(doc->harness());
    auto an = std::make_shared<layout::Analysis>(m_analysis);
    auto p = std::make_shared<route3d::Placement>(route3d::place(*h, *an, &m_session.library()));
    auto result = std::make_shared<std::vector<route3d::Interference>>();
    emit message(tr("Checking interference..."));
    m_checkThread = QThread::create([bodies, h, an, p, result] { *result = route3d::findInterference(*bodies, *h, *p, *an); });
    connect(m_checkThread, &QThread::finished, this, [this, result, h] {
        m_interference->clear();
        for (const route3d::Interference& i : *result) {
            const core::Segment* s = core::findById(h->segments, i.segment);
            const QString part = m_loaded && i.part >= 0 && static_cast<std::size_t>(i.part) < m_loaded->parts.size()
                                     ? qs(m_loaded->parts[static_cast<std::size_t>(i.part)].path)
                                     : QString("?");
            auto* it = new QListWidgetItem(tr("%1 into %2 by %3 mm").arg(qs(s ? s->name : i.segment), part, QLocale().toString(i.depth, 'f', 1)),
                                           m_interference);
            it->setData(Qt::UserRole, qs(i.segment));
        }
        m_interference->setVisible(!result->empty());
        emit message(result->empty() ? tr("No interference with the mechanical context.")
                                     : tr("%n interference(s) with the mechanical context.", nullptr, static_cast<int>(result->size())));
        emit interferenceChecked(static_cast<int>(result->size()));
    });
    connect(m_checkThread, &QThread::finished, m_checkThread, &QObject::deleteLater);
    m_checkThread->start();
}

void Route3dPage::paintOverlay(QPainter& p, const Viewport3d& view) const {
    QFont f = p.font();
    f.setPixelSize(11);
    p.setFont(f);
    const QColor ink = palette().color(QPalette::WindowText);
    // UI-02: node names placed clear of each other; connectors first, a branch point's name dropped when crowded.
    struct Named {
        int rank;
        QPointF at;
        QString name;
    };
    std::vector<Named> named;
    for (const auto& [id, name] : m_nodeNames) {
        const auto at = m_placement.node.find(id);
        if (at == m_placement.node.end() || name.isEmpty()) continue;
        const auto px = view.toPixel(vec(at->second));
        if (!px) continue;
        const auto rank = m_nodeRank.find(id);
        named.push_back({rank == m_nodeRank.end() ? 1 : rank->second, *px, name});
    }
    std::stable_sort(named.begin(), named.end(), [](const Named& a, const Named& b) { return a.rank < b.rank; });
    const QFontMetricsF fm(p.font());
    std::vector<LabelRequest> requests;
    for (const Named& n : named) requests.push_back({n.at, QSizeF(fm.horizontalAdvance(n.name) + 2, fm.height()), n.rank == 2});
    const std::vector<std::optional<QRectF>> boxes = layoutLabels(requests, {QRectF(0, 0, view.width(), 24)}, QRectF(0, 0, view.width(), view.height()));
    p.setPen(ink);
    for (std::size_t i = 0; i < named.size(); ++i)
        if (boxes[i]) p.drawText(*boxes[i], Qt::AlignLeft | Qt::AlignVCenter, named[i].name);
    if (m_drag && m_drag->moved && m_drag->plan && !m_drag->plan->segment.empty() && m_session.current()) {  // live length
        const core::Segment* s = core::findById(m_session.current()->harness().segments, m_drag->plan->segment);
        const auto at = m_placement.node.find(m_drag->target.id);
        if (s && at != m_placement.node.end())
            if (const auto px = view.toPixel(vec(at->second))) {
                QString text = tr("%1: %2 mm").arg(qs(s->name), QLocale().toString(m_drag->plan->length, 'f', 0));
                if (m_drag->plan->held) text += " " + tr("(fixed)");
                else if (s->fixed) text += " " + tr("(fixed: %1 mm)").arg(QLocale().toString(s->length, 'f', 0));
                p.setPen(QColor(0x1f, 0x6f, 0xeb));
                p.drawText(*px + QPointF(9, 16), text);
            }
    }
    if (m_activeSegment) {  // the control points: squares, the active one filled
        const auto path = m_placement.path.find(*m_activeSegment);
        if (path != m_placement.path.end())
            for (std::size_t k = 1; k + 1 < path->second.size(); ++k) {
                const auto px = view.toPixel(vec(path->second[k]));
                if (!px) continue;
                p.setPen(QPen(QColor(0x16, 0xa3, 0x4a), 1.5));
                p.setBrush(static_cast<int>(k) - 1 == m_activePoint ? QBrush(QColor(0x16, 0xa3, 0x4a)) : QBrush(Qt::NoBrush));
                p.drawRect(QRectF(px->x() - 4, px->y() - 4, 8, 8));
            }
    }
}

core::Harness Route3dPage::previewOf(const Drag& d) {
    core::Harness h = m_session.current() ? m_session.current()->harness() : core::Harness{};
    if (d.target.kind == route3d::HarnessPick::Kind::Node) {
        if (d.plan) return route3d::withMove(std::move(h), *d.plan);
        for (core::Node& n : h.nodes)
            if (n.id == d.target.id) n.position3d = d.current;
    } else {
        for (core::Segment& s : h.segments)
            if (s.id == d.target.id && d.target.point >= 0 && d.target.point < static_cast<int>(s.path3d.size()))
                s.path3d[static_cast<std::size_t>(d.target.point)] = d.current;
    }
    return h;
}

bool Route3dPage::press(Viewport3d& view, QMouseEvent* e) {
    core::HarnessDocument* doc = m_session.current();
    if (!doc) return false;
    const QPointF pos = e->position();
    if (!view.lockedView()) {
        // R3D-02: Ctrl+click on the context puts the selected node there.
        if (!(e->modifiers() & Qt::ControlModifier) || m_selection.ids().size() != 1) return false;
        const core::Id id = m_selection.ids()[0];
        const core::Node* node = nullptr;
        for (const core::Node& n : doc->harness().nodes)
            if (n.id == id || (!n.ref.empty() && n.ref == id)) node = &n;
        if (!node) return false;
        const core::Id nodeId = node->id;
        const bool isConnector = node->kind == core::NodeKind::Connector;
        const auto hit = view.pickAt(pos);
        if (!hit || (hit->userId & route3d::kHarnessUserBit)) return false;
        // R3D-02: Ctrl+Shift+click turns the selected connector about its axis so that its key points at the clicked
        // feature (an edge of a flange, a second hole: its axis), the connector staying where it is.
        if (e->modifiers() & Qt::ShiftModifier) {
            if (!isConnector || !m_placement.node.count(nodeId) || !m_placement.axis.count(nodeId)) return false;
            core::Point3 target{hit->point.x, hit->point.y, hit->point.z};
            if (m_loaded)
                if (const route3d::Snap s = route3d::snapAt(*m_loaded, *hit, view.camera().back()); s.hole) target = s.point;
            const core::Point3 o = m_placement.node.at(nodeId);
            const double roll = route3d::rollToward(m_placement.axis.at(nodeId), {target.x - o.x, target.y - o.y, target.z - o.z});
            if (auto r = route3d::setNodeRoll3d(*doc, nodeId, roll); !r) {
                emit message(qs(r.error().message));
            } else {
                emit message(tr("%1 turned to %2°: its key points at the clicked place.")
                                 .arg(m_nodeNames.count(nodeId) ? m_nodeNames.at(nodeId) : QString())
                                 .arg(QLocale().toString(roll, 'f', 1)));
            }
            return true;
        }
        // Exactly there: its side of the tree follows; a fixed length that no longer matches is listed. On a hole or a
        // round boss the node goes on its axis; a connector turns to the hole or face (R3D-02).
        core::Point3 at{hit->point.x, hit->point.y, hit->point.z};
        std::optional<route3d::Snap> snap;
        if (m_loaded) {
            snap = route3d::snapAt(*m_loaded, *hit, view.camera().back());
            at = snap->point;
        }
        doc->beginGroup("Place on the context");
        route3d::applyNodeMove3d(*doc, route3d::planNodeMove3d(doc->harness(), m_analysis, &m_session.library(), nodeId, at, false),
                                 &m_session.library());
        if (snap && isConnector) (void)route3d::setNodeAxis3d(*doc, nodeId, snap->axis);
        doc->endGroup();
        const core::Id nid = nodeId;
        emit message(tr("%1 placed on %2").arg(m_nodeNames.count(nid) ? m_nodeNames.at(nid) : QString(),
                                                m_loaded && hit->userId < m_loaded->parts.size() ? qs(m_loaded->parts[hit->userId].path) : QString()));
        return true;
    }
    // Control points of the active segment first, then nodes.
    std::optional<Drag> d;
    if (m_activeSegment) {
        const core::Segment* s = core::findById(doc->harness().segments, *m_activeSegment);
        for (std::size_t k = 0; s && k < s->path3d.size(); ++k)
            if (const auto px = view.toPixel(vec(s->path3d[k])); px && pixelDistance(*px, pos) <= kHandlePx) {
                d = Drag{&view, {route3d::HarnessPick::Kind::ControlPoint, s->id, static_cast<int>(k)}, pos, s->path3d[k], s->path3d[k], false};
                m_activePoint = static_cast<int>(k);
                break;
            }
    }
    if (!d) {
        double best = kHandlePx;
        for (const auto& [id, at] : m_placement.node)
            if (const auto px = view.toPixel(vec(at)); px && pixelDistance(*px, pos) <= best) {
                best = pixelDistance(*px, pos);
                d = Drag{&view, {route3d::HarnessPick::Kind::Node, id, -1}, pos, at, at, false};
            }
        if (d) {
            m_activeSegment.reset();
            m_activePoint = -1;
            m_selection.set({d->target.id}, this);
        }
    }
    if (!d) return false;
    m_drag = d;
    rebuildHarness();
    updateCoordinates();
    return true;
}

bool Route3dPage::move(Viewport3d& view, QMouseEvent* e) {
    if (!m_drag || m_drag->view != &view) return false;
    const QPointF delta = e->position() - m_drag->press;
    if (!m_drag->moved && std::hypot(delta.x(), delta.y()) < 3) return true;
    m_drag->moved = true;
    const render::Camera cam = view.camera();
    const double wpp = view.worldPerPixel();
    const render::Vec3 r = cam.right(), u = cam.up();
    // Two axes of the view; 1 mm steps on them, the third coordinate unchanged.
    core::Point3 p = m_drag->start;
    const double dx = delta.x() * wpp, dy = -delta.y() * wpp;
    p.x += r.x * dx + u.x * dy;
    p.y += r.y * dx + u.y * dy;
    p.z += r.z * dx + u.z * dy;
    auto step = [](double v) { return std::round(v); };
    if (std::fabs(r.x) + std::fabs(u.x) > 0.5) p.x = step(p.x);
    if (std::fabs(r.y) + std::fabs(u.y) > 0.5) p.y = step(p.y);
    if (std::fabs(r.z) + std::fabs(u.z) > 0.5) p.z = step(p.z);
    if (core::HarnessDocument* doc = m_session.current()) {
        if (m_drag->target.kind == route3d::HarnessPick::Kind::Node) {
            m_drag->plan = route3d::planNodeMove3d(doc->harness(), m_analysis, &m_session.library(), m_drag->target.id, p);
            p = m_drag->plan->nodes.at(m_drag->target.id);
        } else {
            p = route3d::limitControlPoint(doc->harness(), m_analysis, &m_session.library(), m_drag->target.id, m_drag->target.point,
                                           m_drag->start, p);
        }
    }
    m_drag->current = p;
    const core::Harness preview = previewOf(*m_drag);
    rebuildHarness(&preview);
    updateBend();  // R3D-12: the radius while dragging
    for (int i = 0; i < 3; ++i) {
        const QSignalBlocker block(m_coords[static_cast<std::size_t>(i)]);
        m_coords[static_cast<std::size_t>(i)]->setValue(i == 0 ? p.x : i == 1 ? p.y : p.z);
    }
    return true;
}

bool Route3dPage::release(Viewport3d& view, QMouseEvent*) {
    if (!m_drag || m_drag->view != &view) return false;
    const Drag d = *m_drag;
    m_drag.reset();
    core::HarnessDocument* doc = m_session.current();
    if (!doc || !d.moved) {
        rebuildHarness();
        return true;
    }
    if (d.target.kind == route3d::HarnessPick::Kind::Node) {
        if (d.plan) route3d::applyNodeMove3d(*doc, *d.plan, &m_session.library());
        if (d.plan && d.plan->held)
            if (const core::Segment* s = core::findById(doc->harness().segments, d.plan->segment))
                emit message(tr("%1 kept at its fixed length of %2 mm: it turns about the node at its other end. Make it free "
                                "(Layout, Fixed column) to stretch it.")
                                 .arg(qs(s->name), QLocale().toString(s->length, 'f', 0)));
    } else if (const core::Segment* s = core::findById(doc->harness().segments, d.target.id)) {
        std::vector<core::Point3> pts = s->path3d;
        if (d.target.point >= 0 && d.target.point < static_cast<int>(pts.size())) pts[static_cast<std::size_t>(d.target.point)] = d.current;
        if (auto r = route3d::setSegmentPath3d(*doc, s->id, std::move(pts), &m_session.library()); !r) emit message(qs(r.error().message));
    }
    return true;
}

bool Route3dPage::doubleClick(Viewport3d& view, QMouseEvent* e) {
    core::HarnessDocument* doc = m_session.current();
    if (!doc || !view.lockedView()) return false;
    const QPointF pos = e->position();
    double best = kSegmentPx, bestT = 0;
    std::optional<core::Id> segment;
    std::size_t piece = 0;
    for (const auto& [id, pts] : m_placement.path)
        for (std::size_t i = 1; i < pts.size(); ++i) {
            const auto a = view.toPixel(vec(pts[i - 1])), b = view.toPixel(vec(pts[i]));
            if (!a || !b) continue;
            double t = 0;
            const double dd = toSegment(pos, *a, *b, t);
            if (dd < best) {
                best = dd;
                bestT = t;
                segment = id;
                piece = i - 1;
            }
        }
    if (!segment) return false;
    const auto& pts = m_placement.path.at(*segment);
    const core::Point3 a = pts[piece], b = pts[piece + 1];
    const core::Point3 q{std::round(a.x + (b.x - a.x) * bestT), std::round(a.y + (b.y - a.y) * bestT), std::round(a.z + (b.z - a.z) * bestT)};
    const core::Segment* s = core::findById(doc->harness().segments, *segment);
    if (!s) return false;
    std::vector<core::Point3> path = s->path3d;
    path.insert(path.begin() + static_cast<std::ptrdiff_t>(piece), q);  // pts[piece] is node a or point piece - 1
    m_activeSegment = *segment;
    m_activePoint = static_cast<int>(piece);
    m_selection.set({*segment}, this);
    if (auto r = route3d::setSegmentPath3d(*doc, *segment, std::move(path), &m_session.library()); !r) emit message(qs(r.error().message));
    else emit message(tr("Control point added to %1; drag it, or press Delete to remove it.").arg(qs(s->name)));
    updateCoordinates();
    return true;
}

bool Route3dPage::key(Viewport3d&, QKeyEvent* e) {
    if (e->key() == Qt::Key_Delete || e->key() == Qt::Key_Backspace) {
        if (!m_activeSegment || m_activePoint < 0) return false;
        deleteSelection();
        return true;
    }
    if (e->key() == Qt::Key_Escape && m_drag) {
        m_drag.reset();
        rebuildHarness();
        return true;
    }
    return false;
}

void Route3dPage::deleteSelection() {
    core::HarnessDocument* doc = m_session.current();
    if (doc) {  // R3D-07: selected routing aids (their control point stays)
        std::vector<core::Id> aids;
        for (const core::Id& id : m_selection.ids())
            if (core::findById(doc->harness().aids, id)) aids.push_back(id);
        if (!aids.empty()) {
            m_selection.clear(nullptr);
            m_activePoint = -1;
            if (auto r = layout::removeTopologyObjects(*doc, aids); !r) emit message(qs(r.error().message));
            return;
        }
    }
    if (!doc || !m_activeSegment || m_activePoint < 0) {
        emit message(tr("Select a control point of a segment to remove it; the 3D stage does not delete netlist objects."));
        return;
    }
    const core::Segment* s = core::findById(doc->harness().segments, *m_activeSegment);
    if (!s || m_activePoint >= static_cast<int>(s->path3d.size())) return;
    std::vector<core::Point3> path = s->path3d;
    path.erase(path.begin() + m_activePoint);
    m_activePoint = -1;
    if (auto r = route3d::setSegmentPath3d(*doc, s->id, std::move(path), &m_session.library()); !r) emit message(qs(r.error().message));
}

void Route3dPage::placeFromLayout() {
    core::HarnessDocument* doc = m_session.current();
    if (!doc) return;
    if (doc->harness().nodes.empty()) {
        emit message(tr("The harness has no topology yet: create nodes and segments on the Layout stage first."));
        return;
    }
    const std::size_t n = route3d::placeFromLayout(*doc, 0.0, &m_session.library());
    emit message(tr("%n node(s) placed in 3D.", nullptr, static_cast<int>(n)));
    for (Viewport3d* v : m_views) v->zoomToFit();
}

void Route3dPage::exportStep(const QString& fileName, bool withContext, bool individualWires) {
    core::HarnessDocument* doc = m_session.current();
    if (!doc) return;
    route3d::StepExportOptions opt;
    opt.individualWires = individualWires;
    if (withContext) {
        if (!doc->harness().context) {
            emit message(tr("This harness has no mechanical context."));
            emit exported(false);
            return;
        }
        opt.context = (harnessDir() / fromUtf8(doc->harness().context->file)).lexically_normal();
    }
    const fs::path file = toPath(fileName);
    // The library is used here, on its thread (its Lua generators are not thread-safe); the solids and the file are made on a
    // worker thread from plain data, so the document may change meanwhile (UI-06).
    auto model = std::make_shared<route3d::StepModel>(route3d::harnessStepModel(doc->harness(), &m_session.library()));
    auto outcome = std::make_shared<std::string>();
    auto report = std::make_shared<route3d::StepExportReport>();
    emit message(tr("Writing %1...").arg(fromPath(file.filename())));
    QThread* thread = QThread::create([model, file, opt, outcome, report] {
        auto r = route3d::exportStepModel(*model, file, opt);
        if (r) *report = *r;
        else *outcome = r.error().message.empty() ? "failed" : r.error().message;
    });
    connect(thread, &QThread::finished, this, [this, outcome, report, file] {
        if (!outcome->empty()) {
            emit message(tr("STEP export failed: %1").arg(qs(*outcome)));
            emit exported(false);
            return;
        }
        emit message(tr("%1 written: %2 bundle(s), %3 covering(s), %4 connector and splice bodies%5")
                         .arg(fromPath(file.filename()))
                         .arg(report->bundles)
                         .arg(report->coverings)
                         .arg(report->bodies)
                         .arg(report->withContext ? tr(", with the mechanical context") : QString()));
        emit exported(true);
    });
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    m_exports.push_back(thread);
    thread->start();
}

void Route3dPage::updateBend() {
    QString text;
    bool tight = false;
    if (m_activeSegment && m_activePoint >= 0)
        if (const auto bent = m_placement.bent.find(*m_activeSegment); bent != m_placement.bent.end()) {
            const auto piece = std::find_if(bent->second.pieces.begin(), bent->second.pieces.end(),
                                            [&](const route3d::PathPiece& p) { return p.arc && p.point == m_activePoint; });
            const QString minimum = QLocale().toString(bent->second.radius, 'f', 0);
            if (piece != bent->second.pieces.end()) {
                tight = piece->tight;
                text = tight ? tr("Bend: radius %1 mm, below the minimum of %2 mm: move the point or its neighbours further away.")
                                   .arg(QLocale().toString(piece->radius, 'f', 0), minimum)
                             : tr("Bend: radius %1 mm (minimum %2 mm).").arg(QLocale().toString(piece->radius, 'f', 0), minimum);
            } else {
                text = tr("No bend at this point (minimum radius %1 mm).").arg(minimum);
            }
        }
    m_bend->setText(text);
    m_bend->setStyleSheet(tight ? "color: #d00000;" : QString());
}

void Route3dPage::updateCoordinates() {
    updateBend();
    core::HarnessDocument* doc = m_session.current();
    std::optional<core::Point3> at;
    QString title;
    if (doc && m_activeSegment && m_activePoint >= 0) {
        if (const core::Segment* s = core::findById(doc->harness().segments, *m_activeSegment);
            s && m_activePoint < static_cast<int>(s->path3d.size())) {
            at = s->path3d[static_cast<std::size_t>(m_activePoint)];
            title = tr("%1, point %2").arg(qs(s->name)).arg(m_activePoint + 1);
        }
    } else if (doc && m_selection.ids().size() == 1) {
        const core::Id id = m_selection.ids()[0];
        for (const core::Node& n : doc->harness().nodes)
            if (n.id == id || (!n.ref.empty() && n.ref == id)) {
                at = m_placement.node.count(n.id) ? m_placement.node.at(n.id) : core::Point3{};
                title = m_nodeNames.count(n.id) ? m_nodeNames.at(n.id) : qs(n.name);
                if (!n.position3d) title += " " + tr("(not placed)");
                break;
            }
    }
    m_coordTitle->setText(at ? title : tr("Select a node or a control point"));
    {
        const QSignalBlocker block(m_axis);
        const auto node = (m_activeSegment && m_activePoint >= 0) ? std::nullopt : selectedNode();
        const core::Node* n = doc && node ? core::findById(doc->harness().nodes, *node) : nullptr;
        const bool connector = n && n->kind == core::NodeKind::Connector;
        m_axis->setEnabled(connector);
        m_mate->setEnabled(connector);
        int index = 0;
        if (connector && n->axis3d) {
            static const core::Point3 axes[] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
            index = -1;
            for (int k = 0; k < 6; ++k)
                if (std::fabs(n->axis3d->x - axes[k].x) + std::fabs(n->axis3d->y - axes[k].y) + std::fabs(n->axis3d->z - axes[k].z) < 1e-6) index = k + 1;
            if (index < 0) {  // another direction (from a snap): shown as such
                const QString text = QString("(%1, %2, %3)").arg(n->axis3d->x, 0, 'f', 2).arg(n->axis3d->y, 0, 'f', 2).arg(n->axis3d->z, 0, 'f', 2);
                if (m_axis->count() > 7) m_axis->setItemText(7, text);
                else m_axis->addItem(text);
                index = 7;
            }
        }
        if (index != 7 && m_axis->count() > 7) m_axis->removeItem(7);
        m_axis->setCurrentIndex(index);
        const QSignalBlocker blockRoll(m_roll);
        m_roll->setEnabled(connector);
        m_roll->setValue(connector ? n->roll3d.value_or(0.0) : 0.0);
        for (const char* name : {"rollMinus90", "rollPlus90"})
            if (auto* b = findChild<QPushButton*>(name)) b->setEnabled(connector);
    }
    for (int i = 0; i < 3; ++i) {
        QDoubleSpinBox* sb = m_coords[static_cast<std::size_t>(i)];
        const QSignalBlocker block(sb);
        sb->setEnabled(at.has_value());
        sb->setValue(at ? (i == 0 ? at->x : i == 1 ? at->y : at->z) : 0.0);
    }
    m_applyCoords->setEnabled(at.has_value());
}

void Route3dPage::applyCoordinates() {
    core::HarnessDocument* doc = m_session.current();
    if (!doc) return;
    const core::Point3 p{m_coords[0]->value(), m_coords[1]->value(), m_coords[2]->value()};
    if (m_activeSegment && m_activePoint >= 0) {
        const core::Segment* s = core::findById(doc->harness().segments, *m_activeSegment);
        if (!s || m_activePoint >= static_cast<int>(s->path3d.size())) return;
        std::vector<core::Point3> path = s->path3d;
        path[static_cast<std::size_t>(m_activePoint)] = p;
        if (auto r = route3d::setSegmentPath3d(*doc, s->id, std::move(path), &m_session.library()); !r) emit message(qs(r.error().message));
        return;
    }
    if (m_selection.ids().size() != 1) return;
    const core::Id id = m_selection.ids()[0];
    for (const core::Node& n : doc->harness().nodes)
        if (n.id == id || (!n.ref.empty() && n.ref == id)) {  // typed: exactly there, its side follows
            route3d::applyNodeMove3d(*doc, route3d::planNodeMove3d(doc->harness(), m_analysis, &m_session.library(), n.id, p, false),
                                     &m_session.library());
            return;
        }
}

}  // namespace lvd::app
