// SPDX-License-Identifier: Apache-2.0
#include "app/layout_page.h"

#include <QGraphicsLineItem>
#include <QGraphicsObject>
#include <QGraphicsSceneContextMenuEvent>
#include <QGraphicsSceneHoverEvent>
#include <QGraphicsSceneMouseEvent>
#include <QMenu>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLocale>
#include <QPainter>
#include <QSplitter>
#include <QTabWidget>
#include <QTableWidget>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <numbers>

#include "app/netlist_scene.h"
#include "app/selection.h"
#include "app/icons.h"
#include "app/session.h"
#include "app/units.h"
#include "layout/layout.h"
#include "lib/part.h"

namespace lvd::app {

namespace {

QString qs(const std::string& s) {
    return QString::fromStdString(s);
}

constexpr double kGrid = 10.0;
constexpr double kLengthStep = 5.0;  // new segments: drawn distance rounded to 5 mm

double snapTo(double v, double step) {
    return std::round(v / step) * step;
}

QString mm(double v) {
    return QLocale().toString(v, 'f', std::fabs(v - std::round(v)) < 1e-9 ? 0 : 1);
}

// PRJ-10: the display units of the open project, set by the scene on every rebuild (the items have no session).
DisplayUnits s_units;

// A length with its unit, as the drawing labels show it.
QString lengthLabel(double v) {
    return s_units.inches ? s_units.length(v) + " in" : mm(v) + " mm";
}

using layout::BundlePart;

QString typeName(BundlePart t) {
    switch (t) {
        case BundlePart::HeatShrink: return QObject::tr("Heat-shrink sleeve");
        case BundlePart::Braid: return QObject::tr("Braided sleeve");
        case BundlePart::Tube: return QObject::tr("Convoluted tube");
        case BundlePart::Tape: return QObject::tr("Tape");
        case BundlePart::OtherCovering: return QObject::tr("Covering");
        case BundlePart::Tie: return QObject::tr("Cable tie");
        case BundlePart::Clamp: return QObject::tr("Clamp");
        case BundlePart::TieBase: return QObject::tr("Tie base");
        case BundlePart::Grommet: return QObject::tr("Grommet");
    }
    return {};
}

// Notes of a part-less covering (file content: English).
std::string typeNote(BundlePart t) {
    switch (t) {
        case BundlePart::HeatShrink: return "heat-shrink sleeve";
        case BundlePart::Braid: return "braided sleeve";
        case BundlePart::Tube: return "convoluted tube";
        case BundlePart::Tape: return "tape";
        default: return {};
    }
}

// Type of a covering: from its library part, else from the note a part-less one was given.
std::optional<BundlePart> coveringType(const lib::Library& lib, const core::Covering& c) {
    if (auto p = lib.resolve(c.part))
        if (auto t = layout::bundlePartOf(*p)) return t;
    for (BundlePart t : {BundlePart::HeatShrink, BundlePart::Braid, BundlePart::Tube, BundlePart::Tape})
        if (c.notes == typeNote(t)) return t;
    return std::nullopt;
}

double wallOf(const lib::Library& lib, const core::PartRef& part) {
    auto p = lib.resolve(part);
    return p ? 2 * std::max(0.0, p->attributes.num("wall_mm", 0.0)) : 0.0;
}

}  // namespace

// ---- items -----------------------------------------------------------------------------------------------------

class LayoutNodeItem final : public QGraphicsObject {
public:
    LayoutNodeItem(LayoutScene* scene, core::Node node, QString label)
        : m_scene(scene), m_node(std::move(node)), m_label(std::move(label)) {
        setFlags(ItemIsMovable | ItemIsSelectable | ItemSendsGeometryChanges);
        setZValue(2);
    }
    const core::Node& node() const { return m_node; }
    bool isBranch() const { return m_node.kind == core::NodeKind::Branch; }

    QRectF boundingRect() const override { return isBranch() ? QRectF(-8, -8, 16, 16) : QRectF(-40, -14, 80, 28); }
    QPainterPath shape() const override {
        QPainterPath p;
        if (isBranch()) p.addEllipse(QPointF(0, 0), 7, 7);
        else p.addRoundedRect(QRectF(-36, -11, 72, 22), 4, 4);
        return p;
    }
    void paint(QPainter* p, const QStyleOptionGraphicsItem*, QWidget*) override {
        p->setRenderHint(QPainter::Antialiasing, true);
        const QColor ink(0x1c, 0x24, 0x30), accent(0x1f, 0x6f, 0xeb);
        p->setPen(QPen(isSelected() ? accent : ink, isSelected() ? 2 : 1.2));
        if (isBranch()) {
            p->setBrush(ink);
            p->drawEllipse(QPointF(0, 0), 5, 5);
            return;
        }
        p->setBrush(m_node.kind == core::NodeKind::Connector ? QColor(0xdb, 0xe8, 0xff) : QColor(0xf6, 0xf7, 0xf9));
        p->drawRoundedRect(QRectF(-36, -11, 72, 22), 4, 4);
        QFont f = p->font();
        f.setPixelSize(11);
        f.setBold(true);
        p->setFont(f);
        p->setPen(ink);
        p->drawText(QRectF(-36, -11, 72, 22), Qt::AlignCenter, m_label);
    }

protected:
    QVariant itemChange(GraphicsItemChange change, const QVariant& value) override {
        if (change == ItemPositionChange) return m_scene->constrainNode(this, value.toPointF());
        if (change == ItemPositionHasChanged) m_scene->nodeMoved(this);
        return QGraphicsObject::itemChange(change, value);
    }

private:
    LayoutScene* m_scene;
    core::Node m_node;
    QString m_label;
};

class LayoutSegmentItem final : public QGraphicsItem {
public:
    // `symbol`: scale of the texts and node boxes (1 on a harness of usual size, smaller on a small one).
    LayoutSegmentItem(core::Segment s, QString suffix, double width, double symbol = 1.0)
        : m_segment(std::move(s)), m_suffix(std::move(suffix)), m_width(width), m_length(m_segment.length), m_k(symbol) {
        setFlags(ItemIsSelectable);
        setZValue(1);
        setToolTip(label() + "\n" +
                   (m_segment.fixed ? QObject::tr("Fixed length: kept when a node is dragged, the segment turns")
                                    : QObject::tr("Free length: dragging a node stretches the segment")));
    }
    const core::Segment& segment() const { return m_segment; }
    double width() const { return m_width; }
    double symbolScale() const { return m_k; }
    // Point at `mm` from node a, as a fraction of the stored length along the drawn line (coverings, ties).
    QPointF pointAt(double mm) const {
        const double l = m_segment.length > 0 ? m_segment.length : 1.0;
        return m_a + (m_b - m_a) * std::clamp(mm / l, 0.0, 1.0);
    }
    // Distance from node a (mm of the stored length) of the point of the line nearest to `p`.
    double mmAt(QPointF p) const {
        const QPointF d = m_b - m_a;
        const double l2 = QPointF::dotProduct(d, d);
        const double t = l2 > 1e-9 ? std::clamp(QPointF::dotProduct(p - m_a, d) / l2, 0.0, 1.0) : 0.0;
        return t * m_segment.length;
    }
    double angleDegrees() const { return std::atan2(m_b.y() - m_a.y(), m_b.x() - m_a.x()) * 180.0 / std::numbers::pi; }
    QString label() const { return qs(m_segment.name) + "  " + lengthLabel(m_length) + m_suffix; }
    // Live length while a node is dragged (NET-17).
    void setLength(double length) {
        if (length == m_length) return;
        m_length = length;
        update();
    }
    // `boxA`/`boxB`: a node drawn as a box (72 x 22) at that end, else a dot; the label keeps clear of them.
    void setEnds(QPointF a, QPointF b, bool boxA = false, bool boxB = false) {
        prepareGeometryChange();
        m_a = a;
        m_b = b;
        m_boxA = boxA;
        m_boxB = boxB;
        refreshParts();
    }
    void refreshParts();
    // The label (up to 180 px) turns with the segment: room for it in every direction.
    QRectF boundingRect() const override {
        const double r = 100 * m_k;
        return QRectF(m_a, m_b).normalized().adjusted(-r, -r, r, r);
    }
    QPainterPath shape() const override {
        QPainterPath path(m_a);
        path.lineTo(m_b);
        QPainterPathStroker st;
        st.setWidth(std::max(10.0, m_width + 6));
        return st.createStroke(path);
    }
    void paint(QPainter* p, const QStyleOptionGraphicsItem*, QWidget*) override {
        p->setRenderHint(QPainter::Antialiasing, true);
        if (isSelected()) {
            p->setPen(QPen(QColor(0x1f, 0x6f, 0xeb, 90), m_width + 8, Qt::SolidLine, Qt::RoundCap));
            p->drawLine(m_a, m_b);
        }
        p->setPen(QPen(QColor(0xc2, 0x41, 0x0c), m_width, Qt::SolidLine, Qt::RoundCap));
        p->drawLine(m_a, m_b);
        QFont f = p->font();
        f.setPixelSize(10);
        p->setFont(f);
        const bool changed = m_length != m_segment.length;
        // The label along the segment, kept upright, on the side above the bundle; coverings and ties write below
        // it, so their texts do not meet.
        // The free part of the line, between the node boxes (or dots) at its ends, seen from the label's height; the
        // label is centred on it and shortened (no diameter, then the name only) when it does not fit.
        const double raw = angleDegrees() * std::numbers::pi / 180.0;
        const double c = std::fabs(std::cos(raw)), s = std::fabs(std::sin(raw));
        // A dot is where other segments meet, with their labels: keep a wider berth there.
        auto clear = [&](bool box) { return (box ? c * 36 + s * (11 + 24) + 4 : 24.0) * m_k; };
        const QPointF dir = m_b - m_a;
        const double len = std::hypot(dir.x(), dir.y());
        const double ca = clear(m_boxA), cb = clear(m_boxB);
        const double room = (len - ca - cb) / m_k - (m_segment.fixed ? 14 : 0);  // in text units
        const QFontMetricsF fm(f);
        QString text = label();
        if (fm.horizontalAdvance(text) > room) text = qs(m_segment.name) + "  " + lengthLabel(m_length);
        if (fm.horizontalAdvance(text) > room) text = qs(m_segment.name);
        if (fm.horizontalAdvance(text) > room) return;  // too short at this zoom: the tooltip and the table tell it
        const QPointF centre = len > 1e-6 ? m_a + dir * ((ca + (len - cb - ca) / 2) / len) : m_a;
        double angle = angleDegrees();
        if (angle > 90) angle -= 180;
        if (angle < -90) angle += 180;
        p->save();
        p->translate(centre);
        p->rotate(angle);
        p->scale(m_k, m_k);
        p->setPen(changed ? QColor(0x1f, 0x6f, 0xeb) : QColor(0x40, 0x48, 0x56));
        const QRectF box(-90, -m_width / 2 / m_k - 20, 180, 14);  // clear of a cable tie's head
        p->drawText(box, Qt::AlignCenter, text);
        if (m_segment.fixed) {  // padlock before the label
            const double x = -QFontMetricsF(f).horizontalAdvance(text) / 2 - 11, y = box.top() + 5;
            p->setPen(QPen(QColor(0x40, 0x48, 0x56), 1.1));
            p->setBrush(Qt::NoBrush);
            p->drawArc(QRectF(x + 1.5, y - 3.5, 5, 6), 0, 180 * 16);
            p->setBrush(QColor(0x40, 0x48, 0x56));
            p->drawRect(QRectF(x, y, 8, 6));
        }
        p->restore();
    }

private:
    core::Segment m_segment;
    QString m_suffix;
    double m_width;
    double m_length;
    double m_k = 1.0;
    QPointF m_a, m_b;
    bool m_boxA = false, m_boxB = false;
};

// A covering or a cable tie on its segment (a child of the segment item, scene coordinates). Dragged along the
// segment; a covering also by either end. The edit is made on release.
class LayoutBundlePartItem final : public QGraphicsItem {
public:
    LayoutBundlePartItem(LayoutScene* scene, LayoutSegmentItem* segment, core::Id id, bool tie, double start, double end,
                         std::optional<BundlePart> type, QString text, int nest)
        : QGraphicsItem(segment), m_scene(scene), m_seg(segment), m_id(std::move(id)), m_tie(tie), m_start(start), m_end(end),
          m_type(type), m_text(std::move(text)), m_nest(nest) {
        setFlags(ItemIsSelectable);
        setAcceptHoverEvents(true);
        setToolTip(tie ? QObject::tr("%1: drag it along the segment; right-click for the size; Delete removes it").arg(m_text)
                       : QObject::tr("%1: drag it along the segment, or drag an end to change its length; right-click for the size; "
                                     "Delete removes it")
                             .arg(m_text));
    }
    const core::Id& id() const { return m_id; }
    bool isTie() const { return m_tie; }
    double start() const { return m_start; }
    double end() const { return m_end; }
    std::optional<BundlePart> partType() const { return m_tie ? std::optional(BundlePart::Tie) : m_type; }
    void refresh() {
        prepareGeometryChange();
        update();
    }

