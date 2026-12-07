// SPDX-License-Identifier: Apache-2.0
#include "app/system_view.h"

#include <QDialogButtonBox>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPdfWriter>
#include <QPushButton>
#include <QSplitter>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <map>

#include "app/session.h"
#include "lvd/version.h"

namespace lvd::app {

namespace {

QString qs(const std::string& s) {
    return QString::fromStdString(s);
}

}  // namespace

// ---- units -------------------------------------------------------------------------------------------------------

UnitsDialog::UnitsDialog(Session& session, QWidget* parent) : QDialog(parent), m_session(session) {
    setWindowTitle(tr("Units"));
    resize(1040, 480);
    if (const core::Project* p = session.project()) m_units = p->units;
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(new QLabel(tr("Boxes, racks and LRUs of the system, with their fixed connectors. Harness connectors "
                                    "mate with them (connector properties, \"Mates with\")."),
                                 this));
    auto* split = new QSplitter(Qt::Horizontal, this);
    m_unitTable = new QTableWidget(0, 3, split);
    m_unitTable->setHorizontalHeaderLabels({tr("Unit"), tr("Name"), tr("Note")});
    m_connTable = new QTableWidget(0, 3, split);
    m_connTable->setHorizontalHeaderLabels({tr("Connector"), tr("Part number"), tr("Note")});
    m_pinTable = new QTableWidget(0, 2, split);
    m_pinTable->setHorizontalHeaderLabels({tr("Pin"), tr("Signal")});
    m_pinTable->setToolTip(tr("Signal the unit has on each pin; the mating check compares it with the harness (CHK-05)"));
    for (QTableWidget* t : {m_unitTable, m_connTable, m_pinTable}) {
        t->verticalHeader()->setVisible(false);
        t->horizontalHeader()->setStretchLastSection(true);
        t->setSelectionBehavior(QAbstractItemView::SelectRows);
        t->setSelectionMode(QAbstractItemView::SingleSelection);
        split->addWidget(t);
    }
    layout->addWidget(split, 1);
    auto* bar = new QHBoxLayout;
    auto* addUnitB = new QPushButton(tr("Add Unit"), this);
    auto* addConnB = new QPushButton(tr("Add Connector"), this);
    auto* remove = new QPushButton(tr("Remove"), this);
    for (QPushButton* b : {addUnitB, addConnB, remove}) bar->addWidget(b);
    bar->addStretch();
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    bar->addWidget(buttons);
    layout->addLayout(bar);
    connect(addUnitB, &QPushButton::clicked, this, &UnitsDialog::addUnit);
    connect(addConnB, &QPushButton::clicked, this, &UnitsDialog::addConnector);
    connect(remove, &QPushButton::clicked, this, &UnitsDialog::removeSelected);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_unitTable, &QTableWidget::itemChanged, this, [this] { readBack(); });
    connect(m_connTable, &QTableWidget::itemChanged, this, [this] { readBack(); });
    connect(m_pinTable, &QTableWidget::itemChanged, this, [this] { readPins(); });
    connect(m_connTable, &QTableWidget::currentCellChanged, this, [this](int row) {
        if (!m_filling) selectConnector(row);
    });
    connect(m_unitTable, &QTableWidget::currentCellChanged, this, [this](int row) {
        if (m_filling) return;
        m_unit = row;
        fillConnectors();
    });
    fillUnits();
    if (!m_units.empty()) m_unitTable->selectRow(0);
}

void UnitsDialog::fillUnits() {
    m_filling = true;
    m_unitTable->setRowCount(static_cast<int>(m_units.size()));
    for (int r = 0; r < static_cast<int>(m_units.size()); ++r) {
        const core::Unit& u = m_units[static_cast<std::size_t>(r)];
        m_unitTable->setItem(r, 0, new QTableWidgetItem(qs(u.refdes)));
        m_unitTable->setItem(r, 1, new QTableWidgetItem(qs(u.name)));
        m_unitTable->setItem(r, 2, new QTableWidgetItem(qs(u.notes)));
    }
    m_filling = false;
    if (m_unit >= static_cast<int>(m_units.size())) m_unit = static_cast<int>(m_units.size()) - 1;
    fillConnectors();
}

