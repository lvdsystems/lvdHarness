// SPDX-License-Identifier: Apache-2.0
#include "app/panels.h"

#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QHeaderView>
#include <QLocale>
#include <QPushButton>
#include <QTableWidget>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QStackedWidget>
#include <QStyle>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include "app/icons.h"
#include "app/library_dock.h"
#include "app/selection.h"
#include "app/session.h"
#include "app/wire_colors.h"
#include "checks/checks.h"
#include "core/naming.h"
#include "core/ops.h"
#include "layout/layout.h"

namespace lvd::app {

namespace {
QString qs(const std::string& s) {
    return QString::fromStdString(s);
}
}  // namespace

// ---- stage bar -----------------------------------------------------------------------------------------------

StageBar::StageBar(QWidget* parent) : QWidget(parent) {
    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    m_group = new QButtonGroup(this);
    m_group->setExclusive(true);
    m_titles = {tr("1  Netlist"), tr("2  Layout"), tr("3  3D Route"), tr("4  Formboard"), tr("5  Labels"), tr("6  Drawings"), tr("7  BOM")};
    const Icon icons[] = {Icon::StageNetlist,   Icon::StageLayout, Icon::StageRoute3d, Icon::StageFormboard,
                          Icon::StageLabels,    Icon::StageDrawings, Icon::StageBom};
    const QString tips[] = {tr("Connectors, wires, cables and splices: the electrical design and its checks"),
                            tr("Bundle topology: nodes, segments, lengths and coverings"),
                            tr("Route the harness in the 3D model of the equipment"),
                            tr("Full-scale board for building the harness: pegs, holders and ties"),
                            tr("Wire markers, connector flags and identification labels"),
                            tr("Drawing set: wiring diagram, wire list, assembly, cut list and pin-outs"),
                            tr("Bill of materials of the harness or of the whole project")};
    for (int i = 0; i < static_cast<int>(Stage::Count); ++i) {
        auto* b = new QToolButton(this);
        b->setCheckable(true);
        b->setAutoRaise(true);
        b->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);  // icon for the context, the text as before
        b->setIcon(icon(icons[i]));
        b->setIconSize(QSize(24, 24));
        b->setToolTip(tips[i]);
        b->setMinimumWidth(130);
        b->setText(m_titles[static_cast<std::size_t>(i)]);
        b->setObjectName(QString("stage%1").arg(i));
        m_group->addButton(b, i);
        layout->addWidget(b);
        m_buttons.push_back(b);
    }
    layout->addStretch();
    m_buttons[0]->setChecked(true);
    setStyleSheet("QToolButton { padding: 5px 14px; text-align: left; border: none; border-right: 1px solid palette(mid); }"
                  "QToolButton:checked { font-weight: bold; border-bottom: 2px solid palette(highlight); }");
    connect(m_group, &QButtonGroup::idClicked, this, [this](int id) {
        m_current = static_cast<Stage>(id);
        emit stageSelected(m_current);
    });
}

void StageBar::setStatus(Stage stage, const QString& text) {
    const auto i = static_cast<std::size_t>(stage);
    QToolButton* b = m_buttons[i];
    b->setText(text.isEmpty() ? m_titles[i] : m_titles[i] + "\n" + text);
    // Wide enough for the bold text of the current stage, so the status is never cut.
    QFont bold = b->font();
    bold.setBold(true);
    const QFontMetrics fm(bold);
    int widest = 0;
    for (const QString& line : b->text().split('\n')) widest = std::max(widest, fm.horizontalAdvance(line));
    b->setMinimumWidth(std::max(130, widest + b->iconSize().width() + 44));
}

void StageBar::setCurrent(Stage stage) {
    m_current = stage;
    m_buttons[static_cast<std::size_t>(stage)]->setChecked(true);
}

// ---- problems ------------------------------------------------------------------------------------------------

ProblemsModel::ProblemsModel(Session& session, QObject* parent) : QAbstractTableModel(parent), m_session(session) {
    m_timer = new QTimer(this);
    m_timer->setSingleShot(true);
    m_timer->setInterval(150);
    connect(m_timer, &QTimer::timeout, this, &ProblemsModel::recheckNow);
    auto later = [this] { m_timer->start(); };
    connect(&session, &Session::harnessChanged, this, later);
    connect(&session, &Session::currentChanged, this, later);
    connect(&session, &Session::libraryReloaded, this, later);
    connect(&session, &Session::projectChanged, this, later);  // units and their parts: mating checks
}

void ProblemsModel::recheckNow() {
    m_timer->stop();
    beginResetModel();
    m_issues.clear();
    if (core::HarnessDocument* d = m_session.current()) m_issues = checks::run(d->harness(), m_session.library(), m_session.project());
    // Errors first, waived ones last, stable otherwise.
    std::stable_sort(m_issues.begin(), m_issues.end(), [](const core::Issue& a, const core::Issue& b) {
        if (a.waived.empty() != b.waived.empty()) return a.waived.empty();
        return a.severity < b.severity;
    });
    m_errors = m_warnings = 0;
    for (const core::Issue& i : m_issues)
        if (i.waived.empty()) (i.severity == core::Severity::Error ? m_errors : m_warnings)++;
    endResetModel();
    emit countsChanged(m_errors, m_warnings);
}

int ProblemsModel::rowCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : static_cast<int>(m_issues.size());
}
int ProblemsModel::columnCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : ColumnCount;
}

const core::Issue* ProblemsModel::issue(int row) const {
    return row >= 0 && row < rowCount() ? &m_issues[static_cast<std::size_t>(row)] : nullptr;
}

QVariant ProblemsModel::headerData(int section, Qt::Orientation o, int role) const {
    if (o != Qt::Horizontal || role != Qt::DisplayRole) return QAbstractTableModel::headerData(section, o, role);
    switch (section) {
        case Severity: return tr("Severity");
        case Code: return tr("Rule");
        case Message: return tr("Problem");
        default: return {};
    }
}

QVariant ProblemsModel::data(const QModelIndex& index, int role) const {
    const core::Issue* i = issue(index.row());
    if (!i) return {};
    const bool err = i->severity == core::Severity::Error;
    const bool waived = !i->waived.empty();
    if (role == Qt::DisplayRole) {
        switch (index.column()) {
            case Severity: return waived ? tr("Waived") : err ? tr("Error") : tr("Warning");
            case Code: return qs(i->code);
            case Message: return waived ? tr("%1 (waived: %2)").arg(qs(i->message), qs(i->waived)) : qs(i->message);
            default: return {};
        }
    }
    if (role == Qt::ForegroundRole && waived) return QColor(0x80, 0x88, 0x94);
    if (role == Qt::ToolTipRole && index.column() == Code && !i->code.empty() && !i->object.empty())
        return waived ? tr("Right-click to remove the waiver") : tr("Right-click to waive this check for this object");
    if (role == Qt::DecorationRole && index.column() == Severity && waived) return {};
    if (role == Qt::DecorationRole && index.column() == Severity)
        return QApplication::style()->standardIcon(err ? QStyle::SP_MessageBoxCritical : QStyle::SP_MessageBoxWarning);
    return {};
}