    QRectF boundingRect() const override {
        const double k = m_seg->symbolScale();
        const double h = halfWidth() + (18 + 11 * m_nest) * k;
        return QRectF(m_seg->pointAt(m_start), m_seg->pointAt(m_end)).normalized().adjusted(-h - 120 * k, -h, h + 120 * k, h);
    }
    QPainterPath shape() const override {
        QPainterPath path;
        path.addPolygon(local().map(QPolygonF(bodyRect().adjusted(-1.5, -1, 1.5, 1))));
        path.closeSubpath();
        return path;
    }
    void paint(QPainter* p, const QStyleOptionGraphicsItem*, QWidget*) override {
        p->setRenderHint(QPainter::Antialiasing, true);
        p->save();
        p->setTransform(local(), true);
        const QColor accent(0x1f, 0x6f, 0xeb);
        const QRectF r = bodyRect();
        if (m_tie) {
            p->setPen(isSelected() ? QPen(accent, 1.5) : Qt::NoPen);
            p->setBrush(QColor(0x22, 0x22, 0x22));
            p->drawRect(r);
            p->drawRect(QRectF(r.center().x() - 3, r.top() - 3.5, 6, 4));  // the head
        } else {
            QColor fill(0x55, 0x5f, 0x6d, 150);
            const QColor edge(0x2b, 0x31, 0x3a);
            Qt::BrushStyle hatch = Qt::NoBrush;
            switch (m_type.value_or(BundlePart::OtherCovering)) {
                case BundlePart::HeatShrink: fill = QColor(0x1f, 0x22, 0x27, 200); break;
                case BundlePart::Braid:
                    fill = QColor(0x9c, 0xb8, 0xd9, 150);
                    hatch = Qt::DiagCrossPattern;
                    break;
                case BundlePart::Tube:
                    fill = QColor(0x6b, 0x72, 0x80, 140);
                    hatch = Qt::VerPattern;
                    break;
                case BundlePart::Tape:
                    fill = QColor(0xd9, 0xc2, 0x7a, 160);
                    hatch = Qt::BDiagPattern;
                    break;
                default: break;
            }
            p->setPen(QPen(isSelected() ? accent : edge, isSelected() ? 2.0 : 1.0));
            p->setBrush(fill);
            p->drawRoundedRect(r, 2, 2);
            if (hatch != Qt::NoBrush) {
                p->setPen(Qt::NoPen);
                p->setBrush(QBrush(edge, hatch));
                p->drawRoundedRect(r, 2, 2);
            }
        }
        // Text along the bundle, kept upright, below it (the segment label is above): one line per level, coverings
        // nested further down, a tie under the coverings it sits in.
        QFont f = p->font();
        f.setPixelSize(9);
        p->setFont(f);
        p->setPen(isSelected() ? accent : QColor(0x40, 0x48, 0x56));
        QString text = m_text;
        if (!m_tie) text += "  " + lengthLabel(m_end - m_start);
        const double k = m_seg->symbolScale();
        const double angle = m_seg->angleDegrees();
        const double below = std::max(r.height() / 2, m_seg->width() / 2) + (8 + 11 * m_nest) * k;
        const bool flip = angle > 90 || angle < -90;
        p->translate(r.center() + QPointF(0, flip ? -below : below));  // "below" on the screen also when upside down
        if (flip) p->rotate(180);
        p->scale(k, k);
        // No wider than the covering (a tie: its own room), cut with an ellipsis: texts of neighbours do not meet.
        const double room = std::clamp(std::max(r.width() / k, m_tie ? 120.0 : 40.0), 40.0, 240.0);
        text = QFontMetricsF(f).elidedText(text, Qt::ElideRight, room);
        p->drawText(QRectF(-room / 2, -6, room, 12), Qt::AlignCenter, text);
        p->restore();
    }

protected:
    void hoverMoveEvent(QGraphicsSceneHoverEvent* e) override { setCursor(endAt(e->scenePos()) != 0 ? Qt::SizeHorCursor : Qt::SizeAllCursor); }
    void mousePressEvent(QGraphicsSceneMouseEvent* e) override {
        QGraphicsItem::mousePressEvent(e);
        if (e->button() != Qt::LeftButton) return;
        m_grab = endAt(e->scenePos());
        m_pressMm = m_seg->mmAt(e->scenePos());
        m_from = {m_start, m_end};
        m_moved = false;
        e->accept();
    }
    void mouseMoveEvent(QGraphicsSceneMouseEvent* e) override {
        if (!(e->buttons() & Qt::LeftButton)) return;
        const double len = m_seg->segment().length;
        const double at = std::round(m_seg->mmAt(e->scenePos()));
        if (m_tie) {
            m_start = m_end = std::clamp(at, 0.0, len);
        } else if (m_grab < 0) {
            m_start = std::clamp(at, 0.0, std::max(0.0, m_end - 1));
        } else if (m_grab > 0) {
            m_end = std::clamp(at, std::min(len, m_start + 1), len);
        } else {
            const double width = m_from.second - m_from.first;
            m_start = std::clamp(std::round(m_from.first + at - std::round(m_pressMm)), 0.0, std::max(0.0, len - width));
            m_end = m_start + width;
        }
        m_moved = true;
        refresh();
    }
    void mouseReleaseEvent(QGraphicsSceneMouseEvent* e) override;

private:
    double halfWidth() const { return m_tie ? m_seg->width() / 2 + 4 : m_seg->width() / 2 + 3 + 2.5 * m_nest; }
    // Item frame: origin at the start point, x along the segment (scene units).
    QTransform local() const {
        QTransform t;
        const QPointF a = m_seg->pointAt(m_start);
        t.translate(a.x(), a.y());
        t.rotate(m_seg->angleDegrees());
        return t;
    }
    QRectF bodyRect() const {
        const QPointF a = m_seg->pointAt(m_start), b = m_seg->pointAt(m_end);
        const double l = std::hypot(b.x() - a.x(), b.y() - a.y()), h = halfWidth();
        return m_tie ? QRectF(-1.5, -h, 3, 2 * h) : QRectF(0, -h, std::max(l, 2.0), 2 * h);
    }
    // -1 near the start, 1 near the end of a covering (resize handles), 0 elsewhere.
    int endAt(QPointF scenePos) const {
        if (m_tie) return 0;
        const QPointF q = local().inverted().map(scenePos);
        const double l = bodyRect().width(), grip = std::min(5.0, l / 4);
        if (q.x() < grip) return -1;
        if (q.x() > l - grip) return 1;
        return 0;
    }

