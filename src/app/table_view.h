// SPDX-License-Identifier: Apache-2.0
#pragma once
// Table view for harness tables: selection shared with the canvas (NET-21) and spreadsheet keys (NET-04):
// Ctrl+C copies the selected cells as tab-separated text, Ctrl+V pastes such text from the current cell
// (adding rows when the model allows it), Ctrl+D fills the top cell of the selection down. A paste or a fill
// is one undo step.

#include <QTableView>

#include <functional>

namespace lvd::app {

class Session;
class Selection;
class HarnessTableModel;

class HarnessTableView final : public QTableView {
    Q_OBJECT

public:
    HarnessTableView(Session& session, Selection& selection, HarnessTableModel* model, QWidget* parent = nullptr);

    // Called by paste when the text has more rows than the table; returns false when rows cannot be added.
    void setRowAdder(std::function<bool()> adder) { m_addRow = std::move(adder); }

    // UI-05: the text drawn in an empty table, saying how to fill it.
    void setPlaceholder(const QString& text) { m_placeholder = text; viewport()->update(); }
    const QString& placeholder() const { return m_placeholder; }

    void copySelection();
    void paste(const QString& text);
    void fillDown();

protected:
    void keyPressEvent(QKeyEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

private:
    void syncToHub();
    void syncFromHub(QObject* source);

    Session& m_session;
    Selection& m_selection;
    HarnessTableModel* m_model;
    std::function<bool()> m_addRow;
    bool m_syncing = false;
    QString m_placeholder;
};

}  // namespace lvd::app