// ---- properties ----------------------------------------------------------------------------------------------

PropertiesPanel::PropertiesPanel(Session& session, Selection& selection, QWidget* parent)
    : QWidget(parent), m_session(session), m_selection(selection) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(6, 6, 6, 6);
    m_pages = new QStackedWidget(this);
    layout->addWidget(m_pages);

    m_summary = new QLabel(this);
    m_summary->setWordWrap(true);
    m_summary->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    m_summary->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_pages->addWidget(m_summary);

    auto* conn = new QWidget(this);
    auto* cl = new QVBoxLayout(conn);
    cl->setContentsMargins(0, 0, 0, 0);
    auto* form = new QFormLayout;
    m_refdes = new QLineEdit(conn);
    m_part = new QLineEdit(conn);
    m_part->setPlaceholderText(tr("Part number, e.g. DE-9S"));
    form->addRow(tr("Reference:"), m_refdes);
    form->addRow(tr("Part number:"), m_part);
    m_mate = new QComboBox(conn);
    m_mate->setToolTip(tr("The unit connector this connector plugs into (PRJ-04); edit units with Project > Units"));
    form->addRow(tr("Mates with:"), m_mate);
    cl->addLayout(form);
    connect(m_mate, &QComboBox::activated, this, [this] {
        core::HarnessDocument* doc = m_session.current();
        if (!doc || m_filling || m_connectorId.empty()) return;
        const core::Connector* c = core::findById(doc->harness().connectors, m_connectorId);
        if (!c) return;
        core::Connector n = *c;
        n.mate = {m_mate->currentData(Qt::UserRole + 1).toString().toStdString(), m_mate->currentData().toString().toStdString()};
        if (n.mate == c->mate) return;
        if (auto r = core::ops::updateConnector(*doc, n); !r) emit message(qs(r.error().message));
    });
    m_partInfo = new QLabel(conn);
    m_partInfo->setWordWrap(true);
    cl->addWidget(m_partInfo);
    m_face = new FaceView(conn);
    m_face->setMinimumHeight(150);
    cl->addWidget(m_face, 1);
    m_cavities = new QTableWidget(conn);
    m_cavities->setColumnCount(5);
    m_cavities->setHorizontalHeaderLabels({tr("Cavity"), tr("Size"), tr("Wires"), tr("Contact P/N"), tr("Treatment")});
    m_cavities->verticalHeader()->setVisible(false);
    m_cavities->horizontalHeader()->setStretchLastSection(true);
    m_cavities->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_cavities->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
    cl->addWidget(m_cavities, 2);
    auto* bulk = new QHBoxLayout;
    m_bulkContact = new QLineEdit(conn);
    m_bulkContact->setPlaceholderText(tr("Contact P/N for the selected cavities"));
    auto* apply = new QPushButton(tr("Set"), conn);
    bulk->addWidget(m_bulkContact, 1);
    bulk->addWidget(apply);
    cl->addLayout(bulk);
    // NET-16: accessories of this connector.
    cl->addWidget(new QLabel(tr("Accessories (backshell, boot, dust cap, jackposts...):"), conn));
    m_accessories = new QListWidget(conn);
    m_accessories->setObjectName("accessories");
    m_accessories->setMaximumHeight(90);
    cl->addWidget(m_accessories);
    auto* accRow = new QHBoxLayout;
    m_accessoryEdit = new QLineEdit(conn);
    m_accessoryEdit->setObjectName("accessoryPart");
    m_accessoryEdit->setPlaceholderText(tr("Accessory part number"));
    auto* addAcc = new QPushButton(tr("Add"), conn);
    auto* removeAcc = new QPushButton(tr("Remove"), conn);
    accRow->addWidget(m_accessoryEdit, 1);
    accRow->addWidget(addAcc);
    accRow->addWidget(removeAcc);
    cl->addLayout(accRow);
    connect(addAcc, &QPushButton::clicked, this, [this] {
        if (addAccessory(m_accessoryEdit->text())) m_accessoryEdit->clear();
    });
    connect(m_accessoryEdit, &QLineEdit::returnPressed, this, [this] {
        if (addAccessory(m_accessoryEdit->text())) m_accessoryEdit->clear();
    });
    connect(removeAcc, &QPushButton::clicked, this, [this] { removeAccessory(m_accessories->currentRow()); });
    m_pages->addWidget(conn);

    // Page 2: splice, terminal or component.
    auto* term = new QWidget(this);
    auto* tl = new QVBoxLayout(term);
    tl->setContentsMargins(0, 0, 0, 0);
    m_termTitle = new QLabel(term);
    tl->addWidget(m_termTitle);
    auto* tf = new QFormLayout;
    m_termForm = tf;
    m_termName = new QLineEdit(term);
    m_termKind = new QComboBox(term);
    m_termPart = new QLineEdit(term);
    m_termValue = new QLineEdit(term);
    m_termValue->setPlaceholderText(tr("e.g. 1N4148, 10k, 5 A"));
    m_termNotes = new QLineEdit(term);
    tf->addRow(tr("Name:"), m_termName);
    tf->addRow(tr("Kind:"), m_termKind);
    tf->addRow(tr("Part number:"), m_termPart);
    tf->addRow(tr("Value:"), m_termValue);
    tf->addRow(tr("Note:"), m_termNotes);
    tl->addLayout(tf);
    m_termInfo = new QLabel(term);
    m_termInfo->setWordWrap(true);
    tl->addWidget(m_termInfo);
    tl->addStretch();
    m_pages->addWidget(term);

    // Page 3: cable with its shield terminations (NET-06, NET-07).
    auto* cab = new QWidget(this);
    auto* cbl = new QVBoxLayout(cab);
    cbl->setContentsMargins(0, 0, 0, 0);
    m_cableTitle = new QLabel(cab);
    cbl->addWidget(m_cableTitle);
    auto* cf = new QFormLayout;
    m_cableName = new QLineEdit(cab);
    m_cablePart = new QLineEdit(cab);
    m_shield = new QCheckBox(tr("Shielded"), cab);
    cf->addRow(tr("Name:"), m_cableName);
    cf->addRow(tr("Part number:"), m_cablePart);
    m_cableKind = new QComboBox(cab);
    m_cableKind->setObjectName("cableKind");
    // Same order as core::CableKind.
    m_cableKind->addItems({tr("Multicore"), tr("Twisted pair"), tr("Twisted triple"), tr("Twisted quad"), tr("Coax"), tr("Twinax"),
                           tr("Quadrax"), tr("Fibre")});
    m_cableKind->setToolTip(tr("A differential signal is a twisted pair, shielded or not, with its impedance"));
    cf->addRow(tr("Type:"), m_cableKind);
    connect(m_cableKind, &QComboBox::activated, this, &PropertiesPanel::commitCable);
    m_impedance = new QLineEdit(cab);
    m_impedance->setObjectName("impedance");
    m_impedance->setPlaceholderText(tr("not specified"));
    m_impedance->setToolTip(tr("Characteristic impedance in ohm (e.g. 100 for Ethernet, 120 for CAN)"));
    cf->addRow(tr("Impedance (Ω):"), m_impedance);
    connect(m_impedance, &QLineEdit::editingFinished, this, &PropertiesPanel::commitCable);
    m_cableIn = new QComboBox(cab);
    m_cableIn->setObjectName("outerCable");
    m_cableIn->setToolTip(tr("The cable this one runs inside, e.g. a pair inside a multi-pair jacket. With a part number "
                             "on the outer cable, the BOM lists only the outer cable."));
    cf->addRow(tr("Inside cable:"), m_cableIn);
    connect(m_cableIn, &QComboBox::activated, this, &PropertiesPanel::commitCable);
    cf->addRow(QString(), m_shield);
    const QStringList terms = {tr("Floating (cut back)"), tr("Pigtail (drain to a pin)"), tr("Solder sleeve"), tr("Band to backshell")};
    for (int e = 0; e < 2; ++e) {
        m_shieldTerm[e] = new QComboBox(cab);
        m_shieldTerm[e]->addItems(terms);
        m_shieldTo[e] = new QLineEdit(cab);
        m_shieldTo[e]->setPlaceholderText(tr("drain to, e.g. P1.5"));
        cf->addRow(e == 0 ? tr("Shield end A:") : tr("Shield end B:"), m_shieldTerm[e]);
        cf->addRow(QString(), m_shieldTo[e]);
        connect(m_shieldTerm[e], &QComboBox::activated, this, &PropertiesPanel::commitCable);
        connect(m_shieldTo[e], &QLineEdit::editingFinished, this, &PropertiesPanel::commitCable);
    }
    cbl->addLayout(cf);
    m_cableInfo = new QLabel(cab);
    m_cableInfo->setWordWrap(true);
    cbl->addWidget(m_cableInfo);
    cbl->addStretch();
    m_pages->addWidget(cab);
    connect(m_cableName, &QLineEdit::editingFinished, this, &PropertiesPanel::commitCable);
    connect(m_cablePart, &QLineEdit::editingFinished, this, &PropertiesPanel::commitCable);
    connect(m_shield, &QCheckBox::clicked, this, &PropertiesPanel::commitCable);
    for (QLineEdit* e : {m_termName, m_termPart, m_termValue, m_termNotes})
        connect(e, &QLineEdit::editingFinished, this, &PropertiesPanel::commitTermination);
    connect(m_termKind, &QComboBox::activated, this, &PropertiesPanel::commitTermination);

    connect(apply, &QPushButton::clicked, this, [this] {
        QList<int> rows;
        for (const QModelIndex& i : m_cavities->selectionModel()->selectedRows()) rows << i.row();
        if (rows.isEmpty()) {
            emit message(tr("Select the cavities in the table first."));
            return;
        }
        setContactForRows(rows, m_bulkContact->text());
    });
    connect(m_cavities, &QTableWidget::itemChanged, this, [this](QTableWidgetItem* item) {
        if (m_filling || item->column() != 3) return;
        // Queued: applying refreshes the table, which must not replace the item inside its own signal.
        const int row = item->row();
        const QString text = item->text();
        QMetaObject::invokeMethod(this, [this, row, text] { setContactForRows({row}, text); }, Qt::QueuedConnection);
    });

    connect(m_refdes, &QLineEdit::editingFinished, this, &PropertiesPanel::commitConnector);
    connect(m_part, &QLineEdit::editingFinished, this, &PropertiesPanel::commitConnector);
    connect(&selection, &Selection::changed, this, &PropertiesPanel::refresh);
    connect(&session, &Session::harnessChanged, this, &PropertiesPanel::refresh);
    connect(&session, &Session::currentChanged, this, &PropertiesPanel::refresh);
    connect(&session, &Session::projectChanged, this, &PropertiesPanel::refresh);
    refresh();
}

