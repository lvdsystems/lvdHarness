// SPDX-License-Identifier: Apache-2.0
#pragma once
// Labels stage (SPEC LBL-01..07): rules for wire markers and connector flags, hand-placed identification and custom
// labels on segments, the list of every label with a rendered preview, and the exports: label printer CSV/XLSX
// with serial numbers and a printable label sheet PDF at true size.

#include <QWidget>

#include <vector>

#include "core/error.h"
#include "label/label.h"

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QPainter;
class QSpinBox;
class QTableWidget;

namespace lvd::app {

class Session;
class Selection;

// Paints one label into `r` (device units): cut outline, text fitted to the free area, barcode (vector). `pxPerMm`
// sets line widths and the quiet zone.
void paintLabel(QPainter& p, const QRectF& r, double pxPerMm, const label::Instance& in);

// A4 portrait sheets with the labels at true size, left to right and top to bottom, 3 mm apart. Returns pages.
core::Result<int> exportLabelSheetPdf(const std::vector<label::Instance>& labels, const QString& file, const QString& title);

class LabelsPage final : public QWidget {
    Q_OBJECT

public:
    LabelsPage(Session& session, Selection& selection, QWidget* parent = nullptr);
    void refresh();
    // Adds a label on the selected segment (or the first one), in its middle.
    void addLabel(core::LabelKind kind);
    void deleteSelection();
    QTableWidget* labelTable() { return m_labels; }
    QTableWidget* instanceTable() { return m_instances; }
    // Labels for the serials of the export bar (first serial and quantity), for every export.
    core::Result<std::vector<label::Instance>> instancesForExport() const;
    core::Result<void> exportPrinterTable(const QString& file) const;  // .csv or .xlsx
    void setSerials(const QString& first, int count);

signals:
    void message(const QString& text);

private:
    struct RuleRow {
        QCheckBox* enabled = nullptr;
        QLineEdit* text = nullptr;
        QLineEdit* stock = nullptr;
        QDoubleSpinBox* offset = nullptr;
        QComboBox* barcode = nullptr;
    };
    void applyRules();
    void editLabel(const core::Id& id, int column, const QString& text);
    void showPreview();

    Session& m_session;
    Selection& m_selection;
    RuleRow m_wire, m_flag;
    QLineEdit* m_cage = nullptr;
    QTableWidget* m_labels = nullptr;
    QTableWidget* m_instances = nullptr;
    QLabel* m_preview = nullptr;
    QLineEdit* m_firstSerial = nullptr;
    QSpinBox* m_quantity = nullptr;
    std::vector<label::Instance> m_current;  // instances shown in the table
    bool m_filling = false;
};

}  // namespace lvd::app
