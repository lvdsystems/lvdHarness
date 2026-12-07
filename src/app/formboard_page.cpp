// SPDX-License-Identifier: Apache-2.0
#include "app/formboard_page.h"

#include <QApplication>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QGraphicsEllipseItem>
#include <QGraphicsSceneContextMenuEvent>
#include <QGraphicsSceneMouseEvent>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QMenu>
#include <QLabel>
#include <QLocale>
#include <QPainter>
#include <QPdfWriter>
#include <QPushButton>
#include <QSettings>
#include <QVBoxLayout>

#include <cmath>

#include "app/netlist_scene.h"
#include "app/icons.h"
#include "app/session.h"
#include "app/units.h"
#include "core/harness_io.h"
#include "layout/layout.h"
#include "lvd/version.h"

namespace lvd::app {

namespace {

QString qs(const std::string& s) {
    return QString::fromStdString(s);
}
QPointF Q(core::Point2 p) {
    return {p.x, p.y};
}

// Draws text whose height is given in mm, independent of the device resolution: render at 10x in a scaled frame.
void textMm(QPainter& p, QPointF at, double heightMm, const QString& t, bool bold = false, Qt::Alignment align = Qt::AlignLeft | Qt::AlignBottom) {
    p.save();
    p.translate(at);
    p.scale(0.1, 0.1);
    QFont f("Arial");
    f.setPixelSize(std::max(1, static_cast<int>(std::lround(heightMm * 10))));
    f.setBold(bold);
    p.setFont(f);
    const QRectF box = (align & Qt::AlignRight) ? QRectF(-4000, -heightMm * 14, 4000, heightMm * 14)
                                                : QRectF(0, -heightMm * 14, 4000, heightMm * 14);
    p.drawText(box, align, t);
    p.restore();
}

}  // namespace

void paintBoard(QPainter& p, const formboard::Board& b, const QString& title) {
    const double W = b.settings.width, H = b.settings.height;
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::TextAntialiasing, true);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(0xf3, 0xea, 0xd7));  // board
    p.drawRect(QRectF(0, 0, W, H));
    p.setPen(QPen(QColor(0xe0, 0xd2, 0xb4), 0.3));
    for (double x = 50; x < W; x += 50) p.drawLine(QPointF(x, 0), QPointF(x, H));
    for (double y = 50; y < H; y += 50) p.drawLine(QPointF(0, y), QPointF(W, y));
    p.setPen(QPen(QColor(0x6b, 0x4f, 0x2a), 0.8));
    p.setBrush(Qt::NoBrush);
    p.drawRect(QRectF(0, 0, W, H));
    p.setPen(QColor(0x40, 0x30, 0x20));
    textMm(p, {8, 12}, 6, title, true);
    textMm(p, {8, 20}, 3.5, QObject::tr("Formboard 1:1 - board %1 x %2 mm").arg(W).arg(H));

    // Coverings under the bundles, bundles, then labels.
    for (const formboard::CoverMark& c : b.coverings) {
        p.setPen(QPen(QColor(0x1f, 0x6f, 0xeb, 110), c.width, Qt::SolidLine, Qt::FlatCap));
        p.drawLine(Q(c.a), Q(c.b));
    }
    for (const formboard::Run& r : b.runs) {
        const double w = std::max(1.5, r.diameter);
        if (r.flat) {  // NET-22: a flat cable laid flat, grey, with the red edge of conductor 1
            p.setPen(QPen(QColor(0x9c, 0xa3, 0xaf), w, Qt::SolidLine, Qt::FlatCap));
            p.drawLine(Q(r.a), Q(r.b));
            const double len = std::hypot(r.b.x - r.a.x, r.b.y - r.a.y);
            if (len > 1e-6) {
                const QPointF n((r.a.y - r.b.y) / len * (w / 2 - 0.4), (r.b.x - r.a.x) / len * (w / 2 - 0.4));
                p.setPen(QPen(QColor(0xd0, 0x10, 0x10), 0.8, Qt::SolidLine, Qt::FlatCap));
                p.drawLine(Q(r.a) + n, Q(r.b) + n);
            }
            continue;
        }
        p.setPen(QPen(r.loopCut ? QColor(0xb4, 0x53, 0x09) : QColor(0xc2, 0x41, 0x0c), w, r.loopCut ? Qt::DashLine : Qt::SolidLine, Qt::RoundCap));
        p.drawLine(Q(r.a), Q(r.b));
    }
    p.setPen(QColor(0x20, 0x20, 0x20));
    for (const formboard::Run& r : b.runs) {
        const QPointF m = (Q(r.a) + Q(r.b)) / 2;
        double ang = std::atan2(r.b.y - r.a.y, r.b.x - r.a.x) * 180.0 / 3.14159265358979;
        if (ang > 90) ang -= 180;
        if (ang < -90) ang += 180;
        p.save();
        p.translate(m);
        p.rotate(ang);
        textMm(p, {-30, -std::max(1.5, r.diameter) / 2 - 1.5}, 4,
               r.name.empty() ? QString() : qs(r.name) + "  " + qs(formboard::lengthText(b.units, r.length)) + " " + b.units.lengthUnit(), true);
        QStringList wires;
        for (const std::string& w : r.wires) wires << qs(w);
        QString list = wires.join(" ");
        if (list.size() > 60) list = list.left(57) + "...";
        textMm(p, {-30, std::max(1.5, r.diameter) / 2 + 4.5}, 2.5, list);
        p.restore();
    }
    // Ties across the bundle; covering start and end marks with their distance from node a of the segment.
    auto across = [&](core::Point2 at, double angle, double half) {
        const QPointF n(-std::sin(angle) * half, std::cos(angle) * half);
        p.drawLine(Q(at) - n, Q(at) + n);
    };
    p.setPen(QPen(QColor(0x15, 0x80, 0x3d), 0.9, Qt::SolidLine, Qt::FlatCap));
    for (const formboard::Tie& t : b.ties) across(t.at, t.angle, 4);
    const auto mmText = [&](double v) { return qs(formboard::lengthText(b.units, v)); };  // PRJ-10
    for (const formboard::CoverMark& c : b.coverings) {
        p.setPen(QPen(QColor(0x1d, 0x4e, 0xd8), 0.6));
        across(c.a, c.angle, c.width / 2 + 2);
        across(c.b, c.angle, c.width / 2 + 2);
        p.setPen(QColor(0x1d, 0x4e, 0xd8));
        const QPointF n(-std::sin(c.angle), std::cos(c.angle));
        const QPointF off = n * (c.width / 2 + 5);
        textMm(p, Q(c.a) + off, 2.5, qs(c.part) + "  " + mmText(c.start));
        textMm(p, Q(c.b) + off, 2.5, mmText(c.end));
    }
    // Labels (LBL-05): a tag across the bundle with the label texts beside it.
    for (const formboard::LabelMark& m : b.labels) {
        const bool marker = m.kind == "wire marker";
        const QColor c = marker ? QColor(0x0f, 0x76, 0x6e) : QColor(0xb9, 0x1c, 0x1c);
        p.setPen(QPen(c, 0.5));
        p.setBrush(Qt::white);
        p.save();
        p.translate(Q(m.at));
        p.rotate(m.angle * 180.0 / 3.14159265358979);
        p.drawRect(QRectF(-2, -6, 4, 12));
        p.restore();
        QStringList texts;
        for (const std::string& t : m.texts) texts << qs(t).replace('\n', ' ');
        QString list = texts.join(" ");
        if (list.size() > 50) list = list.left(47) + "...";
        p.setPen(c);
        const QPointF n(-std::sin(m.angle), std::cos(m.angle));
        textMm(p, Q(m.at) + n * 11 + QPointF(-2, 0), 2.5, QStringLiteral("[%1]").arg(list));
    }
    // Wires leaving each branch, along the run, small.
    p.setPen(QColor(0x5b, 0x21, 0xb6));
    for (const formboard::BranchExit& e : b.exits) {
        QStringList wires;
        for (const std::string& w : e.wires) wires << qs(w);
        QString list = wires.join(" ");
        if (list.size() > 40) list = list.left(37) + "...";
        double ang = e.angle * 180.0 / 3.14159265358979;
        const bool flip = ang > 90 || ang < -90;
        if (flip) ang += 180;
        p.save();
        p.translate(Q(e.at));
        p.rotate(ang);
        // Above the run name label (4 mm text just over the bundle), so short runs stay readable.
        textMm(p, {flip ? -2.0 : 2.0, -(e.diameter / 2 + 8.0)}, 2.2, list, false, flip ? (Qt::AlignRight | Qt::AlignBottom) : (Qt::AlignLeft | Qt::AlignBottom));
        p.restore();
    }
    // Holders: 40 x 20 mm behind the connector, along its run.
    for (const formboard::Holder& h : b.holders) {
        p.save();
        p.translate(Q(h.at));
        p.rotate(h.angle * 180.0 / 3.14159265358979);
        p.setPen(QPen(QColor(0x20, 0x20, 0x20), 0.6));
        p.setBrush(QColor(0xdb, 0xe8, 0xff));
        p.drawRect(QRectF(-40, -10, 40, 20));
        p.restore();
        p.setPen(QColor(0x10, 0x10, 0x10));
        textMm(p, Q(h.at) + QPointF(-20, -14), 5, qs(h.refdes), true);
        textMm(p, Q(h.at) + QPointF(-20, -8.5), 3, qs(h.part));
        // FRM-05: the face from the wire side, key up, beyond the holder.
        const formboard::FaceGeometry g = formboard::faceGeometry(h);
        if (g.outline.empty()) continue;
        p.setPen(QPen(QColor(0x20, 0x20, 0x20), 0.4));
        p.setBrush(QColor(0xff, 0xff, 0xff, 0xd0));
        if (g.outline == "circular") p.drawEllipse(Q(g.centre), g.radius, g.radius);
        if (!g.polygon.empty()) {
            QPolygonF poly;
            for (const core::Point2& q : g.polygon) poly << Q(q);
            p.drawPolygon(poly);
        }
        p.setBrush(Qt::NoBrush);
        for (const auto& c : g.cavities) {
            p.setPen(QPen(QColor(0x20, 0x20, 0x20), 0.25));
            p.drawEllipse(Q(c.at), g.cavityRadius, g.cavityRadius);
            if (g.cavityRadius > 0.8) textMm(p, Q(c.at) + QPointF(-g.cavityRadius * 0.7, g.cavityRadius * 0.45), g.cavityRadius * 0.9, qs(c.name));
        }
        QPolygonF key;
        for (const core::Point2& q : g.key) key << Q(q);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0xf5, 0x9e, 0x0b));
        p.drawPolygon(key);
        p.setPen(QColor(0x10, 0x10, 0x10));
        textMm(p, Q(h.faceAt) + QPointF(-h.faceSize / 2, h.faceSize / 2), 2.5,
               QObject::tr("%1 wire side, key up").arg(qs(h.refdes)));
    }
    for (const auto& [pt, label] : b.nodeLabels) textMm(p, Q(pt) + QPointF(4, -4), 3.5, qs(label));
    // Pegs on top: 4 mm, with a cross for the drill centre.
    for (const formboard::Peg& peg : b.pegs) {
        p.setPen(QPen(Qt::black, 0.3));
        p.setBrush(peg.reason == "run" ? QColor(0x40, 0x40, 0x40) : Qt::black);
        p.drawEllipse(Q(peg.at), 2, 2);
        p.setPen(QPen(Qt::white, 0.25));
        p.drawLine(Q(peg.at) + QPointF(-1.2, 0), Q(peg.at) + QPointF(1.2, 0));
        p.drawLine(Q(peg.at) + QPointF(0, -1.2), Q(peg.at) + QPointF(0, 1.2));
    }
}

