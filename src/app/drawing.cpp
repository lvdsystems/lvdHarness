// SPDX-License-Identifier: Apache-2.0
#include "app/drawing.h"

#include <QComboBox>
#include <QDate>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontMetricsF>
#include <QGraphicsPixmapItem>
#include <QGraphicsRectItem>
#include <QGraphicsScene>
#include <QGraphicsSceneMouseEvent>
#include <QGraphicsView>
#include <QHBoxLayout>
#include <QImage>
#include <QLabel>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QPdfWriter>
#include <QRegularExpression>
#include <QPrintDialog>
#include <QPrinter>
#include <QPushButton>
#include <QScrollArea>
#include <QSettings>
#include <QSvgGenerator>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <map>

#include "app/dxf_device.h"
#include "app/icons.h"
#include "app/units.h"
#include "app/library_dock.h"
#include "app/netlist_scene.h"
#include "app/session.h"
#include "core/harness_io.h"
#include "core/ops.h"
#include "exchange/production.h"
#include "exchange/wirelist.h"
#include "label/label.h"
#include "layout/layout.h"
#include "lvd/version.h"

namespace lvd::app {

namespace {

constexpr double kMargin = 10.0;      // frame inset, mm
constexpr double kTitleH = 32.0;      // title block height, mm
constexpr double kTitleW = 170.0;     // title block width, mm
constexpr double kRowH = 6.0;         // table row height, mm
constexpr double kBlockTitleH = 7.0;  // pin-out table title, mm
constexpr double kPdfPxPerMm = 40.0;  // 1016 dpi
constexpr double kDxfUnitsPerMm = 10.0;
constexpr double kPi = 3.14159265358979;
constexpr double kFace = 26.0;  // face view box on the assembly sheet, mm

QString qs(const std::string& s) {
    return QString::fromStdString(s);
}

QSizeF landscapeMm(const QPageSize& size) {
    const QSizeF s = size.size(QPageSize::Millimeter);
    return {std::max(s.width(), s.height()), std::min(s.width(), s.height())};
}

// Body area of a sheet: inside the frame, below the heading, above the title block.
struct Body {
    double x, y, width, bottom;
};
Body bodyOf(const QSizeF& mm, double titleH = kTitleH) {
    return {kMargin + 5, kMargin + 14, mm.width() - 2 * kMargin - 10, mm.height() - kMargin - titleH - 3};
}

// Painter helper in sheet millimetres.
struct Pen {
    QPainter& p;
    double k;
    QRectF R(double x, double y, double w, double h) const { return QRectF(x * k, y * k, w * k, h * k); }
    QPointF P(double x, double y) const { return QPointF(x * k, y * k); }
    void font(double pt, bool bold = false) const {
        QFont f("Arial");
        // Size in device pixels: pt -> mm -> px, so text size does not depend on the device DPI.
        f.setPixelSize(std::max(1, static_cast<int>(std::lround(pt * 25.4 / 72.0 * k))));
        f.setBold(bold);
        p.setFont(f);
    }
    void stroke(QColor c, double widthMm, Qt::PenStyle style = Qt::SolidLine) const {
        p.setPen(QPen(c, widthMm * k, style, Qt::RoundCap, Qt::RoundJoin));
    }
};

const QColor kInk(0x10, 0x10, 0x10);

// Column widths from the content: header and cell lengths, clamped.
std::vector<double> weightsFor(const table::Sheet& s) {
    std::vector<double> w(s.headers.size(), 3.0);
    for (std::size_t c = 0; c < s.headers.size(); ++c) w[c] = std::max(w[c], static_cast<double>(s.headers[c].size()) * 0.8);
    for (std::size_t r = 0; r < s.rows.size() && r < 500; ++r)
        for (std::size_t c = 0; c < s.rows[r].size() && c < w.size(); ++c) w[c] = std::max(w[c], static_cast<double>(s.rows[r][c].display().size()));
    for (double& x : w) x = std::min(x, 40.0) + 1.5;
    return w;
}

std::vector<bool> numericColumns(const table::Sheet& s) {
    std::vector<bool> n(s.headers.size(), false);
    for (std::size_t c = 0; c < n.size(); ++c) {
        bool any = false, all = true;
        for (const auto& row : s.rows)
            if (c < row.size() && row[c].kind != table::Cell::Kind::Empty) {
                any = true;
                all = all && row[c].kind == table::Cell::Kind::Number;
            }
        n[c] = any && all;
    }
    return n;
}

// Header row plus rows [first, first + count). Returns the y below the last row.
double paintTable(const Pen& d, const table::Sheet& s, int first, int count, double x0, double y, double width, double fontPt = 8) {
    const std::vector<double> weights = weightsFor(s);
    const std::vector<bool> numeric = numericColumns(s);
    double total = 0;
    for (double w : weights) total += w;
    auto row = [&](const std::vector<QString>& cells, bool header) {
        double x = x0;
        if (header) d.p.fillRect(d.R(x0, y, width, kRowH), QColor(0xe8, 0xec, 0xf2));
        d.font(header ? fontPt - 0.5 : fontPt, header);
        d.p.setPen(kInk);
        for (std::size_t c = 0; c < weights.size(); ++c) {
            const double w = weights[c] / total * width;
            const bool right = !header && numeric[c];
            d.p.drawText(d.R(x + 1.2, y, w - 2.4, kRowH), (right ? Qt::AlignRight : Qt::AlignLeft) | Qt::AlignVCenter,
                         c < cells.size() ? cells[c] : QString());
            x += w;
        }
        d.stroke(QColor(0xb0, 0xb0, 0xb0), 0.2);
        d.p.drawLine(d.P(x0, y + kRowH), d.P(x0 + width, y + kRowH));
        y += kRowH;
    };
    std::vector<QString> head;
    for (const std::string& h : s.headers) head.push_back(qs(h));
    row(head, true);
    for (int r = first; r < first + count && r < static_cast<int>(s.rows.size()); ++r) {
        std::vector<QString> cells;
        for (const table::Cell& c : s.rows[static_cast<std::size_t>(r)]) cells.push_back(qs(c.display()));
        row(cells, false);
    }
    return y;
}

QString headingOf(SheetKind k) {
    switch (k) {
        case SheetKind::Diagram: return QObject::tr("WIRING DIAGRAM");
        case SheetKind::WireList: return QObject::tr("WIRE LIST");
        case SheetKind::Assembly: return QObject::tr("ASSEMBLY DRAWING");
        case SheetKind::CutList: return QObject::tr("CUT LIST");
        case SheetKind::Pinout: return QObject::tr("PIN-OUT TABLES");
    }
    return {};
}

}  // namespace

// ---- plan ----------------------------------------------------------------------------------------------------

DrawingSet::Plan DrawingSet::plan(const QPageSize& size) const {
    Plan out;
    core::HarnessDocument* d = m_session.current();
    if (!d) return out;
    const core::Harness& h = d->harness();
    const lib::Library& lib = m_session.library();
    const core::Units units = DisplayUnits::coreUnits(m_session);  // PRJ-10
    out.wires = exchange::wireListSheet(h, &lib, units);
    out.cuts = exchange::cutListSheet(h, &lib, units);
    out.pinouts = exchange::pinoutSheets(h, &lib, units);
    bom::Options bomOptions;
    bomOptions.feet = units.inches;
    out.bom = bom::derive(h, lib, bomOptions);

    const Body b = bodyOf(landscapeMm(size), titleHeight());
    const int per = std::max(1, static_cast<int>((b.bottom - b.y - kRowH) / kRowH));
    auto tablePages = [&](SheetKind kind, const table::Sheet& s) {
        for (int first = 0; first < static_cast<int>(s.rows.size()); first += per)
            out.pages.push_back({kind, {{0, first, std::min(per, static_cast<int>(s.rows.size()) - first), b.x, b.y, b.width}}});
    };
    out.pages.push_back({SheetKind::Diagram, {}});
    tablePages(SheetKind::WireList, out.wires);
    if (out.pages.size() == 1) out.pages.push_back({SheetKind::WireList, {{0, 0, 0, b.x, b.y, b.width}}});  // header only
    if (!h.segments.empty()) out.pages.push_back({SheetKind::Assembly, {}});
    tablePages(SheetKind::CutList, out.cuts);

    // Pin-out tables flow in columns, top to bottom, then to the next column and sheet.
    constexpr double kGap = 6.0, kColumn = 120.0;
    const int cols = std::max(1, static_cast<int>((b.width + kGap) / (kColumn + kGap)));
    const double cw = (b.width - kGap * (cols - 1)) / cols;
    Page cur{SheetKind::Pinout, {}};
    int col = 0;
    double y = b.y;
    auto nextColumn = [&] {
        y = b.y;
        if (++col == cols) {
            out.pages.push_back(std::move(cur));
            cur = {SheetKind::Pinout, {}};
            col = 0;
        }
    };
    for (int t = 0; t < static_cast<int>(out.pinouts.size()); ++t) {
        const int n = static_cast<int>(out.pinouts[static_cast<std::size_t>(t)].rows.size());
        int first = 0;
        do {
            const int avail = static_cast<int>((b.bottom - y - kBlockTitleH - kRowH) / kRowH);
            // Do not start a table with fewer than three rows at the bottom of a column.
            if (y > b.y && (avail < std::min(3, n - first) || avail < 1)) {
                nextColumn();
                continue;
            }
            const int count = std::max(0, std::min(avail, n - first));
            cur.blocks.push_back({t, first, count, b.x + col * (cw + kGap), y, cw});
            y += kBlockTitleH + kRowH * (count + 1) + 5;
            first += count;
            if (first < n) nextColumn();
        } while (first < n);
    }
    if (!cur.blocks.empty()) out.pages.push_back(std::move(cur));
    return out;
}

// ---- painting ------------------------------------------------------------------------------------------------

void DrawingSet::paintFrame(QPainter& p, double k, const Plan& plan, int page, const QPageSize& size) {
    const core::Harness& h = m_session.current()->harness();
    const QSizeF mm = landscapeMm(size);
    const Pen d{p, k};
    p.fillRect(d.R(0, 0, mm.width(), mm.height()), Qt::white);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::TextAntialiasing, true);