void PropertiesPanel::refresh() {
    core::HarnessDocument* doc = m_session.current();
    m_connectorId.clear();
    if (!doc || m_selection.isEmpty()) {
        m_summary->setText(doc ? tr("Select a connector, a wire, a node or a segment.") : tr("No harness open."));
        m_pages->setCurrentIndex(0);
        return;
    }
    const core::Harness& h = doc->harness();
    if (m_selection.ids().size() > 1) {
        m_summary->setText(tr("%n objects selected.", nullptr, static_cast<int>(m_selection.ids().size())));
        m_pages->setCurrentIndex(0);
        return;
    }
    core::Id id = m_selection.ids().front();
    m_termId.clear();
    m_cableId.clear();
    // UI-01: in the topology stages a connector, splice, terminal or component node shows the object it stands for.
    if (const core::Node* n = core::findById(h.nodes, id); n && !n->ref.empty()) id = n->ref;
    if (const core::Connector* c = core::findById(h.connectors, id)) {
        m_connectorId = c->id;
        if (!m_refdes->hasFocus()) m_refdes->setText(qs(c->refdes));
        if (!m_part->hasFocus()) m_part->setText(qs(c->part.mpn));
        {
            const bool was = m_filling;
            m_filling = true;
            m_mate->clear();
            m_mate->addItem(tr("(none)"), QString());
            if (const core::Project* p = m_session.project())
                for (const core::Unit& u : p->units)
                    for (const core::UnitConnector& uc : u.connectors) {
                        m_mate->addItem(QStringLiteral("%1.%2  %3").arg(qs(u.refdes), qs(uc.refdes), qs(uc.part.mpn)), qs(uc.id));
                        m_mate->setItemData(m_mate->count() - 1, qs(u.id), Qt::UserRole + 1);
                    }
            int at = m_mate->findData(qs(c->mate.connector));
            if (at < 0 && !c->mate.empty()) {  // refers to a unit connector that is not in the project
                m_mate->addItem(tr("(missing unit connector)"), qs(c->mate.connector));
                at = m_mate->count() - 1;
            }
            m_mate->setCurrentIndex(std::max(0, at));
            m_mate->setEnabled(m_session.project() != nullptr);
            m_filling = was;
        }
        QMap<QString, QColor> colors;
        for (const core::Wire& w : h.wires)
            for (const core::Endpoint* e : {&w.from, &w.to})
                if (e->kind == core::Endpoint::Kind::Cavity && e->target == c->id)
                    colors.insert(qs(e->cavity), wireColors(qs(w.color), QColor(0x50, 0x58, 0x66)).base);
        auto p = c->part.empty() ? core::Result<lib::Part>(std::unexpected(core::Error{})) : m_session.library().resolve(c->part);
        m_partInfo->setText(p ? qs(p->description) : (c->part.empty() ? QString() : tr("Not in the library.")));
        m_face->setConnector(p ? p->connector : std::nullopt, colors);
        fillCavities(h, *c, p && p->connector ? &*p->connector : nullptr);
        fillAccessories(*c);
        m_pages->setCurrentIndex(1);
        return;
    }
    // Splices, terminals and components are edited here.
    auto showTermination = [&](const QString& title, const core::Id& tid, const std::string& name, const core::PartRef& part,
                               const QStringList& kinds, int kind, const std::string* value, const std::string& notes) {
        m_termId = tid;
        m_filling = true;
        m_termTitle->setText("<b>" + title + "</b>");
        if (!m_termName->hasFocus()) m_termName->setText(qs(name));
        m_termKind->clear();
        m_termKind->addItems(kinds);
        m_termKind->setCurrentIndex(kind);
        m_termKind->setEnabled(kinds.size() > 1);
        if (!m_termPart->hasFocus()) m_termPart->setText(qs(part.mpn));
        m_termForm->setRowVisible(m_termValue, value != nullptr);
        if (value && !m_termValue->hasFocus()) m_termValue->setText(qs(*value));
        if (!m_termNotes->hasFocus()) m_termNotes->setText(qs(notes));
        QStringList wires;
        for (const core::Wire& w : h.wires)
            for (const core::Endpoint* e : {&w.from, &w.to})
                if (!e->isOpen() && e->target == tid) wires << qs(core::endpointText(h, *e)) + ": " + qs(w.name);
        auto p = part.empty() ? core::Result<lib::Part>(std::unexpected(core::Error{})) : m_session.library().resolve(part);
        QString info = p ? qs(p->description) : (part.empty() ? QString() : tr("Not in the library."));
        if (!wires.isEmpty()) info += (info.isEmpty() ? "" : "<br>") + tr("Wires: %1").arg(wires.join(", ").toHtmlEscaped());
        m_termInfo->setText(info);
        m_filling = false;
        m_pages->setCurrentIndex(2);
    };
    if (const core::Splice* s = core::findById(h.splices, id)) {
        showTermination(tr("Splice"), s->id, s->name, s->part, {tr("Inline"), tr("End")}, s->kind == core::SpliceKind::End ? 1 : 0,
                        nullptr, s->notes);
        return;
    }
    if (const core::Terminal* t = core::findById(h.terminals, id)) {
        showTermination(tr("Terminal"), t->id, t->name, t->part,
                        {tr("Ring"), tr("Spade"), tr("Ferrule"), tr("Ground lug"), tr("Flying lead"), tr("Other")},
                        static_cast<int>(t->kind), nullptr, t->notes);
        return;
    }
    if (const core::Component* c = core::findById(h.components, id)) {
        showTermination(tr("Inline component"), c->id, c->name, c->part, {tr("Diode"), tr("Resistor"), tr("Fuse"), tr("Other")},
                        static_cast<int>(c->kind), &c->value, c->notes);
        return;
    }
    QString text;
    if (const core::Wire* w = core::findById(h.wires, id)) {
        text = tr("<b>Wire %1</b><br>%2 &rarr; %3<br>Part: %4<br>Colour: %5<br>Length: %6 mm<br>Signal: %7")
                   .arg(qs(w->name).toHtmlEscaped(), qs(core::endpointText(h, w->from)).toHtmlEscaped(),
                        qs(core::endpointText(h, w->to)).toHtmlEscaped(), qs(w->part.mpn).toHtmlEscaped(),
                        qs(w->color).toHtmlEscaped(), QLocale().toString(w->length, 'g', 12), qs(w->signal).toHtmlEscaped());
        text += "<br><br>" + tr("Edit the wire in the wire table.");
    } else if (const core::Splice* s = core::findById(h.splices, id)) {
        text = tr("<b>Splice %1</b>").arg(qs(s->name).toHtmlEscaped());
    } else if (const core::Terminal* t = core::findById(h.terminals, id)) {
        text = tr("<b>Terminal %1</b>").arg(qs(t->name).toHtmlEscaped());
    } else if (const core::Node* n = core::findById(h.nodes, id)) {
        text = topologyText(h, *n);
    } else if (const core::Segment* seg = core::findById(h.segments, id)) {
        text = topologyText(h, *seg);
    } else if (const QString onBundle = partOnBundleText(h, id); !onBundle.isEmpty()) {
        text = onBundle;
    } else if (const core::Cable* c = core::findById(h.cables, id)) {
        m_cableId = c->id;
        const bool was = m_filling;
        m_filling = true;
        m_cableTitle->setText(tr("<b>Cable %1</b>, %n core(s)", nullptr, static_cast<int>(c->cores.size())).arg(qs(c->name).toHtmlEscaped()));
        if (!m_cableName->hasFocus()) m_cableName->setText(qs(c->name));
        if (!m_cablePart->hasFocus()) m_cablePart->setText(qs(c->part.mpn));
        m_cableKind->setCurrentIndex(static_cast<int>(c->kind));
        if (!m_impedance->hasFocus()) m_impedance->setText(c->impedance > 0 ? QLocale().toString(c->impedance, 'g', 6) : QString());
        // Outer cable choices: every other cable that is not inside this one.
        m_cableIn->clear();
        m_cableIn->addItem(tr("(none)"), QString());
        for (const core::Cable& o : h.cables) {
            if (o.id == c->id) continue;
            const auto chain = core::outerCables(h, o);
            if (std::any_of(chain.begin(), chain.end(), [&](const core::Cable* x) { return x->id == c->id; })) continue;
            m_cableIn->addItem(qs(o.name), qs(o.id));
        }
        m_cableIn->setCurrentIndex(std::max(0, m_cableIn->findData(qs(c->in))));
        m_shield->setChecked(c->shield.present);
        const core::ShieldEnd* ends[] = {&c->shield.a, &c->shield.b};
        for (int e = 0; e < 2; ++e) {
            m_shieldTerm[e]->setCurrentIndex(static_cast<int>(ends[e]->termination));
            if (!m_shieldTo[e]->hasFocus()) m_shieldTo[e]->setText(qs(core::endpointText(h, ends[e]->to)));
            m_shieldTerm[e]->setEnabled(c->shield.present);
            m_shieldTo[e]->setEnabled(c->shield.present && ends[e]->termination == core::ShieldTermination::Pigtail);
        }
        QStringList cores;
        for (const core::Id& coreId : c->cores)
            if (const core::Wire* cw = core::findById(h.wires, coreId)) cores << qs(cw->name);
        QString info = tr("Cores: %1").arg(cores.join(", "));
        QStringList inside;
        for (const core::Cable& o : h.cables)
            if (o.in == c->id) inside << qs(o.name);
        if (!inside.isEmpty()) info += "\n" + tr("Cables inside: %1").arg(inside.join(", "));
        m_cableInfo->setText(info);
        m_filling = was;
        m_pages->setCurrentIndex(3);
        return;
    }
    m_summary->setText(text);
    m_pages->setCurrentIndex(0);
}

