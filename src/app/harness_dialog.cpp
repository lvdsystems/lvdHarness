// SPDX-License-Identifier: Apache-2.0
#include "app/harness_dialog.h"

#include <QComboBox>
#include <QDate>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>

namespace lvd::app {

namespace {

QString qs(const std::string& s) {
    return QString::fromStdString(s);
}

std::string cell(const QTableWidget* t, int r, int c) {
    const QTableWidgetItem* it = t->item(r, c);
    return it ? it->text().trimmed().toStdString() : std::string();
}

}  // namespace

HarnessPropertiesDialog::HarnessPropertiesDialog(const core::HarnessInfo& info, QWidget* parent) : QDialog(parent), m_start(info) {
    setWindowTitle(tr("Harness Properties"));
    auto* layout = new QVBoxLayout(this);
    auto* form = new QFormLayout;
    m_pn = new QLineEdit(qs(info.partNumber), this);
    m_pn->setObjectName("partNumber");
    m_rev = new QLineEdit(qs(info.revision), this);
    m_rev->setObjectName("revision");
    m_title = new QLineEdit(qs(info.title), this);
    m_author = new QLineEdit(qs(info.author), this);
    m_author->setObjectName("author");
    m_status = new QComboBox(this);
    m_status->addItems({tr("Draft"), tr("Released")});
    m_status->setCurrentIndex(info.status == core::HarnessStatus::Released ? 1 : 0);
    m_notes = new QPlainTextEdit(qs(info.notes), this);
    m_notes->setMaximumHeight(70);
    form->addRow(tr("Part number:"), m_pn);
    form->addRow(tr("Revision:"), m_rev);
    form->addRow(tr("Title:"), m_title);
    form->addRow(tr("Author:"), m_author);
    form->addRow(tr("Status:"), m_status);
    form->addRow(tr("Notes:"), m_notes);
    layout->addLayout(form);

    layout->addWidget(new QLabel(tr("Revision history (shown in the revision block of the drawings):"), this));
    m_history = new QTableWidget(0, 4, this);
    m_history->setObjectName("history");
    m_history->setHorizontalHeaderLabels({tr("Revision"), tr("Date"), tr("Description"), tr("Author")});
    m_history->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    m_history->verticalHeader()->hide();
    for (const core::RevisionEntry& e : info.history) addRow(e);
    layout->addWidget(m_history, 1);
    auto* row = new QHBoxLayout;
    auto* next = new QPushButton(tr("New Revision"), this);
    next->setToolTip(tr("Next revision letter, with a history row dated today for its description"));
    auto* add = new QPushButton(tr("Add Row"), this);
    auto* remove = new QPushButton(tr("Remove Row"), this);
    row->addWidget(next);
    row->addWidget(add);
    row->addWidget(remove);
    row->addStretch();
    layout->addLayout(row);
    connect(next, &QPushButton::clicked, this, &HarnessPropertiesDialog::newRevision);
    connect(add, &QPushButton::clicked, this, [this] { addRow({m_rev->text().trimmed().toStdString(), QDate::currentDate().toString(Qt::ISODate).toStdString(), m_author->text().trimmed().toStdString(), {}}); });
    connect(remove, &QPushButton::clicked, this, [this] {
        if (m_history->currentRow() >= 0) m_history->removeRow(m_history->currentRow());
    });

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
    resize(640, 520);
}

void HarnessPropertiesDialog::addRow(const core::RevisionEntry& e) {
    const int r = m_history->rowCount();
    m_history->insertRow(r);
    m_history->setItem(r, 0, new QTableWidgetItem(qs(e.revision)));
    m_history->setItem(r, 1, new QTableWidgetItem(qs(e.date)));
    m_history->setItem(r, 2, new QTableWidgetItem(qs(e.description)));
    m_history->setItem(r, 3, new QTableWidgetItem(qs(e.author)));
    m_history->setCurrentCell(r, 2);
}

QString HarnessPropertiesDialog::nextRevision(const QString& revision) {
    const QString r = revision.trimmed();
    if (r.isEmpty()) return "A";
    bool numeric = false;
    const int n = r.toInt(&numeric);
    if (numeric) return QString::number(n + 1);
    // Letters: A..Z, then AA, AB... (as a spreadsheet column); anything else gets "-1" appended.
    for (const QChar c : r)
        if (c < 'A' || c > 'Z') return r + "-1";
    QString s = r;
    int i = static_cast<int>(s.size()) - 1;
    while (i >= 0 && s[i] == 'Z') s[i--] = 'A';
    if (i < 0) return "A" + s;
    s[i] = QChar(s[i].unicode() + 1);
    return s;
}

void HarnessPropertiesDialog::newRevision() {
    const QString next = nextRevision(m_rev->text());
    m_rev->setText(next);
    m_status->setCurrentIndex(0);  // a new revision starts as a draft
    addRow({next.toStdString(), QDate::currentDate().toString(Qt::ISODate).toStdString(), m_author->text().trimmed().toStdString(), {}});
    m_history->setFocus();
}

core::HarnessInfo HarnessPropertiesDialog::info() const {
    core::HarnessInfo i = m_start;
    i.partNumber = m_pn->text().trimmed().toStdString();
    i.revision = m_rev->text().trimmed().toStdString();
    i.title = m_title->text().trimmed().toStdString();
    i.author = m_author->text().trimmed().toStdString();
    i.status = m_status->currentIndex() == 1 ? core::HarnessStatus::Released : core::HarnessStatus::Draft;
    i.notes = m_notes->toPlainText().toStdString();
    i.history.clear();
    for (int r = 0; r < m_history->rowCount(); ++r) {
        core::RevisionEntry e{cell(m_history, r, 0), cell(m_history, r, 1), cell(m_history, r, 3), cell(m_history, r, 2)};
        if (e.revision.empty() && e.date.empty() && e.author.empty() && e.description.empty()) continue;
        i.history.push_back(std::move(e));
    }
    return i;
}

}  // namespace lvd::app