    d.stroke(kInk, 0.5);
    p.setBrush(Qt::NoBrush);
    p.drawRect(d.R(kMargin, kMargin, mm.width() - 2 * kMargin, mm.height() - 2 * kMargin));

    // The date of the current revision from the history (the same drawing every time), else today.
    QString date = QDate::currentDate().toString(Qt::ISODate);
    for (const core::RevisionEntry& e : h.info.history)
        if (e.revision == h.info.revision && !e.date.empty()) date = qs(e.date);
    const QString status = h.info.status == core::HarnessStatus::Released ? QObject::tr("Released") : QObject::tr("Draft");
    const double right = mm.width() - kMargin, bottom = mm.height() - kMargin;
    double tx = right - kTitleW;
    const double ty = bottom - kTitleH;
    if (const draw::DxfDrawing* t = titleBlock()) {
        // DRW-01: the imported title block, its fields filled in.
        const std::map<QString, QString> fields{{"title", qs(h.info.title)},
                                                {"pn", qs(h.info.partNumber)},
                                                {"part_number", qs(h.info.partNumber)},
                                                {"rev", qs(h.info.revision)},
                                                {"revision", qs(h.info.revision)},
                                                {"sheet", QString::number(page + 1)},
                                                {"sheets", QString::number(plan.pages.size())},
                                                {"project", m_session.displayName()},
                                                {"status", status},
                                                {"size", size.name()},
                                                {"author", qs(h.info.author)},
                                                {"drawn_by", qs(h.info.author)},
                                                {"date", date},
                                                {"tool", QStringLiteral("lvdHarness %1").arg(LVD_VERSION_FULL)}};
        paintTitleBlock(p, k, *t, right, bottom, fields);
        tx = right - t->width();
    } else {
        paintBuiltInTitle(p, k, tx, ty, page, plan, size, date, status);
    }
    paintRevisions(p, k, tx, bottom);

    d.font(10, true);
    p.setPen(kInk);
    p.drawText(d.R(kMargin + 5, kMargin + 3, 200, 7), Qt::AlignLeft | Qt::AlignVCenter, headingOf(plan.pages[static_cast<std::size_t>(page)].kind));
}

void DrawingSet::paintBuiltInTitle(QPainter& p, double k, double tx, double ty, int page, const Plan& plan, const QPageSize& size,
                                   const QString& date, const QString& status) {
    const Pen d{p, k};
    const core::Harness& h = m_session.current()->harness();
    d.stroke(kInk, 0.35);
    p.drawRect(d.R(tx, ty, kTitleW, kTitleH));
    const double rowH = kTitleH / 4;
    for (int i = 1; i < 4; ++i) p.drawLine(d.P(tx, ty + rowH * i), d.P(tx + kTitleW, ty + rowH * i));
    const double c1 = tx + 100, c2 = tx + 135;
    p.drawLine(d.P(c1, ty + rowH), d.P(c1, ty + kTitleH));
    p.drawLine(d.P(c2, ty + rowH), d.P(c2, ty + kTitleH));
    auto cell = [&](double x, double y, double w, const QString& label, const QString& value, double valuePt = 9, bool bold = false) {
        d.font(5.5);
        p.setPen(QColor(0x60, 0x60, 0x60));
        p.drawText(d.R(x + 1.2, y + 0.6, w - 2.4, 3), Qt::AlignLeft | Qt::AlignTop, label);
        d.font(valuePt, bold);
        p.setPen(kInk);
        p.drawText(d.R(x + 1.2, y + 2.8, w - 2.4, rowH - 3.2), Qt::AlignLeft | Qt::AlignVCenter, value);
    };
    cell(tx, ty, kTitleW, QObject::tr("Title"), qs(h.info.title), 11, true);
    cell(tx, ty + rowH, 100, QObject::tr("Part number"), qs(h.info.partNumber), 10, true);
    cell(c1, ty + rowH, 35, QObject::tr("Revision"), qs(h.info.revision), 10, true);
    cell(c2, ty + rowH, kTitleW - 135, QObject::tr("Sheet"), QObject::tr("%1 of %2").arg(page + 1).arg(plan.pages.size()), 10);
    cell(tx, ty + 2 * rowH, 100, QObject::tr("Project"), m_session.displayName());
    cell(c1, ty + 2 * rowH, 35, QObject::tr("Status"), status);
    cell(c2, ty + 2 * rowH, kTitleW - 135, QObject::tr("Size"), size.name());
    cell(tx, ty + 3 * rowH, 100, QObject::tr("Drawn by"), qs(h.info.author));
    cell(c1, ty + 3 * rowH, 35, QObject::tr("Date"), date);
    cell(c2, ty + 3 * rowH, kTitleW - 135, QObject::tr("Tool"), QStringLiteral("lvdHarness %1").arg(LVD_VERSION_FULL), 6);
}

// ---- imported title block (DRW-01) ----------------------------------------------------------------------------------

std::filesystem::path DrawingSet::titleBlockPath(const std::filesystem::path& libraryDir) {
    return libraryDir / "sheet_templates" / "title_block.dxf";
}

std::vector<std::filesystem::path> DrawingSet::titleBlockDirs() const {
    std::vector<std::filesystem::path> out;
    if (const core::Project* p = m_session.project(); p && !p->libraries.empty())
        out.push_back((m_session.projectFile().parent_path() / std::filesystem::path(p->libraries.front())).lexically_normal());
    if (const std::filesystem::path c = m_session.companyLibraryDir(); !c.empty()) out.push_back(c);
    return out;
}

std::filesystem::path DrawingSet::titleBlockFile() const {
    std::error_code ec;
    for (const std::filesystem::path& dir : titleBlockDirs())
        if (const auto f = titleBlockPath(dir); std::filesystem::is_regular_file(f, ec)) return f;
    return {};
}

const draw::DxfDrawing* DrawingSet::titleBlock() const {
    const std::filesystem::path f = titleBlockFile();
    if (f.empty()) {
        m_title.reset();
        m_titleFile.clear();
        m_titleProblem.clear();
        return nullptr;
    }
    std::error_code ec;
    const auto time = std::filesystem::last_write_time(f, ec);
    if (f != m_titleFile || time != m_titleTime) {  // (re)read
        m_titleFile = f;
        m_titleTime = time;
        m_title.reset();
        m_titleProblem.clear();
        auto r = draw::readDxfFile(f);
        if (r && r->width() > 1 && r->height() > 1) m_title = std::move(*r);
        else m_titleProblem = QString::fromStdWString(f.filename().wstring()) + ": " + (r ? QObject::tr("empty drawing") : qs(r.error().message));
    }
    return m_title ? &*m_title : nullptr;
}

double DrawingSet::titleWidth() const {
    const draw::DxfDrawing* t = titleBlock();
    return t ? t->width() : kTitleW;
}

double DrawingSet::titleHeight() const {
    const draw::DxfDrawing* t = titleBlock();
    return t ? std::max(t->height(), 5.0) : kTitleH;
}