namespace {
QString mm(double v) {
    return QLocale().toString(v, 'f', v == std::floor(v) ? 0 : 1);
}
QString nodeName(const core::Harness& h, const core::Id& id) {
    const core::Node* n = core::findById(h.nodes, id);
    return n ? qs(n->name.empty() ? n->id : n->name) : QStringLiteral("?");
}
QString segmentName(const core::Harness& h, const core::Id& id) {
    const core::Segment* s = core::findById(h.segments, id);
    return s ? qs(s->name.empty() ? s->id : s->name) : QStringLiteral("?");
}
}  // namespace

QString PropertiesPanel::topologyText(const core::Harness& h, const core::Node& n) const {
    QString kind;
    switch (n.kind) {
        case core::NodeKind::Connector: kind = tr("Connector node"); break;
        case core::NodeKind::Splice: kind = tr("Splice node"); break;
        case core::NodeKind::Terminal: kind = tr("Terminal node"); break;
        case core::NodeKind::Component: kind = tr("Component node"); break;
        case core::NodeKind::Branch: kind = tr("Branch point"); break;
    }
    QString text = QStringLiteral("<b>%1 %2</b>").arg(kind, nodeName(h, n.id).toHtmlEscaped());
    text += "<br>" + (n.position ? tr("Layout position: %1, %2 mm").arg(mm(n.position->x), mm(n.position->y))
                                 : tr("Layout position: not placed"));
    text += "<br>" + (n.position3d ? tr("3D position: %1, %2, %3 mm").arg(mm(n.position3d->x), mm(n.position3d->y), mm(n.position3d->z))
                                   : tr("3D position: not placed"));
    QStringList segs;
    for (const core::Segment& s : h.segments)
        if (s.a == n.id || s.b == n.id)
            segs << tr("%1 to %2 (%3 mm)").arg(segmentName(h, s.id), nodeName(h, s.a == n.id ? s.b : s.a), mm(s.length));
    text += "<br>" + (segs.isEmpty() ? tr("No segment: connect it in the Layout stage.") : tr("Segments: %1").arg(segs.join(", ").toHtmlEscaped()));
    return text;
}