    LayoutScene* m_scene;
    LayoutSegmentItem* m_seg;
    core::Id m_id;
    bool m_tie;
    double m_start, m_end;
    std::optional<BundlePart> m_type;
    QString m_text;
    int m_nest;
    int m_grab = 0;
    double m_pressMm = 0;
    std::pair<double, double> m_from;
    bool m_moved = false;
};

void LayoutSegmentItem::refreshParts() {
    for (QGraphicsItem* c : childItems())
        if (auto* part = dynamic_cast<LayoutBundlePartItem*>(c)) part->refresh();
}

void LayoutBundlePartItem::mouseReleaseEvent(QGraphicsSceneMouseEvent* e) {
    QGraphicsItem::mouseReleaseEvent(e);
    if (!m_moved) return;
    m_moved = false;
    core::HarnessDocument* doc = m_scene->session().current();
    if (!doc) return;
    core::Result<void> r;
    if (m_tie) {
        const core::Tie* t = core::findById(doc->harness().ties, m_id);
        if (!t) return;
        core::Tie n = *t;
        n.position = m_start;
        r = layout::updateTie(*doc, n);
    } else {
        const core::Covering* c = core::findById(doc->harness().coverings, m_id);
        if (!c) return;
        core::Covering n = *c;
        n.start = m_start;
        n.end = m_end;
        r = layout::updateCovering(*doc, n);
    }
    if (!r) {
        emit m_scene->message(qs(r.error().message));
        m_scene->scheduleRebuild();
    }
}

// ---- scene -----------------------------------------------------------------------------------------------------

LayoutScene::LayoutScene(Session& session, Selection& selection, QObject* parent)
    : QGraphicsScene(parent), m_session(session), m_selection(selection) {
    setItemIndexMethod(QGraphicsScene::NoIndex);
    connect(&session, &Session::currentChanged, this, &LayoutScene::scheduleRebuild);
    connect(&session, &Session::harnessChanged, this, &LayoutScene::scheduleRebuild);
    connect(&session, &Session::libraryReloaded, this, &LayoutScene::scheduleRebuild);
    connect(&session, &Session::projectChanged, this, &LayoutScene::scheduleRebuild);  // display units (PRJ-10)
    connect(&selection, &Selection::changed, this, &LayoutScene::syncFromHub);
    connect(this, &QGraphicsScene::selectionChanged, this, &LayoutScene::syncToHub);
}

LayoutScene::~LayoutScene() {
    disconnect(this, nullptr, this, nullptr);
    m_rebuilding = true;
    clear();
}

void LayoutScene::scheduleRebuild() {
    if (m_pending) return;
    m_pending = true;
    QMetaObject::invokeMethod(this, &LayoutScene::rebuild, Qt::QueuedConnection);
}

void LayoutScene::rebuild() {
    m_pending = false;
    s_units = DisplayUnits::of(m_session);  // PRJ-10: the labels of the items
    m_rebuilding = true;
    m_dragFrom.reset();
    m_dragLine = nullptr;
    clear();
    m_nodes.clear();
    m_segments.clear();
    m_parts.clear();
    core::HarnessDocument* doc = m_session.current();
    if (!doc) {
        m_rebuilding = false;
        return;
    }
    const core::Harness& h = doc->harness();
    const layout::Analysis a = layout::analyze(h, &m_session.library());
    const layout::Flat flat = layout::flatten(h);  // true lengths: 1 scene unit = 1 mm
    // Node boxes and texts have sizes in scene units (mm) that suit a harness of half a metre or more; on a small one
    // (connectors 25 mm apart) they would cover each other, so they shrink with the extent of the harness.
    {
        double minX = 1e18, minY = 1e18, maxX = -1e18, maxY = -1e18;
        for (const auto& [id, q] : flat.pos) {
            minX = std::min(minX, q.x);
            minY = std::min(minY, q.y);
            maxX = std::max(maxX, q.x);
            maxY = std::max(maxY, q.y);
        }
        m_symbol = flat.pos.empty() ? 1.0 : std::clamp(std::max(maxX - minX, maxY - minY) / 700.0, 0.2, 1.0);
    }
    for (const core::Node& n : h.nodes) {
        QString label = qs(n.name);
        if (const core::Connector* c = core::findById(h.connectors, n.ref)) label = qs(c->refdes);
        else if (const core::Splice* s = core::findById(h.splices, n.ref)) label = qs(s->name);
        else if (const core::Terminal* t = core::findById(h.terminals, n.ref)) label = qs(t->name);
        else if (const core::Component* k = core::findById(h.components, n.ref)) label = qs(k->name);
        auto* item = new LayoutNodeItem(this, n, label);
        item->setScale(m_symbol);
        addItem(item);
        const auto fp = flat.pos.find(n.id);
        item->setPos(fp != flat.pos.end() ? QPointF(fp->second.x, fp->second.y) : QPointF(0, 0));
        m_nodes.insert(qs(n.id), item);
    }
    for (const core::Segment& s : h.segments) {
        const auto it = a.segments.find(s.id);
        const double d = it == a.segments.end() ? 0 : it->second.diameter;
        const bool est = it != a.segments.end() && it->second.estimated;
        QString suffix;
        if (d > 0) suffix = QString::fromUtf8("  \xC3\x98") + QLocale().toString(d, 'f', 1) + (est ? "*" : "");
        auto* item = new LayoutSegmentItem(s, suffix, std::clamp(d, 2.0, 14.0), m_symbol);
        addItem(item);
        m_segments.insert(qs(s.id), item);
        LayoutNodeItem* na = m_nodes.value(qs(s.a), nullptr);
        LayoutNodeItem* nb = m_nodes.value(qs(s.b), nullptr);
        if (na && nb) item->setEnds(na->pos(), nb->pos(), !na->isBranch(), !nb->isBranch());
        if (std::find(flat.cut.begin(), flat.cut.end(), s.id) != flat.cut.end()) item->setToolTip(tr("Closes a loop: not drawn at its length"));
    }
    // Coverings (nested ones drawn wider, in file order) and ties, on their segments.
    const lib::Library& lib = m_session.library();
    for (std::size_t i = 0; i < h.coverings.size(); ++i) {
        const core::Covering& c = h.coverings[i];
        LayoutSegmentItem* seg = m_segments.value(qs(c.segment), nullptr);
        if (!seg) continue;
        int nest = 0;
        for (std::size_t k = 0; k < i; ++k) {
            const core::Covering& o = h.coverings[k];
            if (o.segment == c.segment && o.start < c.end && o.end > c.start) ++nest;
        }
        const std::optional<BundlePart> type = coveringType(lib, c);
        const QString text = !c.part.mpn.empty() ? qs(c.part.mpn)
                             : type          ? typeName(*type)
                             : c.notes.empty() ? typeName(BundlePart::OtherCovering)
                                               : qs(c.notes);
        m_parts.insert(qs(c.id), new LayoutBundlePartItem(this, seg, c.id, false, c.start, c.end, type, text, nest));
    }
    for (const core::Tie& t : h.ties) {
        LayoutSegmentItem* seg = m_segments.value(qs(t.segment), nullptr);
        if (!seg) continue;
        // Its text goes under the texts of the coverings it sits in.
        int level = 0;
        for (const core::Covering& c : h.coverings)
            if (c.segment == t.segment && c.start <= t.position && c.end >= t.position) ++level;
        m_parts.insert(qs(t.id), new LayoutBundlePartItem(this, seg, t.id, true, t.position, t.position, BundlePart::Tie,
                                                          t.part.mpn.empty() ? typeName(BundlePart::Tie) : qs(t.part.mpn), level));
    }
    m_rebuilding = false;
    syncFromHub(nullptr);
}

QPointF LayoutScene::constrainNode(LayoutNodeItem* node, QPointF p) {
    if (m_rebuilding || m_carrying) return p;
    const QPointF grid(snapTo(p.x(), kGrid), snapTo(p.y(), kGrid));
    core::HarnessDocument* doc = m_session.current();
    if (!m_drag || !doc || node->node().id != m_drag->node) return grid;
    // A single node: it turns about its anchor (fixed length) or stretches the segment (free length).
    double len = 0;
    const core::Point2 t = layout::dragTarget(doc->harness(), m_drag->pos, m_drag->side, m_drag->node, {grid.x(), grid.y()}, true, &len);
    if (LayoutSegmentItem* s = m_segments.value(qs(m_drag->side.segment), nullptr)) s->setLength(len);
    return QPointF(t.x, t.y);
}

void LayoutScene::nodeMoved(LayoutNodeItem* node) {
    if (m_rebuilding) return;
    std::vector<LayoutNodeItem*> moved{node};
    if (m_drag && !m_carrying && node->node().id == m_drag->node) {
        // Its side of the tree follows rigidly.
        const core::Point2& start = m_drag->pos.at(m_drag->node);
        const QPointF delta = node->pos() - QPointF(start.x, start.y);
        m_carrying = true;
        for (const core::Id& id : m_drag->side.nodes) {
            LayoutNodeItem* n = m_nodes.value(qs(id), nullptr);
            const auto p = m_drag->pos.find(id);
            if (!n || n == node || p == m_drag->pos.end()) continue;
            n->setPos(QPointF(p->second.x, p->second.y) + delta);
            moved.push_back(n);
        }
        m_carrying = false;
    } else if (m_carrying) {
        return;  // the dragged node updates the segments of the nodes it carries
    }
    for (LayoutSegmentItem* s : std::as_const(m_segments)) {
        const bool hit = std::any_of(moved.begin(), moved.end(), [&](LayoutNodeItem* n) {
            return s->segment().a == n->node().id || s->segment().b == n->node().id;
        });
        if (!hit) continue;
        LayoutNodeItem* na = m_nodes.value(qs(s->segment().a), nullptr);
        LayoutNodeItem* nb = m_nodes.value(qs(s->segment().b), nullptr);
        if (na && nb) s->setEnds(na->pos(), nb->pos(), !na->isBranch(), !nb->isBranch());
    }
}

void LayoutScene::setSegmentsFixed(const std::vector<core::Id>& segments, bool fixed) {
    core::HarnessDocument* doc = m_session.current();
    if (!doc || segments.empty()) return;
    if (auto r = layout::setSegmentsFixed(*doc, segments, fixed); !r) emit message(qs(r.error().message));
}

void LayoutScene::contextMenuEvent(QGraphicsSceneContextMenuEvent* event) {
    LayoutSegmentItem* hit = nullptr;
    for (QGraphicsItem* it : items(event->scenePos())) {
        if (auto* part = dynamic_cast<LayoutBundlePartItem*>(it)) {
            bundlePartMenu(part, event->screenPos());
            event->accept();
            return;
        }
        if ((hit = dynamic_cast<LayoutSegmentItem*>(it))) break;
    }
    if (!hit) {
        QGraphicsScene::contextMenuEvent(event);
        return;
    }
    if (!hit->isSelected()) {
        clearSelection();
        hit->setSelected(true);
    }
    std::vector<core::Id> ids;
    bool allFixed = true;
    for (QGraphicsItem* it : selectedItems())
        if (auto* s = dynamic_cast<LayoutSegmentItem*>(it)) {
            ids.push_back(s->segment().id);
            allFixed = allFixed && s->segment().fixed;
        }
    const core::Id segment = hit->segment().id;
    const double here = std::round(hit->mmAt(event->scenePos()));
    QMenu menu;
    QAction* shrink = menu.addAction(icon(Icon::AddHeatShrink), tr("Add &Heat-Shrink Sleeve Here"));
    QAction* tie = menu.addAction(icon(Icon::AddTie), tr("Add Cable &Tie Here"));
    QMenu* whole = menu.addMenu(icon(Icon::AddCovering), tr("&Cover the Whole Segment"));
    std::map<QAction*, BundlePart> cover;
    for (BundlePart t : {BundlePart::Braid, BundlePart::Tube, BundlePart::HeatShrink, BundlePart::Tape, BundlePart::OtherCovering})
        cover[whole->addAction(t == BundlePart::OtherCovering ? tr("Covering without Part Number") : typeName(t))] = t;
    menu.addSeparator();
    QAction* fixed = menu.addAction(tr("&Fixed Length"));
    fixed->setCheckable(true);
    fixed->setChecked(allFixed);
    fixed->setToolTip(tr("A fixed length is kept when a node is dragged; a free one follows the drawing"));
    QAction* chosen = menu.exec(event->screenPos());
    event->accept();
    if (!chosen) return;
    if (chosen == fixed) setSegmentsFixed(ids, !allFixed);
    else if (chosen == shrink) addBundlePart(BundlePart::HeatShrink, segment, here);
    else if (chosen == tie) addBundlePart(BundlePart::Tie, segment, here);
    else if (auto c = cover.find(chosen); c != cover.end()) addBundlePart(c->second, segment);
}

double LayoutScene::diameterAt(const core::Id& segment, double start, double end) const {
    core::HarnessDocument* doc = m_session.current();
    if (!doc) return 0;
    const core::Harness& h = doc->harness();
    const layout::Analysis a = layout::analyze(h, &m_session.library());
    const auto it = a.segments.find(segment);
    double d = it == a.segments.end() ? 0.0 : it->second.diameter;
    for (const core::Covering& c : h.coverings)
        if (c.segment == segment && c.start <= end + 1e-9 && c.end >= start - 1e-9) d += wallOf(m_session.library(), c.part);
    return d;
}

std::optional<core::Id> LayoutScene::addBundlePart(BundlePart type, const core::Id& segment, std::optional<double> at) {
    core::HarnessDocument* doc = m_session.current();
    if (!doc) return std::nullopt;
    const core::Segment* s = core::findById(doc->harness().segments, segment);
    if (!s) return std::nullopt;
    const std::string segName = s->name;
    const double len = s->length;
    if (len <= 0) {
        emit message(tr("Segment %1 has no length yet.").arg(qs(segName)));
        return std::nullopt;
    }
    const double mid = std::clamp(std::round(at.value_or(len / 2)), 0.0, len);
    double start = 0, end = len;
    if (type == BundlePart::HeatShrink) {
        const double l = std::min(kHeatShrinkLength, len);
        start = std::clamp(std::round(mid - l / 2), 0.0, std::max(0.0, len - l));
        end = std::min(len, start + l);
    }
    const double dia = type == BundlePart::Tie ? diameterAt(segment, mid, mid) : diameterAt(segment, start, end);
    const lib::Library& lib = m_session.library();
    const lib::Part* part = type == BundlePart::OtherCovering ? nullptr : layout::suggestBundlePart(lib, type, dia);
    const core::PartRef ref = part ? lib::refOf(*part) : core::PartRef{};
    core::Result<core::Id> r;
    if (type == BundlePart::Tie) {
        r = layout::addTie(*doc, segment, mid, ref);
    } else {
        doc->beginGroup("Add covering");
        r = layout::addCovering(*doc, segment, ref, start, end);
        if (r && !part && !typeNote(type).empty())
            if (const core::Covering* c = core::findById(doc->harness().coverings, *r)) {
                core::Covering n = *c;
                n.notes = typeNote(type);
                (void)layout::updateCovering(*doc, n);
            }
        doc->endGroup();
    }
    if (!r) {
        emit message(qs(r.error().message));
        return std::nullopt;
    }
    const QString what = typeName(type);
    const QString bundle = dia > 0 ? QString::fromUtf8("\xC3\x98") + QLocale().toString(dia, 'f', 1) + " mm" : tr("unknown diameter");
    if (part)
        emit message(tr("%1 %2 added on %3 (bundle %4): drag it along the segment, right-click it for another size.")
                         .arg(what, qs(part->key()), qs(segName), bundle));
    else if (type != BundlePart::OtherCovering && !layout::bundleParts(lib, type).empty())
        emit message(tr("%1 added on %2 without a part number: no size in the library fits the bundle (%3).").arg(what, qs(segName), bundle));
    else
        emit message(tr("%1 added on %2; type its part number in the table.").arg(what, qs(segName)));
    m_selection.set({*r}, nullptr);
    return *r;
}

void LayoutScene::bundlePartMenu(LayoutBundlePartItem* item, QPoint screenPos) {
    core::HarnessDocument* doc = m_session.current();
    if (!doc) return;
    const core::Id id = item->id();
    if (!item->isSelected()) {
        clearSelection();
        item->setSelected(true);
    }
    const core::Harness& h = doc->harness();
    const core::Covering* cov = core::findById(h.coverings, id);
    const core::Tie* tie = core::findById(h.ties, id);
    if (!cov && !tie) return;
    const lib::Library& lib = m_session.library();
    const std::string current = cov ? cov->part.mpn : tie->part.mpn;
    const std::optional<BundlePart> type = item->partType();
    // The bundle under it (a covering's own wall excluded).
    const double dia = tie ? diameterAt(tie->segment, tie->position, tie->position)
                           : diameterAt(cov->segment, cov->start, cov->end) - wallOf(lib, cov->part);
    QMenu menu;
    std::map<QAction*, const lib::Part*> sizes;
    if (type) {
        QMenu* sub = menu.addMenu(tr("&Size"));
        const lib::Part* best = layout::suggestBundlePart(lib, *type, dia);
        const bool isTie = *type == BundlePart::Tie;
        for (const lib::Part* p : layout::bundleParts(lib, *type)) {
            const double lo = p->attributes.num(isTie ? "bundle_min_mm" : "id_min_mm", 0.0);
            const double hi = p->attributes.num(isTie ? "bundle_max_mm" : "id_max_mm", 0.0);
            QString text = qs(p->key()) + QString::fromUtf8("  \xC3\x98") + QLocale().toString(lo, 'f', 1) + QString::fromUtf8("\xE2\x80\x93") +
                           QLocale().toString(hi, 'f', 1) + " mm";
            if (p == best) text += "  " + tr("(fits the bundle)");
            QAction* a = sub->addAction(text);
            a->setCheckable(true);
            a->setChecked(p->key() == current);
            sizes[a] = p;
        }
        if (sizes.empty()) sub->addAction(tr("No such parts in the library"))->setEnabled(false);
    }
    QAction* wholeSeg = cov ? menu.addAction(tr("Cover the &Whole Segment")) : nullptr;
    menu.addSeparator();
    QAction* remove = menu.addAction(icon(Icon::Delete), tr("&Remove"));
    QAction* chosen = menu.exec(screenPos);
    if (!chosen) return;
    core::Result<void> r;
    if (chosen == remove) {
        m_selection.clear(nullptr);
        r = layout::removeTopologyObjects(*doc, {id});
    } else if (chosen == wholeSeg) {
        core::Covering n = *cov;
        if (const core::Segment* s = core::findById(h.segments, n.segment)) {
            n.start = 0;
            n.end = s->length;
        }
        r = layout::updateCovering(*doc, n);
    } else if (auto sz = sizes.find(chosen); sz != sizes.end()) {
        const core::PartRef ref = lib::refOf(*sz->second);
        if (cov) {
            core::Covering n = *cov;
            n.part = ref;
            if (type && n.notes == typeNote(*type)) n.notes.clear();
            r = layout::updateCovering(*doc, n);
        } else {
            core::Tie n = *tie;
            n.part = ref;
            r = layout::updateTie(*doc, n);
        }
    }
    if (!r) emit message(qs(r.error().message));
}

void LayoutScene::drawBackground(QPainter* painter, const QRectF& rect) {
    painter->fillRect(rect, QColor(0xfb, 0xfc, 0xfd));
    const double step = 50;
    if (rect.width() / step > 300) return;
    painter->setPen(QPen(QColor(0xe6, 0xe9, 0xee), 0));
    for (double x = std::floor(rect.left() / step) * step; x < rect.right(); x += step) painter->drawLine(QPointF(x, rect.top()), QPointF(x, rect.bottom()));
    for (double y = std::floor(rect.top() / step) * step; y < rect.bottom(); y += step) painter->drawLine(QPointF(rect.left(), y), QPointF(rect.right(), y));
}

LayoutNodeItem* LayoutScene::nodeAt(QPointF pos) const {
    for (QGraphicsItem* it : items(pos))
        if (auto* n = dynamic_cast<LayoutNodeItem*>(it)) return n;
    return nullptr;
}

void LayoutScene::mousePressEvent(QGraphicsSceneMouseEvent* event) {
    m_pressPositions.clear();
    if (m_drawSegments && event->button() == Qt::LeftButton) {
        if (LayoutNodeItem* n = nodeAt(event->scenePos())) {
            m_dragFrom = n->node().id;
            m_dragLine = addLine(QLineF(n->pos(), event->scenePos()), QPen(QColor(0x1f, 0x6f, 0xeb), 1.5, Qt::DashLine));
            event->accept();
            return;
        }
    }
    m_drag.reset();
    QGraphicsScene::mousePressEvent(event);
    for (QGraphicsItem* it : selectedItems())
        if (auto* n = dynamic_cast<LayoutNodeItem*>(it)) m_pressPositions.insert(qs(n->node().id), n->pos());
    core::HarnessDocument* doc = m_session.current();
    if (doc && m_pressPositions.size() == 1 && event->button() == Qt::LeftButton) {
        const core::Id id = m_pressPositions.constBegin().key().toStdString();
        const layout::Flat flat = layout::flatten(doc->harness());
        if (flat.pos.contains(id)) m_drag = SingleDrag{id, layout::dragSide(doc->harness(), flat, id, {id}), flat.pos};
    }
}

void LayoutScene::mouseMoveEvent(QGraphicsSceneMouseEvent* event) {
    if (m_dragFrom && m_dragLine) {
        QLineF l = m_dragLine->line();
        l.setP2(event->scenePos());
        m_dragLine->setLine(l);
        event->accept();
        return;
    }
    QGraphicsScene::mouseMoveEvent(event);
}

void LayoutScene::mouseReleaseEvent(QGraphicsSceneMouseEvent* event) {
    core::HarnessDocument* doc = m_session.current();
    if (m_dragFrom) {
        const core::Id from = *m_dragFrom;
        const QPointF start = m_dragLine ? m_dragLine->line().p1() : QPointF();
        m_dragFrom.reset();
        delete m_dragLine;
        m_dragLine = nullptr;
        if (!doc) return;
        LayoutNodeItem* target = nodeAt(event->scenePos());
        QPointF end = target ? target->pos() : QPointF(snapTo(event->scenePos().x(), kGrid), snapTo(event->scenePos().y(), kGrid));
        const double length = std::max(kLengthStep, snapTo(QLineF(start, end).length(), kLengthStep));
        if (target && target->node().id == from) return;
        doc->beginGroup("Add segment");
        layout::dragNodes(*doc, {});  // store the picture as shown, so that the new node does not move the rest
        core::Id to = target ? target->node().id : layout::addBranchPoint(*doc, {end.x(), end.y()});
        auto r = layout::addSegment(*doc, from, to, length, false);  // drawn: its length follows the drawing
        doc->endGroup();
        if (!r) emit message(qs(r.error().message));
        else m_selection.set({*r}, nullptr);
        event->accept();
        return;
    }
    QGraphicsScene::mouseReleaseEvent(event);
    m_drag.reset();
    std::vector<std::pair<core::Id, core::Point2>> moves;
    for (auto it = m_pressPositions.constBegin(); it != m_pressPositions.constEnd(); ++it) {
        LayoutNodeItem* n = m_nodes.value(it.key(), nullptr);
        if (n && n->pos() != it.value()) moves.push_back({n->node().id, {n->pos().x(), n->pos().y()}});
    }
    m_pressPositions.clear();
    if (!moves.empty() && doc) layout::dragNodes(*doc, moves);
}

void LayoutScene::syncToHub() {
    if (m_rebuilding) return;
    std::vector<core::Id> ids;
    for (QGraphicsItem* it : selectedItems()) {
        if (auto* n = dynamic_cast<LayoutNodeItem*>(it)) ids.push_back(n->node().id);
        else if (auto* s = dynamic_cast<LayoutSegmentItem*>(it)) ids.push_back(s->segment().id);
        else if (auto* b = dynamic_cast<LayoutBundlePartItem*>(it)) ids.push_back(b->id());
    }
    m_selection.set(std::move(ids), this);
}

void LayoutScene::syncFromHub(QObject* source) {
    if (source == this) return;
    const bool was = m_rebuilding;
    m_rebuilding = true;
    for (QGraphicsItem* it : items()) {
        if (auto* n = dynamic_cast<LayoutNodeItem*>(it)) it->setSelected(m_selection.contains(n->node().id) || m_selection.contains(n->node().ref));
        else if (auto* s = dynamic_cast<LayoutSegmentItem*>(it)) it->setSelected(m_selection.contains(s->segment().id));
        else if (auto* b = dynamic_cast<LayoutBundlePartItem*>(it)) it->setSelected(m_selection.contains(b->id()));
    }
    m_rebuilding = was;
}

// ---- page ------------------------------------------------------------------------------------------------------

LayoutPage::LayoutPage(Session& session, Selection& selection, QWidget* parent)
    : QWidget(parent), m_session(session), m_selection(selection) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    auto* bar = new QHBoxLayout;
    bar->setContentsMargins(6, 4, 6, 0);
    auto button = [&](Icon id, const QString& text, const QString& tip) {
        QToolButton* b = iconButton(this, id, text, tip);
        bar->addWidget(b);
        return b;
    };
    QToolButton* nodes = button(Icon::CreateNodes, tr("Create Nodes"), tr("Create a node for every connector, splice and terminal that has none"));
    QToolButton* branch = button(Icon::AddBranchPoint, tr("Add Branch Point"), tr("Add a branch point in the middle of the view"));
    m_draw = button(Icon::DrawSegments, tr("Draw Segments"), tr("Drag from a node to another node, or to an empty spot to create a branch point there"));
    m_draw->setCheckable(true);
    bar->addSpacing(8);
    QToolButton* shrink = button(Icon::AddHeatShrink, tr("Add Heat-Shrink Sleeve"),
                                 tr("A heat-shrink sleeve in the middle of each selected segment, sized for the bundle; drag it where "
                                    "it goes. Or right-click a segment: Add Heat-Shrink Sleeve Here."));
    QToolButton* tieButton = button(Icon::AddTie, tr("Add Cable Tie"),
                                    tr("A cable tie in the middle of each selected segment; drag it where it goes. Or right-click a "
                                       "segment: Add Cable Tie Here."));
    QToolButton* cover = button(Icon::AddCovering, tr("Add Covering"),
                                tr("Braided sleeve, convoluted tube, heat-shrink tubing or tape over the whole of the selected segments, "
                                   "sized for the bundle; drag its ends to cover only part of it"));
    cover->setPopupMode(QToolButton::InstantPopup);
    auto* coverMenu = new QMenu(cover);
    for (BundlePart t : {BundlePart::Braid, BundlePart::Tube, BundlePart::HeatShrink, BundlePart::Tape, BundlePart::OtherCovering}) {
        QAction* a = coverMenu->addAction(t == BundlePart::OtherCovering ? tr("Covering without Part Number") : typeName(t));
        connect(a, &QAction::triggered, this, [this, t] { addBundlePartToSelection(t); });
    }
    cover->setMenu(coverMenu);
    bar->addSpacing(8);
    QToolButton* autoLen = button(Icon::LengthsFromTopology, tr("Lengths from Topology"), tr("Every wire takes its length from its route and the connector allowances"));
    QToolButton* fixedLen = button(Icon::FixedLengths, tr("Fixed Wire Lengths"), tr("Every wire keeps the length typed in the wire table (the opposite of Lengths from Topology); the segments are not changed"));
    bar->addStretch();
    m_summary = new QLabel(this);
    bar->addWidget(m_summary);
    layout->addLayout(bar);