void UnitsDialog::fillConnectors() {
    m_filling = true;
    m_connTable->setRowCount(0);
    if (m_unit >= 0 && m_unit < static_cast<int>(m_units.size())) {
        const core::Unit& u = m_units[static_cast<std::size_t>(m_unit)];
        m_connTable->setRowCount(static_cast<int>(u.connectors.size()));
        for (int r = 0; r < static_cast<int>(u.connectors.size()); ++r) {
            const core::UnitConnector& c = u.connectors[static_cast<std::size_t>(r)];
            m_connTable->setItem(r, 0, new QTableWidgetItem(qs(c.refdes)));
            m_connTable->setItem(r, 1, new QTableWidgetItem(qs(c.part.mpn)));
            m_connTable->setItem(r, 2, new QTableWidgetItem(qs(c.notes)));
        }
    }
    m_filling = false;
    selectConnector(m_connTable->rowCount() > 0 ? std::clamp(m_conn, 0, m_connTable->rowCount() - 1) : -1);
}

void UnitsDialog::selectConnector(int row) {
    m_conn = row;
    fillPins();
}

void UnitsDialog::fillPins() {
    m_filling = true;
    m_pinTable->setRowCount(0);
    if (m_unit >= 0 && m_unit < static_cast<int>(m_units.size())) {
        const core::Unit& u = m_units[static_cast<std::size_t>(m_unit)];
        if (m_conn >= 0 && m_conn < static_cast<int>(u.connectors.size())) {
            const core::UnitConnector& c = u.connectors[static_cast<std::size_t>(m_conn)];
            // Cavities of the part, then pins listed but not in the part.
            std::vector<std::string> names;
            if (!c.part.empty())
                if (auto p = m_session.library().resolve(c.part); p && p->connector)
                    for (const lib::Cavity& k : p->connector->cavities) names.push_back(k.name);
            for (const core::UnitPin& pin : c.pins)
                if (std::find(names.begin(), names.end(), pin.cavity) == names.end()) names.push_back(pin.cavity);
            m_pinTable->setRowCount(static_cast<int>(names.size()) + 1);  // a free row to add a pin by hand
            for (int r = 0; r < static_cast<int>(names.size()); ++r) {
                const std::string& n = names[static_cast<std::size_t>(r)];
                std::string signal;
                for (const core::UnitPin& pin : c.pins)
                    if (pin.cavity == n) signal = pin.signal;
                m_pinTable->setItem(r, 0, new QTableWidgetItem(qs(n)));
                m_pinTable->setItem(r, 1, new QTableWidgetItem(qs(signal)));
            }
        }
    }
    m_filling = false;
}

void UnitsDialog::readPins() {
    if (m_filling || m_unit < 0 || m_unit >= static_cast<int>(m_units.size())) return;
    core::Unit& u = m_units[static_cast<std::size_t>(m_unit)];
    if (m_conn < 0 || m_conn >= static_cast<int>(u.connectors.size())) return;
    std::vector<core::UnitPin> pins;
    for (int r = 0; r < m_pinTable->rowCount(); ++r) {
        const QString cav = m_pinTable->item(r, 0) ? m_pinTable->item(r, 0)->text().trimmed() : QString();
        const QString sig = m_pinTable->item(r, 1) ? m_pinTable->item(r, 1)->text().trimmed() : QString();
        if (cav.isEmpty() || sig.isEmpty()) continue;
        if (std::any_of(pins.begin(), pins.end(), [&](const core::UnitPin& p) { return p.cavity == cav.toStdString(); })) continue;
        pins.push_back({cav.toStdString(), sig.toStdString()});
    }
    u.connectors[static_cast<std::size_t>(m_conn)].pins = std::move(pins);
    // Keep a free row at the end for the next pin typed by hand.
    const int last = m_pinTable->rowCount() - 1;
    if (last < 0 || (m_pinTable->item(last, 0) && !m_pinTable->item(last, 0)->text().isEmpty())) {
        m_filling = true;
        m_pinTable->setRowCount(m_pinTable->rowCount() + 1);
        m_filling = false;
    }
}

