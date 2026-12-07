// SPDX-License-Identifier: Apache-2.0
#include "app/library_dock.h"

#include <QApplication>
#include <QComboBox>
#include <QDrag>
#include <QMimeData>
#include <QMouseEvent>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <set>

#include "app/part_editor.h"
#include "app/session.h"

namespace lvd::app {

namespace {

QString qs(const std::string& s) {
    return QString::fromStdString(s);
}

constexpr int kRolePn = Qt::UserRole + 1;         // record part number
constexpr int kRoleGenerator = Qt::UserRole + 2;  // generator id

QString kindTitle(lib::PartKind k) {
    switch (k) {
        case lib::PartKind::Connector: return QObject::tr("Connectors");
        case lib::PartKind::Contact: return QObject::tr("Contacts");
        case lib::PartKind::Wire: return QObject::tr("Wires");
        case lib::PartKind::Cable: return QObject::tr("Cables");
        case lib::PartKind::Backshell: return QObject::tr("Backshells");
        case lib::PartKind::Accessory: return QObject::tr("Accessories");
        case lib::PartKind::Splice: return QObject::tr("Splices");
        case lib::PartKind::Terminal: return QObject::tr("Terminals");
        case lib::PartKind::Covering: return QObject::tr("Coverings");
        case lib::PartKind::Label: return QObject::tr("Labels");
        case lib::PartKind::Consumable: return QObject::tr("Consumables");
        case lib::PartKind::Other: return QObject::tr("Other");
    }
    return {};
}

// Tree text of a part: its key, the manufacturer part number when it has an internal one, the description.
QString partText(const lib::Part& p) {
    QString text = qs(p.key());
    if (!p.internalPn.empty() && !p.mpn.empty()) text += "  (" + qs(p.mpn) + ")";
    return text + "  -  " + qs(p.description);
}

}  // namespace

// ---- face view -----------------------------------------------------------------------------------------------

FaceView::FaceView(QWidget* parent) : QWidget(parent) {
    setMinimumSize(160, 120);
}

void FaceView::setConnector(std::optional<lib::ConnectorDef> def, QMap<QString, QColor> cavityColors) {
    m_def = std::move(def);
    m_colors = std::move(cavityColors);
    update();
}

void FaceView::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.fillRect(rect(), palette().base());
    if (!m_def || m_def->cavities.empty()) {
        p.setPen(palette().color(QPalette::PlaceholderText));
        p.drawText(rect(), Qt::AlignCenter, tr("No face view"));
        return;
    }
    paintFace(p, QRectF(8, 18, width() - 16, height() - 24), *m_def, m_colors, palette().color(QPalette::Text), palette().color(QPalette::Base));
    p.setPen(palette().color(QPalette::PlaceholderText));
    p.drawText(QRectF(4, 2, width() - 8, 14), Qt::AlignLeft | Qt::AlignTop,
               tr("Mating face, %1 contacts").arg(m_def->gender == "socket" ? tr("socket") : tr("pin")));
}