// The DXF placed with the bottom-right corner of its extent on the frame corner (right, bottom), 1:1, y flipped;
// "{field}" in its texts replaced.
void DrawingSet::paintTitleBlock(QPainter& p, double k, const draw::DxfDrawing& t, double right, double bottom,
                                 const std::map<QString, QString>& fields) {
    auto S = [&](draw::DxfPoint q) { return QPointF((right - (t.max.x - q.x)) * k, (bottom - (q.y - t.min.y)) * k); };
    p.save();
    p.setPen(QPen(kInk, 0.35 * k, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);
    for (const draw::DxfPolyline& l : t.lines) {
        QPolygonF poly;
        for (const draw::DxfPoint& q : l.points) poly << S(q);
        if (l.closed) p.drawPolygon(poly);
        else p.drawPolyline(poly);
    }
    for (const draw::DxfArc& a : t.arcs) {
        const QPointF c = S(a.centre);
        const QRectF box(c.x() - a.radius * k, c.y() - a.radius * k, 2 * a.radius * k, 2 * a.radius * k);
        double sweep = a.endDeg - a.startDeg;
        while (sweep <= 0) sweep += 360;
        if (sweep >= 360 - 1e-6) {
            p.drawEllipse(box);
        } else {
            QPainterPath path;
            path.arcMoveTo(box, a.startDeg);  // Qt angles are counter-clockwise on screen too (y flipped by Qt)
            path.arcTo(box, a.startDeg, sweep);
            p.drawPath(path);
        }
    }
    static const QRegularExpression field(R"(\{([a-z_]+)\})");
    for (const draw::DxfText& tx : t.texts) {
        QString text = QString::fromStdString(tx.text);
        QString out;
        qsizetype last = 0;
        for (auto it = field.globalMatch(text); it.hasNext();) {
            const auto m = it.next();
            const auto f = fields.find(m.captured(1));
            out += text.mid(last, m.capturedStart() - last) + (f != fields.end() ? f->second : m.captured(0));
            last = m.capturedEnd();
        }
        out += text.mid(last);
        QFont font("Arial");
        font.setPixelSize(std::max(1, static_cast<int>(std::lround(tx.height * k / 0.72))));  // DXF height: capitals
        p.setFont(font);
        p.setPen(kInk);
        const QFontMetricsF fm(font);
        const QStringList lines = out.split('\n');
        const double lineGap = tx.height * k * 1.6;
        const double block = lineGap * static_cast<double>(lines.size() - 1);
        const double cap = tx.height * k;
        // Baseline of the first line from the anchor (y down after the flip).
        double y0 = 0;
        if (tx.vAlign == 1) y0 = -fm.descent() - block;
        else if (tx.vAlign == 2) y0 = cap / 2 - block / 2;
        else if (tx.vAlign == 3) y0 = cap;
        else y0 = -block;  // baseline of the last line on the anchor
        p.save();
        p.translate(S(tx.at));
        p.rotate(-tx.rotationDeg);
        for (int i = 0; i < lines.size(); ++i) {
            const double w = fm.horizontalAdvance(lines[i]);
            const double x = tx.hAlign == 1 ? -w / 2 : tx.hAlign == 2 ? -w : 0;
            p.drawText(QPointF(x, y0 + lineGap * i), lines[i]);
        }
        p.restore();
    }
    p.restore();
}

// Revision block (DRW-01, PRJ-06): left of the title block, in the strip below the sheet body; the latest entries of
// the history, newest at the bottom.
void DrawingSet::paintRevisions(QPainter& p, double k, double tx, double bottom) {
    const Pen d{p, k};
    const core::Harness& h = m_session.current()->harness();
    if (!h.info.history.empty()) {
        const double rw = std::min(110.0, tx - kMargin - 5.0);
        if (rw > 60) {
            const double rx = tx - rw;
            constexpr int kRows = 6;  // header + 5 entries
            const double rh = kTitleH / kRows;
            const std::size_t n = std::min<std::size_t>(h.info.history.size(), kRows - 1);
            const double top = bottom - rh * static_cast<double>(n + 1);
            const double cols[] = {rx, rx + 10, rx + 30, rx + rw - 22, rx + rw};  // Rev | Date | Description | By
            d.stroke(kInk, 0.35);
            p.setBrush(Qt::NoBrush);
            p.drawRect(d.R(rx, top, rw, rh * static_cast<double>(n + 1)));
            for (std::size_t i = 1; i <= n; ++i) p.drawLine(d.P(rx, top + rh * static_cast<double>(i)), d.P(rx + rw, top + rh * static_cast<double>(i)));
            for (int c = 1; c < 4; ++c) p.drawLine(d.P(cols[c], top), d.P(cols[c], top + rh * static_cast<double>(n + 1)));
            auto text = [&](int c, double y, const QString& s, bool head) {
                d.font(head ? 5.5 : 7, head);
                p.setPen(head ? QColor(0x60, 0x60, 0x60) : kInk);
                p.drawText(d.R(cols[c] + 1, y, cols[c + 1] - cols[c] - 2, rh), Qt::AlignLeft | Qt::AlignVCenter, s);
            };
            text(0, top, QObject::tr("Rev"), true);
            text(1, top, QObject::tr("Date"), true);
            text(2, top, QObject::tr("Description"), true);
            text(3, top, QObject::tr("By"), true);
            const auto& hist = h.info.history;
            for (std::size_t i = 0; i < n; ++i) {
                const core::RevisionEntry& e = hist[hist.size() - n + i];
                const double y = top + rh * static_cast<double>(i + 1);
                text(0, y, qs(e.revision), false);
                text(1, y, qs(e.date), false);
                text(2, y, qs(e.description), false);
                text(3, y, qs(e.author), false);
            }
        }
    }
}

void DrawingSet::paintPage(QPainter& p, double k, const Plan& plan, int page, const QPageSize& size) {
    if (!m_session.current() || page < 0 || page >= static_cast<int>(plan.pages.size())) return;
    paintFrame(p, k, plan, page, size);
    const QSizeF mm = landscapeMm(size);
    const Pen d{p, k};
    const Page& pg = plan.pages[static_cast<std::size_t>(page)];
    switch (pg.kind) {
        case SheetKind::Diagram: {
            const QRectF area = d.R(kMargin + 5, kMargin + 12, mm.width() - 2 * kMargin - 10, mm.height() - 2 * kMargin - titleHeight() - 17);
            m_scene.ensureUpToDate();
            m_scene.setPrintMode(true);
            const QRectF src = m_scene.itemsBoundingRect().adjusted(-10, -10, 10, 10);
            if (!src.isEmpty()) m_scene.render(&p, area, src, Qt::KeepAspectRatio);
            m_scene.setPrintMode(false);
            break;
        }
        case SheetKind::WireList:
        case SheetKind::CutList:
            for (const TableBlock& b : pg.blocks)
                paintTable(d, pg.kind == SheetKind::WireList ? plan.wires : plan.cuts, b.first, b.count, b.x, b.y, b.width,
                           pg.kind == SheetKind::CutList ? 7 : 8);
            break;
        case SheetKind::Pinout:
            for (const TableBlock& b : pg.blocks) {
                const table::Sheet& s = plan.pinouts[static_cast<std::size_t>(b.table)];
                d.font(9, true);
                p.setPen(kInk);
                QString title = qs(s.name);
                if (b.first > 0) title += QObject::tr(" (continued)");
                p.drawText(d.R(b.x, b.y, b.width, kBlockTitleH - 1), Qt::AlignLeft | Qt::AlignVCenter, title);
                paintTable(d, s, b.first, b.count, b.x, b.y + kBlockTitleH, b.width, 7);
            }
            break;
        case SheetKind::Assembly: paintAssembly(p, k, plan, size); break;
    }
}

DrawingSet::AssemblyLayout DrawingSet::assemblyLayout(const Plan& plan, const QPageSize& size) const {
    AssemblyLayout L;
    const core::Harness& h = m_session.current()->harness();
    const lib::Library& lib = m_session.library();
    const QSizeF sheet = landscapeMm(size);
    const Body body = bodyOf(sheet, titleHeight());
    auto placed = [&](const std::string& view) -> const core::ViewPlacement* {
        for (const core::ViewPlacement& v : h.sheetLayout)
            if (v.sheet == "assembly" && v.view == view) return &v;
        return nullptr;
    };
    // Keeps a box on the sheet, inside the frame and off the title block.
    const QRectF titleBox(sheet.width() - kMargin - titleWidth(), sheet.height() - kMargin - titleHeight(), titleWidth(), titleHeight());
    auto clampBox = [&](QRectF r) {
        r.setWidth(std::min(r.width(), sheet.width() - 2 * kMargin - 2));
        r.setHeight(std::min(r.height(), sheet.height() - 2 * kMargin - 2));
        r.moveLeft(std::clamp(r.left(), kMargin + 1, sheet.width() - kMargin - 1 - r.width()));
        r.moveTop(std::clamp(r.top(), kMargin + 1, sheet.height() - kMargin - 1 - r.height()));
        if (r.intersects(titleBox)) {
            r.setHeight(std::min(r.height(), titleBox.top() - 1 - (kMargin + 1)));
            r.moveBottom(std::min(r.bottom(), titleBox.top() - 1));
        }
        return r;
    };
    const double aw = body.width * 0.62, ah = body.bottom - body.y;
    L.harness = QRectF(body.x, body.y, aw, ah);
    if (const core::ViewPlacement* v = placed("harness")) {
        L.harness = clampBox(QRectF(v->x, v->y, v->w > 0 ? std::max(40.0, v->w) : aw, v->h > 0 ? std::max(30.0, v->h) : ah));
        L.moved.insert("harness");
    }
    // BOM table under its title; rows that do not fit end with "... see the BOM export".
    const double rx = body.x + aw + 8, rw = body.width - aw - 8;
    QRectF bom(rx, body.y - 7, rw, 0);
    if (const core::ViewPlacement* v = placed("bom")) {
        bom.moveTopLeft(QPointF(v->x, v->y));
        if (v->w > 0) bom.setWidth(std::max(60.0, v->w));
        L.moved.insert("bom");
    }
    const double bomLimit = L.moved.contains("bom") ? body.bottom + titleHeight() : (body.y + ah * 0.62);
    const int fit = std::max(2, static_cast<int>((bomLimit - (bom.top() + 7) - kRowH) / kRowH));
    L.bomRows = std::min(static_cast<int>(plan.bom.lines.size()), fit);
    bom.setHeight(7 + kRowH * (L.bomRows + 1));
    L.bom = clampBox(bom);
    QRectF notes(L.bom.left(), L.bom.bottom() + 8, L.bom.width(), 0);
    if (const core::ViewPlacement* v = placed("notes")) {
        notes = QRectF(v->x, v->y, v->w > 0 ? std::max(60.0, v->w) : rw, 0);
        L.moved.insert("notes");
    }
    notes.setHeight(std::max(20.0, body.bottom - notes.top()));
    L.notes = clampBox(notes);

    // Harness fitted into its box, with room for the face views around it.
    const layout::Flat flat = layout::flatten(h);
    double minX = 1e18, minY = 1e18, maxX = -1e18, maxY = -1e18;
    for (const auto& [id, pt] : flat.pos) {
        minX = std::min(minX, pt.x);
        minY = std::min(minY, pt.y);
        maxX = std::max(maxX, pt.x);
        maxY = std::max(maxY, pt.y);
    }
    constexpr double kPad = kFace + 16.0;
    const double bw = std::max(1.0, maxX - minX), bh = std::max(1.0, maxY - minY);
    L.scale = std::max(0.01, std::min({(L.harness.width() - 2 * kPad) / bw, (L.harness.height() - 2 * kPad) / bh, 1.0}));
    L.origin = QPointF(L.harness.center().x() - (minX + maxX) / 2 * L.scale, L.harness.center().y() - (minY + maxY) / 2 * L.scale);

    // Face views: behind each connector, unless placed by hand.
    for (const core::Node& n : h.nodes) {
        if (n.kind != core::NodeKind::Connector || !flat.pos.contains(n.id)) continue;
        const core::Connector* c = core::findById(h.connectors, n.ref);
        if (!c || c->part.empty()) continue;
        auto part = lib.resolve(c->part);
        if (!part || !part->connector || part->connector->cavities.empty()) continue;
        const core::Point2 fp = flat.pos.at(n.id);
        const QPointF q(L.origin.x() + fp.x * L.scale, L.origin.y() + fp.y * L.scale);
        QPointF dir(1, 0);
        for (const core::Segment& sg : h.segments)
            if ((sg.a == n.id || sg.b == n.id) && flat.pos.contains(sg.a) && flat.pos.contains(sg.b)) {
                const core::Point2 o = flat.pos.at(sg.a == n.id ? sg.b : sg.a);
                const QPointF oq(L.origin.x() + o.x * L.scale, L.origin.y() + o.y * L.scale);
                const double l = std::hypot(oq.x() - q.x(), oq.y() - q.y());
                if (l > 1e-9) dir = (oq - q) / l;
                break;
            }
        const std::string view = "face:" + c->id;
        QRectF box;
        if (const core::ViewPlacement* v = placed(view)) {
            box = clampBox(QRectF(v->x, v->y, kFace, kFace + 4));
            L.moved.insert(view);
        } else {
            QPointF fc = q - dir * (10 + 6 + kFace / 2);
            fc.setX(std::clamp(fc.x(), L.harness.left() + kFace / 2 + 1, L.harness.right() - kFace / 2 - 1));
            fc.setY(std::clamp(fc.y(), L.harness.top() + kFace / 2 + 1, L.harness.bottom() - kFace / 2 - 5));
            box = QRectF(fc.x() - kFace / 2, fc.y() - kFace / 2, kFace, kFace + 4);
        }
        L.faces.push_back({c->id, view, box, q - dir * 10, *part->connector, c->refdes});
    }
    return L;
}

std::vector<DrawingSet::ViewBox> DrawingSet::assemblyViews(const Plan& plan, const QPageSize& size) const {
    std::vector<ViewBox> out;
    if (!m_session.current()) return out;
    const AssemblyLayout L = assemblyLayout(plan, size);
    out.push_back({"harness", L.harness, QObject::tr("Harness"), true});
    out.push_back({"bom", L.bom, QObject::tr("Bill of materials"), false});
    out.push_back({"notes", L.notes, QObject::tr("Notes"), false});
    for (const AssemblyLayout::Face& f : L.faces) out.push_back({f.view, f.box, QObject::tr("%1 face").arg(qs(f.refdes)), false});
    return out;
}

void DrawingSet::paintAssembly(QPainter& p, double k, const Plan& plan, const QPageSize& size) {
    const core::Harness& h = m_session.current()->harness();
    const lib::Library& lib = m_session.library();
    const Pen d{p, k};
    const Body body = bodyOf(landscapeMm(size), titleHeight());
    const AssemblyLayout L = assemblyLayout(plan, size);

    // BOM item numbers for the balloons (DRW-03): by category and part number.
    std::map<std::pair<int, std::string>, int> itemOf;
    for (const bom::Line& l : plan.bom.lines) itemOf[{static_cast<int>(l.category), l.partNumber}] = l.item;
    auto item = [&](bom::Category c, const core::PartRef& ref) {
        const auto it = itemOf.find({static_cast<int>(c), ref.mpn});
        return it == itemOf.end() ? 0 : it->second;
    };

    const layout::Flat flat = layout::flatten(h);
    auto at = [&](const core::Id& node) {
        const core::Point2 q = flat.pos.at(node);
        return QPointF(L.origin.x() + q.x * L.scale, L.origin.y() + q.y * L.scale);  // sheet mm
    };
    auto toPx = [&](QPointF q) { return QPointF(q.x() * k, q.y() * k); };

    auto balloon = [&](QPointF anchor, QPointF centre, int number) {
        if (number <= 0) return;
        d.stroke(kInk, 0.2);
        const QPointF v = anchor - centre;
        const double len = std::hypot(v.x(), v.y());
        if (len > 3.2) p.drawLine(toPx(centre + v / len * 3.2), toPx(anchor));
        p.setBrush(Qt::white);
        d.stroke(kInk, 0.3);
        p.drawEllipse(toPx(centre), 3.2 * k, 3.2 * k);
        p.setBrush(Qt::NoBrush);
        d.font(7, true);
        p.setPen(kInk);
        p.drawText(d.R(centre.x() - 3.2, centre.y() - 3.2, 6.4, 6.4), Qt::AlignCenter, QString::number(number));
    };
    // Text along a run, at most `widthMm` wide (cut with an ellipsis), so that neighbouring texts do not overlap.
    auto runText = [&](QPointF a, QPointF b, double offsetMm, const QString& text, double pt, double widthMm = 80) {
        double ang = std::atan2(b.y() - a.y(), b.x() - a.x()) * 180.0 / kPi;
        if (ang > 90) ang -= 180;
        if (ang < -90) ang += 180;
        p.save();
        p.translate(toPx((a + b) / 2));
        p.rotate(ang);
        d.font(pt);
        p.setPen(kInk);
        const QString shown = QFontMetricsF(p.font()).elidedText(text, Qt::ElideRight, widthMm * k);
        p.drawText(d.R(-widthMm / 2, offsetMm - 4, widthMm, 4), Qt::AlignHCenter | Qt::AlignBottom, shown);
        p.restore();
    };

    // Coverings under the bundle: two lines along the covered extent, with a balloon. A covering note goes one line
    // further out for each covering with a note already on the segment.
    std::map<core::Id, int> notesOnSegment;
    for (const core::Covering& c : h.coverings) {
        const core::Segment* sg = core::findById(h.segments, c.segment);
        if (!sg || !flat.pos.contains(sg->a) || !flat.pos.contains(sg->b) || sg->length <= 0) continue;
        const QPointF a = at(sg->a), b = at(sg->b);
        const QPointF ca = a + (b - a) * std::clamp(c.start / sg->length, 0.0, 1.0), cb = a + (b - a) * std::clamp(c.end / sg->length, 0.0, 1.0);
        const QPointF dir = (b - a) / std::max(1e-9, std::hypot(b.x() - a.x(), b.y() - a.y()));
        const QPointF n(-dir.y(), dir.x());
        d.stroke(kInk, 0.25);
        p.drawLine(toPx(ca + n * 1.8), toPx(cb + n * 1.8));
        p.drawLine(toPx(ca - n * 1.8), toPx(cb - n * 1.8));
        p.drawLine(toPx(ca + n * 1.8), toPx(ca - n * 1.8));
        p.drawLine(toPx(cb + n * 1.8), toPx(cb - n * 1.8));
        const QPointF mid = (ca + cb) / 2;
        balloon(mid - n * 1.8, mid - n * 11 + dir * 8, item(bom::Category::Covering, c.part));
        if (c.part.empty() && !c.notes.empty())
            runText(ca, cb, 7.5 + 3.5 * notesOnSegment[sg->id]++, qs(c.notes), 6,
                    std::clamp(std::hypot(cb.x() - ca.x(), cb.y() - ca.y()), 15.0, 80.0));
    }
    // Ties placed by hand: a short bar across the bundle, with a balloon.
    for (const core::Tie& t : h.ties) {
        const core::Segment* sg = core::findById(h.segments, t.segment);
        if (!sg || !flat.pos.contains(sg->a) || !flat.pos.contains(sg->b) || sg->length <= 0) continue;
        const QPointF a = at(sg->a), b = at(sg->b);
        const QPointF q = a + (b - a) * std::clamp(t.position / sg->length, 0.0, 1.0);
        const QPointF dir = (b - a) / std::max(1e-9, std::hypot(b.x() - a.x(), b.y() - a.y()));
        const QPointF n(-dir.y(), dir.x());
        d.stroke(kInk, 0.5);
        p.drawLine(toPx(q + n * 2.2), toPx(q - n * 2.2));
        balloon(q + n * 2.2, q + n * 10 + dir * 6, item(bom::Category::Tie, t.part));
    }
    // Bundles with their lengths.
    for (const core::Segment& sg : h.segments) {
        if (!flat.pos.contains(sg.a) || !flat.pos.contains(sg.b)) continue;
        const bool cut = std::find(flat.cut.begin(), flat.cut.end(), sg.id) != flat.cut.end();
        d.stroke(kInk, 0.7, cut ? Qt::DashLine : Qt::SolidLine);
        const QPointF a = at(sg.a), b = at(sg.b);
        p.drawLine(toPx(a), toPx(b));
        const double shown = DisplayUnits::coreUnits(m_session).length(sg.length);  // PRJ-10
        const QString len = QLocale::c().toString(shown, 'f', DisplayUnits::of(m_session).inches ? 2 : (sg.length == std::round(sg.length) ? 0 : 1));
        runText(a, b, -2.2, len, 8);
    }
    // Labels (LBL-05): a tick across the bundle; flags, identification and custom labels also get a tag with the text
    // (with the field values of the first serial left as fields), wire markers are explained in the notes.
    const std::vector<label::Instance> labels = label::derive(h, &lib, {"{serial}", "{date}"});
    for (const label::Instance& in : labels) {
        const core::Segment* sg = core::findById(h.segments, in.segment);
        if (!sg || !flat.pos.contains(sg->a) || !flat.pos.contains(sg->b) || sg->length <= 0) continue;
        const QPointF a = at(sg->a), b = at(sg->b);
        const double len = std::max(1e-9, std::hypot(b.x() - a.x(), b.y() - a.y()));
        const QPointF dir = (b - a) / len, nrm(-dir.y(), dir.x());
        const QPointF q = a + (b - a) * std::clamp(in.position / sg->length, 0.0, 1.0);
        d.stroke(kInk, 0.35);
        p.drawLine(toPx(q - nrm * 2.2), toPx(q + nrm * 2.2));
        if (in.kind == label::Kind::WireMarker) continue;
        const QString text = qs(in.text).replace('\n', QStringLiteral(" / "));
        d.font(6);
        const QFontMetricsF fm(p.font(), p.device());
        const double tw = std::min(60.0, fm.horizontalAdvance(text) / k + 2.0), th = 4.0;
        const QPointF c = q + nrm * 9.0;
        const QRectF box(c.x() - tw / 2, c.y() - th / 2, tw, th);
        d.stroke(kInk, 0.2);
        p.drawLine(toPx(q + nrm * 2.2), toPx(c - nrm * th / 2));
        p.setBrush(Qt::white);
        p.drawRect(d.R(box.x(), box.y(), box.width(), box.height()));
        p.setBrush(Qt::NoBrush);
        p.setPen(kInk);
        p.drawText(d.R(box.x() + 0.5, box.y(), box.width() - 1, box.height()), Qt::AlignCenter, fm.elidedText(text, Qt::ElideRight, (tw - 1) * k));
    }
    // Nodes: connectors with body, refdes and balloon; splices; branch points.
    for (const core::Node& n : h.nodes) {
        if (!flat.pos.contains(n.id)) continue;
        const QPointF q = at(n.id);
        QPointF dir(1, 0);  // into the harness
        for (const core::Segment& sg : h.segments)
            if ((sg.a == n.id || sg.b == n.id) && flat.pos.contains(sg.a) && flat.pos.contains(sg.b)) {
                const QPointF o = at(sg.a == n.id ? sg.b : sg.a);
                const double l = std::hypot(o.x() - q.x(), o.y() - q.y());
                if (l > 1e-9) dir = (o - q) / l;
                break;
            }
        const QPointF nrm(-dir.y(), dir.x());
        if (n.kind == core::NodeKind::Connector) {
            const core::Connector* c = core::findById(h.connectors, n.ref);
            // Body: 10 x 7 mm behind the node.
            QPolygonF shell;
            for (QPointF v : {q + nrm * 3.5, q + nrm * 3.5 - dir * 10, q - nrm * 3.5 - dir * 10, q - nrm * 3.5}) shell << toPx(v);
            p.setBrush(QColor(0xf0, 0xf3, 0xf8));
            d.stroke(kInk, 0.35);
            p.drawPolygon(shell);
            p.setBrush(Qt::NoBrush);
            const QString ref = c ? qs(c->refdes) : qs(n.name);
            d.font(9, true);
            p.setPen(kInk);
            const QPointF lab = q - dir * 5 + nrm * 7.5;
            p.drawText(d.R(lab.x() - 15, lab.y() - 3, 30, 6), Qt::AlignCenter, ref);
            if (c) balloon(q - dir * 5 - nrm * 3.5, q - dir * 5 - nrm * 11, item(bom::Category::Connector, c->part));
        } else {
            p.setBrush(kInk);
            d.stroke(kInk, 0.2);
            p.drawEllipse(toPx(q), 1.0 * k, 1.0 * k);
            p.setBrush(Qt::NoBrush);
            QString label = qs(n.name);
            if (const core::Splice* sp = core::findById(h.splices, n.ref)) {
                label = qs(sp->name);
                balloon(q, q - nrm * 9 + dir * 6, item(bom::Category::Splice, sp->part));
            } else if (const core::Terminal* t = core::findById(h.terminals, n.ref)) {
                label = qs(t->name);
                balloon(q, q - nrm * 9 + dir * 6, item(bom::Category::Terminal, t->part));
            } else if (const core::Component* cp = core::findById(h.components, n.ref)) {
                label = qs(cp->name);
                balloon(q, q - nrm * 9 + dir * 6, item(bom::Category::Component, cp->part));
            }
            if (n.kind != core::NodeKind::Branch) {
                d.font(7, true);
                p.setPen(kInk);
                p.drawText(d.R(q.x() + 2, q.y() + 1, 30, 4), Qt::AlignLeft | Qt::AlignTop, label);
            }
        }
    }
    // Face views; one placed by hand gets a dashed leader to its connector.
    for (const AssemblyLayout::Face& f : L.faces) {
        const QRectF face(f.box.left(), f.box.top(), kFace, kFace);
        if (L.moved.contains(f.view)) {
            d.stroke(QColor(0x80, 0x80, 0x80), 0.2, Qt::DashLine);
            const QPointF c = face.center();
            const QPointF v = f.anchor - c;
            const double len = std::hypot(v.x(), v.y());
            const double r = kFace / 2 / std::max(std::fabs(v.x()), std::fabs(v.y())) * len;  // to the box edge
            if (len > r + 1) p.drawLine(toPx(c + v / len * r), toPx(f.anchor));
        }
        const QRectF box = d.R(face.x(), face.y(), face.width(), face.height());
        p.setBrush(Qt::white);
        d.stroke(QColor(0x80, 0x80, 0x80), 0.15);
        p.drawRect(box);
        p.setBrush(Qt::NoBrush);
        paintFace(p, box.adjusted(1.5 * k, 1.5 * k, -1.5 * k, -1.5 * k), f.def, {}, kInk, Qt::white, 1.4 * k);
        d.font(6);
        p.setPen(kInk);
        p.drawText(d.R(face.x() - 10, face.bottom() + 0.5, kFace + 20, 3.5), Qt::AlignCenter, QObject::tr("%1 mating face").arg(qs(f.refdes)));
    }
    d.font(6.5);
    p.setPen(QColor(0x50, 0x50, 0x50));
    p.drawText(d.R(L.harness.left(), L.harness.bottom() - 4, L.harness.width(), 4), Qt::AlignLeft | Qt::AlignBottom, QObject::tr("NOT TO SCALE"));

    // BOM.
    table::Sheet bomTable;
    bomTable.headers = {"Item", "Qty", "Unit", "Part number", "Description"};
    for (const bom::Line& l : plan.bom.lines) {
        const bool metres = l.unit == "m" || l.unit == "ft";
        bomTable.rows.push_back({table::Cell::num(l.item), table::Cell::num(l.quantity, metres ? 1 : -1), table::Cell::of(l.unit),
                                 table::Cell::of(l.partNumber), table::Cell::of(l.description)});
    }
    d.font(9, true);
    p.setPen(kInk);
    p.drawText(d.R(L.bom.left(), L.bom.top(), L.bom.width(), 6), Qt::AlignLeft | Qt::AlignVCenter, QObject::tr("BILL OF MATERIALS"));
    int shown = L.bomRows;
    if (static_cast<int>(bomTable.rows.size()) > shown) {
        shown = std::max(1, shown - 1);
        bomTable.rows.resize(static_cast<std::size_t>(shown));
        bomTable.rows.push_back({table::Cell::empty(), table::Cell::empty(), table::Cell::empty(),
                                 table::Cell::of(QObject::tr("... see the BOM export").toStdString()), table::Cell::empty()});
        ++shown;
    }
    paintTable(d, bomTable, 0, shown, L.bom.left(), L.bom.top() + 7, L.bom.width(), 7);

    // Notes.
    double y = L.notes.top();
    d.font(9, true);
    p.setPen(kInk);
    p.drawText(d.R(L.notes.left(), y, L.notes.width(), 6), Qt::AlignLeft | Qt::AlignVCenter, QObject::tr("NOTES"));
    y += 7;
    const core::Units units = DisplayUnits::coreUnits(m_session);  // PRJ-10
    const QString unit = QString::fromLatin1(units.lengthUnit());
    QStringList notes{QObject::tr("Dimensions in %1. Segment lengths are measured between node centres; wire lengths include the "
                                  "connector allowances.")
                          .arg(units.inches ? QObject::tr("inches") : QStringLiteral("mm")),
                      QObject::tr("Balloons refer to the item numbers of the bill of materials.")};
    if (h.labelRules.wireMarker.enabled)
        notes << QObject::tr("Wire markers \"%1\" at %2 %3 from each wire end (ticks on the bundle).")
                     .arg(qs(h.labelRules.wireMarker.text).replace('\n', QStringLiteral(" / ")))
                     .arg(units.length(h.labelRules.wireMarker.offset))
                     .arg(unit);
    if (h.labelRules.connectorFlag.enabled)
        notes << QObject::tr("Connector flags at %1 %2 from each connector.").arg(units.length(h.labelRules.connectorFlag.offset)).arg(unit);
    for (const QString& line : qs(h.info.notes).split('\n', Qt::SkipEmptyParts)) notes << line.trimmed();
    d.font(7);
    const double bottom = std::max(L.notes.bottom(), body.bottom);
    for (int i = 0; i < notes.size(); ++i) {
        const QRectF r = d.R(L.notes.left() + 5, y, L.notes.width() - 5, bottom - y);
        const QRectF used = p.boundingRect(r, Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap, notes[i]);
        if (used.bottom() > bottom * k) break;
        p.drawText(d.R(L.notes.left(), y, 5, 4), Qt::AlignLeft | Qt::AlignTop, QString::number(i + 1) + ".");
        p.drawText(r, Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap, notes[i]);
        y += used.height() / k + 1.5;
    }
}
// ---- export --------------------------------------------------------------------------------------------------

// DRW-11: the sheet indexes (from 0) to write; `sheets` counts from 1, empty for all.
core::Result<std::vector<int>> DrawingSet::sheetIndexes(const Plan& plan, const std::vector<int>& sheets) {
    const int pages = static_cast<int>(plan.pages.size());
    if (pages == 0) return core::fail(core::ErrorCode::NotFound, "no harness open");
    std::vector<int> out;
    if (sheets.empty()) {
        for (int i = 0; i < pages; ++i) out.push_back(i);
        return out;
    }
    for (const int s : sheets) {
        if (s < 1 || s > pages)
            return core::fail(core::ErrorCode::NotFound,
                              "sheet " + std::to_string(s) + " does not exist: the set has sheets 1 to " + std::to_string(pages));
        if (std::find(out.begin(), out.end(), s - 1) == out.end()) out.push_back(s - 1);
    }
    return out;
}

core::Result<int> DrawingSet::exportPdf(const QString& file, const QPageSize& size, const std::vector<int>& sheets) {
    const Plan pl = plan(size);
    auto which = sheetIndexes(pl, sheets);
    if (!which) return std::unexpected(which.error());
    QPdfWriter pdf(file);
    pdf.setResolution(static_cast<int>(std::lround(kPdfPxPerMm * 25.4)));
    pdf.setPageSize(size);
    pdf.setPageOrientation(QPageLayout::Landscape);
    pdf.setPageMargins(QMarginsF(0, 0, 0, 0));
    pdf.setCreator(QStringLiteral("lvdHarness %1").arg(LVD_VERSION_FULL));
    if (core::HarnessDocument* d = m_session.current()) pdf.setTitle(qs(d->harness().info.title));
    QPainter p;
    if (!p.begin(&pdf)) return core::fail(core::ErrorCode::Io, "cannot write the PDF file");
    bool first = true;
    for (const int i : *which) {
        if (!first) pdf.newPage();
        first = false;
        paintPage(p, kPdfPxPerMm, pl, i, size);
    }
    p.end();
    return static_cast<int>(which->size());
}

core::Result<int> DrawingSet::print(QPrinter& printer, const QPageSize& size) {
    const Plan pl = plan(size);
    const int pages = static_cast<int>(pl.pages.size());
    if (pages == 0) return core::fail(core::ErrorCode::NotFound, "no harness open");
    printer.setPageSize(size);
    printer.setPageOrientation(QPageLayout::Landscape);
    printer.setFullPage(false);  // the printable area: printers cannot print to the paper edge
    if (core::HarnessDocument* d = m_session.current()) printer.setDocName(qs(d->harness().info.title));
    QPainter p;
    if (!p.begin(&printer)) return core::fail(core::ErrorCode::Io, "cannot start the printer");
    const QSizeF mm = landscapeMm(size);
    for (int i = 0; i < pages; ++i) {
        if (i > 0) printer.newPage();
        // The sheet scaled into the printable area (a few mm smaller than the paper), centred.
        const QRectF area = printer.pageRect(QPrinter::DevicePixel);
        const double k = std::min(area.width() / mm.width(), area.height() / mm.height());
        p.save();
        p.translate((area.width() - mm.width() * k) / 2, (area.height() - mm.height() * k) / 2);
        paintPage(p, k, pl, i, size);
        p.restore();
    }
    p.end();
    return pages;
}

namespace {

QString sheetBase(QString base, const QString& ext) {
    if (base.endsWith(ext, Qt::CaseInsensitive)) base.chop(ext.size());
    return base;
}

}  // namespace

core::Result<QStringList> DrawingSet::exportDxf(const QString& baseFile, const QPageSize& size, const std::vector<int>& sheets) {
    const Plan pl = plan(size);
    auto which = sheetIndexes(pl, sheets);
    if (!which) return std::unexpected(which.error());
    const QString base = sheetBase(baseFile, ".dxf");
    const QSizeF mm = landscapeMm(size);
    QStringList files;
    for (const int i : *which) {
        DxfPaintDevice dev(mm.width(), mm.height(), kDxfUnitsPerMm);
        QPainter p;
        if (!p.begin(&dev)) return core::fail(core::ErrorCode::Io, "cannot start the DXF painter");
        paintPage(p, kDxfUnitsPerMm, pl, i, size);
        p.end();
        const QString file = QStringLiteral("%1-%2.dxf").arg(base).arg(i + 1);
        auto r = core::writeTextFileAtomic(std::filesystem::path(file.toStdWString()), dev.writer().finish());
        if (!r) return std::unexpected(r.error());
        files << file;
    }
    return files;
}

core::Result<QStringList> DrawingSet::exportSvg(const QString& baseFile, const QPageSize& size, const std::vector<int>& sheets) {
    const Plan pl = plan(size);
    auto which = sheetIndexes(pl, sheets);
    if (!which) return std::unexpected(which.error());
    const QString base = sheetBase(baseFile, ".svg");
    const QSizeF mm = landscapeMm(size);
    constexpr double kSvgPxPerMm = 96.0 / 25.4;  // SVG user units are CSS pixels
    QStringList files;
    for (const int i : *which) {
        const QString file = QStringLiteral("%1-%2.svg").arg(base).arg(i + 1);
        QSvgGenerator svg;
        svg.setFileName(file);
        svg.setResolution(96);
        svg.setSize(QSize(static_cast<int>(std::ceil(mm.width() * kSvgPxPerMm)), static_cast<int>(std::ceil(mm.height() * kSvgPxPerMm))));
        svg.setViewBox(QRectF(0, 0, mm.width() * kSvgPxPerMm, mm.height() * kSvgPxPerMm));
        svg.setTitle(QStringLiteral("Sheet %1").arg(i + 1));
        svg.setDescription(QStringLiteral("lvdHarness %1").arg(LVD_VERSION_FULL));
        QPainter p;
        if (!p.begin(&svg)) return core::fail(core::ErrorCode::Io, "cannot write the SVG file " + file.toStdString());
        p.fillRect(QRectF(0, 0, mm.width() * kSvgPxPerMm, mm.height() * kSvgPxPerMm), Qt::white);
        paintPage(p, kSvgPxPerMm, pl, i, size);
        p.end();
        files << file;
    }
    return files;
}

namespace {

QImage renderPlanPage(DrawingSet& set, const DrawingSet::Plan& pl, int index, const QPageSize& size, int dpi) {
    const QSizeF mm = landscapeMm(size);
    const double k = dpi / 25.4;
    QImage img(static_cast<int>(std::ceil(mm.width() * k)), static_cast<int>(std::ceil(mm.height() * k)), QImage::Format_RGB32);
    img.setDotsPerMeterX(static_cast<int>(std::lround(k * 1000)));
    img.setDotsPerMeterY(static_cast<int>(std::lround(k * 1000)));
    img.fill(Qt::white);
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::TextAntialiasing);
    set.paintPage(p, k, pl, index, size);
    p.end();
    return img;
}

constexpr int kMinDpi = 20, kMaxDpi = 600;

}  // namespace