void UnitsDialog::readBack() {
    if (m_filling) return;
    auto text = [](QTableWidget* t, int r, int c) { return t->item(r, c) ? t->item(r, c)->text().trimmed().toStdString() : std::string{}; };
    for (int r = 0; r < m_unitTable->rowCount() && r < static_cast<int>(m_units.size()); ++r) {
        core::Unit& u = m_units[static_cast<std::size_t>(r)];
        u.refdes = text(m_unitTable, r, 0);
        u.name = text(m_unitTable, r, 1);
        u.notes = text(m_unitTable, r, 2);
    }
    if (m_unit < 0 || m_unit >= static_cast<int>(m_units.size())) return;
    core::Unit& u = m_units[static_cast<std::size_t>(m_unit)];
    for (int r = 0; r < m_connTable->rowCount() && r < static_cast<int>(u.connectors.size()); ++r) {
        core::UnitConnector& c = u.connectors[static_cast<std::size_t>(r)];
        c.refdes = text(m_connTable, r, 0);
        const std::string pn = text(m_connTable, r, 1);
        if (pn != c.part.mpn) {
            auto p = pn.empty() ? core::Result<lib::Part>(std::unexpected(core::Error{})) : m_session.library().find(pn);
            c.part = pn.empty() ? core::PartRef{} : core::PartRef(p ? lib::refOf(*p) : core::PartRef{std::string{}, pn});
        }
        c.notes = text(m_connTable, r, 2);
    }
}

void UnitsDialog::addUnit() {
    core::Unit u;
    u.refdes = "A" + std::to_string(m_units.size() + 1);
    m_units.push_back(std::move(u));
    m_unit = static_cast<int>(m_units.size()) - 1;
    fillUnits();
    m_unitTable->selectRow(m_unit);
}

void UnitsDialog::addConnector() {
    if (m_unit < 0 || m_unit >= static_cast<int>(m_units.size())) return;
    core::Unit& u = m_units[static_cast<std::size_t>(m_unit)];
    core::UnitConnector c;
    c.refdes = "J" + std::to_string(u.connectors.size() + 1);
    u.connectors.push_back(std::move(c));
    fillConnectors();
}

void UnitsDialog::removeSelected() {
    if (m_connTable->hasFocus() && m_connTable->currentRow() >= 0 && m_unit >= 0) {
        auto& list = m_units[static_cast<std::size_t>(m_unit)].connectors;
        list.erase(list.begin() + m_connTable->currentRow());
        fillConnectors();
        return;
    }
    const int r = m_unitTable->currentRow();
    if (r < 0 || r >= static_cast<int>(m_units.size())) return;
    m_units.erase(m_units.begin() + r);
    m_unit = std::min(r, static_cast<int>(m_units.size()) - 1);
    fillUnits();
}

// ---- system diagram ------------------------------------------------------------------------------------------------