void paintFace(QPainter& p, const QRectF& area, const lib::ConnectorDef& d, const QMap<QString, QColor>& colors, QColor ink, QColor base,
               double minLabelPx) {
    if (d.cavities.empty()) return;
    p.save();
    // Extent: outline or cavities.
    double minX = 1e9, maxX = -1e9, minY = 1e9, maxY = -1e9;
    for (const lib::Cavity& c : d.cavities) {
        minX = std::min(minX, c.x);
        maxX = std::max(maxX, c.x);
        minY = std::min(minY, c.y);
        maxY = std::max(maxY, c.y);
    }
    double w = std::max(d.face.width, maxX - minX + 4), h = std::max(d.face.height > 0 ? d.face.height : d.face.width, maxY - minY + 4);
    if (d.face.shape == "circular") h = w = std::max(w, h);
    const double scale = std::min(area.width() / w, area.height() / h);
    p.translate(area.center());
    p.scale(scale, -scale);  // y up

    p.setPen(QPen(ink, 1.2 / scale));
    p.setBrush(Qt::NoBrush);
    if (d.face.shape == "dsub" && d.face.width > 0) {
        // D-shaped insert: wide side up.
        const double top = (maxX - minX) / 2 + 3.2, bottom = top - (maxY - minY) * 0.55 - 1.0, hh = (maxY - minY) / 2 + 2.6;
        QPainterPath path;
        path.moveTo(-top, hh);
        path.lineTo(top, hh);
        path.lineTo(bottom, -hh);
        path.lineTo(-bottom, -hh);
        path.closeSubpath();
        p.drawPath(path);
        p.drawRect(QRectF(-d.face.width / 2, -(d.face.height > 0 ? d.face.height : 12) / 2, d.face.width,
                          d.face.height > 0 ? d.face.height : 12));
    } else if (d.face.shape == "circular" && d.face.width > 0) {
        p.drawEllipse(QPointF(0, 0), d.face.width / 2, d.face.width / 2);
    } else if (d.face.width > 0) {
        p.drawRect(QRectF(-d.face.width / 2, -d.face.height / 2, d.face.width, d.face.height));
    }

    // Cavities: radius from the smallest spacing.
    double minDist = 1e9;
    for (std::size_t i = 0; i < d.cavities.size(); ++i)
        for (std::size_t j = i + 1; j < d.cavities.size() && j < i + 40; ++j)
            minDist = std::min(minDist, std::hypot(d.cavities[i].x - d.cavities[j].x, d.cavities[i].y - d.cavities[j].y));
    const double r = std::clamp(minDist * 0.35, 0.3, 3.0);
    QFont f("Arial");
    for (const lib::Cavity& c : d.cavities) {
        const QString name = qs(c.name);
        const QColor fill = colors.value(name, QColor());
        p.setPen(QPen(ink, 0.8 / scale));
        p.setBrush(fill.isValid() ? fill : base);
        p.drawEllipse(QPointF(c.x, c.y), r, r);
        if (r * scale > minLabelPx) {  // room for the number
            const double px = std::max(minLabelPx, r * scale * 0.9);
            p.save();
            p.translate(c.x, c.y);
            p.scale(1 / scale, -1 / scale);
            f.setPixelSize(std::max(1, static_cast<int>(px)));
            p.setFont(f);
            p.setPen(fill.isValid() && fill.lightness() < 140 ? Qt::white : ink);
            p.drawText(QRectF(-px * 3, -px, px * 6, px * 2), Qt::AlignCenter, name);
            p.restore();
        }
    }
    p.restore();
}

// ---- configurator --------------------------------------------------------------------------------------------

ConfiguratorDialog::ConfiguratorDialog(const lib::Library& library, const lib::GeneratorInfo& generator, QWidget* parent)
    : QDialog(parent), m_library(library), m_generator(generator) {
    setWindowTitle(tr("Configure %1").arg(qs(generator.family)));
    auto* layout = new QVBoxLayout(this);
    auto* form = new QFormLayout;
    for (const lib::OptionDef& o : generator.options) {
        auto* combo = new QComboBox(this);
        for (const lib::OptionValue& v : o.values) combo->addItem(qs(v.label), qs(v.value));
        connect(combo, &QComboBox::currentIndexChanged, this, &ConfiguratorDialog::update);
        form->addRow(qs(o.label) + ":", combo);
        m_combos.push_back(combo);
    }
    layout->addLayout(form);
    m_pn = new QLabel(this);
    QFont big = m_pn->font();
    big.setPointSizeF(big.pointSizeF() * 1.4);
    big.setBold(true);
    m_pn->setFont(big);
    m_pn->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_description = new QLabel(this);
    m_description->setWordWrap(true);
    m_face = new FaceView(this);
    m_face->setMinimumSize(260, 180);
    layout->addWidget(m_pn);
    layout->addWidget(m_description);
    layout->addWidget(m_face, 1);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    m_ok = buttons->button(QDialogButtonBox::Ok);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
    update();
}

