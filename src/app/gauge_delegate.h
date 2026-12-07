// SPDX-License-Identifier: Apache-2.0
#pragma once
// Editor for the AWG column of the wire table (NET-05): a drop-down list of the gauges the model offers
// (WireTableModel::GaugeChoicesRole). It opens at once; a choice commits and closes the editor.

#include <QStyledItemDelegate>

namespace lvd::app {

class GaugeDelegate final : public QStyledItemDelegate {
    Q_OBJECT

public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QWidget* createEditor(QWidget* parent, const QStyleOptionViewItem& option, const QModelIndex& index) const override;
    void setEditorData(QWidget* editor, const QModelIndex& index) const override;
    void setModelData(QWidget* editor, QAbstractItemModel* model, const QModelIndex& index) const override;
};

}  // namespace lvd::app