    auto* split = new QSplitter(Qt::Vertical, this);
    m_scene = new LayoutScene(session, selection, this);
    m_view = new NetlistView(m_scene, split);
    m_view->setFit(10, 8);  // mm: a small harness fills the view
    split->addWidget(m_view);
    auto* tabs = new QTabWidget(split);
    m_segments = new QTableWidget(tabs);
    m_segments->setColumnCount(7);
    m_segments->setHorizontalHeaderLabels({tr("Segment"), tr("From"), tr("To"), tr("Length (mm)"), tr("Fixed"), tr("Wires"), tr("Bundle (mm)")});
    m_segments->horizontalHeaderItem(4)->setToolTip(
        tr("Fixed: the length is kept when a node is dragged. Free: dragging a node changes the length. A typed length becomes fixed."));
    m_segments->verticalHeader()->setVisible(false);
    m_segments->horizontalHeader()->setStretchLastSection(true);
    m_ends = new QTableWidget(tabs);
    m_ends->setColumnCount(3);
    m_ends->setHorizontalHeaderLabels({tr("Connector"), tr("Allowance (mm)"), tr("Note")});
    m_ends->verticalHeader()->setVisible(false);
    m_ends->horizontalHeader()->setStretchLastSection(true);
    m_coverings = new QTableWidget(tabs);
    m_coverings->setColumnCount(6);
    m_coverings->setHorizontalHeaderLabels({tr("Segment"), tr("Part Number"), tr("Start (mm)"), tr("End (mm)"), tr("Length (mm)"), tr("Note")});
    m_coverings->verticalHeader()->setVisible(false);
    m_coverings->horizontalHeader()->setStretchLastSection(true);
    m_coverings->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_coverings->setToolTip(tr("Start and end are measured from the first node of the segment. Several coverings on one segment nest."));
    m_ties = new QTableWidget(tabs);
    m_ties->setColumnCount(4);
    m_ties->setHorizontalHeaderLabels({tr("Segment"), tr("Part Number"), tr("Position (mm)"), tr("Note")});
    m_ties->verticalHeader()->setVisible(false);
    m_ties->horizontalHeader()->setStretchLastSection(true);
    m_ties->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_ties->setToolTip(tr("The position is measured from the first node of the segment."));
    m_tabs = tabs;
    tabs->addTab(m_segments, tr("Segments"));
    tabs->addTab(m_ends, tr("Connector Allowances"));
    tabs->addTab(m_coverings, tr("Coverings"));
    tabs->addTab(m_ties, tr("Cable Ties"));
    split->addWidget(tabs);
    split->setSizes({600, 240});
    layout->addWidget(split, 1);