void ConfiguratorDialog::update() {
    core::Json opts = core::Json::object();
    for (std::size_t i = 0; i < m_combos.size(); ++i)
        opts.set(m_generator.options[i].key, m_combos[i]->currentData().toString().toStdString());
    auto pn = m_library.encode(m_generator, opts);
    auto part = m_library.build(m_generator, opts);
    if (!pn || !part) {
        m_partNumber.clear();
        m_pn->setText(tr("(invalid combination)"));
        m_description->setText(qs(!pn ? pn.error().message : part.error().message));
        m_face->setConnector(std::nullopt);
        m_ok->setEnabled(false);
        return;
    }
    m_partNumber = qs(*pn);
    m_pn->setText(m_partNumber);
    m_description->setText(qs(part->description));
    m_face->setConnector(part->connector);
    m_ok->setEnabled(true);
}

// ---- panel ---------------------------------------------------------------------------------------------------

LibraryPanel::LibraryPanel(Session& session, QWidget* parent) : QWidget(parent), m_session(session) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    m_search = new QLineEdit(this);
    m_search->setPlaceholderText(tr("Search or type a part number (e.g. DE-9S)"));
    m_search->setClearButtonEnabled(true);
    layout->addWidget(m_search);
    m_tree = new QTreeWidget(this);
    m_tree->setHeaderHidden(true);
    m_tree->setRootIsDecorated(true);
    m_tree->setUniformRowHeights(true);
    m_tree->viewport()->installEventFilter(this);
    layout->addWidget(m_tree, 3);
    m_info = new QLabel(this);
    m_info->setWordWrap(true);
    m_info->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(m_info);
    m_face = new FaceView(this);
    layout->addWidget(m_face, 2);
    auto* buttons = new QHBoxLayout;
    m_configure = new QPushButton(tr("Configure..."), this);
    m_new = new QPushButton(tr("New"), this);
    m_new->setObjectName("newPart");
    m_new->setToolTip(tr("Create a library part with its internal part number, in the company or the project library"));
    auto* newMenu = new QMenu(m_new);
    newMenu->addAction(tr("New Connector..."), this, [this] { openEditor(PartEditorDialog::blank(lib::PartKind::Connector), false); });
    newMenu->addAction(tr("New Contact..."), this, [this] { openEditor(PartEditorDialog::blank(lib::PartKind::Contact), false); });
    newMenu->addAction(tr("New Wire..."), this, [this] { openEditor(PartEditorDialog::blank(lib::PartKind::Wire), false); });
    newMenu->addAction(tr("New Cable..."), this, [this] { openEditor(PartEditorDialog::blank(lib::PartKind::Cable), false); });
    newMenu->addSeparator();
    newMenu->addAction(tr("New Part from the Selected One..."), this, [this] { newPart(true); });
    m_new->setMenu(newMenu);
    m_edit = new QPushButton(tr("Edit..."), this);
    m_edit->setToolTip(tr("Edit the selected part of the company or project library"));
    m_edit->setEnabled(false);
    m_delete = new QPushButton(tr("Delete"), this);
    m_delete->setToolTip(tr("Delete the selected part from the company or project library"));
    m_delete->setEnabled(false);
    m_use = new QPushButton(tr("Use"), this);
    m_use->setToolTip(tr("Place a connector or a cable, assign a wire part to the selected wires, or a contact to the "
                         "selected cavities of a connector"));
    buttons->addWidget(m_configure);
    buttons->addWidget(m_new);
    buttons->addWidget(m_edit);
    buttons->addWidget(m_delete);
    connect(m_delete, &QPushButton::clicked, this, &LibraryPanel::deleteChosen);
    buttons->addStretch();
    buttons->addWidget(m_use);
    layout->addLayout(buttons);
    connect(m_edit, &QPushButton::clicked, this, &LibraryPanel::editChosen);

    m_searchTimer = new QTimer(this);
    m_searchTimer->setSingleShot(true);
    m_searchTimer->setInterval(200);
    connect(m_search, &QLineEdit::textChanged, m_searchTimer, qOverload<>(&QTimer::start));
    connect(m_searchTimer, &QTimer::timeout, this, &LibraryPanel::repopulate);
    connect(m_search, &QLineEdit::returnPressed, this, [this] {
        if (!m_chosen.isEmpty()) emit partActivated(m_chosen);
    });
    connect(m_tree, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* cur) { onCurrentItemChanged(cur); });
    connect(m_tree, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem* it) { activate(it); });
    connect(m_use, &QPushButton::clicked, this, [this] {
        if (!m_chosen.isEmpty()) emit partActivated(m_chosen);
    });
    connect(m_configure, &QPushButton::clicked, this, [this] { activate(m_tree->currentItem()); });
    connect(&session, &Session::libraryReloaded, this, &LibraryPanel::repopulate);
    repopulate();
}

