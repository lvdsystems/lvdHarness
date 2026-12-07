// SPDX-License-Identifier: Apache-2.0
#pragma once
// Project units and system view (SPEC PRJ-04, PRJ-05): the units editor (boxes and their fixed connectors) and the
// system view, a diagram and a table of which harness connector plugs into which unit connector, with the mating
// problems of each pair (CHK-05).

#include <QDialog>
#include <QWidget>

#include <vector>

#include "checks/checks.h"
#include "core/harness.h"

class QTableWidget;
class QPainter;

namespace lvd::app {

class Session;

class UnitsDialog final : public QDialog {
    Q_OBJECT

public:
    UnitsDialog(Session& session, QWidget* parent = nullptr);
    const std::vector<core::Unit>& units() const { return m_units; }
    QTableWidget* unitTable() { return m_unitTable; }
    QTableWidget* connectorTable() { return m_connTable; }
    QTableWidget* pinTable() { return m_pinTable; }  // cavity, signal of the selected connector
    void selectConnector(int row);
    void addUnit();
    void addConnector();
    void removeSelected();

private:
    void fillUnits();
    void fillConnectors();
    void fillPins();
    void readBack();
    void readPins();

    Session& m_session;
    std::vector<core::Unit> m_units;
    QTableWidget* m_unitTable = nullptr;
    QTableWidget* m_connTable = nullptr;
    QTableWidget* m_pinTable = nullptr;
    int m_unit = -1;
    int m_conn = -1;
    bool m_filling = false;
};

// Paints the system diagram fitted into `area` (device units): units on the left with their
// connectors, harnesses on the right, a line per mated pair (red when the pair has problems).
void paintSystem(QPainter& p, const QRectF& area, const std::vector<checks::Connection>& connections);

class SystemViewDialog final : public QDialog {
    Q_OBJECT

public:
    SystemViewDialog(Session& session, QWidget* parent = nullptr);
    const std::vector<checks::Connection>& connections() const { return m_connections; }
    QTableWidget* table() { return m_table; }

private:
    void exportPdf();

    Session& m_session;
    std::vector<checks::Connection> m_connections;
    QTableWidget* m_table = nullptr;
};

}  // namespace lvd::app