    connect(nodes, &QToolButton::clicked, this, [this] {
        if (auto* d = m_session.current()) emit message(tr("%n node(s) created.", nullptr, static_cast<int>(layout::ensureTerminationNodes(*d))));
    });
    connect(branch, &QToolButton::clicked, this, [this] {
        if (auto* d = m_session.current()) {
            const QPointF c = m_view->mapToScene(m_view->viewport()->rect().center());
            d->beginGroup("Add branch point");
            layout::dragNodes(*d, {});
            const core::Id id = layout::addBranchPoint(*d, {snapTo(c.x(), kGrid), snapTo(c.y(), kGrid)});
            d->endGroup();
            m_selection.set({id}, nullptr);
        }
    });
    connect(m_draw, &QToolButton::toggled, this, [this](bool on) {
        m_scene->setDrawSegments(on);
        m_view->setDragMode(on ? QGraphicsView::NoDrag : QGraphicsView::RubberBandDrag);
    });
    connect(shrink, &QToolButton::clicked, this, [this] { addBundlePartToSelection(BundlePart::HeatShrink); });
    connect(tieButton, &QToolButton::clicked, this, [this] { addBundlePartToSelection(BundlePart::Tie); });
    connect(m_ties, &QTableWidget::itemChanged, this, [this](QTableWidgetItem* item) {
        if (m_filling) return;
        const core::Id id = item->data(Qt::UserRole).toString().toStdString();
        const QString text = item->text();
        const int col = item->column();
        QMetaObject::invokeMethod(this, [this, id, col, text] { editTie(id, col, text); }, Qt::QueuedConnection);
    });
    connect(m_ties, &QTableWidget::itemSelectionChanged, this, [this] {
        if (m_filling) return;
        std::vector<core::Id> ids;
        for (const QModelIndex& i : m_ties->selectionModel()->selectedRows())
            ids.push_back(m_ties->item(i.row(), 1)->data(Qt::UserRole).toString().toStdString());
        if (!ids.empty()) m_selection.set(ids, m_ties);
    });
    connect(m_coverings, &QTableWidget::itemChanged, this, [this](QTableWidgetItem* item) {
        if (m_filling) return;
        const core::Id id = item->data(Qt::UserRole).toString().toStdString();
        const QString text = item->text();
        const int col = item->column();
        QMetaObject::invokeMethod(this, [this, id, col, text] { editCovering(id, col, text); }, Qt::QueuedConnection);
    });
    connect(m_coverings, &QTableWidget::itemSelectionChanged, this, [this] {
        if (m_filling) return;
        std::vector<core::Id> ids;
        for (const QModelIndex& i : m_coverings->selectionModel()->selectedRows())
            ids.push_back(m_coverings->item(i.row(), 1)->data(Qt::UserRole).toString().toStdString());
        if (!ids.empty()) m_selection.set(ids, m_coverings);
    });
    connect(autoLen, &QToolButton::clicked, this, [this] {
        if (auto* d = m_session.current()) layout::setAllWireLengthMode(*d, core::LengthMode::Auto);
    });
    connect(fixedLen, &QToolButton::clicked, this, [this] {
        if (auto* d = m_session.current()) layout::setAllWireLengthMode(*d, core::LengthMode::Fixed);
    });
    connect(m_scene, &LayoutScene::message, this, &LayoutPage::message);
    connect(m_segments, &QTableWidget::itemChanged, this, [this](QTableWidgetItem* item) {
        if (m_filling || (item->column() != 0 && item->column() != 3 && item->column() != 4)) return;
        const core::Id id = item->data(Qt::UserRole).toString().toStdString();
        const QString text = item->text();
        const int col = item->column();
        const bool checked = item->checkState() == Qt::Checked;
        QMetaObject::invokeMethod(this, [this, id, text, col, checked] {
            core::HarnessDocument* d = m_session.current();
            if (!d) return;
            const core::Segment* cur = core::findById(d->harness().segments, id);
            if (!cur) return;
            core::Segment s = *cur;
            if (col == 4) {
                s.fixed = checked;
            } else if (col == 0) {
                s.name = text.trimmed().toStdString();
            } else {
                const auto v = DisplayUnits::of(m_session).parseLength(text);  // PRJ-10
                if (!v) {
                    emit message(tr("Enter a length in %1.").arg(DisplayUnits::of(m_session).lengthUnit()));
                    refreshTables();
                    return;
                }
                s.length = std::round(*v * 1000.0) / 1000.0;
                s.fixed = true;  // a typed length is a known length
            }
            if (auto r = layout::updateSegment(*d, s); !r) emit message(QString::fromStdString(r.error().message));
        }, Qt::QueuedConnection);
    });
    connect(m_ends, &QTableWidget::itemChanged, this, [this](QTableWidgetItem* item) {
        if (m_filling || item->column() != 1) return;
        const core::Id id = item->data(Qt::UserRole).toString().toStdString();
        const QString text = item->text();
        QMetaObject::invokeMethod(this, [this, id, text] {
            core::HarnessDocument* d = m_session.current();
            if (!d) return;
            const auto v = DisplayUnits::of(m_session).parseLength(text);  // PRJ-10
            if (!v) {
                emit message(tr("Enter a length in %1.").arg(DisplayUnits::of(m_session).lengthUnit()));
                refreshTables();
                return;
            }
            if (auto r = layout::setAllowance(*d, id, std::round(*v * 1000.0) / 1000.0); !r) emit message(QString::fromStdString(r.error().message));
        }, Qt::QueuedConnection);
    });
    connect(m_segments, &QTableWidget::itemSelectionChanged, this, [this] {
        if (m_filling) return;
        std::vector<core::Id> ids;
        for (const QModelIndex& i : m_segments->selectionModel()->selectedRows())
            ids.push_back(m_segments->item(i.row(), 0)->data(Qt::UserRole).toString().toStdString());
        if (!ids.empty()) m_selection.set(ids, m_segments);
    });
    auto refresh = [this] { QMetaObject::invokeMethod(this, &LayoutPage::refreshTables, Qt::QueuedConnection); };
    connect(&session, &Session::harnessChanged, this, refresh);
    connect(&session, &Session::currentChanged, this, refresh);
    connect(&session, &Session::projectChanged, this, refresh);
    m_segments->setSelectionBehavior(QAbstractItemView::SelectRows);
}