core::Result<int> exportBoardPdf(const formboard::Board& b, const QString& title, const QString& file, std::optional<QPageSize> tile) {
    constexpr double kRes = 600.0;  // dpi
    const double k = kRes / 25.4;   // device px per mm
    QPdfWriter pdf(file);
    pdf.setResolution(static_cast<int>(kRes));
    pdf.setCreator(QStringLiteral("lvdHarness %1").arg(LVD_VERSION_FULL));
    pdf.setTitle(title);
    pdf.setPageMargins(QMarginsF(0, 0, 0, 0));
    const double W = b.settings.width, H = b.settings.height;
    if (!tile) {  // one sheet: the board plus a 10 mm border
        pdf.setPageSize(QPageSize(QSizeF(W + 20, H + 20), QPageSize::Millimeter, QStringLiteral("Board"), QPageSize::ExactMatch));
        QPainter p;
        if (!p.begin(&pdf)) return core::fail(core::ErrorCode::Io, "cannot write the PDF file");
        p.scale(k, k);
        p.translate(10, 10);
        paintBoard(p, b, title);
        p.end();
        return 1;
    }
    pdf.setPageSize(*tile);
    pdf.setPageOrientation(QPageLayout::Landscape);
    const QSizeF page = tile->size(QPageSize::Millimeter);
    const double pw = std::max(page.width(), page.height()), ph = std::min(page.width(), page.height());
    constexpr double kMargin = 8.0, kOverlap = 10.0;
    const double vw = pw - 2 * kMargin, vh = ph - 2 * kMargin;  // board area visible on one page
    const int cols = static_cast<int>(std::ceil((W - kOverlap) / (vw - kOverlap))), rows = static_cast<int>(std::ceil((H - kOverlap) / (vh - kOverlap)));
    QPainter p;
    if (!p.begin(&pdf)) return core::fail(core::ErrorCode::Io, "cannot write the PDF file");
    int n = 0;
    for (int r = 0; r < std::max(rows, 1); ++r)
        for (int c = 0; c < std::max(cols, 1); ++c) {
            if (n++) pdf.newPage();
            const double ox = c * (vw - kOverlap), oy = r * (vh - kOverlap);
            p.resetTransform();
            p.scale(k, k);
            p.save();
            p.setClipRect(QRectF(kMargin, kMargin, vw, vh));
            p.translate(kMargin - ox, kMargin - oy);
            paintBoard(p, b, title);
            p.restore();
            // Alignment marks: crosses at the corners of the overlap bands, and the tile frame.
            p.setPen(QPen(Qt::black, 0.2));
            p.setBrush(Qt::NoBrush);
            p.drawRect(QRectF(kMargin, kMargin, vw, vh));
            for (double x : {kMargin + kOverlap / 2, kMargin + vw - kOverlap / 2})
                for (double y : {kMargin + kOverlap / 2, kMargin + vh - kOverlap / 2}) {
                    p.drawLine(QPointF(x - 4, y), QPointF(x + 4, y));
                    p.drawLine(QPointF(x, y - 4), QPointF(x, y + 4));
                    p.drawEllipse(QPointF(x, y), 1.5, 1.5);
                }
            textMm(p, {kMargin, kMargin - 1.5}, 3,
                   QObject::tr("%1 - tile row %2, column %3 (%4 x %5) - 1:1, overlap %6 mm: align the crosses")
                       .arg(title).arg(r + 1).arg(c + 1).arg(rows).arg(cols).arg(kOverlap));
            // A 100 mm scale bar to check the print scale.
            p.setPen(QPen(Qt::black, 0.4));
            const QPointF s0(pw - kMargin - 100, ph - kMargin / 2);
            p.drawLine(s0, s0 + QPointF(100, 0));
            p.drawLine(s0 + QPointF(0, -1.5), s0 + QPointF(0, 1.5));
            p.drawLine(s0 + QPointF(100, -1.5), s0 + QPointF(100, 1.5));
            textMm(p, s0 + QPointF(30, -1), 2.5, QObject::tr("100 mm"));
        }
    p.end();
    return n;
}