QString PropertiesPanel::topologyText(const core::Harness& h, const core::Segment& s) const {
    QString text = tr("<b>Segment %1</b><br>%2 &rarr; %3").arg(segmentName(h, s.id).toHtmlEscaped(), nodeName(h, s.a).toHtmlEscaped(),
                                                              nodeName(h, s.b).toHtmlEscaped());
    text += "<br>" + (s.fixed ? tr("Length: %1 mm (fixed)") : tr("Length: %1 mm (follows the drawing)")).arg(mm(s.length));
    const lib::Library* library = &m_session.library();
    const layout::Analysis a = layout::analyze(h, library);
    if (auto it = a.segments.find(s.id); it != a.segments.end() && !it->second.wires.empty()) {
        const layout::SegmentLoad& load = it->second;
        QStringList names;
        for (const core::Id& w : load.wires)
            if (const core::Wire* wire = core::findById(h.wires, w)) names << qs(wire->name);
        text += "<br>" + tr("Wires: %n", nullptr, static_cast<int>(names.size())) + " (" + names.join(", ").toHtmlEscaped() + ")";
        text += "<br>" + (load.estimated ? tr("Bundle diameter: about %1 mm (estimated from the gauges)") : tr("Bundle diameter: %1 mm"))
                             .arg(QLocale().toString(load.diameter, 'f', 1));
        if (const layout::BendRadius r = layout::minBendRadius(h, s.id, a, library); r.radius > 0)
            text += "<br>" + tr("Minimum bend radius: %1 mm (%2)").arg(QLocale().toString(r.radius, 'f', 0), qs(r.governing).toHtmlEscaped());
    } else {
        text += "<br>" + tr("No wire runs through this segment.");
    }
    int coverings = 0, ties = 0, aids = 0, labels = 0;
    for (const core::Covering& c : h.coverings) coverings += c.segment == s.id;
    for (const core::Tie& t : h.ties) ties += t.segment == s.id;
    for (const core::RoutingAid& r : h.aids) aids += r.segment == s.id;
    for (const core::Label& l : h.labels) labels += l.segment == s.id;
    if (coverings + ties + aids + labels > 0)
        text += "<br>" + tr("On it: %1 covering(s), %2 tie(s), %3 routing aid(s), %4 label(s)").arg(coverings).arg(ties).arg(aids).arg(labels);
    text += "<br>" + (s.path3d.empty() ? tr("3D path: straight") : tr("3D path: %n control point(s)", nullptr, static_cast<int>(s.path3d.size())));
    text += "<br><br>" + tr("Edit the length in the segment table of the Layout stage.");
    return text;
}