void LayoutPage::refreshTables() {
    m_filling = true;
    m_segments->setRowCount(0);
    m_ends->setRowCount(0);
    core::HarnessDocument* d = m_session.current();
    if (!d) {
        m_filling = false;
        return;
    }
    const core::Harness& h = d->harness();
    const layout::Analysis a = layout::analyze(h, &m_session.library());
    auto nodeName = [&](const core::Id& id) {
        const core::Node* n = core::findById(h.nodes, id);
        if (!n) return QString("?");
        if (const core::Connector* c = core::findById(h.connectors, n->ref)) return qs(c->refdes);
        if (const core::Splice* s = core::findById(h.splices, n->ref)) return qs(s->name);
        if (const core::Terminal* t = core::findById(h.terminals, n->ref)) return qs(t->name);
        if (const core::Component* k = core::findById(h.components, n->ref)) return qs(k->name);
        return qs(n->name);
    };
    auto ro = [](const QString& t) {
        auto* it = new QTableWidgetItem(t);
        it->setFlags(it->flags() & ~Qt::ItemIsEditable);
        return it;
    };
    const DisplayUnits units = DisplayUnits::of(m_session);  // PRJ-10
    auto shown = [&](double v) { return units.inches ? units.length(v) : mm(v); };
    m_segments->horizontalHeaderItem(3)->setText(tr("Length (%1)").arg(units.lengthUnit()));
    m_ends->horizontalHeaderItem(1)->setText(tr("Allowance (%1)").arg(units.lengthUnit()));
    m_segments->setRowCount(static_cast<int>(h.segments.size()));
    for (int r = 0; r < static_cast<int>(h.segments.size()); ++r) {
        const core::Segment& s = h.segments[static_cast<std::size_t>(r)];
        const auto load = a.segments.find(s.id);
        auto* name = new QTableWidgetItem(qs(s.name));
        name->setData(Qt::UserRole, qs(s.id));
        auto* len = new QTableWidgetItem(shown(s.length));
        len->setData(Qt::UserRole, qs(s.id));
        len->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        m_segments->setItem(r, 0, name);
        m_segments->setItem(r, 1, ro(nodeName(s.a)));
        m_segments->setItem(r, 2, ro(nodeName(s.b)));
        m_segments->setItem(r, 3, len);
        auto* fixed = new QTableWidgetItem;
        fixed->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
        fixed->setCheckState(s.fixed ? Qt::Checked : Qt::Unchecked);
        fixed->setData(Qt::UserRole, qs(s.id));
        fixed->setToolTip(s.fixed ? tr("Fixed length") : tr("Free length: follows the drawing"));
        m_segments->setItem(r, 4, fixed);
        m_segments->setItem(r, 5, ro(load == a.segments.end() ? QString() : QString::number(load->second.conductors)));
        QString dia;
        if (load != a.segments.end() && load->second.diameter > 0)
            dia = QLocale().toString(load->second.diameter, 'f', 1) + (load->second.estimated ? tr(" (estimated)") : QString());
        m_segments->setItem(r, 6, ro(dia));
    }
    m_ends->setRowCount(static_cast<int>(h.connectors.size()));
    for (int r = 0; r < static_cast<int>(h.connectors.size()); ++r) {
        const core::Connector& c = h.connectors[static_cast<std::size_t>(r)];
        m_ends->setItem(r, 0, ro(qs(c.refdes)));
        auto* al = new QTableWidgetItem(shown(c.allowance));
        al->setData(Qt::UserRole, qs(c.id));
        al->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        m_ends->setItem(r, 1, al);
        m_ends->setItem(r, 2, ro(tr("added to every wire ending at %1").arg(qs(c.refdes))));
    }
    m_coverings->setRowCount(static_cast<int>(h.coverings.size()));
    for (int r = 0; r < static_cast<int>(h.coverings.size()); ++r) {
        const core::Covering& c = h.coverings[static_cast<std::size_t>(r)];
        const core::Segment* s = core::findById(h.segments, c.segment);
        auto editable = [&](const QString& t, bool number) {
            auto* it = new QTableWidgetItem(t);
            it->setData(Qt::UserRole, qs(c.id));
            if (number) it->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
            return it;
        };
        auto* seg = ro(s ? qs(s->name) : QString("?"));
        seg->setData(Qt::UserRole, qs(c.id));
        m_coverings->setItem(r, 0, seg);
        m_coverings->setItem(r, 1, editable(qs(c.part.mpn), false));
        m_coverings->setItem(r, 2, editable(mm(c.start), true));
        m_coverings->setItem(r, 3, editable(mm(c.end), true));
        auto* len = ro(mm(c.end - c.start));
        len->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        m_coverings->setItem(r, 4, len);
        m_coverings->setItem(r, 5, editable(qs(c.notes), false));
    }
    m_ties->setRowCount(static_cast<int>(h.ties.size()));
    for (int r = 0; r < static_cast<int>(h.ties.size()); ++r) {
        const core::Tie& t = h.ties[static_cast<std::size_t>(r)];
        const core::Segment* s = core::findById(h.segments, t.segment);
        auto cell = [&](const QString& text, bool editable, bool number) {
            auto* it = new QTableWidgetItem(text);
            it->setData(Qt::UserRole, qs(t.id));
            if (!editable) it->setFlags(it->flags() & ~Qt::ItemIsEditable);
            if (number) it->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
            return it;
        };
        m_ties->setItem(r, 0, cell(s ? qs(s->name) : QString("?"), false, false));
        m_ties->setItem(r, 1, cell(qs(t.part.mpn), true, false));
        m_ties->setItem(r, 2, cell(mm(t.position), true, true));
        m_ties->setItem(r, 3, cell(qs(t.notes), true, false));
    }
    m_ties->resizeColumnsToContents();
    m_coverings->resizeColumnsToContents();
    m_segments->resizeColumnsToContents();
    int routed = 0, autoWires = 0;
    for (const core::Wire& w : h.wires) {
        if (a.routes.at(w.id).routed) ++routed;
        if (w.lengthMode == core::LengthMode::Auto) ++autoWires;
    }
    m_summary->setText(tr("%1 nodes, %2 segments; %3 of %4 wires routed, %5 with lengths from the topology")
                           .arg(h.nodes.size()).arg(h.segments.size()).arg(routed).arg(h.wires.size()).arg(autoWires));
    m_filling = false;
}