// ---- scene -----------------------------------------------------------------------------------------------------

namespace {

class BoardItem final : public QGraphicsItem {
public:
    explicit BoardItem(const formboard::Board& b, QString title) : m_board(b), m_title(std::move(title)) { setZValue(0); }
    QRectF boundingRect() const override { return QRectF(-5, -5, m_board.settings.width + 10, m_board.settings.height + 10); }
    void paint(QPainter* p, const QStyleOptionGraphicsItem*, QWidget*) override { paintBoard(*p, m_board, m_title); }

private:
    const formboard::Board& m_board;
    QString m_title;
};

// Invisible grip on a node: dragging it rotates the branch (layout::dragNodes).
class NodeGrip final : public QGraphicsEllipseItem {
public:
    NodeGrip(core::Id id, QPointF at) : QGraphicsEllipseItem(-7, -7, 14, 14), m_id(std::move(id)) {
        setPos(at);
        setPen(Qt::NoPen);
        setBrush(QColor(0x1f, 0x6f, 0xeb, 40));
        setFlags(ItemIsMovable | ItemIsSelectable);
        setZValue(5);
        setCursor(Qt::OpenHandCursor);
        setToolTip(QObject::tr("Drag to rotate this branch; lengths stay as they are"));
    }
    const core::Id& id() const { return m_id; }

private:
    core::Id m_id;
};

// FRM-04: grip on a peg: drag it to move the peg, Delete or right-click to remove it.
class PegGrip final : public QGraphicsEllipseItem {
public:
    PegGrip(QPointF at, bool manual) : QGraphicsEllipseItem(-3.5, -3.5, 7, 7) {
        setPos(at);
        setPen(Qt::NoPen);
        setBrush(QColor(0xf5, 0x9e, 0x0b, manual ? 70 : 0));  // pegs placed by hand are tinted
        setFlags(ItemIsMovable | ItemIsSelectable);
        setZValue(6);
        setCursor(Qt::SizeAllCursor);
        setToolTip(manual ? QObject::tr("Peg placed by hand: drag to move it, Delete or right-click to remove it")
                          : QObject::tr("Proposed peg: drag to move it, Delete or right-click to remove it"));
    }
};

}  // namespace

