// SPDX-License-Identifier: Apache-2.0
#include "app/pin_dialog.h"

#include <QBrush>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QSpinBox>
#include <QTabWidget>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <set>

#include "app/session.h"
#include "core/naming.h"
#include "lib/library.h"

namespace lvd::app {

namespace {

QString qs(const std::string& s) {
    return QString::fromStdString(s);
}

enum Column { CavityCol, NameCol, DirectionCol, WiresCol };

QString columnLetter(int c) {  // 0 -> A, 26 -> AA
    QString s;
    for (++c; c > 0; c = (c - 1) / 26) s.prepend(QChar('A' + (c - 1) % 26));
    return s;
}

QComboBox* directionCombo(QWidget* parent, core::PinDirection d) {
    auto* box = new QComboBox(parent);
    box->addItem(QObject::tr("Passive"), static_cast<int>(core::PinDirection::Passive));
    box->addItem(QObject::tr("IN"), static_cast<int>(core::PinDirection::In));
    box->addItem(QObject::tr("OUT"), static_cast<int>(core::PinDirection::Out));
    box->addItem(QObject::tr("IN/OUT"), static_cast<int>(core::PinDirection::InOut));
    box->setCurrentIndex(std::max(0, box->findData(static_cast<int>(d))));
    box->setFrame(false);
    return box;
}

}  // namespace

// ---- pin names -------------------------------------------------------------------------------------------------

PinNamesDialog::PinNamesDialog(Session& session, const core::Id& connector, QWidget* parent)
    : QDialog(parent), m_session(session), m_connector(connector) {
    setObjectName("pinNamesDialog");
    core::HarnessDocument* doc = session.current();
    const core::Connector* c = doc ? core::findById(doc->harness().connectors, connector) : nullptr;
    setWindowTitle(c ? tr("Pins of %1").arg(qs(c->refdes)) : tr("Pins"));
    resize(620, 560);
    auto* layout = new QVBoxLayout(this);
    auto* intro = new QLabel(tr("Name and direction of each pin, seen from the equipment this connector belongs to. "
                                "The names show in the diagram next to the wire signals."),
                             this);
    intro->setWordWrap(true);
    layout->addWidget(intro);
    m_table = new QTableWidget(this);
    m_table->setColumnCount(4);
    m_table->setHorizontalHeaderLabels({tr("Cavity"), tr("Name"), tr("Direction"), tr("Wires")});
    m_table->verticalHeader()->setVisible(false);
    m_table->horizontalHeader()->setSectionResizeMode(NameCol, QHeaderView::Stretch);
    m_table->horizontalHeader()->setSectionResizeMode(WiresCol, QHeaderView::Stretch);
    layout->addWidget(m_table, 1);

    if (c) {
        const core::Harness& h = doc->harness();
        // Cavities: from the part, otherwise those in use.
        if (auto part = c->part.empty() ? core::Result<lib::Part>(std::unexpected(core::Error{})) : session.library().resolve(c->part);
            part && part->connector) {
            for (const lib::Cavity& k : part->connector->cavities) m_cavities.push_back(k.name);
        } else {
            std::set<std::string> seen;
            for (const core::CavityUse& u : c->cavities) seen.insert(u.cavity);
            for (const core::Wire& w : h.wires)
                for (const core::Endpoint* e : {&w.from, &w.to})
                    if (e->kind == core::Endpoint::Kind::Cavity && e->target == c->id) seen.insert(e->cavity);
            m_cavities.assign(seen.begin(), seen.end());
        }
        std::sort(m_cavities.begin(), m_cavities.end(), [](const std::string& a, const std::string& b) { return core::naturalLess(a, b); });
        m_table->setRowCount(static_cast<int>(m_cavities.size()));
        for (std::size_t i = 0; i < m_cavities.size(); ++i) {
            const int r = static_cast<int>(i);
            const std::string& cav = m_cavities[i];
            const core::CavityUse* use = nullptr;
            for (const core::CavityUse& u : c->cavities)
                if (u.cavity == cav) use = &u;
            auto* cavItem = new QTableWidgetItem(qs(cav));
            cavItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
            m_table->setItem(r, CavityCol, cavItem);
            m_table->setItem(r, NameCol, new QTableWidgetItem(use ? qs(use->name) : QString()));
            m_table->setCellWidget(r, DirectionCol, directionCombo(m_table, use ? use->direction : core::PinDirection::Passive));
            QStringList wires;
            for (const core::Wire& w : h.wires)
                for (const core::Endpoint* e : {&w.from, &w.to})
                    if (*e == core::Endpoint::atCavity(c->id, cav)) wires << (w.signal.empty() ? qs(w.name) : qs(w.name) + " " + qs(w.signal));
            auto* wireItem = new QTableWidgetItem(wires.join(", "));
            wireItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
            wireItem->setForeground(QColor(0x67, 0x72, 0x83));
            m_table->setItem(r, WiresCol, wireItem);
        }
        m_table->resizeColumnToContents(CavityCol);
        m_table->resizeColumnToContents(DirectionCol);
    }

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    QPushButton* import = buttons->addButton(tr("Import from Spreadsheet..."), QDialogButtonBox::ActionRole);
    import->setToolTip(tr("Take names and directions from an Excel workbook or a CSV file: choose the sheet and the columns"));
    QPushButton* clear = buttons->addButton(tr("Clear"), QDialogButtonBox::ResetRole);
    clear->setToolTip(tr("Remove every name and set every pin to passive"));
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(import, &QPushButton::clicked, this, &PinNamesDialog::importFile);
    connect(clear, &QPushButton::clicked, this, [this] {
        for (int r = 0; r < m_table->rowCount(); ++r) {
            m_table->item(r, NameCol)->setText(QString());
            if (auto* box = qobject_cast<QComboBox*>(m_table->cellWidget(r, DirectionCol))) box->setCurrentIndex(0);
        }
    });
}

std::vector<exchange::PinName> PinNamesDialog::pins() const {
    std::vector<exchange::PinName> out;
    for (int r = 0; r < m_table->rowCount(); ++r) {
        exchange::PinName p;
        p.cavity = m_table->item(r, CavityCol)->text().toStdString();
        p.name = m_table->item(r, NameCol)->text().trimmed().toStdString();
        if (auto* box = qobject_cast<QComboBox*>(m_table->cellWidget(r, DirectionCol)))
            p.direction = static_cast<core::PinDirection>(box->currentData().toInt());
        out.push_back(std::move(p));
    }
    return out;
}

int PinNamesDialog::applyImport(const exchange::PinImport& import, bool withDirection) {
    int changed = 0;
    for (const exchange::PinName& p : import.pins)
        for (int r = 0; r < m_table->rowCount(); ++r) {
            if (m_table->item(r, CavityCol)->text().toStdString() != p.cavity) continue;
            m_table->item(r, NameCol)->setText(qs(p.name));
            if (withDirection)
                if (auto* box = qobject_cast<QComboBox*>(m_table->cellWidget(r, DirectionCol)))
                    box->setCurrentIndex(std::max(0, box->findData(static_cast<int>(p.direction))));
            ++changed;
        }
    return changed;
}

void PinNamesDialog::importFile() {
    const QString file = QFileDialog::getOpenFileName(this, tr("Import Pin Names"), QString(),
                                                      tr("Spreadsheets (*.xlsx *.xlsm *.csv *.txt);;All files (*)"));
    if (file.isEmpty()) return;
    const std::u16string u = file.toStdU16String();
    auto sheets = table::readSheetsFile(std::filesystem::path(u));
    if (!sheets) {
        emit message(tr("Cannot read %1: %2").arg(file, qs(sheets.error().message)));
        return;
    }
    PinSheetDialog dlg(std::move(*sheets), m_cavities, this);
    if (dlg.exec() != QDialog::Accepted) return;
    const exchange::PinImport r = dlg.result();
    const int n = applyImport(r, dlg.hasDirection());
    QString text = tr("%n pin(s) imported.", nullptr, n);
    if (!r.unknownCavities.empty()) {
        QStringList u2;
        for (const std::string& s : r.unknownCavities) u2 << qs(s);
        text += " " + tr("Not on this connector: %1.").arg(u2.join(", "));
    }
    if (!r.badDirections.empty()) text += " " + tr("Directions not understood (left passive): %n.", nullptr, static_cast<int>(r.badDirections.size()));
    emit message(text);
}

// ---- sheet mapping ---------------------------------------------------------------------------------------------

PinSheetDialog::PinSheetDialog(std::vector<table::NamedSheet> sheets, std::vector<std::string> cavities, QWidget* parent)
    : QDialog(parent), m_sheets(std::move(sheets)), m_cavities(std::move(cavities)) {
    setObjectName("pinSheetDialog");
    setWindowTitle(tr("Import Pin Names"));
    resize(900, 600);
    auto* layout = new QVBoxLayout(this);
    m_tabs = new QTabWidget(this);
    constexpr std::size_t kMaxRows = 2000, kMaxCols = 60;  // a preview: the import reads every row
    for (const table::NamedSheet& s : m_sheets) {
        auto* t = new QTableWidget(m_tabs);
        std::size_t cols = 0;
        for (const auto& row : s.rows) cols = std::max(cols, row.size());
        cols = std::min(cols, kMaxCols);
        const std::size_t rows = std::min(s.rows.size(), kMaxRows);
        t->setColumnCount(static_cast<int>(cols));
        t->setRowCount(static_cast<int>(rows));
        QStringList letters;
        for (std::size_t c = 0; c < cols; ++c) letters << columnLetter(static_cast<int>(c));
        t->setHorizontalHeaderLabels(letters);
        for (std::size_t r = 0; r < rows; ++r)
            for (std::size_t c = 0; c < std::min(cols, s.rows[r].size()); ++c) {
                auto* item = new QTableWidgetItem(qs(s.rows[r][c]));
                item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
                t->setItem(static_cast<int>(r), static_cast<int>(c), item);
            }
        t->setEditTriggers(QAbstractItemView::NoEditTriggers);
        m_tabs->addTab(t, qs(s.name));
    }
    layout->addWidget(m_tabs, 1);

    auto* form = new QHBoxLayout;
    auto combo = [&](const QString& label, bool optional) {
        form->addWidget(new QLabel(label, this));
        auto* box = new QComboBox(this);
        if (optional) box->addItem(tr("(none)"), -1);
        for (int c = 0; c < static_cast<int>(kMaxCols); ++c) box->addItem(columnLetter(c), c);
        form->addWidget(box);
        connect(box, &QComboBox::currentIndexChanged, this, &PinSheetDialog::updatePreview);
        return box;
    };
    m_cavity = combo(tr("Cavity column:"), false);
    m_name = combo(tr("Name column:"), false);
    m_direction = combo(tr("Direction column:"), true);
    form->addWidget(new QLabel(tr("First data row:"), this));
    m_first = new QSpinBox(this);
    m_first->setRange(1, 1'048'576);
    form->addWidget(m_first);
    connect(m_first, &QSpinBox::valueChanged, this, &PinSheetDialog::updatePreview);
    form->addStretch();
    layout->addLayout(form);
    m_preview = new QLabel(this);
    m_preview->setWordWrap(true);
    layout->addWidget(m_preview);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    buttons->button(QDialogButtonBox::Ok)->setText(tr("Import"));
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_tabs, &QTabWidget::currentChanged, this, &PinSheetDialog::sheetChanged);
    sheetChanged();
}