void LibraryPanel::repopulate() {
    const lib::Library& l = m_session.library();
    const QString filter = m_search->text().trimmed();
    m_tree->clear();
    m_chosen.clear();
    QMap<int, QTreeWidgetItem*> groups;
    auto group = [&](lib::PartKind k) {
        const int key = static_cast<int>(k);
        if (!groups.contains(key)) {
            auto* g = new QTreeWidgetItem(m_tree, {kindTitle(k)});
            g->setFlags(Qt::ItemIsEnabled);
            g->setExpanded(true);
            groups.insert(key, g);
        }
        return groups.value(key);
    };
    // An exact part number first (internal or manufacturer).
    if (!filter.isEmpty()) {
        auto exact = l.find(filter.toStdString());
        if (exact) {
            auto* it = new QTreeWidgetItem(m_tree, {partText(*exact)});
            it->setData(0, kRolePn, qs(exact->key()));
            QFont b = it->font(0);
            b.setBold(true);
            it->setFont(0, b);
            m_tree->setCurrentItem(it);
        }
    }
    for (const lib::GeneratorInfo& g : l.generators()) {
        const QString text = qs(g.family) + "  -  " + qs(g.description);
        if (!filter.isEmpty() && !text.contains(filter, Qt::CaseInsensitive) &&
            !qs(g.id).contains(filter, Qt::CaseInsensitive))
            continue;
        auto* it = new QTreeWidgetItem(group(g.kind), {text});
        it->setData(0, kRoleGenerator, qs(g.id));
        it->setToolTip(0, tr("Configurable family: double-click to choose a part number"));
        QFont fi = it->font(0);
        fi.setItalic(true);
        it->setFont(0, fi);
    }
    for (const lib::Part& p : l.records()) {
        const QString text = partText(p);
        QString searchable = text + " " + qs(p.manufacturer) + " " + qs(p.family);
        for (const lib::ManufacturerPn& m : p.otherMpns) searchable += " " + qs(m.mpn) + " " + qs(m.manufacturer);
        if (!filter.isEmpty() && !searchable.contains(filter, Qt::CaseInsensitive)) continue;
        auto* it = new QTreeWidgetItem(group(p.kind), {text});
        it->setData(0, kRolePn, qs(p.key()));
        if (p.layer != lib::Layer::Builtin) it->setToolTip(0, tr("%1 library: %2").arg(qs(std::string(lib::toString(p.layer))), qs(p.source)));
    }
    if (!m_tree->currentItem()) onCurrentItemChanged(nullptr);
}