FormboardScene::FormboardScene(Session& session, QObject* parent) : QGraphicsScene(parent), m_session(session) {
    setItemIndexMethod(QGraphicsScene::NoIndex);
    setBackgroundBrush(QColor(0x9a, 0xa3, 0xae));
    connect(&session, &Session::currentChanged, this, &FormboardScene::scheduleRebuild);
    connect(&session, &Session::harnessChanged, this, &FormboardScene::scheduleRebuild);
    connect(&session, &Session::projectChanged, this, &FormboardScene::scheduleRebuild);  // display units
}

FormboardScene::~FormboardScene() {
    clear();
}

void FormboardScene::scheduleRebuild() {
    if (m_pending) return;
    m_pending = true;
    QMetaObject::invokeMethod(this, &FormboardScene::rebuild, Qt::QueuedConnection);
}

void FormboardScene::rebuild() {
    m_pending = false;
    clear();
    core::HarnessDocument* d = m_session.current();
    if (!d) {
        m_board = {};
        return;
    }
    const core::Harness& h = d->harness();
    m_board = formboard::build(h, &m_session.library(), DisplayUnits::coreUnits(m_session));  // PRJ-10 texts
    m_title = qs(h.info.partNumber.empty() ? h.info.title : h.info.partNumber + " " + h.info.revision + "  " + h.info.title);
    addItem(new BoardItem(m_board, m_title));
    if (!m_board.problem.empty() && h.segments.empty()) return;
    const layout::Flat flat = layout::flatten(h);
    for (const auto& [id, p] : flat.pos) addItem(new NodeGrip(id, QPointF(p.x + m_board.offset.x, p.y + m_board.offset.y)));
    for (const formboard::Peg& peg : m_board.pegs) addItem(new PegGrip(QPointF(peg.at.x, peg.at.y), peg.reason == "manual"));
    setSceneRect(QRectF(-100, -100, m_board.settings.width + 200, m_board.settings.height + 200));
}