void paintSystem(QPainter& p, const QRectF& area, const std::vector<checks::Connection>& connections) {
    constexpr double kRow = 7, kHead = 9, kGap = 8, kBoxW = 70, kSpan = 70;
    struct Box {
        std::string title;
        std::vector<std::string> rows;
        double y = 0;
    };
    std::vector<Box> units, harnesses;
    auto boxOf = [](std::vector<Box>& list, const std::string& title) -> Box& {
        for (Box& b : list)
            if (b.title == title) return b;
        list.push_back({title, {}, 0});
        return list.back();
    };
    struct Link {
        std::size_t unit, unitRow, harness, harnessRow;
        bool bad;
    };
    std::vector<Link> links;
    for (const checks::Connection& c : connections) {
        std::size_t ui = 0, ur = 0;
        if (!c.unit.empty()) {
            Box& u = boxOf(units, c.unit);
            ui = static_cast<std::size_t>(&u - units.data());
            const std::string row = c.unitConnector + "  " + c.unitPart;
            auto it = std::find(u.rows.begin(), u.rows.end(), row);
            if (it == u.rows.end()) it = u.rows.insert(u.rows.end(), row);
            ur = static_cast<std::size_t>(it - u.rows.begin());
        }
        if (c.harness.empty()) continue;
        Box& h = boxOf(harnesses, c.harness);
        const std::size_t hi = static_cast<std::size_t>(&h - harnesses.data());
        h.rows.push_back(c.connector + "  " + c.connectorPart);
        if (!c.unit.empty()) links.push_back({ui, ur, hi, h.rows.size() - 1, !c.problems.empty()});
    }
    auto stack = [&](std::vector<Box>& list) {
        double y = 0;
        for (Box& b : list) {
            b.y = y;
            y += kHead + kRow * static_cast<double>(std::max<std::size_t>(b.rows.size(), 1)) + kGap;
        }
        return y;
    };
    const double H = std::max(stack(units), stack(harnesses)), W = 2 * kBoxW + kSpan;
    if (H <= 0) return;
    const double s = std::min(area.width() / W, area.height() / H);
    p.save();
    p.translate(area.left() + (area.width() - W * s) / 2, area.top());
    p.scale(s, s);
    p.setRenderHint(QPainter::Antialiasing, true);
    QFont f("Arial");
    const double fontPx = 3.6;
    auto setFont = [&](bool bold) {
        // Text is drawn unscaled, at the device size of a 3.6-unit font, so that small scales stay legible.
        QFont g = f;
        g.setPixelSize(std::max(1, static_cast<int>(fontPx * s)));
        g.setBold(bold);
        p.save();
        p.scale(1 / s, 1 / s);
        return g;
    };
    auto drawBox = [&](const Box& b, double x) {
        const double h = kHead + kRow * static_cast<double>(std::max<std::size_t>(b.rows.size(), 1));
        p.setPen(QPen(QColor(0x1c, 0x24, 0x30), 0.3));
        p.setBrush(QColor(0xf6, 0xf7, 0xf9));
        p.drawRect(QRectF(x, b.y, kBoxW, kHead));
        p.setBrush(Qt::white);
        p.drawRect(QRectF(x, b.y + kHead, kBoxW, h - kHead));
        QFont g = setFont(true);
        p.setFont(g);
        p.drawText(QRectF((x + 2) * s, b.y * s, (kBoxW - 4) * s, kHead * s), Qt::AlignVCenter | Qt::AlignLeft, qs(b.title));
        g.setBold(false);
        p.setFont(g);
        for (std::size_t i = 0; i < b.rows.size(); ++i)
            p.drawText(QRectF((x + 2) * s, (b.y + kHead + kRow * static_cast<double>(i)) * s, (kBoxW - 4) * s, kRow * s),
                       Qt::AlignVCenter | Qt::AlignLeft, qs(b.rows[i]));
        p.restore();
    };
    for (const Box& b : units) drawBox(b, 0);
    for (const Box& b : harnesses) drawBox(b, kBoxW + kSpan);
    for (const Link& l : links) {
        const double y1 = units[l.unit].y + kHead + kRow * (static_cast<double>(l.unitRow) + 0.5);
        const double y2 = harnesses[l.harness].y + kHead + kRow * (static_cast<double>(l.harnessRow) + 0.5);
        p.setPen(QPen(l.bad ? QColor(0xb9, 0x1c, 0x1c) : QColor(0x1f, 0x6f, 0xeb), l.bad ? 0.8 : 0.5));
        QPainterPath path(QPointF(kBoxW, y1));
        path.cubicTo(QPointF(kBoxW + kSpan / 2, y1), QPointF(kBoxW + kSpan / 2, y2), QPointF(kBoxW + kSpan, y2));
        p.setBrush(Qt::NoBrush);
        p.drawPath(path);
    }
    p.restore();
}