bool LibraryPanel::eventFilter(QObject* watched, QEvent* event) {
    if (watched == m_tree->viewport()) {
        if (event->type() == QEvent::MouseButtonPress) {
            auto* e = static_cast<QMouseEvent*>(event);
            m_dragStart = e->button() == Qt::LeftButton ? e->position().toPoint() : QPoint(-1, -1);
        } else if (event->type() == QEvent::MouseMove && m_dragStart.x() >= 0) {
            auto* e = static_cast<QMouseEvent*>(event);
            if ((e->buttons() & Qt::LeftButton) && (e->position().toPoint() - m_dragStart).manhattanLength() >= QApplication::startDragDistance()) {
                const QTreeWidgetItem* it = m_tree->itemAt(m_dragStart);
                m_dragStart = QPoint(-1, -1);
                const QString pn = it ? it->data(0, kRolePn).toString() : QString();
                if (!pn.isEmpty()) {
                    auto* mime = new QMimeData;
                    mime->setData(kPartMimeType, pn.toUtf8());
                    mime->setText(pn);
                    auto* drag = new QDrag(this);
                    drag->setMimeData(mime);
                    drag->exec(Qt::CopyAction);
                    return true;
                }
            }
        }
    }
    return QWidget::eventFilter(watched, event);
}

void LibraryPanel::onCurrentItemChanged(QTreeWidgetItem* item) {
    m_configure->setEnabled(item && !item->data(0, kRoleGenerator).toString().isEmpty());
    const QString pn = item ? item->data(0, kRolePn).toString() : QString();
    if (!pn.isEmpty()) {
        showPreview(pn);
        return;
    }
    m_chosen.clear();
    m_use->setEnabled(false);
    m_edit->setEnabled(false);
    m_delete->setEnabled(false);
    if (item && !item->data(0, kRoleGenerator).toString().isEmpty()) {
        const lib::GeneratorInfo* g = m_session.library().generator(item->data(0, kRoleGenerator).toString().toStdString());
        m_info->setText(g ? tr("%1\nExamples: %2").arg(qs(g->description), qs([&] {
                                std::string s;
                                for (const auto& e : g->examples) s += (s.empty() ? "" : ", ") + e;
                                return s;
                            }()))
                          : QString());
    } else {
        m_info->clear();
    }
    m_face->setConnector(std::nullopt);
}

void LibraryPanel::showPreview(const QString& partNumber) {
    auto p = m_session.library().find(partNumber.toStdString());
    if (!p) {
        m_info->setText(qs(p.error().message));
        m_face->setConnector(std::nullopt);
        m_chosen.clear();
        m_use->setEnabled(false);
        m_edit->setEnabled(false);
        m_delete->setEnabled(false);
        return;
    }
    m_chosen = qs(p->key());
    m_use->setEnabled(true);
    m_edit->setEnabled(p->generator.empty() && p->layer != lib::Layer::Builtin);
    m_delete->setEnabled(m_edit->isEnabled());
    QString info = "<b>" + qs(p->key()).toHtmlEscaped() + "</b><br>" + qs(p->description).toHtmlEscaped();
    if (!p->internalPn.empty() && !p->mpn.empty())
        info += "<br>" + tr("Manufacturer P/N: %1").arg(qs(p->mpn).toHtmlEscaped());
    for (const lib::ManufacturerPn& m : p->otherMpns)
        info += "<br>" + tr("Also: %1").arg(qs(m.mpn + (m.manufacturer.empty() ? std::string() : " (" + m.manufacturer + ")")).toHtmlEscaped());
    if (!p->manufacturer.empty()) info += "<br>" + tr("Manufacturer: %1").arg(qs(p->manufacturer).toHtmlEscaped());
    info += "<br><span style='color:gray'>" + tr("Layer: %1").arg(qs(std::string(lib::toString(p->layer)))) + "</span>";
    m_info->setText(info);
    m_face->setConnector(p->connector);
}

void LibraryPanel::activate(QTreeWidgetItem* item) {
    if (!item) return;
    const QString gen = item->data(0, kRoleGenerator).toString();
    if (!gen.isEmpty()) {
        const lib::GeneratorInfo* g = m_session.library().generator(gen.toStdString());
        if (!g) return;
        ConfiguratorDialog dlg(m_session.library(), *g, this);
        if (dlg.exec() == QDialog::Accepted && !dlg.partNumber().isEmpty()) {
            m_search->setText(dlg.partNumber());
            repopulate();
            emit partActivated(dlg.partNumber());
        }
        return;
    }
    const QString pn = item->data(0, kRolePn).toString();
    if (!pn.isEmpty()) emit partActivated(pn);
}

