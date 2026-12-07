// SPDX-License-Identifier: Apache-2.0
#pragma once
// Pin names and directions of a connector (NET-04): a table with one row per cavity (name, direction IN / OUT /
// IN/OUT / passive, the wires there), filled by hand or imported from a spreadsheet. The import shows every sheet of
// the workbook as a table; the user picks the sheet, the columns of cavity, name and direction and the first data
// row, with a live count of the matched pins.

#include <QDialog>

#include <vector>

#include "core/harness.h"
#include "exchange/pin_names.h"
#include "table/table.h"

class QComboBox;
class QLabel;
class QSpinBox;
class QTabWidget;
class QTableWidget;

namespace lvd::app {

class Session;

class PinNamesDialog final : public QDialog {
    Q_OBJECT

public:
    PinNamesDialog(Session& session, const core::Id& connector, QWidget* parent = nullptr);

    // Every cavity with its name and direction as now in the table.
    std::vector<exchange::PinName> pins() const;
    // Puts imported names (and directions, when `withDirection`) into the table; returns how many rows changed.
    int applyImport(const exchange::PinImport& import, bool withDirection);
    QTableWidget* table() const { return m_table; }

signals:
    void message(const QString& text);

private:
    void importFile();

    Session& m_session;
    core::Id m_connector;
    std::vector<std::string> m_cavities;
    QTableWidget* m_table = nullptr;
};

// Picks the sheet and columns of a pin table in a workbook.
class PinSheetDialog final : public QDialog {
    Q_OBJECT

public:
    PinSheetDialog(std::vector<table::NamedSheet> sheets, std::vector<std::string> cavities, QWidget* parent = nullptr);

    exchange::PinImport result() const;
    bool hasDirection() const;
    // For tests: choose the sheet and columns.
    void setSheet(int index);
    void setColumns(const exchange::PinColumns& c, int firstRow);

private:
    void sheetChanged();
    void updatePreview();
    exchange::PinColumns columns() const;
    int firstRow() const;

    std::vector<table::NamedSheet> m_sheets;
    std::vector<std::string> m_cavities;
    QTabWidget* m_tabs = nullptr;
    QComboBox* m_cavity = nullptr;
    QComboBox* m_name = nullptr;
    QComboBox* m_direction = nullptr;
    QSpinBox* m_first = nullptr;
    QLabel* m_preview = nullptr;
    bool m_filling = false;
};

}  // namespace lvd::app