void FormboardScene::mousePressEvent(QGraphicsSceneMouseEvent* event) {
    QGraphicsScene::mousePressEvent(event);
    m_press.clear();
    m_pegPress.reset();
    for (QGraphicsItem* it : selectedItems()) {
        if (auto* g = dynamic_cast<NodeGrip*>(it)) m_press.insert(qs(g->id()), g->pos());
        if (auto* pg = dynamic_cast<PegGrip*>(it); pg && pg->isUnderMouse()) m_pegPress = pg->pos();
    }
}

void FormboardScene::mouseDoubleClickEvent(QGraphicsSceneMouseEvent* event) {
    // FRM-04: a double click on the board adds a peg there.
    for (QGraphicsItem* it : items(event->scenePos()))
        if (dynamic_cast<PegGrip*>(it) || dynamic_cast<NodeGrip*>(it)) return QGraphicsScene::mouseDoubleClickEvent(event);
    addPegAt(event->scenePos());
    event->accept();
}

bool FormboardScene::addPegAt(QPointF at) {
    core::HarnessDocument* d = m_session.current();
    if (!d || m_board.runs.empty()) return false;
    auto r = formboard::addPeg(*d, m_board, {at.x(), at.y()});
    if (!r) emit message(qs(r.error().message));
    return r.has_value();
}