void LayoutPage::deleteSelection() {
    core::HarnessDocument* d = m_session.current();
    if (!d || m_selection.isEmpty()) return;
    const std::vector<core::Id> ids = m_selection.ids();
    m_selection.clear(nullptr);
    if (auto r = layout::removeTopologyObjects(*d, ids); !r) emit message(QString::fromStdString(r.error().message));
}

void LayoutPage::addCoveringToSelection(const QString& partNumber) {
    core::HarnessDocument* d = m_session.current();
    if (!d) return;
    std::vector<core::Id> segs;
    for (const core::Id& id : m_selection.ids())
        if (core::findById(d->harness().segments, id)) segs.push_back(id);
    if (segs.empty()) {
        emit message(tr("Select one or more segments first."));
        return;
    }
    core::PartRef part;
    if (!partNumber.isEmpty()) {
        auto p = m_session.library().find(partNumber.toStdString());
        part = (p ? lib::refOf(*p) : core::PartRef{std::string{}, partNumber.toStdString()});
    }
    d->beginGroup("Add covering");
    std::vector<core::Id> added;
    for (const core::Id& s : segs) {
        auto r = layout::addCovering(*d, s, part);
        if (r) added.push_back(*r);
        else emit message(qs(r.error().message));
    }
    d->endGroup();
    if (!added.empty()) m_selection.set(added, nullptr);
}

