// SPDX-License-Identifier: Apache-2.0
#include "app/output_pages.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLocale>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <filesystem>
#include <set>

#include "app/icons.h"
#include "app/session.h"
#include "app/units.h"
#include "bom/bom.h"
#include "core/harness_io.h"
#include "core/naming.h"
#include "table/table.h"

namespace lvd::app {

namespace {
QString qs(const std::string& s) {
    return QString::fromStdString(s);
}
}  // namespace

// ---- BOM -----------------------------------------------------------------------------------------------------

BomPage::BomPage(Session& session, QWidget* parent) : QWidget(parent), m_session(session) {
    auto* layout = new QVBoxLayout(this);
    auto* bar = new QHBoxLayout;
    m_scope = new QComboBox(this);
    m_scope->addItem(tr("This harness"));
    m_scope->addItem(tr("Whole project (per harness)"));
    bar->addWidget(m_scope);
    bar->addWidget(new QLabel(tr("Template:"), this));
    m_template = new QComboBox(this);
    m_template->setToolTip(tr("Columns, grouping and sorting. Add templates as JSON files in bom_templates/ of the company library."));
    bar->addWidget(m_template);
    bar->addWidget(new QLabel(tr("Scrap allowance on lengths:"), this));
    m_scrap = new QDoubleSpinBox(this);
    m_scrap->setRange(0, 100);
    m_scrap->setSuffix(" %");
    m_scrap->setDecimals(1);
    m_scrap->setValue(QSettings().value("bom/scrapPercent", 5.0).toDouble());
    bar->addWidget(m_scrap);
    bar->addStretch();
    QToolButton* csv = iconButton(this, Icon::ExportCsv, tr("Export CSV..."));
    QToolButton* xlsx = iconButton(this, Icon::ExportExcel, tr("Export Excel..."));
    QToolButton* json = iconButton(this, Icon::ExportJson, tr("Export JSON..."));
    bar->addWidget(csv);
    bar->addWidget(xlsx);
    bar->addWidget(json);
    layout->addLayout(bar);
    m_table = new QTableWidget(this);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->verticalHeader()->setVisible(false);
    m_table->horizontalHeader()->setStretchLastSection(true);
    m_table->setAlternatingRowColors(true);
    layout->addWidget(m_table, 1);
    m_warnings = new QLabel(this);
    m_warnings->setWordWrap(true);
    m_warnings->setStyleSheet("color: #b45309");
    layout->addWidget(m_warnings);
    loadTemplates();

    connect(m_scrap, &QDoubleSpinBox::valueChanged, this, [this](double v) {
        QSettings().setValue("bom/scrapPercent", v);
        refresh();
    });
    connect(m_template, &QComboBox::currentIndexChanged, this, [this] {
        QSettings().setValue("bom/template", m_template->currentText());
        refresh();
    });
    connect(m_scope, &QComboBox::currentIndexChanged, this, &BomPage::refresh);
    connect(csv, &QPushButton::clicked, this, [this] { exportTo(false); });
    connect(xlsx, &QPushButton::clicked, this, [this] { exportTo(true); });
    connect(json, &QPushButton::clicked, this, [this] {
        core::HarnessDocument* d = m_session.current();
        if (!d) return;
        const QString base = qs(d->harness().info.partNumber.empty() ? "bom" : d->harness().info.partNumber + "_bom");
        const QString file = QFileDialog::getSaveFileName(this, tr("Export BOM"), base + ".json", tr("JSON (*.json)"));
        if (file.isEmpty()) return;
        auto r = exportFile(file);
        emit message(r ? tr("BOM written to %1").arg(file) : tr("Export failed: %1").arg(qs(r.error().message)));
    });
    auto later = [this] {
        m_dirty = true;
        if (isVisible()) refresh();
    };
    connect(&session, &Session::harnessChanged, this, later);
    connect(&session, &Session::currentChanged, this, later);
    connect(&session, &Session::sessionChanged, this, [this] {
        loadTemplates();
        m_dirty = true;
    });
    connect(&session, &Session::libraryReloaded, this, [this] {
        loadTemplates();
        m_dirty = true;
        if (isVisible()) refresh();
    });
}

void BomPage::loadTemplates() {
    const QString keep = m_template->count() ? m_template->currentText() : QSettings().value("bom/template", "engineering").toString();
    m_templates = bom::builtinTemplates();
    QStringList problems;
    std::vector<std::string> libs = m_session.project() ? m_session.project()->libraries : std::vector<std::string>{};
    for (const lib::LibraryRoot& root : lib::standardRoots(m_session.companyLibrary().toStdWString(), m_session.projectFile(), libs)) {
        const std::filesystem::path dir = root.dir / "bom_templates";
        std::error_code ec;
        if (!std::filesystem::is_directory(dir, ec)) continue;
        std::vector<std::filesystem::path> files;
        for (const auto& e : std::filesystem::directory_iterator(dir, ec))
            if (e.path().extension() == ".json") files.push_back(e.path());
        std::sort(files.begin(), files.end());
        for (const std::filesystem::path& f : files) {
            auto text = core::readTextFile(f, 1 << 20);
            auto t = text ? bom::templateFromJson(*text) : core::Result<bom::Template>(std::unexpected(text.error()));
            if (!t) {
                problems << QString::fromStdWString(f.filename().wstring()) + ": " + qs(t.error().message);
                continue;
            }
            // A template with the name of an earlier one replaces it (company over built-in, project over company).
            auto same = std::find_if(m_templates.begin(), m_templates.end(), [&](const bom::Template& x) { return x.name == t->name; });
            if (same != m_templates.end()) *same = std::move(*t);
            else m_templates.push_back(std::move(*t));
        }
    }
    const QSignalBlocker block(m_template);
    m_template->clear();
    for (const bom::Template& t : m_templates) m_template->addItem(qs(t.name));
    m_template->setCurrentIndex(std::max(0, m_template->findText(keep)));
    if (!problems.isEmpty()) emit message(tr("BOM templates not loaded: %1").arg(problems.join("; ")));
}

bool BomPage::selectTemplate(const QString& name) {
    const int i = m_template->findText(name);
    if (i < 0) return false;
    m_template->setCurrentIndex(i);
    refresh();
    return true;
}

void BomPage::setProjectScope(bool project) {
    m_scope->setCurrentIndex(project ? 1 : 0);
    refresh();
}

int BomPage::lineCount() const {
    return m_lines;  // BOM lines, without the category heading rows
}

bom::Options BomPage::options() const {
    bom::Options o;
    o.scrapPercent = m_scrap->value();
    o.feet = DisplayUnits::of(m_session).inches;  // PRJ-10
    return o;
}

table::Sheet BomPage::currentSheet() const {
    core::HarnessDocument* d = m_session.current();
    if (!d) return {};
    if (m_scope->currentIndex() == 1) {
        std::vector<std::pair<std::string, bom::Bom>> all;
        Session& s = m_session;
        for (int i = 0; i < s.harnessCount(); ++i) {
            const core::Harness& h = s.harness(i)->harness();
            const std::string name = h.info.partNumber.empty() ? s.harnessFile(i).stem().string() : h.info.partNumber;
            all.emplace_back(name, bom::derive(h, s.library(), options()));
        }
        return bom::projectSheet(all);
    }
    const int t = std::clamp(m_template->currentIndex(), 0, static_cast<int>(m_templates.size()) - 1);
    return bom::toSheet(bom::derive(d->harness(), m_session.library(), options()), m_templates[static_cast<std::size_t>(t)]);
}

void BomPage::refresh() {
    m_dirty = false;
    core::HarnessDocument* d = m_session.current();
    m_table->clear();
    m_table->setRowCount(0);
    m_template->setEnabled(m_scope->currentIndex() == 0);
    if (!d) {
        m_lines = 0;
        emit linesChanged(0);
        return;
    }
    const bom::Bom b = bom::derive(d->harness(), m_session.library(), options());
    const table::Sheet s = currentSheet();
    m_table->setColumnCount(static_cast<int>(s.headers.size()));
    QStringList headers;
    for (const std::string& h : s.headers) headers << qs(h);
    m_table->setHorizontalHeaderLabels(headers);
    m_table->setRowCount(static_cast<int>(s.rows.size()));
    std::set<std::string> missing;
    for (const bom::Line& l : b.lines)
        if (!l.inLibrary) missing.insert(l.mpn);
    int lines = 0;
    for (int r = 0; r < static_cast<int>(s.rows.size()); ++r) {
        const auto& row = s.rows[static_cast<std::size_t>(r)];
        int filled = 0;
        for (const table::Cell& c : row) filled += c.kind != table::Cell::Kind::Empty;
        const bool heading = filled == 1 && row[0].kind == table::Cell::Kind::Text && s.headers.size() > 1;  // category row
        if (!heading) ++lines;
        for (int c = 0; c < static_cast<int>(s.headers.size()) && c < static_cast<int>(row.size()); ++c) {
            const table::Cell& cell = row[static_cast<std::size_t>(c)];
            QString text = cell.kind == table::Cell::Kind::Number
                               ? QLocale().toString(cell.number, 'f', cell.decimals >= 0 ? cell.decimals : 0)
                               : qs(cell.text);
            auto* item = new QTableWidgetItem(text);
            if (cell.kind == table::Cell::Kind::Number) item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
            if (heading) {
                QFont f = item->font();
                f.setBold(true);
                item->setFont(f);
            }
            if (cell.kind == table::Cell::Kind::Text && missing.contains(cell.text)) item->setForeground(QColor(0xb4, 0x53, 0x09));
            m_table->setItem(r, c, item);
        }
    }
    m_table->resizeColumnsToContents();
    QStringList warn;
    for (const std::string& w : b.warnings) warn << qs(w);
    for (const std::string& pn : missing) warn << tr("%1 is not in the library (no description).").arg(qs(pn));
    m_warnings->setText(warn.join("\n"));
    m_lines = lines;
    emit linesChanged(lines);
}

core::Result<void> BomPage::exportFile(const QString& file) const {
    core::HarnessDocument* d = m_session.current();
    if (!d) return core::fail(core::ErrorCode::NotFound, "no harness open");
    const std::filesystem::path path(file.toStdWString());
    if (file.endsWith(".json", Qt::CaseInsensitive)) {
        const bom::Bom b = bom::derive(d->harness(), m_session.library(), options());
        return core::writeTextFileAtomic(path, bom::toJson(b, d->harness().info.partNumber));
    }
    const table::Sheet s = currentSheet();
    if (file.endsWith(".xlsx", Qt::CaseInsensitive)) {
        table::XlsxOptions xo;
        xo.title = d->harness().info.title;
        auto bytes = table::toXlsx({s}, xo);
        if (!bytes) return std::unexpected(bytes.error());
        return table::writeBinaryFileAtomic(file.toStdString(), *bytes);
    }
    return core::writeTextFileAtomic(path, table::toCsv(s));
}

void BomPage::exportTo(bool xlsx) {
    core::HarnessDocument* d = m_session.current();
    if (!d) return;
    const QString filter = xlsx ? tr("Excel workbook (*.xlsx)") : tr("CSV (*.csv)");
    const QString base = qs(d->harness().info.partNumber.empty() ? "bom" : d->harness().info.partNumber + "_bom");
    const QString file = QFileDialog::getSaveFileName(this, tr("Export BOM"), base + (xlsx ? ".xlsx" : ".csv"), filter);
    if (file.isEmpty()) return;
    auto r = exportFile(file);
    emit message(r ? tr("BOM written to %1").arg(file) : tr("Export failed: %1").arg(qs(r.error().message)));
}
// ---- import dialog -------------------------------------------------------------------------------------------

ImportWireListDialog::ImportWireListDialog(Session& session, std::vector<std::vector<std::string>> rows, QWidget* parent)
    : QDialog(parent), m_session(session), m_rows(std::move(rows)) {
    setWindowTitle(tr("Import Wire List"));
    resize(720, 560);
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(new QLabel(tr("Choose which file column holds each field. Wires are matched by name: existing "
                                    "wires are updated, new names are added."),
                                 this));
    auto* form = new QFormLayout;
    const std::vector<std::string>& header = m_rows.empty() ? std::vector<std::string>{} : m_rows.front();
    const exchange::ColumnMap guess = exchange::guessColumns(header);
    const QStringList labels = {tr("Wire name"), tr("From"), tr("To"), tr("Part number"), tr("Colour"), tr("Length"), tr("Signal"), tr("Notes")};
    const int guessed[] = {guess.name, guess.from, guess.to, guess.part, guess.color, guess.length, guess.signal, guess.notes};
    for (int i = 0; i < labels.size(); ++i) {
        auto* combo = new QComboBox(this);
        combo->addItem(tr("(not imported)"), -1);
        for (int c = 0; c < static_cast<int>(header.size()); ++c)
            combo->addItem(QString("%1: %2").arg(QChar('A' + (c % 26))).arg(qs(header[static_cast<std::size_t>(c)])), c);
        combo->setCurrentIndex(guessed[i] + 1);
        connect(combo, &QComboBox::currentIndexChanged, this, &ImportWireListDialog::replan);
        form->addRow(labels[i] + ":", combo);
        m_combos.push_back(combo);
    }
    m_unit = new QComboBox(this);
    m_unit->addItem(tr("millimetres"), 1.0);
    m_unit->addItem(tr("centimetres"), 10.0);
    m_unit->addItem(tr("metres"), 1000.0);
    m_unit->addItem(tr("inches"), 25.4);
    connect(m_unit, &QComboBox::currentIndexChanged, this, &ImportWireListDialog::replan);
    form->addRow(tr("Lengths in:"), m_unit);
    m_create = new QCheckBox(tr("Create connectors that do not exist yet"), this);
    m_create->setChecked(true);
    connect(m_create, &QCheckBox::toggled, this, &ImportWireListDialog::replan);
    form->addRow(QString(), m_create);
    layout->addLayout(form);
    m_preview = new QPlainTextEdit(this);
    m_preview->setReadOnly(true);
    layout->addWidget(m_preview, 1);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    m_apply = buttons->addButton(tr("Apply"), QDialogButtonBox::AcceptRole);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
    replan();
}

void ImportWireListDialog::replan() {
    core::HarnessDocument* d = m_session.current();
    if (!d) return;
    exchange::ColumnMap m;
    int* fields[] = {&m.name, &m.from, &m.to, &m.part, &m.color, &m.length, &m.signal, &m.notes};
    for (std::size_t i = 0; i < m_combos.size(); ++i) *fields[i] = m_combos[i]->currentData().toInt();
    exchange::ImportOptions o;
    o.createConnectors = m_create->isChecked();
    o.lengthFactor = m_unit->currentData().toDouble();
    std::vector<std::vector<std::string>> dataRows(m_rows.size() > 1 ? m_rows.begin() + 1 : m_rows.end(), m_rows.end());
    m_plan = exchange::planImport(d->harness(), dataRows, m, &m_session.library(), o);
    const core::Harness& h = d->harness();
    QString t = tr("%1 wire(s) to add, %2 to change, %3 unchanged, %4 connector(s) to create, %5 row(s) rejected\n\n")
                    .arg(m_plan.added.size()).arg(m_plan.changed.size()).arg(m_plan.unchanged).arg(m_plan.newConnectors.size()).arg(m_plan.errors.size());
    for (const exchange::RowError& e : m_plan.errors) t += tr("Row %1: %2\n").arg(e.row).arg(qs(e.message));
    for (const core::Connector& c : m_plan.newConnectors) t += tr("New connector %1\n").arg(qs(c.refdes));
    core::Harness preview = h;  // endpoint names of new connectors
    for (const core::Connector& c : m_plan.newConnectors) preview.connectors.push_back(c);
    for (const core::Wire& w : m_plan.added)
        t += tr("+ %1  %2 -> %3\n").arg(qs(w.name), qs(core::endpointText(preview, w.from)), qs(core::endpointText(preview, w.to)));
    for (const auto& [before, after] : m_plan.changed)
        t += tr("~ %1  %2 -> %3\n").arg(qs(after.name), qs(core::endpointText(preview, after.from)), qs(core::endpointText(preview, after.to)));
    m_preview->setPlainText(t);
    m_apply->setEnabled(!m_plan.empty());
}

}  // namespace lvd::app