void PinSheetDialog::setSheet(int index) {
    m_tabs->setCurrentIndex(index);
}

void PinSheetDialog::setColumns(const exchange::PinColumns& c, int firstRow) {
    m_filling = true;
    m_cavity->setCurrentIndex(std::max(0, m_cavity->findData(c.cavity)));
    m_name->setCurrentIndex(std::max(0, m_name->findData(c.name)));
    m_direction->setCurrentIndex(std::max(0, m_direction->findData(c.direction)));
    m_first->setValue(firstRow + 1);
    m_filling = false;
    updatePreview();
}

void PinSheetDialog::sheetChanged() {
    const int i = m_tabs->currentIndex();
    if (i < 0 || static_cast<std::size_t>(i) >= m_sheets.size()) return;
    const exchange::PinColumns g = exchange::guessPinColumns(m_sheets[static_cast<std::size_t>(i)].rows);
    setColumns(g, g.headerRow + 1);
}

exchange::PinColumns PinSheetDialog::columns() const {
    exchange::PinColumns c;
    c.cavity = m_cavity->currentData().toInt();
    c.name = m_name->currentData().toInt();
    c.direction = m_direction->currentData().toInt();
    return c;
}

int PinSheetDialog::firstRow() const {
    return m_first->value() - 1;
}