QString PropertiesPanel::partOnBundleText(const core::Harness& h, const core::Id& id) const {
    auto describe = [&](const QString& title, const core::PartRef& part, const core::Id& segment, const QString& where) {
        QString text = QStringLiteral("<b>%1</b>").arg(title);
        if (!part.empty()) {
            text += " " + qs(part.mpn).toHtmlEscaped();
            if (auto p = m_session.library().resolve(part)) text += "<br>" + qs(p->description).toHtmlEscaped();
            else text += "<br>" + tr("Not in the library.");
        }
        text += "<br>" + tr("On segment %1, %2").arg(segmentName(h, segment).toHtmlEscaped(), where);
        return text;
    };
    if (const core::Covering* c = core::findById(h.coverings, id))
        return describe(tr("Covering"), c->part, c->segment, tr("from %1 to %2 mm").arg(mm(c->start), mm(c->end)));
    if (const core::Tie* t = core::findById(h.ties, id)) return describe(tr("Tie"), t->part, t->segment, tr("at %1 mm").arg(mm(t->position)));
    if (const core::RoutingAid* r = core::findById(h.aids, id))
        return describe(tr("Routing aid"), r->part, r->segment, tr("at %1, %2, %3 mm in 3D").arg(mm(r->position.x), mm(r->position.y), mm(r->position.z)));
    if (const core::Label* l = core::findById(h.labels, id))
        return describe(tr("Label \"%1\"").arg(qs(l->text).toHtmlEscaped()), l->stock, l->segment, tr("at %1 mm").arg(mm(l->position)));
    return {};
}

namespace {
constexpr core::CavityTreatment kTreatments[] = {core::CavityTreatment::Wired, core::CavityTreatment::Empty,
                                                 core::CavityTreatment::Plug, core::CavityTreatment::UnwiredContact};
QString treatmentLabel(core::CavityTreatment t) {
    switch (t) {
        case core::CavityTreatment::Wired: return QObject::tr("Wired");
        case core::CavityTreatment::Empty: return QObject::tr("Empty");
        case core::CavityTreatment::Plug: return QObject::tr("Sealing plug");
        case core::CavityTreatment::UnwiredContact: return QObject::tr("Unwired contact");
    }
    return {};
}
}  // namespace

void PropertiesPanel::commitCable() {
    core::HarnessDocument* doc = m_session.current();
    if (!doc || m_filling || m_cableId.empty()) return;
    const core::Harness& h = doc->harness();
    const core::Cable* cur = core::findById(h.cables, m_cableId);
    if (!cur) return;
    core::Cable c = *cur;
    const std::string name = m_cableName->text().trimmed().toStdString();
    if (name.empty()) {
        emit message(tr("The name cannot be empty."));
        refresh();
        return;
    }
    c.name = name;
    const std::string pn = m_cablePart->text().trimmed().toStdString();
    if (pn.empty()) {
        c.part = {};
    } else if (pn != c.part.mpn) {
        auto p = m_session.library().find(pn);
        if (p && p->kind != lib::PartKind::Cable) {
            emit message(tr("%1 is not a cable.").arg(qs(pn)));
            refresh();
            return;
        }
        c.part = (p ? lib::refOf(*p) : core::PartRef{std::string{}, pn});
    }
    c.kind = static_cast<core::CableKind>(std::clamp(m_cableKind->currentIndex(), 0, static_cast<int>(core::CableKind::Fibre)));
    if (const QString z = m_impedance->text().trimmed(); z.isEmpty()) {
        c.impedance = 0.0;
    } else {
        bool ok = false;
        double v = QLocale().toDouble(z, &ok);
        if (!ok) v = QLocale::c().toDouble(z, &ok);
        if (!ok || v < 0 || !std::isfinite(v)) {
            emit message(tr("Enter the impedance in ohm, or leave it empty."));
            refresh();
            return;
        }
        c.impedance = v;
    }
    c.in = m_cableIn->currentData().toString().toStdString();
    c.shield.present = m_shield->isChecked();
    core::ShieldEnd* ends[] = {&c.shield.a, &c.shield.b};
    for (int e = 0; e < 2; ++e) {
        ends[e]->termination = static_cast<core::ShieldTermination>(std::clamp(m_shieldTerm[e]->currentIndex(), 0, 3));
        if (ends[e]->termination != core::ShieldTermination::Pigtail) {
            ends[e]->to = core::Endpoint::open();  // only a pigtail goes to a pin
            continue;
        }
        auto to = core::parseEndpoint(h, m_shieldTo[e]->text().toStdString());
        if (!to) {
            emit message(tr("Shield end %1: %2").arg(e == 0 ? "A" : "B", qs(to.error().message)));
            refresh();
            return;
        }
        ends[e]->to = *to;
    }
    if (c == *cur) {
        refresh();  // e.g. the drain field of an end that is not a pigtail
        return;
    }
    if (auto r = core::ops::updateCable(*doc, c); !r) emit message(qs(r.error().message));
}

void PropertiesPanel::commitTermination() {
    core::HarnessDocument* doc = m_session.current();
    if (!doc || m_filling || m_termId.empty()) return;
    const core::Harness& h = doc->harness();
    const std::string name = m_termName->text().trimmed().toStdString();
    if (name.empty()) {
        emit message(tr("The name cannot be empty."));
        refresh();
        return;
    }
    const std::string pn = m_termPart->text().trimmed().toStdString();
    auto partRef = [&](const core::PartRef& old) -> core::PartRef {
        if (pn.empty()) return {};
        if (pn == old.mpn) return old;
        auto p = m_session.library().find(pn);
        return (p ? lib::refOf(*p) : core::PartRef{std::string{}, pn});
    };
    const int kind = std::max(0, m_termKind->currentIndex());
    core::Result<void> r;
    if (const core::Splice* s = core::findById(h.splices, m_termId)) {
        core::Splice n = *s;
        n.name = name;
        n.kind = kind == 1 ? core::SpliceKind::End : core::SpliceKind::Inline;
        n.part = partRef(s->part);
        n.notes = m_termNotes->text().toStdString();
        r = core::ops::updateSplice(*doc, n);
    } else if (const core::Terminal* t = core::findById(h.terminals, m_termId)) {
        core::Terminal n = *t;
        n.name = name;
        n.kind = static_cast<core::TerminalKind>(std::min(kind, 5));
        n.part = partRef(t->part);
        n.notes = m_termNotes->text().toStdString();
        r = core::ops::updateTerminal(*doc, n);
    } else if (const core::Component* c = core::findById(h.components, m_termId)) {
        core::Component n = *c;
        n.name = name;
        n.kind = static_cast<core::ComponentKind>(std::min(kind, 3));
        n.part = partRef(c->part);
        n.value = m_termValue->text().trimmed().toStdString();
        n.notes = m_termNotes->text().toStdString();
        r = core::ops::updateComponent(*doc, n);
    }
    if (!r) emit message(qs(r.error().message));
}

