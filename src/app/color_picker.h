// SPDX-License-Identifier: Apache-2.0
#pragma once
// Wire colour picker (NET-05): a popup with the base colour and the stripe colour side by side, plus a text
// field that accepts typed codes ("wh-bu", "9/6"). Used by the wire table and the netlist canvas.

#include <QFrame>
#include <QIcon>
#include <QStyledItemDelegate>

class QLineEdit;
class QListWidget;

namespace lvd::app {

// Small swatch of a colour text: the base colour with the stripe colour on its right half.
QIcon colorIcon(const QString& code, int size = 12);

class ColorPopup final : public QFrame {
    Q_OBJECT

public:
    explicit ColorPopup(QWidget* parent = nullptr);

    void setCode(const QString& code);
    QString code() const;  // normalised
    // Shows the popup with its top-left corner at `global`, kept on the screen.
    void popup(const QPoint& global);

    QListWidget* baseList() const { return m_base; }
    QListWidget* stripeList() const { return m_stripe; }
    QLineEdit* edit() const { return m_edit; }

signals:
    void chosen(const QString& code);  // the user picked a colour (stripe click, double-click or Enter)
    void cancelled();

protected:
    void hideEvent(QHideEvent* event) override;

private:
    void syncLists();
    void choose();

    QLineEdit* m_edit;
    QListWidget* m_base;
    QListWidget* m_stripe;
    bool m_done = false;
};

// Editor for the colour column: a line edit that opens the popup at once; typing still works.
class ColorDelegate final : public QStyledItemDelegate {
    Q_OBJECT

public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QWidget* createEditor(QWidget* parent, const QStyleOptionViewItem& option, const QModelIndex& index) const override;
    void setEditorData(QWidget* editor, const QModelIndex& index) const override;
    void setModelData(QWidget* editor, QAbstractItemModel* model, const QModelIndex& index) const override;
};

}  // namespace lvd::app