bool FormboardScene::removePegAt(QPointF at) {
    core::HarnessDocument* d = m_session.current();
    if (!d) return false;
    auto r = formboard::removePeg(*d, m_board, {at.x(), at.y()});
    if (!r) emit message(qs(r.error().message));
    return r.has_value();
}

void FormboardScene::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Delete || event->key() == Qt::Key_Backspace) {
        QList<QPointF> pegs;
        for (QGraphicsItem* it : selectedItems())
            if (auto* pg = dynamic_cast<PegGrip*>(it)) pegs << pg->pos();
        if (!pegs.isEmpty()) {
            for (const QPointF& p : pegs) removePegAt(p);  // each rebuilds the board; positions stay valid
            event->accept();
            return;
        }
    }
    QGraphicsScene::keyPressEvent(event);
}

void FormboardScene::contextMenuEvent(QGraphicsSceneContextMenuEvent* event) {
    core::HarnessDocument* d = m_session.current();
    if (!d || m_board.runs.empty()) return;
    const QPointF at = event->scenePos();
    bool onPeg = false;
    for (QGraphicsItem* it : items(at)) onPeg = onPeg || dynamic_cast<PegGrip*>(it);
    QMenu menu;
    QAction* remove = onPeg ? menu.addAction(tr("Remove Peg")) : nullptr;
    QAction* add = onPeg ? nullptr : menu.addAction(tr("Add Peg Here"));
    menu.addSeparator();
    QAction* reset = menu.addAction(tr("Reset Pegs to the Proposed Ones"));
    reset->setEnabled(!d->harness().board.extraPegs.empty() || !d->harness().board.removedPegs.empty());
    QAction* chosen = menu.exec(event->screenPos());
    if (chosen && chosen == remove) removePegAt(at);
    if (chosen && chosen == add) addPegAt(at);
    if (chosen == reset) formboard::resetPegs(*d);
    event->accept();
}

void FormboardScene::mouseReleaseEvent(QGraphicsSceneMouseEvent* event) {
    QGraphicsScene::mouseReleaseEvent(event);
    // FRM-04: a peg dragged somewhere else.
    if (m_pegPress) {
        const QPointF from = *m_pegPress;
        m_pegPress.reset();
        for (QGraphicsItem* it : selectedItems())
            if (auto* pg = dynamic_cast<PegGrip*>(it); pg && pg->pos() != from) {
                if (core::HarnessDocument* d = m_session.current())
                    if (auto r = formboard::movePeg(*d, m_board, {from.x(), from.y()}, {pg->pos().x(), pg->pos().y()}); !r) {
                        emit message(qs(r.error().message));
                        scheduleRebuild();
                    }
                m_press.clear();
                return;
            }
    }
    std::vector<std::pair<core::Id, core::Point2>> moves;
    for (QGraphicsItem* it : selectedItems())
        if (auto* g = dynamic_cast<NodeGrip*>(it)) {
            const auto pr = m_press.find(qs(g->id()));
            if (pr != m_press.end() && *pr != g->pos())
                moves.push_back({g->id(), {g->pos().x() - m_board.offset.x, g->pos().y() - m_board.offset.y}});
        }
    m_press.clear();
    if (!moves.empty())
        if (core::HarnessDocument* d = m_session.current()) layout::dragNodes(*d, moves, false);  // on the board a drag only turns branches
}