core::Result<QStringList> DrawingSet::exportPng(const QString& baseFile, const QPageSize& size, int dpi, const std::vector<int>& sheets) {
    if (dpi < kMinDpi || dpi > kMaxDpi)
        return core::fail(core::ErrorCode::InvalidFormat, "dpi " + std::to_string(dpi) + " is out of range: use 20 to 600");
    const Plan pl = plan(size);
    auto which = sheetIndexes(pl, sheets);
    if (!which) return std::unexpected(which.error());
    const QString base = sheetBase(baseFile, ".png");
    QStringList files;
    for (const int i : *which) {
        const QString file = QStringLiteral("%1-%2.png").arg(base).arg(i + 1);
        if (!renderPlanPage(*this, pl, i, size, dpi).save(file, "PNG"))
            return core::fail(core::ErrorCode::Io, "cannot write the PNG file " + file.toStdString());
        files << file;
    }
    return files;
}

core::Result<QImage> DrawingSet::renderSheet(int sheet, const QPageSize& size, int dpi) {
    if (dpi < kMinDpi || dpi > kMaxDpi)
        return core::fail(core::ErrorCode::InvalidFormat, "dpi " + std::to_string(dpi) + " is out of range: use 20 to 600");
    const Plan pl = plan(size);
    auto which = sheetIndexes(pl, {sheet});
    if (!which) return std::unexpected(which.error());
    return renderPlanPage(*this, pl, which->front(), size, dpi);
}

