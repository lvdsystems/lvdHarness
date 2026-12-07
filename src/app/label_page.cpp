// SPDX-License-Identifier: Apache-2.0
#include "app/label_page.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDate>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFontMetricsF>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPainter>
#include <QPdfWriter>
#include <QPushButton>
#include <QSpinBox>
#include <QSplitter>
#include <QStackedWidget>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <filesystem>

#include "app/selection.h"
#include "app/icons.h"
#include "app/session.h"
#include "core/harness_io.h"
#include "label/barcode.h"
#include "layout/layout.h"
#include "lvd/version.h"
#include "table/table.h"

namespace lvd::app {

namespace {

QString qs(const std::string& s) {
    return QString::fromStdString(s);
}

// Barcode choices in combo order.
constexpr core::BarcodeKind kBarcodes[] = {core::BarcodeKind::None, core::BarcodeKind::Code128, core::BarcodeKind::QrCode,
                                           core::BarcodeKind::DataMatrix};
QString barcodeTitle(core::BarcodeKind k) {
    switch (k) {
        case core::BarcodeKind::None: return QObject::tr("None");
        case core::BarcodeKind::Code128: return QObject::tr("Code 128");
        case core::BarcodeKind::QrCode: return QObject::tr("QR code");
        case core::BarcodeKind::DataMatrix: return QObject::tr("Data Matrix");
    }
    return {};
}
QString kindTitle(label::Kind k) {
    switch (k) {
        case label::Kind::WireMarker: return QObject::tr("Wire marker");
        case label::Kind::ConnectorFlag: return QObject::tr("Connector flag");
        case label::Kind::Identification: return QObject::tr("Identification");
        case label::Kind::Custom: return QObject::tr("Custom");
    }
    return {};
}

// Templates hold real line breaks; cells show them as "\n".
QString toCell(const std::string& s) {
    return qs(s).replace('\n', QStringLiteral("\\n"));
}
std::string fromCell(const QString& s) {
    return QString(s).replace(QStringLiteral("\\n"), QStringLiteral("\n")).toStdString();
}

QString mm(double v) {
    return QLocale().toString(v, 'f', std::fabs(v - std::round(v)) < 1e-9 ? 0 : 1);
}

}  // namespace

// ---- painting ----------------------------------------------------------------------------------------------------

void paintLabel(QPainter& p, const QRectF& r, double k, const label::Instance& in) {
    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(QPen(QColor(0x90, 0x90, 0x90), 0.15 * k, Qt::DashLine));
    p.setBrush(Qt::white);
    p.drawRect(r);
    const double pad = 1.0 * k;
    QRectF text = r.adjusted(pad, pad, -pad, -pad);
    if (in.barcode != core::BarcodeKind::None) {
        auto sym = label::encode(in.barcode, in.barcodeData);
        p.setPen(Qt::NoPen);
        p.setBrush(Qt::black);
        if (!sym) {
            p.setPen(QColor(0xb9, 0x1c, 0x1c));
            QFont f("Arial");
            f.setPixelSize(std::max(1, static_cast<int>(1.8 * k)));
            p.setFont(f);
            p.drawText(text, Qt::AlignRight | Qt::AlignBottom, QObject::tr("barcode error"));
        } else if (sym->linear()) {
            // Bars in the lower half, the text above.
            const QRectF area(text.left(), text.center().y() + 0.3 * k, text.width(), text.bottom() - text.center().y() - 0.3 * k);
            const double m = area.width() / sym->width;
            for (int x = 0; x < sym->width; ++x)
                if (sym->dark(x, 0)) p.drawRect(QRectF(area.left() + x * m, area.top(), m, area.height()));
            text.setBottom(area.top() - 0.3 * k);
        } else {
            // Square symbol on the right, as high as the label allows.
            const double side = std::min(text.height(), text.width() * 0.5);
            const QRectF area(text.right() - side, text.center().y() - side / 2, side, side);
            const double m = side / std::max(sym->width, sym->height);
            for (int y = 0; y < sym->height; ++y)
                for (int x = 0; x < sym->width; ++x)
                    if (sym->dark(x, y)) p.drawRect(QRectF(area.left() + x * m, area.top() + y * m, m * 1.001, m * 1.001));
            text.setRight(area.left() - 1.0 * k);
        }
    }
    // Text: the largest size (max 4 mm) at which every line fits.
    const QStringList lines = qs(in.text).split('\n');
    QFont f("Arial");
    f.setBold(in.kind != label::Kind::Custom);
    double px = std::min(4.0 * k, text.height() / std::max<qsizetype>(1, lines.size()) / 1.2);
    for (; px > 0.8 * k; px *= 0.92) {
        f.setPixelSize(std::max(1, static_cast<int>(px)));
        const QFontMetricsF fm(f, p.device());
        double widest = 0;
        for (const QString& l : lines) widest = std::max(widest, fm.horizontalAdvance(l));
        if (widest <= text.width()) break;
    }
    f.setPixelSize(std::max(1, static_cast<int>(px)));
    p.setFont(f);
    p.setPen(Qt::black);
    p.drawText(text, Qt::AlignCenter, lines.join('\n'));
    p.restore();
}

core::Result<int> exportLabelSheetPdf(const std::vector<label::Instance>& labels, const QString& file, const QString& title) {
    if (labels.empty()) return core::fail(core::ErrorCode::NotFound, "there are no labels: enable a rule or add a label");
    constexpr double kRes = 600.0, k = kRes / 25.4, kMargin = 10.0, kGap = 3.0;
    QPdfWriter pdf(file);
    pdf.setResolution(static_cast<int>(kRes));
    pdf.setPageSize(QPageSize(QPageSize::A4));
    pdf.setPageOrientation(QPageLayout::Portrait);
    pdf.setPageMargins(QMarginsF(0, 0, 0, 0));
    pdf.setCreator(QStringLiteral("lvdHarness %1").arg(LVD_VERSION_FULL));
    pdf.setTitle(title);
    QPainter p;
    if (!p.begin(&pdf)) return core::fail(core::ErrorCode::Io, "cannot write the PDF file");
    const double W = 210.0, H = 297.0;
    int pages = 1;
    double x = kMargin, y = kMargin + 6, rowH = 0;
    auto heading = [&] {
        QFont f("Arial");
        f.setPixelSize(static_cast<int>(3 * k));
        p.setFont(f);
        p.setPen(Qt::black);
        p.drawText(QRectF(kMargin * k, (kMargin - 2) * k, (W - 2 * kMargin) * k, 6 * k), Qt::AlignLeft | Qt::AlignTop,
                   QObject::tr("%1 - labels at true size, sheet %2 (print at 100 %)").arg(title).arg(pages));
    };
    heading();
    for (const label::Instance& in : labels) {
        const double w = std::min(in.width, W - 2 * kMargin), h = std::min(in.height, H - 2 * kMargin - 6);
        if (x + w > W - kMargin + 1e-9) {  // next row
            x = kMargin;
            y += rowH + kGap;
            rowH = 0;
        }
        if (y + h > H - kMargin + 1e-9) {  // next sheet
            pdf.newPage();
            ++pages;
            heading();
            x = kMargin;
            y = kMargin + 6;
            rowH = 0;
        }
        paintLabel(p, QRectF(x * k, y * k, w * k, h * k), k, in);
        x += w + kGap;
        rowH = std::max(rowH, h);
    }
    p.end();
    return pages;
}

// ---- page --------------------------------------------------------------------------------------------------------

LabelsPage::LabelsPage(Session& session, Selection& selection, QWidget* parent)
    : QWidget(parent), m_session(session), m_selection(selection) {
    auto* layout = new QVBoxLayout(this);

    // Rules (LBL-01, LBL-02).
    auto* rules = new QGroupBox(tr("Label rules"), this);
    auto* grid = new QGridLayout(rules);
    const QStringList heads = {QString(), tr("Enabled"), tr("Text"), tr("Label stock"), tr("Offset (mm)"), tr("Barcode")};
    for (int c = 0; c < heads.size(); ++c) grid->addWidget(new QLabel("<b>" + heads[c] + "</b>", rules), 0, c);
    auto makeRow = [&](int row, const QString& title, const QString& offsetTip) {
        RuleRow r;
        grid->addWidget(new QLabel(title, rules), row, 0);
        r.enabled = new QCheckBox(rules);
        r.text = new QLineEdit(rules);
        r.text->setToolTip(tr("Fields: {wire} {signal} {color} {cable} {from} {to} {end} {other} {refdes} {part} {pn} {rev} "
                              "{title} {serial} {date} {cage}; \\n for a new line"));
        r.stock = new QLineEdit(rules);
        r.stock->setPlaceholderText(tr("part number (size from the library)"));
        r.offset = new QDoubleSpinBox(rules);
        r.offset->setRange(0, 10000);
        r.offset->setDecimals(0);
        r.offset->setSuffix(" mm");
        r.offset->setToolTip(offsetTip);
        r.barcode = new QComboBox(rules);
        for (core::BarcodeKind b : kBarcodes) r.barcode->addItem(barcodeTitle(b));
        grid->addWidget(r.enabled, row, 1);
        grid->addWidget(r.text, row, 2);
        grid->addWidget(r.stock, row, 3);
        grid->addWidget(r.offset, row, 4);
        grid->addWidget(r.barcode, row, 5);
        connect(r.enabled, &QCheckBox::toggled, this, &LabelsPage::applyRules);
        connect(r.text, &QLineEdit::editingFinished, this, &LabelsPage::applyRules);
        connect(r.stock, &QLineEdit::editingFinished, this, &LabelsPage::applyRules);
        connect(r.offset, &QDoubleSpinBox::editingFinished, this, &LabelsPage::applyRules);
        connect(r.barcode, &QComboBox::currentIndexChanged, this, &LabelsPage::applyRules);
        return r;
    };
    m_wire = makeRow(1, tr("Wire markers (each wire end)"), tr("Distance from the wire end along the bundle"));
    m_flag = makeRow(2, tr("Connector flags"), tr("Distance from the connector along its bundle"));
    grid->addWidget(new QLabel(tr("CAGE code:"), rules), 3, 0);
    m_cage = new QLineEdit(rules);
    m_cage->setMaxLength(16);
    grid->addWidget(m_cage, 3, 1, 1, 2);
    connect(m_cage, &QLineEdit::editingFinished, this, &LabelsPage::applyRules);
    grid->setColumnStretch(2, 3);
    grid->setColumnStretch(3, 1);
    layout->addWidget(rules);

    // Hand-placed labels.
    auto* bar = new QHBoxLayout;
    QToolButton* addId = iconButton(this, Icon::AddIdLabel, tr("Add Identification Label"),
                                    tr("Harness identification label (part number, revision, serial number, date, CAGE) on the selected segment"));
    QToolButton* addCustom = iconButton(this, Icon::AddLabel, tr("Add Label"));
    QToolButton* del = iconButton(this, Icon::Delete, tr("Delete"));
    for (QToolButton* b : {addId, addCustom, del}) bar->addWidget(b);
    bar->addStretch();
    bar->addWidget(new QLabel(tr("First serial:"), this));
    m_firstSerial = new QLineEdit(QStringLiteral("SN0001"), this);
    m_firstSerial->setMaximumWidth(120);
    bar->addWidget(m_firstSerial);
    bar->addWidget(new QLabel(tr("Quantity:"), this));
    m_quantity = new QSpinBox(this);
    m_quantity->setRange(1, 10000);
    bar->addWidget(m_quantity);
    QToolButton* csv = iconButton(this, Icon::PrinterData, tr("Printer Data..."),
                                  tr("CSV or XLSX for the label printer software: one row per label and serial number"));
    QToolButton* pdf = iconButton(this, Icon::LabelSheet, tr("Label Sheet PDF..."));
    bar->addWidget(csv);
    bar->addWidget(pdf);
    layout->addLayout(bar);

    auto* split = new QSplitter(Qt::Vertical, this);
    m_labels = new QTableWidget(split);
    m_labels->setColumnCount(8);
    m_labels->setHorizontalHeaderLabels({tr("Kind"), tr("Segment"), tr("Position (mm)"), tr("Text"), tr("Label stock"), tr("Barcode"),
                                         tr("Barcode data"), tr("Note")});
    m_labels->verticalHeader()->setVisible(false);
    m_labels->horizontalHeader()->setStretchLastSection(true);
    m_labels->setSelectionBehavior(QAbstractItemView::SelectRows);
    split->addWidget(m_labels);
    auto* lower = new QSplitter(Qt::Horizontal, split);
    m_instances = new QTableWidget(lower);
    m_instances->setColumnCount(7);
    m_instances->setHorizontalHeaderLabels({tr("Kind"), tr("Target"), tr("Text"), tr("Barcode"), tr("Label stock"), tr("Size (mm)"), tr("Position")});
    m_instances->verticalHeader()->setVisible(false);
    m_instances->horizontalHeader()->setStretchLastSection(true);
    m_instances->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_instances->setSelectionMode(QAbstractItemView::SingleSelection);
    m_instances->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_preview = new QLabel(lower);
    m_preview->setAlignment(Qt::AlignCenter);
    m_preview->setMinimumWidth(320);
    m_preview->setBackgroundRole(QPalette::Dark);
    m_preview->setAutoFillBackground(true);
    lower->addWidget(m_instances);
    lower->addWidget(m_preview);
    lower->setStretchFactor(0, 3);
    lower->setStretchFactor(1, 1);
    split->addWidget(lower);
    split->setSizes({180, 400});
    layout->addWidget(split, 1);

    connect(addId, &QPushButton::clicked, this, [this] { addLabel(core::LabelKind::Identification); });
    connect(addCustom, &QPushButton::clicked, this, [this] { addLabel(core::LabelKind::Custom); });
    connect(del, &QPushButton::clicked, this, &LabelsPage::deleteSelection);
    connect(m_instances, &QTableWidget::itemSelectionChanged, this, &LabelsPage::showPreview);
    connect(m_labels, &QTableWidget::itemChanged, this, [this](QTableWidgetItem* item) {
        if (m_filling) return;
        const core::Id id = item->data(Qt::UserRole).toString().toStdString();
        const int col = item->column();
        const QString text = item->text();
        QMetaObject::invokeMethod(this, [this, id, col, text] { editLabel(id, col, text); }, Qt::QueuedConnection);
    });
    connect(m_labels, &QTableWidget::itemSelectionChanged, this, [this] {
        if (m_filling) return;
        std::vector<core::Id> ids;
        for (const QModelIndex& i : m_labels->selectionModel()->selectedRows())
            ids.push_back(m_labels->item(i.row(), 0)->data(Qt::UserRole).toString().toStdString());
        if (!ids.empty()) m_selection.set(ids, m_labels);
    });
    connect(csv, &QPushButton::clicked, this, [this] {
        core::HarnessDocument* d = m_session.current();
        if (!d) return;
        const QString base = qs(d->harness().info.partNumber.empty() ? "labels" : d->harness().info.partNumber + "_labels");
        const QString file = QFileDialog::getSaveFileName(this, tr("Export Label Printer Data"), base + ".csv", tr("CSV (*.csv);;Excel (*.xlsx)"));
        if (file.isEmpty()) return;
        auto r = exportPrinterTable(file);
        emit message(r ? tr("Written to %1").arg(file) : tr("Export failed: %1").arg(qs(r.error().message)));
    });
    connect(pdf, &QPushButton::clicked, this, [this] {
        core::HarnessDocument* d = m_session.current();
        if (!d) return;
        auto list = instancesForExport();
        if (!list) {
            emit message(qs(list.error().message));
            return;
        }
        const QString base = qs(d->harness().info.partNumber.empty() ? "labels" : d->harness().info.partNumber + "_labels");
        const QString file = QFileDialog::getSaveFileName(this, tr("Export Label Sheet"), base + ".pdf", tr("PDF (*.pdf)"));
        if (file.isEmpty()) return;
        auto r = exportLabelSheetPdf(*list, file, qs(d->harness().info.partNumber + " " + d->harness().info.title));
        emit message(r ? tr("%n sheet(s) written to %1 (print at 100 %, no scaling)", nullptr, *r).arg(file)
                       : tr("Export failed: %1").arg(qs(r.error().message)));
    });
    // Refresh only while this is the current stage (also when the window is hidden, as in the tests).
    auto later = [this] {
        auto* stack = qobject_cast<QStackedWidget*>(parentWidget());
        if (stack ? stack->currentWidget() == this : isVisible()) QMetaObject::invokeMethod(this, &LabelsPage::refresh, Qt::QueuedConnection);
    };
    connect(&session, &Session::harnessChanged, this, later);
    connect(&session, &Session::currentChanged, this, later);
    connect(&session, &Session::libraryReloaded, this, later);
}

void LabelsPage::setSerials(const QString& first, int count) {
    m_firstSerial->setText(first);
    m_quantity->setValue(count);
}

void LabelsPage::refresh() {
    m_filling = true;
    m_labels->setRowCount(0);
    m_instances->setRowCount(0);
    m_current.clear();
    core::HarnessDocument* d = m_session.current();
    setEnabled(d != nullptr);
    if (!d) {
        m_filling = false;
        return;
    }
    const core::Harness& h = d->harness();
    auto fillRule = [&](const RuleRow& r, const core::LabelRule& rule) {
        r.enabled->setChecked(rule.enabled);
        r.text->setText(toCell(rule.text));
        r.stock->setText(qs(rule.stock.mpn));
        r.offset->setValue(rule.offset);
        r.barcode->setCurrentIndex(static_cast<int>(std::find(std::begin(kBarcodes), std::end(kBarcodes), rule.barcode) - std::begin(kBarcodes)));
    };
    fillRule(m_wire, h.labelRules.wireMarker);
    fillRule(m_flag, h.labelRules.connectorFlag);
    m_cage->setText(qs(h.labelRules.cage));

    m_labels->setRowCount(static_cast<int>(h.labels.size()));
    for (int r = 0; r < static_cast<int>(h.labels.size()); ++r) {
        const core::Label& l = h.labels[static_cast<std::size_t>(r)];
        const core::Segment* s = core::findById(h.segments, l.segment);
        auto cell = [&](const QString& t, bool editable) {
            auto* it = new QTableWidgetItem(t);
            it->setData(Qt::UserRole, qs(l.id));
            if (!editable) it->setFlags(it->flags() & ~Qt::ItemIsEditable);
            return it;
        };
        m_labels->setItem(r, 0, cell(l.kind == core::LabelKind::Identification ? tr("Identification") : tr("Custom"), false));
        m_labels->setItem(r, 1, cell(s ? qs(s->name) : QStringLiteral("?"), false));
        m_labels->setItem(r, 2, cell(mm(l.position), true));
        m_labels->setItem(r, 3, cell(toCell(l.text), true));
        m_labels->setItem(r, 4, cell(qs(l.stock.mpn), true));
        m_labels->setItem(r, 5, cell(l.barcode == core::BarcodeKind::None ? QString() : qs(std::string(core::toString(l.barcode))), true));
        m_labels->item(r, 5)->setToolTip(tr("none, code128, qr or datamatrix"));
        m_labels->setItem(r, 6, cell(toCell(l.barcodeData), true));
        m_labels->setItem(r, 7, cell(qs(l.notes), true));
    }
    m_labels->resizeColumnsToContents();

    m_current = label::derive(h, &m_session.library(), {m_firstSerial->text().trimmed().toStdString(), QDate::currentDate().toString(Qt::ISODate).toStdString()});
    m_instances->setRowCount(static_cast<int>(m_current.size()));
    for (int r = 0; r < static_cast<int>(m_current.size()); ++r) {
        const label::Instance& in = m_current[static_cast<std::size_t>(r)];
        const core::Segment* s = core::findById(h.segments, in.segment);
        QString pos = s ? tr("%1 at %2 mm").arg(qs(s->name), mm(in.position)) : tr("not placed");
        auto* text = new QTableWidgetItem(qs(in.text).replace('\n', " / "));
        if (!in.unknownFields.empty()) {
            QStringList u;
            for (const std::string& f : in.unknownFields) u << "{" + qs(f) + "}";
            text->setForeground(QColor(0xb4, 0x53, 0x09));
            text->setToolTip(tr("Unknown fields: %1").arg(u.join(", ")));
        }
        m_instances->setItem(r, 0, new QTableWidgetItem(kindTitle(in.kind)));
        m_instances->setItem(r, 1, new QTableWidgetItem(qs(in.target)));
        m_instances->setItem(r, 2, text);
        m_instances->setItem(r, 3, new QTableWidgetItem(in.barcode == core::BarcodeKind::None ? QString() : barcodeTitle(in.barcode)));
        m_instances->setItem(r, 4, new QTableWidgetItem(qs(in.stock.mpn)));
        m_instances->setItem(r, 5, new QTableWidgetItem(QStringLiteral("%1 x %2").arg(mm(in.width), mm(in.height))));
        m_instances->setItem(r, 6, new QTableWidgetItem(pos));
    }
    m_instances->resizeColumnsToContents();
    m_filling = false;
    if (!m_current.empty()) m_instances->selectRow(0);
    showPreview();
}

void LabelsPage::showPreview() {
    const int row = m_instances->currentRow();
    if (row < 0 || row >= static_cast<int>(m_current.size())) {
        m_preview->setPixmap({});
        m_preview->setText(tr("No label"));
        return;
    }
    const label::Instance& in = m_current[static_cast<std::size_t>(row)];
    const double k = std::min(280.0 / in.width, 160.0 / in.height);  // fit the preview box
    QImage img(static_cast<int>(in.width * k) + 2, static_cast<int>(in.height * k) + 2, QImage::Format_RGB32);
    img.fill(QColor(0x9a, 0xa3, 0xae));
    QPainter p(&img);
    paintLabel(p, QRectF(1, 1, in.width * k, in.height * k), k, in);
    p.end();
    m_preview->setPixmap(QPixmap::fromImage(img));
}

void LabelsPage::applyRules() {
    core::HarnessDocument* d = m_session.current();
    if (!d || m_filling) return;
    core::LabelSettings s = d->harness().labelRules;
    auto read = [&](const RuleRow& r, core::LabelRule& rule) {
        rule.enabled = r.enabled->isChecked();
        rule.text = fromCell(r.text->text());
        const std::string pn = r.stock->text().trimmed().toStdString();
        if (pn != rule.stock.mpn) {
            auto p = pn.empty() ? core::Result<lib::Part>(core::fail(core::ErrorCode::NotFound, "")) : m_session.library().find(pn);
            rule.stock = pn.empty() ? core::PartRef{} : core::PartRef(p ? lib::refOf(*p) : core::PartRef{std::string{}, pn});
        }
        rule.offset = r.offset->value();
        rule.barcode = kBarcodes[std::clamp(r.barcode->currentIndex(), 0, 3)];
    };
    read(m_wire, s.wireMarker);
    read(m_flag, s.connectorFlag);
    s.cage = m_cage->text().trimmed().toStdString();
    if (auto r = label::setRules(*d, s); !r) {
        emit message(qs(r.error().message));
        refresh();
    }
}

void LabelsPage::addLabel(core::LabelKind kind) {
    core::HarnessDocument* d = m_session.current();
    if (!d) return;
    const core::Harness& h = d->harness();
    core::Id seg;
    for (const core::Id& id : m_selection.ids())
        if (core::findById(h.segments, id)) seg = id;
    if (seg.empty() && !h.segments.empty()) seg = h.segments.front().id;
    if (seg.empty()) {
        emit message(tr("Labels are placed on segments: draw the topology in the Layout stage first."));
        return;
    }
    const core::Segment* s = core::findById(h.segments, seg);
    auto r = label::addLabel(*d, kind, seg, s->length / 2);
    if (!r) emit message(qs(r.error().message));
}

void LabelsPage::deleteSelection() {
    core::HarnessDocument* d = m_session.current();
    if (!d) return;
    std::vector<core::Id> ids;
    for (const core::Id& id : m_selection.ids())
        if (core::findById(d->harness().labels, id)) ids.push_back(id);
    if (ids.empty()) {
        emit message(tr("Select labels in the table first."));
        return;
    }
    m_selection.clear(nullptr);
    if (auto r = layout::removeTopologyObjects(*d, ids); !r) emit message(qs(r.error().message));
}

void LabelsPage::editLabel(const core::Id& id, int column, const QString& text) {
    core::HarnessDocument* d = m_session.current();
    if (!d) return;
    const core::Label* cur = core::findById(d->harness().labels, id);
    if (!cur) return;
    core::Label l = *cur;
    switch (column) {
        case 2: {
            bool ok = false;
            double v = QLocale().toDouble(text, &ok);
            if (!ok) v = QLocale::c().toDouble(text, &ok);
            if (!ok) {
                emit message(tr("Enter a length in millimetres."));
                refresh();
                return;
            }
            l.position = v;
            break;
        }
        case 3: l.text = fromCell(text); break;
        case 4: {
            const std::string pn = text.trimmed().toStdString();
            auto p = pn.empty() ? core::Result<lib::Part>(core::fail(core::ErrorCode::NotFound, "")) : m_session.library().find(pn);
            l.stock = pn.empty() ? core::PartRef{} : core::PartRef(p ? lib::refOf(*p) : core::PartRef{std::string{}, pn});
            break;
        }
        case 5: {
            const QString t = text.trimmed().toLower();
            bool found = t.isEmpty();
            if (found) l.barcode = core::BarcodeKind::None;
            for (core::BarcodeKind b : kBarcodes)
                if (t == qs(std::string(core::toString(b)))) {
                    l.barcode = b;
                    found = true;
                }
            if (!found) {
                emit message(tr("Barcode: none, code128, qr or datamatrix."));
                refresh();
                return;
            }
            break;
        }
        case 6: l.barcodeData = fromCell(text); break;
        case 7: l.notes = text.toStdString(); break;
        default: return;
    }
    if (auto r = label::updateLabel(*d, l); !r) {
        emit message(qs(r.error().message));
        refresh();
    }
}

core::Result<std::vector<label::Instance>> LabelsPage::instancesForExport() const {
    core::HarnessDocument* d = m_session.current();
    if (!d) return core::fail(core::ErrorCode::NotFound, "no harness open");
    auto serials = label::serialRange(m_firstSerial->text().trimmed().toStdString(), m_quantity->value());
    if (!serials) return std::unexpected(serials.error());
    const std::string date = QDate::currentDate().toString(Qt::ISODate).toStdString();
    std::vector<label::Instance> out;
    for (const std::string& s : *serials) {
        auto list = label::derive(d->harness(), &m_session.library(), {s, date});
        out.insert(out.end(), list.begin(), list.end());
    }
    if (out.empty()) return core::fail(core::ErrorCode::NotFound, "there are no labels: enable a rule or add a label");
    return out;
}

core::Result<void> LabelsPage::exportPrinterTable(const QString& file) const {
    core::HarnessDocument* d = m_session.current();
    if (!d) return core::fail(core::ErrorCode::NotFound, "no harness open");
    auto serials = label::serialRange(m_firstSerial->text().trimmed().toStdString(), m_quantity->value());
    if (!serials) return std::unexpected(serials.error());
    const table::Sheet s = label::printerSheet(d->harness(), &m_session.library(), *serials, QDate::currentDate().toString(Qt::ISODate).toStdString());
    if (file.endsWith(".xlsx", Qt::CaseInsensitive)) {
        auto x = table::toXlsx({s});
        if (!x) return std::unexpected(x.error());
        return table::writeBinaryFileAtomic(file.toStdString(), *x);
    }
    table::CsvOptions o;
    o.utf8Bom = true;  // label printer software on Windows guesses the code page otherwise
    return core::writeTextFileAtomic(std::filesystem::path(file.toStdWString()), table::toCsv(s, o));
}

}  // namespace lvd::app
