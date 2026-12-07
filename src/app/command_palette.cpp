// SPDX-License-Identifier: Apache-2.0
#include "app/command_palette.h"

#include <QAction>
#include <QKeyEvent>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QRegularExpression>
#include <QSet>
#include <QVBoxLayout>

#include <algorithm>

namespace lvd::app {

namespace {
constexpr int kRoleIndex = Qt::UserRole + 1;
}  // namespace

QString CommandPalette::label(const QAction* a) {
    QString t = a->text();
    t.remove(QRegularExpression("&(?!&)"));
    if (t.endsWith("...")) t.chop(3);
    return t.trimmed();
}

QList<QAction*> CommandPalette::commands(QWidget* window) {
    QList<QAction*> out;
    QSet<QString> seen;
    for (QAction* a : window->findChildren<QAction*>()) {
        if (a->isSeparator() || a->menu()) continue;  // a submenu holder runs nothing by itself
        if (a->property(kSkipProperty).toBool()) continue;
        const QString t = label(a);
        if (t.isEmpty() || seen.contains(t)) continue;
        seen.insert(t);
        out << a;
    }
    std::sort(out.begin(), out.end(), [](QAction* x, QAction* y) { return QString::localeAwareCompare(label(x), label(y)) < 0; });
    return out;
}

CommandPalette::CommandPalette(QWidget* window, const QList<QAction*>& extra) : QDialog(window), m_window(window) {
    setWindowTitle(tr("Command Palette"));
    auto* layout = new QVBoxLayout(this);
    m_filter = new QLineEdit(this);
    m_filter->setPlaceholderText(tr("Type a command, e.g. \"export pdf\" or \"cable\""));
    m_filter->setClearButtonEnabled(true);
    m_list = new QListWidget(this);
    layout->addWidget(m_filter);
    layout->addWidget(m_list, 1);
    m_actions = commands(window);
    m_actions << extra;
    std::stable_sort(m_actions.begin(), m_actions.end(),
                     [](QAction* x, QAction* y) { return QString::localeAwareCompare(label(x), label(y)) < 0; });
    for (int i = 0; i < m_actions.size(); ++i) {
        QAction* a = m_actions[i];
        QString text = label(a);
        if (!a->shortcut().isEmpty()) text += "    " + a->shortcut().toString(QKeySequence::NativeText);
        auto* item = new QListWidgetItem(a->icon(), text, m_list);
        item->setData(kRoleIndex, i);
        item->setToolTip(a->toolTip());
        if (!a->isEnabled()) item->setFlags(item->flags() & ~Qt::ItemIsEnabled);
    }
    connect(m_filter, &QLineEdit::textChanged, this, &CommandPalette::setFilter);
    connect(m_filter, &QLineEdit::returnPressed, this, [this] {
        if (runCurrent()) accept();
    });
    connect(m_list, &QListWidget::itemActivated, this, [this](QListWidgetItem* it) {
        m_list->setCurrentItem(it);
        if (runCurrent()) accept();
    });
    // Up/Down in the filter move in the list.
    m_filter->installEventFilter(this);
    setFilter({});
    resize(520, 420);
}

bool CommandPalette::eventFilter(QObject* watched, QEvent* event) {
    if (watched == m_filter && event->type() == QEvent::KeyPress) {
        const int key = static_cast<QKeyEvent*>(event)->key();
        if (key == Qt::Key_Down || key == Qt::Key_Up) {
            int r = m_list->currentRow();
            do {
                r += key == Qt::Key_Down ? 1 : -1;
            } while (r >= 0 && r < m_list->count() && m_list->item(r)->isHidden());
            if (r >= 0 && r < m_list->count()) m_list->setCurrentRow(r);
            return true;
        }
    }
    return QDialog::eventFilter(watched, event);
}

void CommandPalette::setFilter(const QString& text) {
    const QStringList words = text.simplified().split(' ', Qt::SkipEmptyParts);
    QListWidgetItem* first = nullptr;
    for (int r = 0; r < m_list->count(); ++r) {
        QListWidgetItem* it = m_list->item(r);
        const QString hay = it->text() + " " + it->toolTip();
        const bool show = std::all_of(words.begin(), words.end(), [&](const QString& w) { return hay.contains(w, Qt::CaseInsensitive); });
        it->setHidden(!show);
        if (show && !first && (it->flags() & Qt::ItemIsEnabled)) first = it;
    }
    m_list->setCurrentItem(first);
}

int CommandPalette::visibleCount() const {
    int n = 0;
    for (int r = 0; r < m_list->count(); ++r) n += !m_list->item(r)->isHidden();
    return n;
}

bool CommandPalette::runCurrent() {
    QListWidgetItem* it = m_list->currentItem();
    if (!it || it->isHidden() || !(it->flags() & Qt::ItemIsEnabled)) return false;
    QAction* a = m_actions.value(it->data(kRoleIndex).toInt(), nullptr);
    if (!a || !a->isEnabled()) return false;
    a->trigger();
    return true;
}

}  // namespace lvd::app
