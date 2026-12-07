// SPDX-License-Identifier: Apache-2.0
#include "app/icons.h"

#include <QGuiApplication>
#include <QIconEngine>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QPixmap>
#include <QToolButton>

#include <algorithm>
#include <cmath>
#include <initializer_list>

namespace lvd::app {

namespace {

// Drawing helpers on the 24-unit grid.
class Pen {
public:
    Pen(QPainter& p, QColor ink, QColor accent) : m_p(p), m_ink(std::move(ink)), m_accent(std::move(accent)) {}

    void line(std::initializer_list<QPointF> pts, bool accent = false, double width = 1.6) {
        QPainterPath path;
        bool first = true;
        for (const QPointF& pt : pts) {
            if (first) path.moveTo(pt);
            else path.lineTo(pt);
            first = false;
        }
        stroke(path, accent, width);
    }
    void closed(std::initializer_list<QPointF> pts, bool accent = false, double width = 1.6) {
        QPolygonF poly;
        for (const QPointF& pt : pts) poly << pt;
        QPainterPath path;
        path.addPolygon(poly);
        path.closeSubpath();
        stroke(path, accent, width);
    }
    // A sine from x0 to x1 about y (two periods): one wire of a twisted pair.
    void wave(double x0, double x1, double y, double amp, double phase, bool accent = false, double width = 1.6) {
        QPainterPath path;
        for (int i = 0; i <= 32; ++i) {
            const double t = i / 32.0, x = x0 + (x1 - x0) * t, v = y + amp * std::sin(phase + t * 4 * 3.14159265358979);
            if (i == 0) path.moveTo(x, v);
            else path.lineTo(x, v);
        }
        stroke(path, accent, width);
    }
    void rect(QRectF r, bool accent = false, double width = 1.6) {
        QPainterPath path;
        path.addRect(r);
        stroke(path, accent, width);
    }
    void circle(QPointF c, double r, bool filled, bool accent = false, double width = 1.6) {
        m_p.setPen(filled ? Qt::NoPen : pen(accent, width));
        m_p.setBrush(filled ? QBrush(accent ? m_accent : m_ink) : QBrush(Qt::NoBrush));
        m_p.drawEllipse(c, r, r);
    }
    // "+" badge in the top-left corner: the action adds something.
    void plus() {
        line({{2.5, 5.5}, {8.5, 5.5}}, true, 2.0);
        line({{5.5, 2.5}, {5.5, 8.5}}, true, 2.0);
    }

private:
    QPen pen(bool accent, double width) const {
        return QPen(accent ? m_accent : m_ink, width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    }
    void stroke(const QPainterPath& path, bool accent, double width) {
        m_p.setPen(pen(accent, width));
        m_p.setBrush(Qt::NoBrush);
        m_p.drawPath(path);
    }

    QPainter& m_p;
    QColor m_ink;
    QColor m_accent;
};

void draw(Pen& d, Icon id) {
    switch (id) {
        case Icon::AddWire:  // an orthogonal wire between two pins
            d.line({{4, 11}, {12, 11}, {12, 19}, {20, 19}});
            d.circle({4, 11}, 2.2, true);
            d.circle({20, 19}, 2.2, true);
            d.plus();
            break;
        case Icon::AddSplice:  // three wires joined at a dot
            d.line({{3, 15}, {12, 15}});
            d.line({{12, 15}, {21, 10}});
            d.line({{12, 15}, {21, 20}});
            d.circle({12, 15}, 3.2, true);
            d.plus();
            break;
        case Icon::AddTerminal:  // ring terminal crimped on a wire
            d.line({{2, 15}, {6, 15}});
            d.closed({{6, 12.5}, {12, 12.5}, {12, 17.5}, {6, 17.5}});
            d.line({{12, 15}, {14, 15}});
            d.circle({18, 15}, 4.2, false);
            d.circle({18, 15}, 1.4, true);
            d.plus();
            break;
        case Icon::AddComponent:  // resistor in a wire
            d.line({{2, 15}, {6, 15}, {7.5, 11}, {10.5, 19}, {13.5, 11}, {16.5, 19}, {18, 15}, {22, 15}});
            d.plus();
            break;
        case Icon::Delete:  // waste bin
            d.line({{4.5, 6.5}, {19.5, 6.5}});
            d.line({{9.5, 6.5}, {9.5, 3.5}, {14.5, 3.5}, {14.5, 6.5}});
            d.closed({{6.5, 6.5}, {7.8, 20.5}, {16.2, 20.5}, {17.5, 6.5}});
            d.line({{10.5, 10}, {10.5, 17}}, false, 1.3);
            d.line({{13.5, 10}, {13.5, 17}}, false, 1.3);
            break;
        case Icon::ZoomFit:  // corners of the view around the drawing
            d.line({{3, 8}, {3, 3}, {8, 3}});
            d.line({{16, 3}, {21, 3}, {21, 8}});
            d.line({{21, 16}, {21, 21}, {16, 21}});
            d.line({{8, 21}, {3, 21}, {3, 16}});
            d.rect({8, 9, 8, 6}, true, 1.4);
            break;
        case Icon::TidyWires:  // nested orthogonal wires on separate lanes, no crossings
            d.line({{3, 5}, {15, 5}, {15, 12}, {21, 12}});
            d.line({{3, 9.5}, {11.5, 9.5}, {11.5, 16}, {21, 16}}, true);
            d.line({{3, 14}, {8, 14}, {8, 20}, {21, 20}});
            break;
        case Icon::StageNetlist:  // two connector blocks wired together
            d.rect({2.5, 4.5, 5.5, 15});
            d.rect({16, 4.5, 5.5, 15});
            d.line({{8, 8.5}, {16, 8.5}});
            d.line({{8, 12}, {12, 12}, {12, 15.5}, {16, 15.5}}, true);
            break;
        case Icon::StageLayout:  // bundle topology: a branch point and three ends
            d.line({{3.5, 12}, {11, 12}, {20, 5}}, false, 2.2);
            d.line({{11, 12}, {20, 19}}, false, 2.2);
            d.circle({11, 12}, 2.4, true, true);
            d.circle({3.5, 12}, 2, false);
            d.circle({20, 5}, 2, false);
            d.circle({20, 19}, 2, false);
            break;
        case Icon::StageRoute3d:  // a box with a route over it
            d.closed({{12, 3}, {20.5, 7.5}, {12, 12}, {3.5, 7.5}});
            d.line({{3.5, 7.5}, {3.5, 16.5}, {12, 21}, {20.5, 16.5}, {20.5, 7.5}});
            d.line({{12, 12}, {12, 21}});
            d.line({{6, 14}, {9, 15.6}, {9, 12.6}}, true, 1.8);
            break;
        case Icon::StageFormboard:  // the board with pegs along a bundle
            d.rect({2.5, 4, 19, 16});
            d.line({{5, 16}, {11, 16}, {11, 9}, {19, 9}}, true, 2.0);
            for (const QPointF& peg : {QPointF(8, 13.8), QPointF(13.2, 12.5), QPointF(16, 11.2)}) d.circle(peg, 1.2, true);
            break;
        case Icon::StageLabels:  // a tag with text lines
            d.closed({{3, 7.5}, {15, 7.5}, {21, 12}, {15, 16.5}, {3, 16.5}});
            d.circle({16.5, 12}, 1.2, true);
            d.line({{6, 10.7}, {12, 10.7}}, true, 1.3);
            d.line({{6, 13.3}, {10.5, 13.3}}, true, 1.3);
            break;
        case Icon::StageDrawings:  // a sheet with a drawing and its title block
            d.rect({3.5, 3, 17, 18});
            d.rect({12.5, 16, 8, 5}, false, 1.2);
            d.line({{6.5, 7}, {14, 7}, {14, 12.5}, {17.5, 12.5}}, true, 1.6);
            break;
        case Icon::StageBom:  // a numbered list
            for (double y : {6.5, 12.0, 17.5}) {
                d.circle({5, y}, 1.5, true, true);
                d.line({{9, y}, {20, y}});
            }
            break;

        // ---- layout page
        case Icon::CreateNodes:  // a block gets its node
            d.rect({3, 11, 7, 9});
            d.line({{10, 15.5}, {16, 15.5}});
            d.circle({18.5, 15.5}, 2.6, true, true);
            d.plus();
            break;
        case Icon::AddBranchPoint:  // a bundle that branches
            d.line({{3, 15}, {12, 15}, {21, 9}}, false, 2.0);
            d.line({{12, 15}, {21, 21}}, false, 2.0);
            d.circle({12, 15}, 2.6, true, true);
            d.plus();
            break;
        case Icon::DrawSegments:  // a pencil drawing a segment
            d.closed({{16, 3.5}, {20.5, 8}, {9, 19.5}, {4.5, 19.5}, {4.5, 15}});
            d.line({{13.5, 6}, {18, 10.5}});
            d.line({{3, 22}, {21, 22}}, true, 1.6);
            break;
        case Icon::AddCovering:  // a sleeve over a bundle
            d.line({{2, 15}, {22, 15}}, false, 2.2);
            d.rect({8, 11, 10, 8}, true, 1.6);
            for (double x : {10.0, 13.0, 16.0}) d.line({{x, 19}, {x + 2, 11}}, true, 1.0);
            d.plus();
            break;
        case Icon::AddHeatShrink:  // a short shrunk sleeve with the heat waves over it
            d.line({{2, 17}, {22, 17}}, false, 2.2);
            d.rect({8, 14, 8, 6}, false, 1.8);
            for (double x : {8.5, 12.0, 15.5}) d.line({{x, 11}, {x + 1, 9}, {x, 7}, {x + 1, 5}}, true, 1.2);
            d.plus();
            break;
        case Icon::AddTie:  // a cable tie around a bundle, with its head
            d.line({{2, 14}, {22, 14}}, false, 2.6);
            d.line({{12, 7}, {12, 21}}, true, 1.8);
            d.rect({10, 4.5, 4, 3}, true, 1.4);
            d.plus();
            break;
        case Icon::MakeCable:  // two wires twisted into a pair, in a jacket
            d.wave(3, 21, 12, 3.0, 0.0, false, 1.5);
            d.wave(3, 21, 12, 3.0, 3.14159265358979, true, 1.5);
            d.line({{3, 6.5}, {21, 6.5}}, false, 1.0);
            d.line({{3, 17.5}, {21, 17.5}}, false, 1.0);
            break;
        case Icon::AddClamp:  // a loop clamp around a bundle, with its mounting tab
            d.line({{2, 12}, {22, 12}}, false, 2.4);
            d.circle({12, 12}, 5, false, true, 1.8);
            d.line({{12, 17}, {12, 21}, {19, 21}}, true, 1.8);
            d.plus();
            break;
        case Icon::Interference:  // a bundle running into a block, with the clash marked
            d.rect({13, 4, 8, 16});
            d.line({{2, 12}, {16, 12}}, false, 2.4);
            d.line({{9, 5}, {11, 8}}, true, 1.6);
            d.line({{9, 19}, {11, 16}}, true, 1.6);
            d.line({{6, 6}, {8, 9}}, true, 1.6);
            break;
        case Icon::LengthsFromTopology:  // the length measured along the route
            d.line({{3, 6}, {21, 6}}, true, 1.3);
            d.line({{3, 3.5}, {3, 8.5}}, true, 1.3);
            d.line({{21, 3.5}, {21, 8.5}}, true, 1.3);
            d.line({{6, 4}, {3, 6}, {6, 8}}, true, 1.3);
            d.line({{18, 4}, {21, 6}, {18, 8}}, true, 1.3);
            d.line({{3, 20}, {9, 20}, {15, 12}, {21, 12}}, false, 2.0);
            break;
        case Icon::FixedLengths:  // a ruler
            d.rect({2.5, 8.5, 19, 7.5});
            for (double x : {5.5, 8.5, 11.5, 14.5, 17.5})
                d.line({{x, 8.5}, {x, (static_cast<int>(x) % 2) ? 12.5 : 11}}, false, 1.2);
            break;

        // ---- exports: a document with what it holds
        case Icon::ExportPdf:
            d.closed({{5, 2.5}, {14.5, 2.5}, {19, 7}, {19, 21.5}, {5, 21.5}});
            d.line({{14.5, 2.5}, {14.5, 7}, {19, 7}}, false, 1.2);
            for (double y : {11.0, 14.5, 18.0}) d.line({{8, y}, {16, y}}, true, 1.4);
            break;
        case Icon::ExportTiledPdf:  // full scale on several sheets
            d.rect({3, 3, 8.5, 8.5});
            d.rect({12.5, 3, 8.5, 8.5});
            d.rect({3, 12.5, 8.5, 8.5});
            d.rect({12.5, 12.5, 8.5, 8.5});
            d.line({{6, 17}, {12, 12}, {18, 7}}, true, 1.6);
            break;
        case Icon::ExportDxf:  // vector drawing for CAD
            d.closed({{5, 2.5}, {14.5, 2.5}, {19, 7}, {19, 21.5}, {5, 21.5}});
            d.line({{14.5, 2.5}, {14.5, 7}, {19, 7}}, false, 1.2);
            d.line({{8, 18}, {11, 11}, {16, 14}}, true, 1.4);
            for (const QPointF& n : {QPointF(8, 18), QPointF(11, 11), QPointF(16, 14)}) d.rect({n.x() - 1.3, n.y() - 1.3, 2.6, 2.6}, true, 1.1);
            break;
        case Icon::ExportCsv:  // plain table
            d.closed({{5, 2.5}, {14.5, 2.5}, {19, 7}, {19, 21.5}, {5, 21.5}});
            d.line({{14.5, 2.5}, {14.5, 7}, {19, 7}}, false, 1.2);
            for (double y : {11.0, 14.5, 18.0}) d.line({{8, y}, {16, y}}, false, 1.1);
            d.line({{11.5, 9.5}, {11.5, 19.5}}, true, 1.3);
            break;
        case Icon::ExportExcel:  // spreadsheet with its header row
            d.rect({3, 4, 18, 16});
            d.line({{3, 8.5}, {21, 8.5}}, true, 2.4);
            d.line({{3, 12.5}, {21, 12.5}}, false, 1.1);
            d.line({{3, 16.5}, {21, 16.5}}, false, 1.1);
            d.line({{9, 4}, {9, 20}}, false, 1.1);
            d.line({{15, 4}, {15, 20}}, false, 1.1);
            break;
        case Icon::ExportJson: {  // structured data: braces
            d.line({{9, 4}, {7, 4}, {6.5, 5}, {6.5, 10.5}, {4.5, 12}, {6.5, 13.5}, {6.5, 19}, {7, 20}, {9, 20}});
            d.line({{15, 4}, {17, 4}, {17.5, 5}, {17.5, 10.5}, {19.5, 12}, {17.5, 13.5}, {17.5, 19}, {17, 20}, {15, 20}});
            d.circle({10, 12}, 1.1, true, true);
            d.circle({14, 12}, 1.1, true, true);
            break;
        }
        case Icon::PegList:  // pegs, one per row
            for (double y : {6.5, 12.0, 17.5}) {
                d.circle({5, y}, 2.0, false, true, 1.4);
                d.line({{9.5, y}, {20, y}});
            }
            break;
        case Icon::PrinterData:  // label printer
            d.rect({6.5, 2.5, 11, 6});
            d.rect({3, 8.5, 18, 8});
            d.closed({{6.5, 14}, {17.5, 14}, {17.5, 21.5}, {6.5, 21.5}}, true, 1.4);
            d.line({{9, 17.5}, {15, 17.5}}, true, 1.2);
            break;
        case Icon::Print:  // office printer with a sheet coming out
            d.rect({7, 2.5, 10, 6});
            d.rect({3, 8.5, 18, 9});
            d.rect({7, 14, 10, 7.5});
            d.line({{9.5, 17}, {14.5, 17}}, true, 1.1);
            d.line({{9.5, 19.3}, {13, 19.3}}, true, 1.1);
            d.circle({18, 11.2}, 0.9, true);
            break;
        case Icon::LabelSheet:  // a sheet of labels
            d.rect({4, 2.5, 16, 19});
            for (double y : {5.0, 10.5, 16.0})
                for (double x : {6.5, 12.5}) d.rect({x, y, 5, 3.5}, true, 1.1);
            break;
        case Icon::AddIdLabel:  // identification label with a barcode
            d.closed({{3, 9}, {15, 9}, {21, 14}, {15, 19}, {3, 19}});
            for (double x : {6.0, 7.5, 10.0, 11.0, 12.5}) d.line({{x, 11.5}, {x, 16.5}}, true, x == 7.5 || x == 12.5 ? 1.4 : 0.8);
            d.plus();
            break;
        case Icon::AddLabel:  // a plain tag
            d.closed({{3, 9}, {15, 9}, {21, 14}, {15, 19}, {3, 19}});
            d.circle({16.5, 14}, 1.2, true);
            d.plus();
            break;
        case Icon::ArrangeSheet:  // views moved on a sheet
            d.rect({2.5, 3.5, 19, 17});
            d.rect({5, 6, 6, 5}, false, 1.2);
            d.rect({13, 13, 6, 5}, true, 1.4);
            d.line({{11, 11}, {13, 13}}, true, 1.2);
            break;
        case Icon::ImportContext:  // a box (the assembly) with an arrow going in
        case Icon::RemoveContext:  // the same box crossed out
            d.closed({{12, 8}, {20.5, 12}, {12, 16}, {3.5, 12}});
            d.line({{3.5, 12}, {3.5, 18}, {12, 22}, {20.5, 18}, {20.5, 12}});
            d.line({{12, 16}, {12, 22}});
            if (id == Icon::ImportContext) {
                d.line({{12, 1.5}, {12, 10}}, true, 1.8);
                d.line({{8.5, 6.5}, {12, 10}, {15.5, 6.5}}, true, 1.8);
            } else {
                d.line({{8, 2}, {16, 8}}, true, 1.8);
                d.line({{16, 2}, {8, 8}}, true, 1.8);
            }
            break;
        case Icon::ViewIso:  // a cube seen from a corner
            d.closed({{12, 3}, {20.5, 7.5}, {12, 12}, {3.5, 7.5}}, true, 1.4);
            d.line({{3.5, 7.5}, {3.5, 16.5}, {12, 21}, {20.5, 16.5}, {20.5, 7.5}});
            d.line({{12, 12}, {12, 21}});
            break;
        case Icon::ViewTop:  // the cube from above: its top face
        case Icon::ViewFront:
        case Icon::ViewRight:
            d.rect({4, 4, 16, 16});
            if (id == Icon::ViewTop) d.rect({7, 7, 10, 10}, true, 1.6);
            else if (id == Icon::ViewFront) d.line({{4, 20}, {20, 20}}, true, 3.0);
            else d.line({{20, 4}, {20, 20}}, true, 3.0);
            break;
        case Icon::PlaceFromLayout:  // the flat layout lifted into a box
            d.line({{3, 19}, {8, 15}, {14, 17}, {21, 13}});
            d.circle({8, 15}, 1.4, true);
            d.circle({14, 17}, 1.4, true);
            d.closed({{12, 2.5}, {19, 6}, {12, 9.5}, {5, 6}}, true, 1.4);
            d.line({{12, 11.5}, {12, 14}}, true, 1.4);
            break;
        case Icon::ExportStep:  // a solid with an arrow going out
            d.closed({{9, 8}, {16, 11.5}, {9, 15}, {2, 11.5}});
            d.line({{2, 11.5}, {2, 17}, {9, 20.5}, {16, 17}, {16, 11.5}});
            d.line({{9, 15}, {9, 20.5}});
            d.line({{14, 6}, {21, 6}}, true, 1.8);
            d.line({{18, 3}, {21, 6}, {18, 9}}, true, 1.8);
            break;
        case Icon::FourViews:  // four panes
            d.rect({3, 3, 8, 8});
            d.rect({13, 3, 8, 8}, true, 1.6);
            d.rect({3, 13, 8, 8});
            d.rect({13, 13, 8, 8});
            break;
    }
}

class PaintedIcon final : public QIconEngine {
public:
    explicit PaintedIcon(Icon id) : m_id(id) {}