// ---- arranging the assembly sheet ------------------------------------------------------------------------------

namespace {

// Frame over one view, in sheet mm. Drag to move; the harness view also resizes from its bottom-right corner.
class ViewFrame final : public QGraphicsRectItem {
public:
    ViewFrame(ArrangeSheetDialog* dlg, DrawingSet::ViewBox box) : m_dlg(dlg), m_box(std::move(box)) {
        setRect(0, 0, m_box.rect.width(), m_box.rect.height());
        setPos(m_box.rect.topLeft());
        setFlags(ItemIsMovable | ItemIsSelectable);
        setPen(QPen(QColor(0x1f, 0x6f, 0xeb), 0.6, Qt::DashLine));
        setBrush(QColor(0x1f, 0x6f, 0xeb, 18));
        setToolTip(m_box.resizable ? QObject::tr("%1: drag to move, drag the corner to resize").arg(m_box.title)
                                   : QObject::tr("%1: drag to move").arg(m_box.title));
        setCursor(Qt::SizeAllCursor);
        setZValue(2);
    }
    void paint(QPainter* p, const QStyleOptionGraphicsItem* o, QWidget* w) override {
        QGraphicsRectItem::paint(p, o, w);
        p->setPen(QColor(0x1f, 0x6f, 0xeb));
        QFont f("Arial");
        f.setPixelSize(4);
        p->setFont(f);
        p->drawText(rect().adjusted(1, 0.5, -1, 0), Qt::AlignTop | Qt::AlignRight, m_box.title);
        if (m_box.resizable) p->fillRect(QRectF(rect().right() - 5, rect().bottom() - 5, 5, 5), QColor(0x1f, 0x6f, 0xeb));
    }

protected:
    void mousePressEvent(QGraphicsSceneMouseEvent* e) override {
        m_resizing = m_box.resizable && e->pos().x() > rect().right() - 6 && e->pos().y() > rect().bottom() - 6;
        if (m_resizing) {
            e->accept();
            return;
        }
        QGraphicsRectItem::mousePressEvent(e);
    }
    void mouseMoveEvent(QGraphicsSceneMouseEvent* e) override {
        if (m_resizing) {
            setRect(0, 0, std::max(40.0, e->pos().x()), std::max(30.0, e->pos().y()));
            return;
        }
        QGraphicsRectItem::mouseMoveEvent(e);
    }
    void mouseReleaseEvent(QGraphicsSceneMouseEvent* e) override {
        QGraphicsRectItem::mouseReleaseEvent(e);
        const QSizeF size = m_box.resizable ? rect().size() : QSizeF();
        const std::string view = m_box.view;
        const QPointF at = pos();
        ArrangeSheetDialog* dlg = m_dlg;
        m_resizing = false;
        // Queued: the commit rebuilds the scene, which deletes this item.
        QMetaObject::invokeMethod(dlg, [dlg, view, at, size] { dlg->moveView(view, at, size); }, Qt::QueuedConnection);
    }

private:
    ArrangeSheetDialog* m_dlg;
    DrawingSet::ViewBox m_box;
    bool m_resizing = false;
};

}  // namespace