void PropertiesPanel::fillCavities(const core::Harness& h, const core::Connector& c, const lib::ConnectorDef* def) {
    const int keepRow = m_cavities->currentRow();
    m_filling = true;
    // Cavities: from the part definition, otherwise those that are used or configured.
    std::vector<std::pair<std::string, std::string>> rows;  // name, size
    std::map<std::string, QStringList> wires;
    for (const core::Wire& w : h.wires)
        for (const core::Endpoint* e : {&w.from, &w.to})
            if (e->kind == core::Endpoint::Kind::Cavity && e->target == c.id) wires[e->cavity] << qs(w.name);
    if (def) {
        for (const lib::Cavity& k : def->cavities) rows.emplace_back(k.name, k.contactSize);
    } else {
        std::set<std::string> names;
        for (const auto& [n, _] : wires) names.insert(n);
        for (const core::CavityUse& u : c.cavities) names.insert(u.cavity);
        for (const std::string& n : names) rows.emplace_back(n, std::string{});
        std::sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) { return core::naturalLess(a.first, b.first); });
    }
    m_cavities->setRowCount(static_cast<int>(rows.size()));
    for (int r = 0; r < static_cast<int>(rows.size()); ++r) {
        const auto& [name, size] = rows[static_cast<std::size_t>(r)];
        const core::CavityUse* use = nullptr;
        for (const core::CavityUse& u : c.cavities)
            if (u.cavity == name) use = &u;
        auto ro = [](const QString& t) {
            auto* it = new QTableWidgetItem(t);
            it->setFlags(it->flags() & ~Qt::ItemIsEditable);
            return it;
        };
        m_cavities->setItem(r, 0, ro(qs(name)));
        m_cavities->setItem(r, 1, ro(qs(size)));
        m_cavities->setItem(r, 2, ro(wires.contains(name) ? wires[name].join(", ") : QString()));
        m_cavities->setItem(r, 3, new QTableWidgetItem(use ? qs(use->contact.mpn) : QString()));
        auto* combo = qobject_cast<QComboBox*>(m_cavities->cellWidget(r, 4));
        if (!combo) {
            combo = new QComboBox(m_cavities);
            for (core::CavityTreatment t : kTreatments) combo->addItem(treatmentLabel(t), static_cast<int>(t));
            connect(combo, &QComboBox::currentIndexChanged, this, [this, combo](int) {
                if (m_filling) return;
                for (int row = 0; row < m_cavities->rowCount(); ++row)
                    if (m_cavities->cellWidget(row, 4) == combo) {
                        const std::string name = m_cavities->item(row, 0)->text().toStdString();
                        const auto t = static_cast<core::CavityTreatment>(combo->currentData().toInt());
                        QMetaObject::invokeMethod(this, [this, name, t] { applyCavities({name}, std::nullopt, t); },
                                                  Qt::QueuedConnection);
                        return;
                    }
            });
            m_cavities->setCellWidget(r, 4, combo);
        }
        combo->setCurrentIndex(combo->findData(static_cast<int>(use ? use->treatment : core::CavityTreatment::Wired)));
    }
    if (keepRow >= 0 && keepRow < m_cavities->rowCount()) m_cavities->selectRow(keepRow);
    m_cavities->resizeColumnsToContents();  // the dock is narrow: no wasted width
    m_filling = false;
}

void PropertiesPanel::setContactForRows(const QList<int>& rows, const QString& partNumber) {
    const std::string pn = partNumber.trimmed().toStdString();
    core::PartRef ref;
    if (!pn.empty()) {
        auto p = m_session.library().find(pn);
        if (p && p->kind != lib::PartKind::Contact) {
            emit message(tr("%1 is not a contact.").arg(qs(pn)));
            refresh();
            return;
        }
        ref = (p ? lib::refOf(*p) : core::PartRef{std::string{}, pn});
        if (!p) emit message(tr("%1 is not in the library; it is kept as typed.").arg(qs(pn)));
    }
    std::vector<std::string> names;
    for (int r : rows)
        if (r >= 0 && r < m_cavities->rowCount()) names.push_back(m_cavities->item(r, 0)->text().toStdString());
    applyCavities(names, ref, std::nullopt);
}

void PropertiesPanel::fillAccessories(const core::Connector& c) {
    const int keep = m_accessories->currentRow();
    m_accessories->clear();
    for (const core::PartRef& a : c.accessories) {
        auto p = m_session.library().resolve(a);
        m_accessories->addItem(qs(a.mpn) + (p ? "  -  " + qs(p->description) : "  " + tr("(not in the library)")));
    }
    if (keep >= 0 && keep < m_accessories->count()) m_accessories->setCurrentRow(keep);
}

bool PropertiesPanel::setAccessories(std::vector<core::PartRef> accessories) {
    core::HarnessDocument* doc = m_session.current();
    const core::Connector* c = doc && !m_connectorId.empty() ? core::findById(doc->harness().connectors, m_connectorId) : nullptr;
    if (!c) return false;
    core::Connector n = *c;
    n.accessories = std::move(accessories);
    if (n == *c) return false;
    if (auto r = core::ops::updateConnector(*doc, n); !r) {
        emit message(qs(r.error().message));
        return false;
    }
    return true;
}

bool PropertiesPanel::addAccessory(const lib::Part& part) {
    using K = lib::PartKind;
    const QString key = qs(part.key());
    core::HarnessDocument* doc = m_session.current();
    const core::Connector* c = doc && !m_connectorId.empty() ? core::findById(doc->harness().connectors, m_connectorId) : nullptr;
    if (!c) {
        emit message(tr("Select the connector that should get %1.").arg(key));
        return false;
    }
    if (part.kind == K::Connector || part.kind == K::Contact || part.kind == K::Wire || part.kind == K::Cable) {
        emit message(tr("%1 is a %2, not an accessory.").arg(key, qs(std::string(lib::toString(part.kind)))));
        return false;
    }
    core::Connector n = *c;
    const QString refdes = qs(c->refdes);
    n.accessories.push_back(lib::refOf(part));
    // NET-18: a backshell gives the wire length inside it; the connector's allowance takes it in the same step.
    const double inside = part.attributes.num("wire_allowance_mm", 0.0);
    const bool allowance = std::isfinite(inside) && inside > 0 && inside <= 1000 && std::fabs(inside - c->allowance) > 1e-9;
    if (allowance) n.allowance = inside;
    if (auto r = core::ops::updateConnector(*doc, n); !r) {
        emit message(qs(r.error().message));
        return false;
    }
    if (allowance)
        emit message(tr("%1 added to %2; its wire allowance is now %3 mm (the wires inside the backshell). Undo to keep the old one.")
                         .arg(key, refdes, QLocale().toString(inside, 'f', 0)));
    else
        emit message(tr("%1 added to %2.").arg(key, refdes));
    return true;
}

