// SPDX-License-Identifier: Apache-2.0
#pragma once
// Harness properties (PRJ-06): part number, revision, title, author, status, notes and the revision history that
// the drawings show in their revision block (DRW-01).

#include <QDialog>

#include "core/harness.h"

class QComboBox;
class QLineEdit;
class QPlainTextEdit;
class QTableWidget;

namespace lvd::app {

class HarnessPropertiesDialog final : public QDialog {
    Q_OBJECT

public:
    explicit HarnessPropertiesDialog(const core::HarnessInfo& info, QWidget* parent = nullptr);

    // The data as entered (empty history rows dropped, cells trimmed).
    core::HarnessInfo info() const;
    // New Revision: the next revision letter or number in the Revision field and a history row with today's date
    // and the author, ready for its description.
    void newRevision();

    static QString nextRevision(const QString& revision);  // "A" -> "B", "Z" -> "AA", "3" -> "4", "" -> "A"

private:
    void addRow(const core::RevisionEntry& e);

    core::HarnessInfo m_start;
    QLineEdit* m_pn = nullptr;
    QLineEdit* m_rev = nullptr;
    QLineEdit* m_title = nullptr;
    QLineEdit* m_author = nullptr;
    QComboBox* m_status = nullptr;
    QPlainTextEdit* m_notes = nullptr;
    QTableWidget* m_history = nullptr;
};

}  // namespace lvd::app
