// SPDX-License-Identifier: Apache-2.0
#include "app/table_view.h"

#include <QApplication>
#include <QClipboard>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QKeyEvent>
#include <QPainter>

#include <algorithm>
#include <climits>
#include <map>
#include <set>

#include "app/selection.h"
#include "app/session.h"
#include "app/table_models.h"

namespace lvd::app {

void HarnessTableView::paintEvent(QPaintEvent* event) {
    QTableView::paintEvent(event);
    if (m_placeholder.isEmpty() || !model() || model()->rowCount() > 0) return;
    QPainter p(viewport());
    p.setPen(palette().color(QPalette::PlaceholderText));
    p.drawText(viewport()->rect().adjusted(16, 16, -16, -16), Qt::AlignTop | Qt::AlignLeft | Qt::TextWordWrap, m_placeholder);
}

HarnessTableView::HarnessTableView(Session& session, Selection& selection, HarnessTableModel* model, QWidget* parent)
    : QTableView(parent), m_session(session), m_selection(selection), m_model(model) {
    setModel(model);
    setSelectionBehavior(QAbstractItemView::SelectItems);
    setSelectionMode(QAbstractItemView::ExtendedSelection);
    setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed | QAbstractItemView::AnyKeyPressed);
    setAlternatingRowColors(true);
    verticalHeader()->setDefaultSectionSize(fontMetrics().height() + 6);
    verticalHeader()->setVisible(false);
    horizontalHeader()->setStretchLastSection(true);
    setWordWrap(false);
    connect(selectionModel(), &QItemSelectionModel::selectionChanged, this, &HarnessTableView::syncToHub);
    connect(&selection, &Selection::changed, this, &HarnessTableView::syncFromHub);
    connect(model, &QAbstractItemModel::modelReset, this, [this] { syncFromHub(nullptr); });
}

void HarnessTableView::syncToHub() {
    if (m_syncing) return;
    std::vector<core::Id> ids;
    std::set<int> rows;
    for (const QModelIndex& i : selectionModel()->selectedIndexes()) rows.insert(i.row());
    for (int r : rows)
        if (auto id = m_model->idAt(r); !id.empty()) ids.push_back(id);
    m_selection.set(std::move(ids), this);
}

void HarnessTableView::syncFromHub(QObject* source) {
    if (source == this) return;
    m_syncing = true;
    QItemSelection sel;
    int first = -1;
    for (const core::Id& id : m_selection.ids()) {
        const int r = m_model->rowOf(id);
        if (r < 0) continue;
        sel.select(m_model->index(r, 0), m_model->index(r, m_model->columnCount() - 1));
        if (first < 0) first = r;
    }
    selectionModel()->select(sel, QItemSelectionModel::ClearAndSelect);
    if (first >= 0) scrollTo(m_model->index(first, 0));
    m_syncing = false;
}

void HarnessTableView::keyPressEvent(QKeyEvent* event) {
    if (event->matches(QKeySequence::Copy)) {
        copySelection();
        return;
    }
    if (event->matches(QKeySequence::Paste)) {
        paste(QApplication::clipboard()->text());
        return;
    }
    if (event->key() == Qt::Key_D && event->modifiers() == Qt::ControlModifier) {
        fillDown();
        return;
    }
    QTableView::keyPressEvent(event);
}

void HarnessTableView::copySelection() {
    const QModelIndexList idx = selectionModel()->selectedIndexes();
    if (idx.isEmpty()) return;
    int r0 = INT_MAX, r1 = -1, c0 = INT_MAX, c1 = -1;
    for (const QModelIndex& i : idx) {
        r0 = std::min(r0, i.row());
        r1 = std::max(r1, i.row());
        c0 = std::min(c0, i.column());
        c1 = std::max(c1, i.column());
    }
    std::set<std::pair<int, int>> chosen;
    for (const QModelIndex& i : idx) chosen.insert({i.row(), i.column()});
    QString text;
    for (int r = r0; r <= r1; ++r) {
        QStringList cells;
        for (int c = c0; c <= c1; ++c)
            cells << (chosen.contains({r, c}) ? m_model->data(m_model->index(r, c), Qt::EditRole).toString() : QString());
        text += cells.join('\t') + '\n';
    }
    QApplication::clipboard()->setText(text);
}

void HarnessTableView::paste(const QString& text) {
    core::HarnessDocument* doc = m_session.current();
    if (!doc || text.isEmpty()) return;
    QString t = text;
    t.replace("\r\n", "\n");
    if (t.endsWith('\n')) t.chop(1);
    const QStringList lines = t.split('\n');
    QModelIndex start = currentIndex();
    if (!start.isValid()) start = m_model->index(0, 0);
    const int r0 = start.isValid() ? start.row() : 0;
    const int c0 = start.isValid() ? start.column() : 0;
    doc->beginGroup("Paste");
    int rejected = 0;
    for (int i = 0; i < lines.size(); ++i) {
        const int r = r0 + i;
        while (r >= m_model->rowCount())
            if (!m_addRow || !m_addRow()) break;
        if (r >= m_model->rowCount()) break;
        const QStringList cells = lines[i].split('\t');
        for (int j = 0; j < cells.size(); ++j) {
            const QModelIndex idx = m_model->index(r, c0 + j);
            if (!idx.isValid() || !(m_model->flags(idx) & Qt::ItemIsEditable)) continue;
            if (!m_model->setData(idx, cells[j], Qt::EditRole)) ++rejected;
        }
    }
    doc->endGroup();
    if (rejected > 0) emit m_model->editRejected(tr("%n pasted cells were not accepted.", nullptr, rejected));
}

void HarnessTableView::fillDown() {
    core::HarnessDocument* doc = m_session.current();
    if (!doc) return;
    std::map<int, std::vector<int>> byColumn;
    for (const QModelIndex& i : selectionModel()->selectedIndexes()) byColumn[i.column()].push_back(i.row());
    doc->beginGroup("Fill down");
    for (auto& [col, rows] : byColumn) {
        std::sort(rows.begin(), rows.end());
        if (rows.size() < 2) continue;
        const QVariant v = m_model->data(m_model->index(rows.front(), col), Qt::EditRole);
        for (std::size_t k = 1; k < rows.size(); ++k) {
            const QModelIndex idx = m_model->index(rows[k], col);
            if (m_model->flags(idx) & Qt::ItemIsEditable) m_model->setData(idx, v, Qt::EditRole);
        }
    }
    doc->endGroup();
}

}  // namespace lvd::app
