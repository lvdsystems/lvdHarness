// SPDX-License-Identifier: Apache-2.0
#pragma once
// BOM stage page (BOM-01..07) and the wire list import dialog (IO-01).

#include <QDialog>
#include <QWidget>

#include <string>
#include <vector>

#include "bom/bom.h"
#include "exchange/wirelist.h"

class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QPlainTextEdit;
class QPushButton;
class QTableWidget;
class QCheckBox;

namespace lvd::app {

class Session;

class BomPage final : public QWidget {
    Q_OBJECT

public:
    explicit BomPage(Session& session, QWidget* parent = nullptr);
    void refresh();
    int lineCount() const;
    // The table as shown: current template, this harness or the whole project (BOM-06, BOM-08).
    table::Sheet currentSheet() const;
    void setProjectScope(bool project);
    // Selects a template by name; false when there is none with that name.
    bool selectTemplate(const QString& name);
    // Built-in templates and the *.json files in "bom_templates" of the company and project library folders.
    const std::vector<bom::Template>& templates() const { return m_templates; }
    core::Result<void> exportFile(const QString& file) const;  // .csv, .xlsx or .json (BOM-07)

signals:
    void message(const QString& text);
    void linesChanged(int count);

private:
    void exportTo(bool xlsx);
    void loadTemplates();
    bom::Options options() const;

    Session& m_session;
    std::vector<bom::Template> m_templates;
    QComboBox* m_template = nullptr;
    QComboBox* m_scope = nullptr;
    QDoubleSpinBox* m_scrap = nullptr;
    QTableWidget* m_table = nullptr;
    QLabel* m_warnings = nullptr;
    bool m_dirty = true;
    int m_lines = 0;
};

class ImportWireListDialog final : public QDialog {
    Q_OBJECT

public:
    // `rows` includes the header row.
    ImportWireListDialog(Session& session, std::vector<std::vector<std::string>> rows, QWidget* parent = nullptr);
    const exchange::ImportPlan& plan() const { return m_plan; }

private:
    void replan();

    Session& m_session;
    std::vector<std::vector<std::string>> m_rows;
    std::vector<QComboBox*> m_combos;  // name, from, to, part, colour, length, signal, notes
    QCheckBox* m_create = nullptr;
    QComboBox* m_unit = nullptr;
    QPlainTextEdit* m_preview = nullptr;
    QPushButton* m_apply = nullptr;
    exchange::ImportPlan m_plan;
};

}  // namespace lvd::app
