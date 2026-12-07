// SPDX-License-Identifier: Apache-2.0
#include "app/color_picker.h"

#include <QApplication>
#include <QGridLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QPixmap>
#include <QScreen>
#include <QShortcut>
#include <QStyle>
#include <QTimer>

#include <algorithm>

#include "app/wire_colors.h"

namespace lvd::app {

QIcon colorIcon(const QString& code, int size) {
    QPixmap pm(size, size);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    const WireColors c = wireColors(code, QColor());
    const QRectF r(0.5, 0.5, size - 1.0, size - 1.0);
    if (c.base.isValid()) p.fillRect(r, c.base);
    if (c.stripe.isValid()) p.fillRect(QRectF(size / 2.0, 0.5, size / 2.0 - 0.5, size - 1.0), c.stripe);
    p.setPen(QColor(0x80, 0x80, 0x80));
    p.drawRect(r);
    return QIcon(pm);
}

namespace {

QListWidgetItem* colorItem(QListWidget* list, const QString& code, const QString& text) {
    auto* it = new QListWidgetItem(code.isEmpty() ? QIcon() : colorIcon(code, 14), text, list);
    it->setData(Qt::UserRole, code);
    return it;
}

}  // namespace

ColorPopup::ColorPopup(QWidget* parent) : QFrame(parent, Qt::Popup) {
    setFrameShape(QFrame::StyledPanel);
    setAttribute(Qt::WA_DeleteOnClose, false);
    auto* grid = new QGridLayout(this);
    grid->setContentsMargins(6, 6, 6, 6);
    grid->setSpacing(4);
    grid->addWidget(new QLabel(tr("Base"), this), 0, 0);
    grid->addWidget(new QLabel(tr("Stripe"), this), 0, 1);
    m_base = new QListWidget(this);
    m_stripe = new QListWidget(this);
    for (QListWidget* l : {m_base, m_stripe}) {
        l->setSelectionMode(QAbstractItemView::SingleSelection);
        l->setUniformItemSizes(true);
    }
    colorItem(m_stripe, {}, tr("none"));
    for (const ColorCode& c : kStandardColors) {
        const QString code = QString::fromLatin1(c.code);
        const QString name = QCoreApplication::translate("WireColors", c.name);
        colorItem(m_base, code, code + "  " + name);
        colorItem(m_stripe, code, code + "  " + name);
    }
    const int rows = static_cast<int>(kStandardColors.size()) + 1;
    const int h = m_stripe->sizeHintForRow(0) * rows + 2 * m_stripe->frameWidth() + 2;
    m_base->setFixedHeight(h);
    m_stripe->setFixedHeight(h);
    m_base->setMinimumWidth(130);
    m_stripe->setMinimumWidth(130);
    grid->addWidget(m_base, 1, 0);
    grid->addWidget(m_stripe, 1, 1);
    m_edit = new QLineEdit(this);
    m_edit->setPlaceholderText(tr("Type a code: WH/BU, wh-bu, 9/6"));
    m_edit->setToolTip(tr("IEC 60757 codes (BK BN RD OG YE GN BU VT GY WH PK TQ), English abbreviations or "
                          "MIL-STD-681 digits. Other codes are kept as typed."));
    grid->addWidget(m_edit, 2, 0, 1, 2);

    connect(m_edit, &QLineEdit::textEdited, this, [this] { syncLists(); });
    connect(m_edit, &QLineEdit::returnPressed, this, [this] { choose(); });
    connect(m_base, &QListWidget::itemClicked, this, [this](QListWidgetItem* it) {
        const QStringList parts = code().split('/');
        QString text = it->data(Qt::UserRole).toString();
        if (parts.size() > 1) text += "/" + parts.mid(1).join('/');
        m_edit->setText(text);
        syncLists();
    });
    connect(m_base, &QListWidget::itemDoubleClicked, this, [this] { choose(); });
    connect(m_stripe, &QListWidget::itemClicked, this, [this](QListWidgetItem* it) {
        QString base = code().section('/', 0, 0);
        if (base.isEmpty()) base = m_base->currentItem() ? m_base->currentItem()->data(Qt::UserRole).toString() : QString();
        const QString stripe = it->data(Qt::UserRole).toString();
        if (base.isEmpty()) return;  // pick the base colour first
        m_edit->setText(stripe.isEmpty() ? base : base + "/" + stripe);
        choose();
    });
    auto* esc = new QShortcut(QKeySequence(Qt::Key_Escape), this);
    connect(esc, &QShortcut::activated, this, &QWidget::close);
}

void ColorPopup::setCode(const QString& code) {
    m_edit->setText(normalizeColorCode(code));
    syncLists();
}

QString ColorPopup::code() const {
    return normalizeColorCode(m_edit->text());
}

void ColorPopup::syncLists() {
    const QStringList parts = code().split('/', Qt::SkipEmptyParts);
    auto select = [](QListWidget* l, const QString& c) {
        const QSignalBlocker block(l);
        l->clearSelection();
        for (int i = 0; i < l->count(); ++i)
            if (l->item(i)->data(Qt::UserRole).toString() == c) {
                l->setCurrentRow(i);
                l->scrollToItem(l->item(i));
                return;
            }
        l->setCurrentRow(-1);
    };
    select(m_base, parts.value(0));
    select(m_stripe, parts.size() > 1 ? parts[1] : QString());
}

void ColorPopup::choose() {
    m_done = true;
    const QString c = code();
    close();
    emit chosen(c);
}

void ColorPopup::popup(const QPoint& global) {
    m_done = false;
    adjustSize();
    QPoint p = global;
    if (const QScreen* s = QGuiApplication::screenAt(global)) {
        const QRect a = s->availableGeometry();
        p.setX(std::clamp(p.x(), a.left(), std::max(a.left(), a.right() - width())));
        if (p.y() + height() > a.bottom()) p.setY(std::max(a.top(), p.y() - height() - 24));
    }
    move(p);
    show();
    m_edit->setFocus();
    m_edit->selectAll();
}

void ColorPopup::hideEvent(QHideEvent* event) {
    QFrame::hideEvent(event);
    if (!m_done) {
        m_done = true;
        emit cancelled();
    }
}

// ---- delegate ------------------------------------------------------------------------------------------------

QWidget* ColorDelegate::createEditor(QWidget* parent, const QStyleOptionViewItem&, const QModelIndex&) const {
    auto* edit = new QLineEdit(parent);
    auto* popup = new ColorPopup(edit);
    QAction* open = edit->addAction(QApplication::style()->standardIcon(QStyle::SP_ArrowDown), QLineEdit::TrailingPosition);
    open->setToolTip(tr("Choose a colour"));
    auto* self = const_cast<ColorDelegate*>(this);
    auto show = [edit, popup] {
        popup->setCode(edit->text());
        popup->popup(edit->mapToGlobal(QPoint(0, edit->height())));
    };
    connect(open, &QAction::triggered, edit, show);
    connect(popup, &ColorPopup::chosen, edit, [self, edit](const QString& code) {
        edit->setText(code);
        emit self->commitData(edit);
        emit self->closeEditor(edit, QAbstractItemDelegate::NoHint);
    });
    connect(popup, &ColorPopup::cancelled, edit, [edit] { edit->setFocus(); });
    // Open the list right away when editing starts with a double-click or F2, but not when the user starts
    // typing into the cell (the editor then already holds that first character).
    QTimer::singleShot(0, edit, [edit, show] {
        if (edit->isVisible() && edit->property("lvdh_typed").toBool() == false) show();
    });
    connect(edit, &QLineEdit::textEdited, edit, [edit] { edit->setProperty("lvdh_typed", true); });
    return edit;
}

void ColorDelegate::setEditorData(QWidget* editor, const QModelIndex& index) const {
    if (auto* e = qobject_cast<QLineEdit*>(editor)) e->setText(index.data(Qt::EditRole).toString());
}

void ColorDelegate::setModelData(QWidget* editor, QAbstractItemModel* model, const QModelIndex& index) const {
    if (auto* e = qobject_cast<QLineEdit*>(editor)) model->setData(index, normalizeColorCode(e->text()), Qt::EditRole);
}

}  // namespace lvd::app