ArrangeSheetDialog::ArrangeSheetDialog(Session& session, DrawingSet& drawing, const QPageSize& size, QWidget* parent)
    : QDialog(parent), m_session(session), m_drawing(drawing), m_size(size) {
    setWindowTitle(tr("Arrange Assembly Sheet"));
    resize(1200, 860);
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(new QLabel(tr("Drag the views to place them; the harness view also resizes from its corner. Positions are saved "
                                    "with the harness and kept when the drawing changes."),
                                 this));
    m_scene = new QGraphicsScene(this);
    m_view = new QGraphicsView(m_scene, this);
    m_view->setRenderHint(QPainter::Antialiasing, true);
    m_view->setBackgroundBrush(QColor(0x9a, 0xa3, 0xae));
    layout->addWidget(m_view, 1);
    auto* bar = new QHBoxLayout;
    auto* reset = new QPushButton(tr("Reset Layout"), this);
    auto* undo = new QPushButton(tr("Undo"), this);
    auto* close = new QPushButton(tr("Close"), this);
    bar->addWidget(reset);
    bar->addWidget(undo);
    bar->addStretch();
    bar->addWidget(close);
    layout->addLayout(bar);
    connect(reset, &QPushButton::clicked, this, [this] {
        if (core::HarnessDocument* d = m_session.current()) core::ops::resetSheetLayout(*d, "assembly");
        rebuild();
    });
    connect(undo, &QPushButton::clicked, this, [this] {
        if (core::HarnessDocument* d = m_session.current(); d && d->canUndo()) d->undo();
        rebuild();
    });
    connect(close, &QPushButton::clicked, this, &QDialog::accept);
    rebuild();
}

