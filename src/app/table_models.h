// SPDX-License-Identifier: Apache-2.0
#pragma once
// Table views of the current harness (NET-03, NET-04): wires and connectors. Edits are turned into
// core::ops calls on the session's current document, so the canvas and every other view follow, and each
// cell edit is one undo step.

#include <QAbstractTableModel>

#include <vector>

#include "core/document.h"

namespace lvd::app {

class Session;

class HarnessTableModel : public QAbstractTableModel {
    Q_OBJECT

public:
    explicit HarnessTableModel(Session& session, QObject* parent = nullptr);

    int rowCount(const QModelIndex& parent = {}) const override;
    virtual core::Id idAt(int row) const = 0;
    int rowOf(const core::Id& id) const;

signals:
    void editRejected(const QString& message);

protected:
    const core::Harness* harness() const;
    virtual int count(const core::Harness& h) const = 0;
    virtual bool affectedBy(const std::vector<core::Change>& changes, bool& structural) const = 0;
    Session& m_session;
};

class WireTableModel final : public HarnessTableModel {
    Q_OBJECT

public:
    enum Column { Name, From, To, Part, Awg, Color, Length, Signal, Cable, Notes, ColumnCount };
    // NET-05: the choices of the AWG cell, a list of {text, value} maps. With a generated wire part, one per
    // gauge of the same family and colour (choosing one changes the part); otherwise the usual gauges, stored
    // as the wire's `gauge` until a part is chosen. An empty value clears the gauge.
    static constexpr int GaugeChoicesRole = Qt::UserRole + 1;

    explicit WireTableModel(Session& session, QObject* parent = nullptr);

    int columnCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QVariant headerData(int section, Qt::Orientation o, int role) const override;
    Qt::ItemFlags flags(const QModelIndex& index) const override;
    bool setData(const QModelIndex& index, const QVariant& value, int role) override;
    core::Id idAt(int row) const override;

protected:
    int count(const core::Harness& h) const override { return static_cast<int>(h.wires.size()); }
    bool affectedBy(const std::vector<core::Change>& changes, bool& structural) const override;
};

class ConnectorTableModel final : public HarnessTableModel {
    Q_OBJECT

public:
    enum Column { Refdes, Part, Description, Wired, Mate, Notes, ColumnCount };

    explicit ConnectorTableModel(Session& session, QObject* parent = nullptr);

    int columnCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QVariant headerData(int section, Qt::Orientation o, int role) const override;
    Qt::ItemFlags flags(const QModelIndex& index) const override;
    bool setData(const QModelIndex& index, const QVariant& value, int role) override;
    core::Id idAt(int row) const override;

protected:
    int count(const core::Harness& h) const override { return static_cast<int>(h.connectors.size()); }
    bool affectedBy(const std::vector<core::Change>& changes, bool& structural) const override;
};

}  // namespace lvd::app