// ---- page ------------------------------------------------------------------------------------------------------

FormboardPage::FormboardPage(Session& session, QWidget* parent) : QWidget(parent), m_session(session) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    auto* bar = new QHBoxLayout;
    bar->setContentsMargins(6, 4, 6, 0);
    auto spin = [&](const QString& label, double max) {
        bar->addWidget(new QLabel(label, this));
        auto* s = new QDoubleSpinBox(this);
        s->setRange(10, max);
        s->setDecimals(0);
        s->setSuffix(" mm");
        s->setSingleStep(50);
        bar->addWidget(s);
        connect(s, &QDoubleSpinBox::editingFinished, this, &FormboardPage::applySettings);
        return s;
    };
    m_width = spin(tr("Board:"), 20000);
    bar->addWidget(new QLabel(QStringLiteral("x"), this));
    m_height = spin(QString(), 20000);
    m_spacing = spin(tr("Max peg spacing:"), 2000);
    bar->addSpacing(16);
    m_status = new QLabel(this);
    bar->addWidget(m_status, 1);
    auto* fit = new QPushButton(tr("Fit to Board"), this);
    fit->setObjectName("fitToBoard");
    fit->setToolTip(tr("When the harness does not fit, turn it and if needed fold it at a node so that it does; lengths do not "
                       "change (FRM-03). One undo step."));
    bar->addWidget(fit);
    connect(fit, &QPushButton::clicked, this, &FormboardPage::fitToBoard);
    m_tile = new QComboBox(this);
    m_tile->addItem(tr("Tiles A3"), static_cast<int>(QPageSize::A3));
    m_tile->addItem(tr("Tiles A4"), static_cast<int>(QPageSize::A4));
    m_tile->setCurrentIndex(std::max(0, m_tile->findData(QSettings().value("formboard/tile", static_cast<int>(QPageSize::A3)).toInt())));
    bar->addWidget(m_tile);
    QToolButton* tiled = iconButton(this, Icon::ExportTiledPdf, tr("PDF 1:1 Tiled..."), tr("Full scale on sheets of the chosen size, to tape together"));
    QToolButton* sheet = iconButton(this, Icon::ExportPdf, tr("PDF 1:1 Sheet..."), tr("Full scale on one sheet as large as the board, for a plotter"));
    QToolButton* dxf = iconButton(this, Icon::ExportDxf, tr("DXF..."));
    QToolButton* csv = iconButton(this, Icon::PegList, tr("Peg List..."));
    for (QToolButton* b : {tiled, sheet, dxf, csv}) bar->addWidget(b);
    layout->addLayout(bar);
    m_scene = new FormboardScene(session, this);
    connect(m_scene, &FormboardScene::message, this, &FormboardPage::message);
    m_view = new NetlistView(m_scene, this);
    m_view->setDragMode(QGraphicsView::NoDrag);
    layout->addWidget(m_view, 1);

    connect(tiled, &QPushButton::clicked, this, [this] { exportPdf(true); });
    connect(sheet, &QPushButton::clicked, this, [this] { exportPdf(false); });
    connect(dxf, &QPushButton::clicked, this, [this] { exportText(true); });
    connect(csv, &QPushButton::clicked, this, [this] { exportText(false); });
    connect(m_tile, &QComboBox::currentIndexChanged, this, [this] { QSettings().setValue("formboard/tile", m_tile->currentData().toInt()); });
    auto later = [this] { QMetaObject::invokeMethod(this, &FormboardPage::refresh, Qt::QueuedConnection); };
    connect(&session, &Session::harnessChanged, this, later);
    connect(&session, &Session::currentChanged, this, later);
}

bool FormboardPage::fitToBoard() {
    core::HarnessDocument* d = m_session.current();
    if (!d) return false;
    if (d->harness().segments.empty()) {
        emit message(tr("The harness has no topology: draw it in the Layout stage."));
        return false;
    }
    if (formboard::build(d->harness(), &m_session.library()).fits) {
        emit message(tr("The harness already fits the board."));
        return true;
    }
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const auto proposal = formboard::fitToBoard(d->harness(), &m_session.library());
    QApplication::restoreOverrideCursor();
    if (!proposal) {
        emit message(tr("No way to fold the harness onto this board was found: use a larger board, or turn branches by dragging."));
        return false;
    }
    formboard::applyFit(*d, *proposal);
    emit message(tr("Fits the board: %1 (%2 x %3 mm). Undo restores the previous layout.")
                     .arg(qs(proposal->description))
                     .arg(std::lround(proposal->width))
                     .arg(std::lround(proposal->height)));
    return true;
}