    void paint(QPainter* p, const QRect& rect, QIcon::Mode mode, QIcon::State) override {
        const QPalette pal = QGuiApplication::palette();
        const bool off = mode == QIcon::Disabled;
        QColor ink = pal.color(off ? QPalette::Disabled : QPalette::Active, QPalette::WindowText);
        QColor accent = pal.color(QPalette::Active, QPalette::Highlight);
        if (off) accent = ink;
        p->save();
        p->setRenderHint(QPainter::Antialiasing, true);
        const double s = std::min(rect.width(), rect.height()) / 24.0;
        p->translate(rect.x() + (rect.width() - 24 * s) / 2, rect.y() + (rect.height() - 24 * s) / 2);
        p->scale(s, s);
        Pen pen(*p, ink, accent);
        draw(pen, m_id);
        p->restore();
    }
    QPixmap pixmap(const QSize& size, QIcon::Mode mode, QIcon::State state) override { return scaledPixmap(size, mode, state, 1.0); }
    QPixmap scaledPixmap(const QSize& size, QIcon::Mode mode, QIcon::State state, qreal scale) override {
        QPixmap pm(size * scale);
        pm.setDevicePixelRatio(scale);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        paint(&p, QRect(QPoint(0, 0), size), mode, state);
        return pm;
    }
    QIconEngine* clone() const override { return new PaintedIcon(m_id); }
    QString key() const override { return QStringLiteral("lvdPainted"); }

private:
    Icon m_id;
};

}  // namespace

QIcon icon(Icon id) {
    return QIcon(new PaintedIcon(id));
}

QToolButton* iconButton(QWidget* parent, Icon id, const QString& text, const QString& tip) {
    auto* b = new QToolButton(parent);
    b->setText(text);
    b->setIcon(icon(id));
    b->setIconSize(QSize(24, 24));
    b->setToolButtonStyle(Qt::ToolButtonIconOnly);
    b->setAutoRaise(true);
    b->setAccessibleName(text);
    QString name = text;
    name.remove(QLatin1Char('&'));
    b->setToolTip(tip.isEmpty() ? name : QStringLiteral("<b>%1</b><br>%2").arg(name.toHtmlEscaped(), tip.toHtmlEscaped()));
    return b;
}

}  // namespace lvd::app