bool PropertiesPanel::addAccessory(const QString& partNumber) {
    const std::string pn = partNumber.trimmed().toStdString();
    if (pn.empty()) return false;
    if (auto p = m_session.library().find(pn)) return addAccessory(*p);
    // Not in the library: kept as typed (LIB-02 reports it), like a contact part number.
    core::HarnessDocument* doc = m_session.current();
    const core::Connector* c = doc && !m_connectorId.empty() ? core::findById(doc->harness().connectors, m_connectorId) : nullptr;
    if (!c) return false;
    std::vector<core::PartRef> list = c->accessories;
    list.push_back({{}, pn});
    if (!setAccessories(std::move(list))) return false;
    emit message(tr("%1 is not in the library; it is kept as typed.").arg(qs(pn)));
    return true;
}

bool PropertiesPanel::removeAccessory(int row) {
    core::HarnessDocument* doc = m_session.current();
    const core::Connector* c = doc && !m_connectorId.empty() ? core::findById(doc->harness().connectors, m_connectorId) : nullptr;
    if (!c || row < 0 || row >= static_cast<int>(c->accessories.size())) {
        emit message(tr("Select an accessory in the list first."));
        return false;
    }
    std::vector<core::PartRef> list = c->accessories;
    list.erase(list.begin() + row);
    return setAccessories(std::move(list));
}

int PropertiesPanel::assignContact(const lib::Part& contact) {
    core::HarnessDocument* doc = m_session.current();
    const core::Connector* c = doc && !m_connectorId.empty() ? core::findById(doc->harness().connectors, m_connectorId) : nullptr;
    const QString key = qs(contact.key());
    if (!c) {
        emit message(tr("Select the connector (and, in its Properties, the cavities) that should use %1.").arg(key));
        return 0;
    }
    std::optional<lib::ConnectorDef> def;
    if (!c->part.empty())
        if (auto p = m_session.library().resolve(c->part); p && p->connector) def = p->connector;
    const std::string gender = contact.attributes.str("gender");
    if (def && !def->gender.empty() && !gender.empty() && def->gender != gender) {
        emit message(tr("%1 is a %2 contact; %3 takes %4 contacts.").arg(key, qs(gender), qs(c->refdes), qs(def->gender)));
        return 0;
    }
    // The cavities: those selected, or the wired ones without a contact.
    std::vector<std::string> names;
    for (const QModelIndex& i : m_cavities->selectionModel()->selectedRows())
        names.push_back(m_cavities->item(i.row(), 0)->text().toStdString());
    const bool selected = !names.empty();
    if (!selected) {
        std::set<std::string> wired;
        for (const core::Wire& w : doc->harness().wires)
            for (const core::Endpoint* e : {&w.from, &w.to})
                if (e->kind == core::Endpoint::Kind::Cavity && e->target == c->id) wired.insert(e->cavity);
        for (const std::string& n : wired) {
            const auto u = std::find_if(c->cavities.begin(), c->cavities.end(), [&](const core::CavityUse& x) { return x.cavity == n; });
            if (u == c->cavities.end() || (u->contact.empty() && u->treatment == core::CavityTreatment::Wired)) names.push_back(n);
        }
    }
    const std::string size = contact.attributes.str("size");
    int skipped = 0;
    if (def && !size.empty())
        std::erase_if(names, [&](const std::string& n) {
            const lib::Cavity* k = def->cavity(n);
            const bool other = k && !k->contactSize.empty() && k->contactSize != size;
            skipped += other;
            return other;
        });
    if (names.empty()) {
        emit message(skipped ? tr("No cavity of %1 takes contact size %2.").arg(qs(c->refdes), qs(size))
                     : selected ? QString()
                                : tr("Every wired cavity of %1 has its contact: select the cavities to change in its Properties.").arg(qs(c->refdes)));
        return 0;
    }
    const int n = static_cast<int>(names.size());
    applyCavities(names, lib::refOf(contact), std::nullopt);
    QString text = tr("%1 set in %n cavity(ies) of %2.", nullptr, n).arg(key, qs(c->refdes));
    if (skipped) text += " " + tr("%n cavity(ies) of another contact size left out.", nullptr, skipped);
    emit message(text);
    return n;
}

void PropertiesPanel::applyCavities(const std::vector<std::string>& cavities, const std::optional<core::PartRef>& contact,
                                    std::optional<core::CavityTreatment> treatment) {
    core::HarnessDocument* doc = m_session.current();
    if (!doc || m_connectorId.empty() || cavities.empty()) return;
    const core::Connector* cur = core::findById(doc->harness().connectors, m_connectorId);
    if (!cur) return;
    core::Connector c = *cur;
    for (const std::string& name : cavities) {
        auto it = std::find_if(c.cavities.begin(), c.cavities.end(), [&](const core::CavityUse& u) { return u.cavity == name; });
        if (it == c.cavities.end()) {
            c.cavities.push_back({name, {}, core::CavityTreatment::Wired, {}});
            it = c.cavities.end() - 1;
        }
        if (contact) it->contact = *contact;
        if (treatment) it->treatment = *treatment;
        // A setting equal to the default carries no information: drop it (keeps files small).
        if (it->contact.empty() && it->treatment == core::CavityTreatment::Wired && it->notes.empty()) c.cavities.erase(it);
    }
    std::sort(c.cavities.begin(), c.cavities.end(),
              [](const core::CavityUse& a, const core::CavityUse& b) { return core::naturalLess(a.cavity, b.cavity); });
    if (c == *cur) return;
    (void)core::ops::updateConnector(*doc, c);
}

void PropertiesPanel::commitConnector() {
    core::HarnessDocument* doc = m_session.current();
    if (!doc || m_connectorId.empty()) return;
    const core::Connector* cur = core::findById(doc->harness().connectors, m_connectorId);
    if (!cur) return;
    core::Connector c = *cur;
    const std::string refdes = m_refdes->text().trimmed().toStdString();
    if (refdes.empty() || refdes.find('.') != std::string::npos) {
        emit message(tr("A reference designator cannot be empty or contain '.'."));
        m_refdes->setText(qs(cur->refdes));
        return;
    }
    c.refdes = refdes;
    const std::string pn = m_part->text().trimmed().toStdString();
    if (pn != c.part.mpn) {
        if (pn.empty()) {
            c.part = {};
        } else {
            auto p = m_session.library().find(pn);
            if (p && p->kind != lib::PartKind::Connector) {
                emit message(tr("%1 is not a connector.").arg(qs(pn)));
                m_part->setText(qs(cur->part.mpn));
                return;
            }
            c.part = (p ? lib::refOf(*p) : core::PartRef{std::string{}, pn});
            if (!p) emit message(tr("%1 is not in the library; it is kept as typed.").arg(qs(pn)));
        }
    }
    if (c == *cur) return;
    (void)core::ops::updateConnector(*doc, c);
}

}  // namespace lvd::app