int ArrangeSheetDialog::frameCount() const {
    int n = 0;
    for (QGraphicsItem* it : m_scene->items()) n += dynamic_cast<ViewFrame*>(it) != nullptr;
    return n;
}

void ArrangeSheetDialog::rebuild() {
    m_scene->clear();
    if (!m_session.current()) return;
    const DrawingSet::Plan plan = m_drawing.plan(m_size);
    int page = -1;
    for (int i = 0; i < static_cast<int>(plan.pages.size()); ++i)
        if (plan.pages[static_cast<std::size_t>(i)].kind == SheetKind::Assembly) page = i;
    if (page < 0) return;
    const QSizeF mm = landscapeMm(m_size);
    constexpr double k = 4.0;  // px per mm of the background
    QImage img(static_cast<int>(mm.width() * k), static_cast<int>(mm.height() * k), QImage::Format_RGB32);
    img.fill(Qt::white);
    QPainter p(&img);
    m_drawing.paintPage(p, k, plan, page, m_size);
    p.end();
    auto* bg = m_scene->addPixmap(QPixmap::fromImage(img));
    bg->setScale(1.0 / k);
    bg->setTransformationMode(Qt::SmoothTransformation);
    for (const DrawingSet::ViewBox& v : m_drawing.assemblyViews(plan, m_size)) m_scene->addItem(new ViewFrame(this, v));
    m_scene->setSceneRect(QRectF(QPointF(0, 0), mm));
    m_view->fitInView(m_scene->sceneRect(), Qt::KeepAspectRatio);
}

bool ArrangeSheetDialog::moveView(const std::string& view, QPointF topLeft, QSizeF size) {
    core::HarnessDocument* d = m_session.current();
    if (!d) return false;
    core::ViewPlacement v;
    v.view = view;
    v.x = std::round(std::max(0.0, topLeft.x()) * 10) / 10;
    v.y = std::round(std::max(0.0, topLeft.y()) * 10) / 10;
    if (size.isValid() && !size.isEmpty()) {
        v.w = std::round(size.width() * 10) / 10;
        v.h = std::round(size.height() * 10) / 10;
    }
    const bool ok = core::ops::placeView(*d, v).has_value();
    rebuild();
    return ok;
}

// ---- page ----------------------------------------------------------------------------------------------------

