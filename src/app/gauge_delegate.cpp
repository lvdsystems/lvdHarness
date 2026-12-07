// SPDX-License-Identifier: Apache-2.0
#include "app/gauge_delegate.h"

#include <QComboBox>
#include <QTimer>

#include "app/table_models.h"

namespace lvd::app {

QWidget* GaugeDelegate::createEditor(QWidget* parent, const QStyleOptionViewItem&, const QModelIndex& index) const {
    const QVariantList choices = index.data(WireTableModel::GaugeChoicesRole).toList();
    if (choices.isEmpty()) return nullptr;  // the gauge comes from a part that has no other gauges
    auto* box = new QComboBox(parent);
    box->setObjectName("gaugeEditor");
    for (const QVariant& c : choices) {
        const QVariantMap m = c.toMap();
        box->addItem(m.value("text").toString(), m.value("value"));
    }
    box->setMaxVisibleItems(20);
    connect(box, &QComboBox::activated, this, [this, box] {
        auto* self = const_cast<GaugeDelegate*>(this);
        emit self->commitData(box);
        emit self->closeEditor(box);
    });
    QTimer::singleShot(0, box, [box] {
        if (box->isVisible()) box->showPopup();
    });
    return box;
}

void GaugeDelegate::setEditorData(QWidget* editor, const QModelIndex& index) const {
    auto* box = static_cast<QComboBox*>(editor);
    const int i = box->findData(index.data(Qt::EditRole).toString());
    box->setCurrentIndex(i >= 0 ? i : 0);
}

void GaugeDelegate::setModelData(QWidget* editor, QAbstractItemModel* model, const QModelIndex& index) const {
    auto* box = static_cast<QComboBox*>(editor);
    model->setData(index, box->currentData().toString(), Qt::EditRole);
}

}  // namespace lvd::app