void FormboardPage::refresh() {
    core::HarnessDocument* d = m_session.current();
    m_filling = true;
    if (d) {
        m_width->setValue(d->harness().board.width);
        m_height->setValue(d->harness().board.height);
        m_spacing->setValue(d->harness().board.pegSpacing);
    }
    m_filling = false;
    m_scene->rebuild();
    const formboard::Board& b = m_scene->board();
    if (!d) m_status->clear();
    else if (!b.problem.empty()) m_status->setText("<span style='color:#b45309'>" + qs(b.problem).toHtmlEscaped() + "</span>");
    else m_status->setText(tr("%n peg(s), %1 holders; harness %2 x %3 mm, fits the board", nullptr, static_cast<int>(b.pegs.size()))
                               .arg(b.holders.size())
                               .arg(std::lround(b.max.x - b.min.x))
                               .arg(std::lround(b.max.y - b.min.y)));
}

void FormboardPage::zoomToFit() {
    m_view->fitInView(m_scene->sceneRect(), Qt::KeepAspectRatio);
}

void FormboardPage::applySettings() {
    core::HarnessDocument* d = m_session.current();
    if (!d || m_filling) return;
    core::BoardSettings s = d->harness().board;  // keeps the pegs changed by hand
    s.width = m_width->value();
    s.height = m_height->value();
    s.pegSpacing = m_spacing->value();
    if (s == d->harness().board) return;
    core::CommandList cmds;
    cmds.push_back(std::make_unique<core::SetBoardCommand>(s));
    d->execute("Board settings", std::move(cmds));
}

void FormboardPage::exportPdf(bool tiled) {
    core::HarnessDocument* d = m_session.current();
    if (!d) return;
    const formboard::Board& b = m_scene->board();
    if (b.runs.empty()) {
        emit message(qs(b.problem));
        return;
    }
    const QString base = qs(d->harness().info.partNumber.empty() ? "formboard" : d->harness().info.partNumber + "_formboard");
    const QString file = QFileDialog::getSaveFileName(this, tr("Export Formboard PDF"), base + ".pdf", tr("PDF (*.pdf)"));
    if (file.isEmpty()) return;
    std::optional<QPageSize> tile;
    if (tiled) tile = QPageSize(static_cast<QPageSize::PageSizeId>(m_tile->currentData().toInt()));
    auto r = exportBoardPdf(b, qs(d->harness().info.title), file, tile);
    emit message(r ? tr("%n page(s) written to %1 (print at 100 %, no scaling)", nullptr, *r).arg(file) : tr("Export failed: %1").arg(qs(r.error().message)));
}

void FormboardPage::exportText(bool asDxf) {
    core::HarnessDocument* d = m_session.current();
    if (!d) return;
    const formboard::Board& b = m_scene->board();
    if (b.runs.empty()) {
        emit message(qs(b.problem));
        return;
    }
    const QString base = qs(d->harness().info.partNumber.empty() ? "formboard" : d->harness().info.partNumber + "_formboard");
    const QString file = QFileDialog::getSaveFileName(this, asDxf ? tr("Export Formboard DXF") : tr("Export Peg List"),
                                                      base + (asDxf ? ".dxf" : "_pegs.csv"), asDxf ? tr("DXF (*.dxf)") : tr("CSV (*.csv)"));
    if (file.isEmpty()) return;
    const std::string text = asDxf ? formboard::dxf(b, d->harness().info.title) : formboard::pegCsv(b);
    auto r = core::writeTextFileAtomic(std::filesystem::path(file.toStdWString()), text);
    emit message(r ? tr("Written to %1").arg(file) : tr("Export failed: %1").arg(qs(r.error().message)));
}

}  // namespace lvd::app