namespace {

class SystemDiagram final : public QWidget {
public:
    SystemDiagram(const std::vector<checks::Connection>& c, QWidget* parent) : QWidget(parent), m_c(c) { setMinimumHeight(220); }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.fillRect(rect(), Qt::white);
        paintSystem(p, QRectF(rect()).adjusted(10, 10, -10, -10), m_c);
    }

private:
    const std::vector<checks::Connection>& m_c;
};

}  // namespace

SystemViewDialog::SystemViewDialog(Session& session, QWidget* parent) : QDialog(parent), m_session(session) {
    setWindowTitle(tr("System View"));
    resize(980, 720);
    std::vector<std::pair<std::string, const core::Harness*>> hs;
    for (int i = 0; i < session.harnessCount(); ++i) {
        const core::Harness& h = session.harness(i)->harness();
        hs.emplace_back(h.info.partNumber.empty() ? session.harnessFile(i).stem().string() : h.info.partNumber, &h);
    }
    if (const core::Project* p = session.project()) m_connections = checks::systemConnections(*p, hs, session.library());
    auto* layout = new QVBoxLayout(this);
    auto* split = new QSplitter(Qt::Vertical, this);
    split->addWidget(new SystemDiagram(m_connections, split));
    m_table = new QTableWidget(static_cast<int>(m_connections.size()), 7, split);
    m_table->setHorizontalHeaderLabels({tr("Unit"), tr("Connector"), tr("Part number"), tr("Harness"), tr("Harness connector"),
                                        tr("Part number"), tr("Status")});
    m_table->verticalHeader()->setVisible(false);
    m_table->horizontalHeader()->setStretchLastSection(true);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    for (int r = 0; r < static_cast<int>(m_connections.size()); ++r) {
        const checks::Connection& c = m_connections[static_cast<std::size_t>(r)];
        const QString status = c.harness.empty() ? tr("nothing plugged in")
                               : c.problems.empty() ? tr("OK")
                                                    : [&] {
                                                          QStringList l;
                                                          for (const std::string& x : c.problems) l << qs(x);
                                                          return l.join("; ");
                                                      }();
        const QString cells[] = {qs(c.unit), qs(c.unitConnector), qs(c.unitPart), qs(c.harness), qs(c.connector), qs(c.connectorPart), status};
        for (int col = 0; col < 7; ++col) {
            auto* it = new QTableWidgetItem(cells[col]);
            if (col == 6 && !c.problems.empty()) it->setForeground(QColor(0xb9, 0x1c, 0x1c));
            m_table->setItem(r, col, it);
        }
    }
    m_table->resizeColumnsToContents();
    split->addWidget(m_table);
    split->setSizes({440, 240});
    layout->addWidget(split, 1);
    auto* bar = new QHBoxLayout;
    if (!session.project()) bar->addWidget(new QLabel(tr("Open a project to see its units."), this));
    bar->addStretch();
    auto* pdf = new QPushButton(tr("Export PDF..."), this);
    auto* close = new QPushButton(tr("Close"), this);
    bar->addWidget(pdf);
    bar->addWidget(close);
    layout->addLayout(bar);
    connect(pdf, &QPushButton::clicked, this, &SystemViewDialog::exportPdf);
    connect(close, &QPushButton::clicked, this, &QDialog::accept);
}

void SystemViewDialog::exportPdf() {
    const QString file = QFileDialog::getSaveFileName(this, tr("Export System View"), "system.pdf", tr("PDF (*.pdf)"));
    if (file.isEmpty()) return;
    QPdfWriter pdf(file);
    pdf.setResolution(600);
    pdf.setPageSize(QPageSize(QPageSize::A3));
    pdf.setPageOrientation(QPageLayout::Landscape);
    pdf.setCreator(QStringLiteral("lvdHarness %1").arg(LVD_VERSION_FULL));
    QPainter p(&pdf);
    const double k = 600.0 / 25.4;
    paintSystem(p, QRectF(15 * k, 15 * k, (420 - 30) * k, (297 - 30) * k), m_connections);
    p.end();
}

}  // namespace lvd::app