void LibraryPanel::setSearchText(const QString& text) {
    m_search->setText(text);
    repopulate();
}

void LibraryPanel::newPart(bool fromChosen) {
    if (!fromChosen) {
        openEditor(PartEditorDialog::blankConnector(), false);
        return;
    }
    QString pn = m_chosen;
    if (pn.isEmpty()) {  // a configurable family: choose its part number first
        QTreeWidgetItem* item = m_tree->currentItem();
        const QString gen = item ? item->data(0, kRoleGenerator).toString() : QString();
        const lib::GeneratorInfo* g = gen.isEmpty() ? nullptr : m_session.library().generator(gen.toStdString());
        if (!g) {
            emit message(tr("Select a part (or a configurable family) to start from."));
            return;
        }
        ConfiguratorDialog dlg(m_session.library(), *g, this);
        if (dlg.exec() != QDialog::Accepted || dlg.partNumber().isEmpty()) return;
        pn = dlg.partNumber();
    }
    auto p = m_session.library().find(pn.toStdString());
    if (!p) {
        emit message(qs(p.error().message));
        return;
    }
    openEditor(std::move(*p), false);
}

void LibraryPanel::editChosen() {
    auto p = m_chosen.isEmpty() ? core::Result<lib::Part>(std::unexpected(core::Error{core::ErrorCode::NotFound, ""}))
                                : m_session.library().find(m_chosen.toStdString());
    if (!p || !p->generator.empty() || p->layer == lib::Layer::Builtin) {
        emit message(tr("Only parts of the company or project library can be edited; use New to start from this one."));
        return;
    }
    openEditor(std::move(*p), true);
}

bool LibraryPanel::deleteChosen() {
    auto p = m_chosen.isEmpty() ? core::Result<lib::Part>(std::unexpected(core::Error{core::ErrorCode::NotFound, ""}))
                                : m_session.library().find(m_chosen.toStdString());
    if (!p || !p->generator.empty() || p->layer == lib::Layer::Builtin) {
        emit message(tr("Only parts of the company or project library can be deleted."));
        return false;
    }
    // Where the open project uses it: by its key or one of its manufacturer part numbers.
    std::set<std::string> names{p->key()};
    if (!p->mpn.empty()) names.insert(p->mpn);
    for (const lib::ManufacturerPn& m : p->otherMpns) names.insert(m.mpn);
    int uses = 0;
    QStringList where;
    for (int i = 0; i < m_session.harnessCount(); ++i) {
        const core::HarnessDocument* doc = m_session.harness(i);
        int here = 0;
        for (const auto& [owner, ref] : core::partRefs(doc->harness())) here += !ref->empty() && names.contains(ref->mpn);
        if (here) where << QString::fromStdWString(m_session.harnessFile(i).stem().wstring());
        uses += here;
    }
    QString text = tr("Delete %1 from the %2 library (%3)?").arg(qs(p->key()), qs(std::string(lib::toString(p->layer))), qs(p->source));
    if (uses)
        text += "\n\n" + tr("The open project uses it %n time(s) (%1): those references will no longer be found in the library.", nullptr, uses)
                             .arg(where.join(", "));
    const bool go = m_confirm ? m_confirm(text) : QMessageBox::question(this, tr("Delete Library Part"), text) == QMessageBox::Yes;
    if (!go) return false;
    const QString key = qs(p->key());
    if (auto r = lib::removePart(std::filesystem::path(p->source), p->key()); !r) {
        emit message(qs(r.error().message));
        return false;
    }
    m_session.reloadLibrary();
    emit message(tr("%1 deleted from the library.").arg(key));
    return true;
}

void LibraryPanel::openEditor(lib::Part start, bool editing) {
    PartEditorDialog dlg(m_session, std::move(start), editing, this);
    if (dlg.exec() != QDialog::Accepted) return;
    emit message(dlg.status());
    setSearchText(dlg.savedKey());
}

}  // namespace lvd::app