bool PinSheetDialog::hasDirection() const {
    return m_direction->currentData().toInt() >= 0;
}

exchange::PinImport PinSheetDialog::result() const {
    const int i = m_tabs->currentIndex();
    if (i < 0 || static_cast<std::size_t>(i) >= m_sheets.size()) return {};
    return exchange::readPinNames(m_sheets[static_cast<std::size_t>(i)].rows, columns(), firstRow(), m_cavities);
}

void PinSheetDialog::updatePreview() {
    if (m_filling) return;
    // Colour the chosen columns in the sheet and count what would be imported.
    if (auto* t = qobject_cast<QTableWidget*>(m_tabs->currentWidget())) {
        const exchange::PinColumns c = columns();
        for (int r = 0; r < t->rowCount(); ++r)
            for (int col = 0; col < t->columnCount(); ++col)
                if (QTableWidgetItem* item = t->item(r, col)) {
                    QColor bg;
                    if (r >= firstRow()) {
                        if (col == c.cavity) bg = QColor(31, 111, 235, 40);
                        else if (col == c.name) bg = QColor(26, 143, 74, 40);
                        else if (col == c.direction) bg = QColor(192, 90, 0, 40);
                    }
                    item->setBackground(bg.isValid() ? QBrush(bg) : QBrush());
                }
    }
    const exchange::PinImport r = result();
    QString text = tr("%n pin(s) will be imported (cavity blue, name green, direction orange).", nullptr, static_cast<int>(r.pins.size()));
    if (!r.unknownCavities.empty()) {
        QStringList u;
        for (std::size_t k = 0; k < r.unknownCavities.size() && k < 12; ++k) u << qs(r.unknownCavities[k]);
        text += " " + tr("Not on this connector: %1%2").arg(u.join(", "), r.unknownCavities.size() > 12 ? QStringLiteral("...") : QString());
    }
    if (!r.badDirections.empty()) text += " " + tr("%n direction(s) not understood.", nullptr, static_cast<int>(r.badDirections.size()));
    m_preview->setText(text);
}

}  // namespace lvd::app