void LayoutPage::addBundlePartToSelection(BundlePart type) {
    core::HarnessDocument* d = m_session.current();
    if (!d) return;
    std::vector<core::Id> segs;
    for (const core::Id& id : m_selection.ids())
        if (core::findById(d->harness().segments, id)) segs.push_back(id);
    if (segs.empty()) {
        emit message(tr("Select one or more segments first, or right-click a segment to put it where you click."));
        return;
    }
    d->beginGroup(type == BundlePart::Tie ? "Add tie" : "Add covering");
    std::vector<core::Id> added;
    for (const core::Id& s : segs)
        if (auto id = m_scene->addBundlePart(type, s)) added.push_back(*id);
    d->endGroup();
    if (!added.empty()) {
        m_selection.set(added, nullptr);
        m_tabs->setCurrentWidget(type == BundlePart::Tie ? m_ties : m_coverings);
    }
}

void LayoutPage::editTie(const core::Id& id, int column, const QString& text) {
    core::HarnessDocument* d = m_session.current();
    if (!d) return;
    const core::Tie* cur = core::findById(d->harness().ties, id);
    if (!cur) return;
    core::Tie t = *cur;
    switch (column) {
        case 1: {
            const std::string pn = text.trimmed().toStdString();
            if (pn.empty()) {
                t.part = {};
                break;
            }
            auto p = m_session.library().find(pn);
            if (p && layout::bundlePartOf(*p) != BundlePart::Tie) {
                emit message(tr("%1 is not a cable tie.").arg(qs(pn)));
                refreshTables();
                return;
            }
            t.part = (p ? lib::refOf(*p) : core::PartRef{std::string{}, pn});
            break;
        }
        case 2: {
            bool ok = false;
            double v = QLocale().toDouble(text, &ok);
            if (!ok) v = QLocale::c().toDouble(text, &ok);
            if (!ok) {
                emit message(tr("Enter a length in millimetres."));
                refreshTables();
                return;
            }
            t.position = v;
            break;
        }
        case 3: t.notes = text.toStdString(); break;
        default: return;
    }
    if (auto r = layout::updateTie(*d, t); !r) {
        emit message(qs(r.error().message));
        refreshTables();
    }
}

void LayoutPage::editCovering(const core::Id& id, int column, const QString& text) {
    core::HarnessDocument* d = m_session.current();
    if (!d) return;
    const core::Covering* cur = core::findById(d->harness().coverings, id);
    if (!cur) return;
    core::Covering c = *cur;
    switch (column) {
        case 1: {
            const std::string pn = text.trimmed().toStdString();
            if (pn.empty()) {
                c.part = {};
                break;
            }
            auto p = m_session.library().find(pn);
            if (p && p->kind != lib::PartKind::Covering) {
                emit message(tr("%1 is a %2, not a covering.").arg(qs(pn), qs(std::string(lib::toString(p->kind)))));
                refreshTables();
                return;
            }
            c.part = (p ? lib::refOf(*p) : core::PartRef{std::string{}, pn});
            break;
        }
        case 2:
        case 3: {
            bool ok = false;
            double v = QLocale().toDouble(text, &ok);
            if (!ok) v = QLocale::c().toDouble(text, &ok);
            if (!ok) {
                emit message(tr("Enter a length in millimetres."));
                refreshTables();
                return;
            }
            (column == 2 ? c.start : c.end) = v;
            break;
        }
        case 5: c.notes = text.toStdString(); break;
        default: return;
    }
    if (auto r = layout::updateCovering(*d, c); !r) {
        emit message(qs(r.error().message));
        refreshTables();
    }
}

void LayoutPage::zoomToFit() {
    m_view->zoomToFit();
}

}  // namespace lvd::app