DrawingsPage::DrawingsPage(Session& session, NetlistScene& scene, QWidget* parent)
    : QWidget(parent), m_session(session), m_drawing(session, scene) {
    auto* layout = new QVBoxLayout(this);
    auto* bar = new QHBoxLayout;
    bar->addWidget(new QLabel(tr("Wiring diagram, wire list, assembly, cut list and pin-outs. Sheet size:"), this));
    m_size = new QComboBox(this);
    // DRW-09: ISO A4..A0 and ANSI A (Letter) to E.
    for (auto id : {QPageSize::A4, QPageSize::A3, QPageSize::A2, QPageSize::A1, QPageSize::A0, QPageSize::Letter, QPageSize::Tabloid,
                    QPageSize::AnsiC, QPageSize::AnsiD, QPageSize::AnsiE})
        m_size->addItem(QPageSize(id).name(), static_cast<int>(id));
    m_size->setCurrentIndex(m_size->findData(QSettings().value("drawing/pageSize", static_cast<int>(QPageSize::A3)).toInt()));
    bar->addWidget(m_size);
    // DRW-01: the company title block, imported from a DXF.
    auto* title = new QPushButton(tr("Title Block"), this);
    title->setObjectName("titleBlock");
    title->setToolTip(tr("Use a title block drawn in CAD: import its DXF; texts like {pn}, {rev}, {title}, {date}, {sheet} are "
                         "filled from the harness"));
    auto* titleMenu = new QMenu(title);
    titleMenu->addAction(tr("Import DXF into the Project Library..."), this, [this] { importTitleBlockDialog(false); });
    titleMenu->addAction(tr("Import DXF into the Company Library..."), this, [this] { importTitleBlockDialog(true); });
    titleMenu->addSeparator();
    titleMenu->addAction(tr("Use the Built-in Title Block in This Project"), this, [this] { removeProjectTitleBlock(); });
    title->setMenu(titleMenu);
    bar->addWidget(title);
    m_titleInfo = new QLabel(this);
    m_titleInfo->setObjectName("titleBlockInfo");
    bar->addWidget(m_titleInfo);
    bar->addStretch();
    QToolButton* arrange = iconButton(this, Icon::ArrangeSheet, tr("Arrange Assembly..."),
                                      tr("Move the views of the assembly sheet; the placement is kept when the drawing changes (DRW-07)"));
    bar->addWidget(arrange);
    connect(arrange, &QPushButton::clicked, this, [this] {
        if (!m_session.current()) return;
        if (m_session.current()->harness().segments.empty()) {
            emit message(tr("The assembly sheet needs a topology: draw it in the Layout stage."));
            return;
        }
        ArrangeSheetDialog dlg(m_session, m_drawing, pageSize(), this);
        dlg.exec();
        refresh();
    });
    QToolButton* pdf = iconButton(this, Icon::ExportPdf, tr("Export PDF..."));
    QToolButton* dxf = iconButton(this, Icon::ExportDxf, tr("Export DXF..."));
    QToolButton* print = iconButton(this, Icon::Print, tr("Print..."), tr("Print the drawing set through the system print dialog (DRW-08)"));
    bar->addWidget(pdf);
    bar->addWidget(dxf);
    bar->addWidget(print);
    connect(print, &QToolButton::clicked, this, [this] {
        QPrinter printer(QPrinter::HighResolution);
        printer.setPageSize(pageSize());
        printer.setPageOrientation(QPageLayout::Landscape);
        QPrintDialog dlg(&printer, this);
        dlg.setWindowTitle(tr("Print Drawings"));
        if (dlg.exec() != QDialog::Accepted) return;
        auto r = m_drawing.print(printer, pageSize());
        emit message(r ? tr("%n sheet(s) sent to the printer.", nullptr, *r) : tr("Printing failed: %1").arg(qs(r.error().message)));
    });
    layout->addLayout(bar);
    m_scroll = new QScrollArea(this);
    m_scroll->setWidgetResizable(true);
    m_scroll->setBackgroundRole(QPalette::Dark);
    m_sheets = new QWidget;
    m_sheetLayout = new QVBoxLayout(m_sheets);
    m_sheetLayout->setAlignment(Qt::AlignHCenter | Qt::AlignTop);
    m_scroll->setWidget(m_sheets);
    layout->addWidget(m_scroll, 1);
    connect(m_size, &QComboBox::currentIndexChanged, this, [this] {
        QSettings().setValue("drawing/pageSize", m_size->currentData().toInt());
        refresh();
    });
    connect(pdf, &QPushButton::clicked, this, &DrawingsPage::exportPdf);
    connect(dxf, &QPushButton::clicked, this, &DrawingsPage::exportDxf);
    auto later = [this] {
        if (isVisible()) QMetaObject::invokeMethod(this, &DrawingsPage::refresh, Qt::QueuedConnection);
    };
    connect(&session, &Session::harnessChanged, this, later);
    connect(&session, &Session::currentChanged, this, later);
}

QPageSize DrawingsPage::pageSize() const {
    return QPageSize(static_cast<QPageSize::PageSizeId>(m_size->currentData().toInt()));
}

bool DrawingsPage::importTitleBlock(const QString& dxfFile, bool company) {
    const std::filesystem::path source(dxfFile.toStdWString());
    // Read it first: a file that cannot be used is not copied anywhere (IO-07).
    auto drawing = draw::readDxfFile(source);
    if (!drawing) {
        emit message(tr("The title block was not imported: %1").arg(qs(drawing.error().message)));
        return false;
    }
    std::filesystem::path dir;
    if (company) {
        dir = m_session.companyLibraryDir();
        if (dir.empty()) {
            emit message(tr("Choose the company library folder first (Library menu)."));
            return false;
        }
    } else {
        auto d = m_session.projectLibraryDir();
        if (!d) {
            emit message(qs(d.error().message));
            return false;
        }
        dir = *d;
    }
    const std::filesystem::path target = DrawingSet::titleBlockPath(dir);
    std::error_code ec;
    std::filesystem::create_directories(target.parent_path(), ec);
    std::filesystem::copy_file(source, target, std::filesystem::copy_options::overwrite_existing, ec);
    if (ec) {
        emit message(tr("Cannot write %1: %2").arg(QString::fromStdWString(target.wstring()), QString::fromLocal8Bit(ec.message().c_str())));
        return false;
    }
    emit message(tr("Title block imported (%1 x %2 mm, %3 texts) into %4.")
                     .arg(std::lround(drawing->width()))
                     .arg(std::lround(drawing->height()))
                     .arg(drawing->texts.size())
                     .arg(QString::fromStdWString(target.wstring())));
    refresh();
    return true;
}

void DrawingsPage::importTitleBlockDialog(bool company) {
    const QString file = QFileDialog::getOpenFileName(this, tr("Import Title Block"), QString(), tr("DXF drawing (*.dxf)"));
    if (!file.isEmpty()) importTitleBlock(file, company);
}

bool DrawingsPage::removeProjectTitleBlock() {
    for (const std::filesystem::path& dir : m_drawing.titleBlockDirs()) {
        if (dir == m_session.companyLibraryDir()) break;  // only the project's own
        std::error_code ec;
        if (std::filesystem::remove(DrawingSet::titleBlockPath(dir), ec)) {
            emit message(tr("The project's title block was removed."));
            refresh();
            return true;
        }
    }
    emit message(tr("The project has no title block of its own."));
    return false;
}

void DrawingsPage::refresh() {
    // Which title block the sheets use (DRW-01).
    const draw::DxfDrawing* tb = m_drawing.titleBlock();
    const std::filesystem::path tbFile = m_drawing.titleBlockFile();
    if (tb) m_titleInfo->setText(tr("Title block: %1").arg(QString::fromStdWString(tbFile.filename().wstring())));
    else if (!tbFile.empty()) m_titleInfo->setText(tr("Title block: built-in (%1)").arg(m_drawing.titleBlockProblem()));
    else m_titleInfo->setText(tr("Title block: built-in"));
    m_titleInfo->setToolTip(tbFile.empty() ? QString() : QString::fromStdWString(tbFile.wstring()));
    while (QLayoutItem* it = m_sheetLayout->takeAt(0)) {
        delete it->widget();
        delete it;
    }
    const QPageSize size = pageSize();
    const DrawingSet::Plan plan = m_drawing.plan(size);
    m_pages = static_cast<int>(plan.pages.size());
    const QSizeF mm = landscapeMm(size);
    const double k = std::max(1.0, 1150.0 / mm.width());  // preview about 1150 px wide
    for (int i = 0; i < m_pages; ++i) {
        QImage img(static_cast<int>(mm.width() * k), static_cast<int>(mm.height() * k), QImage::Format_RGB32);
        img.fill(Qt::white);
        QPainter p(&img);
        m_drawing.paintPage(p, k, plan, i, size);
        p.end();
        auto* label = new QLabel;
        label->setPixmap(QPixmap::fromImage(img));
        label->setFrameShape(QFrame::Box);
        m_sheetLayout->addWidget(label);
    }
    emit pagesChanged(m_pages);
}

void DrawingsPage::exportPdf() {
    core::HarnessDocument* d = m_session.current();
    if (!d) return;
    const QString base = qs(d->harness().info.partNumber.empty() ? "wiring" : d->harness().info.partNumber);
    const QString file = QFileDialog::getSaveFileName(this, tr("Export PDF"), base + ".pdf", tr("PDF (*.pdf)"));
    if (file.isEmpty()) return;
    auto r = m_drawing.exportPdf(file, pageSize());
    emit message(r ? tr("%n sheet(s) written to %1", nullptr, *r).arg(file) : tr("PDF export failed: %1").arg(qs(r.error().message)));
}

void DrawingsPage::exportDxf() {
    core::HarnessDocument* d = m_session.current();
    if (!d) return;
    const QString base = qs(d->harness().info.partNumber.empty() ? "drawing" : d->harness().info.partNumber);
    const QString file = QFileDialog::getSaveFileName(this, tr("Export DXF (one file per sheet)"), base + ".dxf", tr("DXF (*.dxf)"));
    if (file.isEmpty()) return;
    auto r = m_drawing.exportDxf(file, pageSize());
    emit message(r ? tr("%n DXF file(s) written, the first is %1", nullptr, static_cast<int>(r->size())).arg(r->value(0))
                   : tr("DXF export failed: %1").arg(qs(r.error().message)));
}

}  // namespace lvd::app
