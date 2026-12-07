// SPDX-License-Identifier: Apache-2.0
#include "app/netlist_scene.h"

#include <QApplication>
#include <QDate>
#include <QFontMetricsF>
#include <QGraphicsEllipseItem>
#include <QGraphicsObject>
#include <QGraphicsPathItem>
#include <QGraphicsSceneContextMenuEvent>
#include <QGraphicsSceneHoverEvent>
#include <QGraphicsSceneMouseEvent>
#include <QGraphicsSimpleTextItem>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QKeyEvent>
#include <QMenu>
#include <QMimeData>
#include <QPainter>
#include <QSet>
#include <QScrollBar>
#include <QSettings>
#include <QStyleOptionGraphicsItem>
#include <QWheelEvent>

#include <algorithm>
#include <bit>
#include <cmath>
#include <map>
#include <set>

#include "app/color_picker.h"
#include "app/library_dock.h"
#include "app/selection.h"
#include "app/session.h"
#include "app/wire_colors.h"
#include "checks/checks.h"
#include "core/naming.h"
#include "core/ops.h"
#include "lib/library.h"

namespace lvd::app {

namespace {

constexpr double kHeader = 22.0;
constexpr double kRow = 18.0;
constexpr double kBlockWidth = 210.0;
constexpr double kNameColumn = 44.0;
constexpr double kPinOut = 12.0;     // pin centre distance outside the block edge
constexpr double kPinRadius = 3.5;
constexpr double kSnapPixels = 20.0;  // a wire end snaps to the nearest pin within this screen distance
constexpr double kSpliceRadius = 6.0;
constexpr double kTerminalWidth = 60.0;
constexpr double kComponentWidth = 80.0;
// A wire whose two ends leave on the same side goes around this far out, beyond the wire names beside the pins
// ("W12  BU/WH" is about 60 at 10 px), the cable symbols beyond them (kCableMarkOut) and the lane spread (+-12).
constexpr double kAroundClear = 104.0;
// Distance of a cable symbol from the pins of its cores: beyond the wire names.
constexpr double kCableMarkOut = 76.0;

// The wire name goes beside the "to" pin when "from" is a splice, terminal or component and "to" a connector.
bool labelAtTo(const core::Wire& w) {
    return w.from.kind != core::Endpoint::Kind::Cavity && w.to.kind == core::Endpoint::Kind::Cavity;
}

const QColor kInk(0x1c, 0x24, 0x30);
const QColor kMuted(0x67, 0x72, 0x83);
const QColor kAccent(0x1f, 0x6f, 0xeb);
const QColor kSnapColor(0x1a, 0x8f, 0x4a);

QString qs(const std::string& s) {
    return QString::fromStdString(s);
}

double snap(double v) {
    return std::round(v / NetlistScene::kGrid) * NetlistScene::kGrid;
}

// NET-01 bends: an orthogonal and minimal polyline. Two points that are not aligned get a corner (across first),
// repeated points go, and so does any point in the middle of a straight run, so every inner segment has
// perpendicular neighbours and moving it keeps the wire orthogonal. The two ends stay.
std::vector<QPointF> tidyPolyline(const std::vector<QPointF>& in) {
    constexpr double kEps = 0.01;
    auto same = [](double a, double b) { return std::abs(a - b) < kEps; };
    std::vector<QPointF> o;
    for (const QPointF& pt : in) {
        if (!o.empty()) {
            const QPointF a = o.back();
            if (same(a.x(), pt.x()) && same(a.y(), pt.y())) continue;
            if (!same(a.x(), pt.x()) && !same(a.y(), pt.y())) o.push_back({pt.x(), a.y()});
        }
        o.push_back(pt);
    }
    for (bool changed = true; changed && o.size() > 2;) {
        changed = false;
        for (std::size_t i = 1; i + 1 < o.size(); ++i) {
            const QPointF a = o[i - 1], b = o[i], c = o[i + 1];
            const bool straight = (same(a.x(), b.x()) && same(b.x(), c.x())) || (same(a.y(), b.y()) && same(b.y(), c.y()));
            const bool repeated = same(a.x(), b.x()) && same(a.y(), b.y());
            if (straight || repeated) {
                o.erase(o.begin() + static_cast<std::ptrdiff_t>(i));
                changed = true;
                break;
            }
        }
        // A narrow back-track (out, a short step across, and back the other way) is one corner instead: it only
        // makes the wire run over itself.
        constexpr double kNarrow = 20.0;
        for (std::size_t i = 1; !changed && i + 2 < o.size(); ++i) {
            const QPointF a = o[i - 1], b = o[i], c = o[i + 1], d = o[i + 2];
            const bool vertical = same(a.x(), b.x()) && same(c.x(), d.x()) && same(b.y(), c.y());
            const bool horizontal = same(a.y(), b.y()) && same(c.y(), d.y()) && same(b.x(), c.x());
            const double step = QLineF(b, c).length();
            if (step > kNarrow || (!vertical && !horizontal)) continue;
            const bool opposite = vertical ? (b.y() - a.y()) * (d.y() - c.y()) < 0 : (b.x() - a.x()) * (d.x() - c.x()) < 0;
            if (!opposite) continue;
            // Across first from `a` for a vertical back-track; for a horizontal one only away from the ends, where
            // a pin wants to leave horizontally.
            if (horizontal && (i - 1 == 0 || i + 2 == o.size() - 1)) continue;
            const QPointF corner = vertical ? QPointF(d.x(), a.y()) : QPointF(a.x(), d.y());
            o.erase(o.begin() + static_cast<std::ptrdiff_t>(i), o.begin() + static_cast<std::ptrdiff_t>(i) + 2);
            o.insert(o.begin() + static_cast<std::ptrdiff_t>(i), corner);
            changed = true;
        }
    }
    return o;
}

QPainterPath polylinePath(const std::vector<QPointF>& pts) {
    QPainterPath path;
    if (pts.empty()) return path;
    path.moveTo(pts.front());
    for (std::size_t i = 1; i < pts.size(); ++i) path.lineTo(pts[i]);
    return path;
}

// NET-06 nested cables: the cores of a cable and of every cable inside it.
std::vector<core::Id> allCores(const core::Harness& h, const core::Cable& c) {
    std::vector<core::Id> out = c.cores;
    for (const core::Cable& o : h.cables) {
        if (o.id == c.id) continue;
        const auto chain = core::outerCables(h, o);
        if (std::any_of(chain.begin(), chain.end(), [&](const core::Cable* x) { return x->id == c.id; }))
            out.insert(out.end(), o.cores.begin(), o.cores.end());
    }
    return out;
}

// How many levels of cables are inside `c` (0: none), to draw its symbol around theirs.
int innerDepth(const core::Harness& h, const core::Cable& c) {
    int depth = 0;
    for (const core::Cable& o : h.cables) {
        const auto chain = core::outerCables(h, o);
        for (std::size_t i = 0; i < chain.size(); ++i)
            if (chain[i]->id == c.id) depth = std::max(depth, static_cast<int>(i) + 1);
    }
    return depth;
}

}  // namespace

// ---- items ---------------------------------------------------------------------------------------------------

struct Row {
    QString cavity;
    QString signal;          // pin name, otherwise the signals of its wires
    bool unusable = false;   // declared empty or plugged
    bool wired = false;
    bool named = false;      // the pin has a name of its own (NET-04)
    core::PinDirection direction = core::PinDirection::Passive;
};

// Short tag and colour of a pin direction; passive has none.
std::pair<QString, QColor> directionTag(core::PinDirection d) {
    switch (d) {
        case core::PinDirection::In: return {QObject::tr("IN"), QColor(0x1a, 0x8f, 0x4a)};
        case core::PinDirection::Out: return {QObject::tr("OUT"), QColor(0xc0, 0x5a, 0x00)};
        case core::PinDirection::InOut: return {QObject::tr("I/O"), QColor(0x1f, 0x6f, 0xeb)};
        case core::PinDirection::Passive: break;
    }
    return {};
}

class BlockItem final : public QGraphicsObject {
public:
    enum class Kind { Connector, Splice, Terminal, Component };

    BlockItem(NetlistScene* scene, Kind kind, core::Id id) : m_scene(scene), m_kind(kind), m_id(std::move(id)) {
        setFlags(ItemIsMovable | ItemIsSelectable | ItemSendsGeometryChanges);
        setAcceptHoverEvents(true);
        setZValue(1);
    }

    // A pin of the block: the cavity row (connector) or pin index (component), and the side.
    struct PinRef {
        int row = 0;
        bool right = false;
        bool operator==(const PinRef&) const = default;
    };

    Kind kind() const { return m_kind; }
    const core::Id& id() const { return m_id; }
    void setTitle(QString title, QString subtitle) {
        m_title = std::move(title);
        m_subtitle = std::move(subtitle);
    }
    // Component: its kind and pin names (pin 0 on the left, pin 1 on the right).
    void setComponent(core::ComponentKind kind) { m_component = kind; }
    QString pin(int index) const { return QString::fromLatin1(core::componentPin(m_component, index)); }
    void setRows(std::vector<Row> rows) {
        prepareGeometryChange();
        m_rows = std::move(rows);
    }

    QRectF boundingRect() const override {
        constexpr double m = kPinOut + 8;  // pins and their hover halo outside the body
        switch (m_kind) {
            case Kind::Connector: return {-m, -1, kBlockWidth + 2 * m, kHeader + kRow * static_cast<double>(std::max<std::size_t>(m_rows.size(), 1)) + 2};
            case Kind::Splice: return {-kSpliceRadius - 30, -kSpliceRadius - 4, 2 * kSpliceRadius + 60, 2 * kSpliceRadius + 22};
            case Kind::Terminal: return {-m, -1, kTerminalWidth + 2 * m, 22};
            case Kind::Component: return {-8, -16, kComponentWidth + 16, 42};
        }
        return {};
    }

    int rowAt(QPointF local) const {
        if (m_kind != Kind::Connector || local.x() < -kPinOut - 6 || local.x() > kBlockWidth + kPinOut + 6 || local.y() < kHeader)
            return -1;
        const int r = static_cast<int>((local.y() - kHeader) / kRow);
        return r < static_cast<int>(m_rows.size()) ? r : -1;
    }

    // Pin centre in item coordinates.
    QPointF pinLocal(PinRef pin) const {
        switch (m_kind) {
            case Kind::Connector: return {pin.right ? kBlockWidth + kPinOut : -kPinOut, kHeader + kRow * (pin.row + 0.5)};
            case Kind::Splice: return {0, 0};
            case Kind::Terminal: return {pin.right ? kTerminalWidth + kPinOut : -kPinOut, 10};
            case Kind::Component: return {pin.row == 1 ? kComponentWidth : 0, 12};
        }
        return {};
    }

    // True when `local` is on the pin symbol itself (outside the body of a connector or terminal): there a drag draws
    // a wire even with the move tool (NET-02), so the first try on a new design works.
    bool onPinSymbol(QPointF local, PinRef pin) const {
        if (m_kind != Kind::Connector && m_kind != Kind::Terminal) return false;
        return QLineF(local, pinLocal(pin)).length() <= kPinRadius + 5;
    }

    // The pin a press at `local` grabs, if any. Connector rows: the outer half of the row on each side and the
    // pin itself; the header and empty or plugged cavities move the block. Splice: the dot. Terminal and
    // component: the outer quarter on each side.
    std::optional<PinRef> pinZone(QPointF local) const {
        switch (m_kind) {
            case Kind::Connector: {
                const int r = rowAt(local);
                if (r < 0 || m_rows[static_cast<std::size_t>(r)].unusable) return std::nullopt;
                return PinRef{r, local.x() >= kBlockWidth / 2};
            }
            case Kind::Splice:
                if (QLineF(local, QPointF(0, 0)).length() <= kSpliceRadius + 4) return PinRef{0, false};
                return std::nullopt;
            case Kind::Terminal:
                if (local.y() < -2 || local.y() > 22) return std::nullopt;
                if (local.x() < kTerminalWidth / 4) return PinRef{0, false};
                if (local.x() > kTerminalWidth * 3 / 4) return PinRef{0, true};
                return std::nullopt;
            case Kind::Component:
                if (local.y() < 0 || local.y() > 26) return std::nullopt;
                if (local.x() < kComponentWidth / 4) return PinRef{0, false};
                if (local.x() > kComponentWidth * 3 / 4) return PinRef{1, true};
                return std::nullopt;
        }
        return std::nullopt;
    }

    // Every pin that takes a wire, with its endpoint.
    std::vector<std::pair<PinRef, core::Endpoint>> allPins() const {
        std::vector<std::pair<PinRef, core::Endpoint>> out;
        switch (m_kind) {
            case Kind::Connector:
                for (std::size_t i = 0; i < m_rows.size(); ++i) {
                    if (m_rows[i].unusable) continue;
                    for (bool right : {false, true})
                        out.push_back({PinRef{static_cast<int>(i), right}, endpoint(PinRef{static_cast<int>(i), right})});
                }
                break;
            case Kind::Splice: out.push_back({PinRef{}, endpoint(PinRef{})}); break;
            case Kind::Terminal:
                out.push_back({PinRef{0, false}, endpoint(PinRef{0, false})});
                out.push_back({PinRef{0, true}, endpoint(PinRef{0, true})});
                break;
            case Kind::Component:
                out.push_back({PinRef{0, false}, endpoint(PinRef{0, false})});
                out.push_back({PinRef{1, true}, endpoint(PinRef{1, true})});
                break;
        }
        return out;
    }

    core::Endpoint endpoint(PinRef pin) const {
        switch (m_kind) {
            case Kind::Connector: return core::Endpoint::atCavity(m_id, m_rows[static_cast<std::size_t>(pin.row)].cavity.toStdString());
            case Kind::Splice: return core::Endpoint::atSplice(m_id);
            case Kind::Terminal: return core::Endpoint::atTerminal(m_id);
            case Kind::Component: return core::Endpoint::atComponent(m_id, this->pin(pin.row).toStdString());
        }
        return {};
    }
    bool pinWired(PinRef pin) const {
        if (m_kind == Kind::Connector) return m_rows[static_cast<std::size_t>(pin.row)].wired;
        return m_wiredPins.contains(pin.row);
    }
    void setWiredPins(QSet<int> pins) { m_wiredPins = std::move(pins); }
    int rowOf(const QString& cavity) const {
        for (std::size_t i = 0; i < m_rows.size(); ++i)
            if (m_rows[i].cavity == cavity) return static_cast<int>(i);
        return -1;
    }
    const std::vector<Row>& rows() const { return m_rows; }

    // Connection point in scene coordinates: the pin of the row (connector), of the pin index (component) or
    // of the side (terminal).
    QPointF port(int row, bool rightSide) const { return mapToScene(pinLocal(PinRef{row, rightSide})); }
    QPointF centre() const {
        switch (m_kind) {
            case Kind::Connector: return mapToScene(QPointF(kBlockWidth / 2, 0));
            case Kind::Splice: return scenePos();
            case Kind::Terminal: return mapToScene(QPointF(30, 10));
            case Kind::Component: return mapToScene(QPointF(40, 12));
        }
        return scenePos();
    }

    void setHover(std::optional<PinRef> pin) {
        if (pin == m_hover) return;
        m_hover = pin;
        update();
    }

    // Pin symbol: a short stub from the body and a circle, filled when wired, larger and blue under the mouse.
    void paintPin(QPainter* p, PinRef pin, QPointF bodyEdge) const {
        const QPointF c = pinLocal(pin);
        const bool hot = m_hover && *m_hover == pin && !m_scene->printing();
        p->setPen(QPen(kInk, 1.0));
        if (bodyEdge != c) p->drawLine(bodyEdge, c + QPointF(bodyEdge.x() < c.x() ? -kPinRadius : kPinRadius, 0));
        if (hot) {
            p->setPen(Qt::NoPen);
            p->setBrush(QColor(kAccent.red(), kAccent.green(), kAccent.blue(), 60));
            p->drawEllipse(c, kPinRadius + 5, kPinRadius + 5);
            p->setBrush(kAccent);
            p->drawEllipse(c, kPinRadius + 1.5, kPinRadius + 1.5);
            return;
        }
        p->setPen(QPen(kInk, 1.2));
        p->setBrush(pinWired(pin) ? QBrush(kInk) : QBrush(Qt::white));
        p->drawEllipse(c, kPinRadius, kPinRadius);
    }

    void paint(QPainter* p, const QStyleOptionGraphicsItem*, QWidget*) override {
        const QColor ink = kInk;
        const QColor muted = kMuted;
        const QColor accent = kAccent;
        QPen pen(isSelected() ? accent : ink, isSelected() ? 2.0 : 1.0);
        p->setRenderHint(QPainter::Antialiasing, true);
        QFont f = p->font();
        f.setPixelSize(11);  // scene units: scales with the diagram on screen and in PDF
        p->setFont(f);
        switch (m_kind) {
            case Kind::Connector: {
                const double h = kRow * static_cast<double>(std::max<std::size_t>(m_rows.size(), 1));
                p->setPen(pen);
                p->setBrush(QColor(0xf6, 0xf7, 0xf9));
                p->drawRect(QRectF(0, 0, kBlockWidth, kHeader));
                p->setBrush(Qt::white);
                p->drawRect(QRectF(0, kHeader, kBlockWidth, h));
                if (m_hover && !m_scene->printing() && m_hover->row < static_cast<int>(m_rows.size()))
                    p->fillRect(QRectF(0.5, kHeader + kRow * m_hover->row + 0.5, kBlockWidth - 1, kRow - 1),
                                QColor(kAccent.red(), kAccent.green(), kAccent.blue(), 36));
                QFont bold = f;
                bold.setBold(true);
                p->setFont(bold);
                p->setPen(ink);
                p->drawText(QRectF(6, 0, kBlockWidth - 12, kHeader), Qt::AlignVCenter | Qt::AlignLeft,
                            m_title + "  " + m_subtitle);
                p->setFont(f);
                for (std::size_t i = 0; i < m_rows.size(); ++i) {
                    const double y = kHeader + kRow * static_cast<double>(i);
                    const Row& r = m_rows[i];
                    if (i > 0) {
                        p->setPen(QPen(QColor(0xc9, 0xce, 0xd6), 0.8));
                        p->drawLine(QPointF(0, y), QPointF(kBlockWidth, y));
                    }
                    p->setPen(QPen(QColor(0xc9, 0xce, 0xd6), 0.8));
                    p->drawLine(QPointF(kNameColumn, y), QPointF(kNameColumn, y + kRow));
                    p->setPen(r.unusable ? muted : ink);
                    p->drawText(QRectF(4, y, kNameColumn - 8, kRow), Qt::AlignVCenter | Qt::AlignRight, r.cavity);
                    // NET-04 direction: a small tag at the right end of the row.
                    double tagWidth = 0;
                    if (const auto [tag, colour] = directionTag(r.direction); !tag.isEmpty() && !r.unusable) {
                        QFont small = f;
                        small.setPixelSize(8);
                        small.setBold(true);
                        p->setFont(small);
                        tagWidth = QFontMetricsF(small).horizontalAdvance(tag) + 6;
                        const QRectF box(kBlockWidth - tagWidth - 3, y + 4, tagWidth, kRow - 8);
                        p->setPen(QPen(colour, 0.9));
                        p->setBrush(QColor(colour.red(), colour.green(), colour.blue(), 28));
                        p->drawRoundedRect(box, 2, 2);
                        p->setBrush(Qt::NoBrush);
                        p->drawText(box, Qt::AlignCenter, tag);
                        p->setFont(f);
                        tagWidth += 4;
                    }
                    p->setPen(r.wired || r.named ? ink : muted);
                    p->drawText(QRectF(kNameColumn + 6, y, kBlockWidth - kNameColumn - 10 - tagWidth, kRow),
                                Qt::AlignVCenter | Qt::AlignLeft, r.unusable ? QObject::tr("(empty)") : r.signal);
                }
                if (m_rows.empty()) {
                    p->setPen(muted);
                    p->drawText(QRectF(6, kHeader, kBlockWidth - 12, kRow), Qt::AlignVCenter,
                                QObject::tr("no cavities: set a part number"));
                }
                for (std::size_t i = 0; i < m_rows.size(); ++i) {
                    const double y = kHeader + kRow * (static_cast<double>(i) + 0.5);
                    if (m_rows[i].unusable) {  // no pin: a small cross outside each edge
                        p->setPen(QPen(muted, 1.0));
                        for (double x : {-kPinOut, kBlockWidth + kPinOut}) {
                            p->drawLine(QPointF(x - 3, y - 3), QPointF(x + 3, y + 3));
                            p->drawLine(QPointF(x - 3, y + 3), QPointF(x + 3, y - 3));
                        }
                        continue;
                    }
                    paintPin(p, PinRef{static_cast<int>(i), false}, QPointF(0, y));
                    paintPin(p, PinRef{static_cast<int>(i), true}, QPointF(kBlockWidth, y));
                }
                break;
            }
            case Kind::Splice:
                p->setPen(pen);
                p->setBrush(ink);
                if (m_hover && !m_scene->printing()) {
                    p->setPen(Qt::NoPen);
                    p->setBrush(QColor(kAccent.red(), kAccent.green(), kAccent.blue(), 60));
                    p->drawEllipse(QPointF(0, 0), kSpliceRadius + 5, kSpliceRadius + 5);
                    p->setPen(pen);
                    p->setBrush(kAccent);
                }
                p->drawEllipse(QPointF(0, 0), kSpliceRadius, kSpliceRadius);
                p->setBrush(ink);
                p->setPen(ink);
                p->drawText(QRectF(-30, kSpliceRadius + 2, 60, 14), Qt::AlignCenter, m_title);  // below: wires leave sideways
                break;
            case Kind::Terminal:
                p->setPen(pen);
                p->setBrush(QColor(0xf6, 0xf7, 0xf9));
                p->drawRoundedRect(QRectF(0, 0, kTerminalWidth, 20), 4, 4);
                p->setPen(ink);
                p->drawText(QRectF(0, 0, kTerminalWidth, 20), Qt::AlignCenter, m_title);
                paintPin(p, PinRef{0, false}, QPointF(0, 10));
                paintPin(p, PinRef{0, true}, QPointF(kTerminalWidth, 10));
                break;
            case Kind::Component: {
                // Leads to both pins, the symbol in the middle, name above, pin names at the ends.
                p->setPen(pen);
                p->setBrush(Qt::NoBrush);
                p->drawLine(QPointF(0, 12), QPointF(26, 12));
                p->drawLine(QPointF(54, 12), QPointF(80, 12));
                switch (m_component) {
                    case core::ComponentKind::Diode: {
                        QPolygonF tri;
                        tri << QPointF(28, 4) << QPointF(28, 20) << QPointF(48, 12);
                        p->setBrush(ink);
                        p->drawPolygon(tri);
                        p->drawLine(QPointF(48, 4), QPointF(48, 20));
                        p->drawLine(QPointF(48, 12), QPointF(54, 12));
                        p->drawLine(QPointF(26, 12), QPointF(28, 12));
                        break;
                    }
                    case core::ComponentKind::Resistor: p->drawRect(QRectF(26, 6, 28, 12)); break;
                    case core::ComponentKind::Fuse:
                        p->drawRect(QRectF(26, 7, 28, 10));
                        p->drawLine(QPointF(26, 12), QPointF(54, 12));
                        break;
                    case core::ComponentKind::Other:
                        p->setBrush(QColor(0xf6, 0xf7, 0xf9));
                        p->drawRect(QRectF(26, 4, 28, 16));
                        break;
                }
                p->setPen(ink);
                p->drawText(QRectF(0, -16, 80, 14), Qt::AlignCenter, m_title + (m_subtitle.isEmpty() ? QString() : "  " + m_subtitle));
                QFont small = f;
                small.setPixelSize(9);
                p->setFont(small);
                p->setPen(muted);
                p->drawText(QRectF(0, 14, 24, 12), Qt::AlignLeft | Qt::AlignTop, pin(0));
                p->drawText(QRectF(56, 14, 24, 12), Qt::AlignRight | Qt::AlignTop, pin(1));
                paintPin(p, PinRef{0, false}, QPointF(0, 12));
                paintPin(p, PinRef{1, true}, QPointF(kComponentWidth, 12));
                break;
            }
        }
    }

protected:
    QVariant itemChange(GraphicsItemChange change, const QVariant& value) override {
        if (change == ItemPositionChange) {
            const QPointF p = value.toPointF();
            return QPointF(snap(p.x()), snap(p.y()));
        }
        if (change == ItemPositionHasChanged) m_scene->blockMoved(this);
        return QGraphicsObject::itemChange(change, value);
    }
    void hoverMoveEvent(QGraphicsSceneHoverEvent* event) override {
        // Pins answer the mouse with the wire tool (or Ctrl, which moves wire ends); with the move tool only the pin
        // symbol itself does, and the rest of the block moves it.
        const bool wiring = m_scene->wireTool() || (event->modifiers() & Qt::ControlModifier);
        auto pin = (event->modifiers() & Qt::AltModifier) ? std::nullopt : pinZone(event->pos());
        if (pin && !wiring && !onPinSymbol(event->pos(), *pin)) pin.reset();
        setHover(pin);
        setCursor(pin ? Qt::CrossCursor : Qt::SizeAllCursor);
        QGraphicsObject::hoverMoveEvent(event);
    }
    void hoverLeaveEvent(QGraphicsSceneHoverEvent* event) override {
        setHover(std::nullopt);
        unsetCursor();
        QGraphicsObject::hoverLeaveEvent(event);
    }

private:
    NetlistScene* m_scene;
    Kind m_kind;
    core::Id m_id;
    QString m_title, m_subtitle;
    std::vector<Row> m_rows;
    std::optional<PinRef> m_hover;
    QSet<int> m_wiredPins;
    core::ComponentKind m_component = core::ComponentKind::Diode;
};

class WireItem final : public QGraphicsPathItem {
public:
    WireItem(core::Wire w, int lane) : m_wire(std::move(w)), m_lane(lane) {
        setFlags(ItemIsSelectable);
        setZValue(0);
    }
    const core::Wire& wire() const { return m_wire; }
    int lane() const { return m_lane; }

    void setRoute(const QPainterPath& path, QPointF labelAt, bool labelLeft, bool showLabel = true) {
        setPath(path);
        m_labelAt = labelAt;
        m_labelLeft = labelLeft;
        m_showLabel = showLabel;
    }

    QRectF boundingRect() const override { return QGraphicsPathItem::boundingRect().adjusted(-80, -14, 80, 4); }
    QPainterPath shape() const override {
        QPainterPathStroker s;
        s.setWidth(8);
        return s.createStroke(path());
    }

    void paint(QPainter* p, const QStyleOptionGraphicsItem*, QWidget*) override {
        p->setRenderHint(QPainter::Antialiasing, true);
        const WireColors c = wireColors(qs(m_wire.color), QColor(0x50, 0x58, 0x66));
        const bool sel = isSelected();
        if (sel) {
            p->setPen(QPen(QColor(0x1f, 0x6f, 0xeb, 90), 7, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            p->drawPath(path());
        }
        p->setPen(QPen(c.base, 2.0, Qt::SolidLine, Qt::FlatCap, Qt::RoundJoin));
        p->setBrush(Qt::NoBrush);
        p->drawPath(path());
        if (c.stripe.isValid()) {
            QPen stripe(c.stripe, 2.0, Qt::CustomDashLine, Qt::FlatCap, Qt::RoundJoin);
            stripe.setDashPattern({2, 4});
            p->setPen(stripe);
            p->drawPath(path());
        }
        if (!m_showLabel) return;  // references: the name is in the tags
        QFont f = p->font();
        f.setPixelSize(10);
        p->setFont(f);
        p->setPen(QColor(0x67, 0x72, 0x83));
        const QString label = qs(m_wire.name) + (m_wire.color.empty() ? QString() : "  " + qs(m_wire.color));
        const QRectF r = m_labelLeft ? QRectF(m_labelAt.x() - 150, m_labelAt.y() - 13, 146, 12)
                                     : QRectF(m_labelAt.x() + 4, m_labelAt.y() - 13, 146, 12);
        p->drawText(r, (m_labelLeft ? Qt::AlignRight : Qt::AlignLeft) | Qt::AlignBottom, label);
    }

private:
    core::Wire m_wire;
    int m_lane;
    QPointF m_labelAt;
    bool m_labelLeft = false;
    bool m_showLabel = true;
};

// Cable symbol at one end of a cable (NET-06, NET-07, NET-21): an ellipse around its cores near that end (dashed
// for a twisted group, solid for a jacket), a second ellipse for a shield, and below it the shield termination of
// that end: an open stub (floating), the drain line to its pin (pigtail), a sleeve (solder sleeve) or a chassis
// mark (band). A click on the termination mark changes it; a drag from it to a pin draws the drain.
class CableMark final : public QGraphicsItem {
public:
    CableMark(core::Cable c, int end) : m_cable(std::move(c)), m_end(end) {
        setFlags(ItemIsSelectable);
        setZValue(0.5);
    }
    const core::Cable& cable() const { return m_cable; }
    int end() const { return m_end; }  // 0: shield end "a" (cores' from side), 1: end "b"
    const core::ShieldEnd& shieldEnd() const { return m_end == 0 ? m_cable.shield.a : m_cable.shield.b; }
    // NET-06: the cores it encloses (its own and those of the cables inside it), how many cable levels are inside it,
    // and whether a compact outer cable draws it.
    void setNesting(std::vector<core::Id> cores, int depth, bool absorbed) {
        m_cores = std::move(cores);
        m_depth = depth;
        m_absorbed = absorbed;
    }
    const std::vector<core::Id>& cores() const { return m_cores; }
    int depth() const { return m_depth; }
    bool absorbed() const { return m_absorbed; }

    // `labelLeft`: the cores leave their pins to the left, so the label goes left of the symbol, off the pins.
    void setGeometry(const QRectF& ellipse, bool labelLeft = false) {
        prepareGeometryChange();
        m_ellipse = ellipse;
        m_labelLeft = labelLeft;
        m_drain.clear();
    }
    // Pigtail: the drain line from the termination mark to its pin (empty: no pin yet).
    void setDrain(std::vector<QPointF> polyline) {
        prepareGeometryChange();
        m_drain = std::move(polyline);
    }
    const std::vector<QPointF>& drain() const { return m_drain; }
    bool hasGeometry() const { return !m_ellipse.isNull(); }
    bool hasTermination() const { return m_cable.shield.present && hasGeometry(); }
    // Where the termination mark sits (the end of the stub below the ellipse) and its click zone.
    QPointF terminationPos() const { return {m_ellipse.center().x(), m_ellipse.bottom() + 3 + kStub}; }
    QRectF terminationZone() const { return QRectF(terminationPos() - QPointF(8, 9), QSizeF(16, 16)); }

    QRectF boundingRect() const override {
        QRectF r = m_ellipse.adjusted(m_labelLeft ? -120 : -6, -6, m_labelLeft ? 6 : 120, 14 + kStub);
        if (!m_drain.empty()) r = r.united(polylinePath(m_drain).boundingRect().adjusted(-3, -3, 3, 3));
        return r;
    }
    QPainterPath shape() const override {
        QPainterPath p;
        p.addEllipse(m_ellipse.adjusted(-4, -4, 4, 4));
        if (hasTermination()) p.addRect(terminationZone());
        return p;
    }

    void paint(QPainter* p, const QStyleOptionGraphicsItem*, QWidget*) override {
        if (m_ellipse.isNull()) return;
        p->setRenderHint(QPainter::Antialiasing, true);
        const QColor c = isSelected() ? QColor(0x1f, 0x6f, 0xeb) : QColor(0x67, 0x72, 0x83);
        p->setBrush(Qt::NoBrush);
        p->setPen(QPen(c, 1.0, twisted() ? Qt::DashLine : Qt::SolidLine));
        p->drawEllipse(m_ellipse);
        if (m_cable.shield.present) {
            p->setPen(QPen(c, 1.0, Qt::SolidLine));
            p->drawEllipse(m_ellipse.adjusted(-3, -3, 3, 3));
            paintTermination(p, c);
        }
        QFont f = p->font();
        f.setPixelSize(10);
        p->setFont(f);
        p->setPen(c);
        // Full label at the "a" end, the name only at the other end.
        QString label = qs(m_cable.name);
        if (m_end == 0) {
            label += kindText();
            if (m_cable.shield.present) label += QObject::tr(" shielded");
        }
        // Below and beside the ellipse, on the side away from the pins: clear of the cores above, of the termination
        // below and of the wire names at the pins.
        const QRectF box = m_labelLeft ? QRectF(m_ellipse.left() - 114, m_ellipse.bottom() - 2, 110, 12)
                                       : QRectF(m_ellipse.right() + 4, m_ellipse.bottom() - 2, 110, 12);
        const int flags = (m_labelLeft ? Qt::AlignRight : Qt::AlignLeft) | Qt::AlignTop;
        // On a backing of the canvas colour: the label stays readable where wires run past it.
        QColor back = QApplication::palette().color(QPalette::Base);
        back.setAlpha(220);
        p->fillRect(p->boundingRect(box, flags, label).adjusted(-1, 0, 1, 0), back);
        p->drawText(box, flags, label);
    }

private:
    static constexpr double kStub = 12.0;

    bool twisted() const {
        using K = core::CableKind;
        return m_cable.kind == K::TwistedPair || m_cable.kind == K::TwistedTriple || m_cable.kind == K::TwistedQuad ||
               m_cable.kind == K::Twinax || m_cable.kind == K::Quadrax;
    }
    QString kindText() const {
        switch (m_cable.kind) {
            case core::CableKind::TwistedPair: return QObject::tr(" TP");
            case core::CableKind::TwistedTriple: return QObject::tr(" TT");
            case core::CableKind::TwistedQuad: return QObject::tr(" TQ");
            case core::CableKind::Coax: return QObject::tr(" coax");
            case core::CableKind::Twinax: return QObject::tr(" twinax");
            case core::CableKind::Quadrax: return QObject::tr(" quadrax");
            default: return {};
        }
    }

    void paintTermination(QPainter* p, const QColor& c) {
        const QPointF top(m_ellipse.center().x(), m_ellipse.bottom() + 3);
        const QPointF t = terminationPos();
        const core::ShieldEnd& se = shieldEnd();
        p->setPen(QPen(c, 1.2));
        switch (se.termination) {
            case core::ShieldTermination::Floating:  // insulated, cut back: a stub ending in a ring
                p->drawLine(top, t - QPointF(0, 3));
                p->drawEllipse(t, 3, 3);
                break;
            case core::ShieldTermination::Pigtail:
                p->drawLine(top, t);
                p->setBrush(c);
                p->drawEllipse(top, 2, 2);
                p->setBrush(Qt::NoBrush);
                if (m_drain.size() >= 2) {
                    p->setPen(QPen(c, 1.2, Qt::DashLine));
                    p->drawPath(polylinePath(m_drain));
                } else {  // pigtail without a pin yet
                    p->setPen(QPen(QColor(0xc0, 0x6a, 0x00), 1.2));
                    p->drawText(QRectF(t.x() - 6, t.y() - 1, 12, 12), Qt::AlignCenter, QStringLiteral("?"));
                }
                break;
            case core::ShieldTermination::SolderSleeve:
                p->drawLine(top, t - QPointF(0, 3));
                p->setBrush(c);
                p->drawRect(QRectF(t.x() - 5, t.y() - 3, 10, 6));
                p->setBrush(Qt::NoBrush);
                break;
            case core::ShieldTermination::Band:  // 360-degree band to the backshell: chassis mark
                p->drawLine(top, t);
                p->drawLine(t + QPointF(-7, 0), t + QPointF(7, 0));
                for (double dx : {-6.0, -1.0, 4.0}) p->drawLine(t + QPointF(dx + 3, 0), t + QPointF(dx, 4));
                break;
        }
    }

    core::Cable m_cable;
    int m_end;
    std::vector<core::Id> m_cores;
    int m_depth = 0;
    bool m_absorbed = false;
    QRectF m_ellipse;
    std::vector<QPointF> m_drain;
    bool m_labelLeft = false;
};

// Jacket of a cable drawn compact (NET-21): one thick line between the fan-out points at its two ends, with the
// cable name and core count. The cores are drawn only from their pins to the fan-out points.
class CableJacket final : public QGraphicsPathItem {
public:
    CableJacket(core::Cable c, int cores) : m_cable(std::move(c)), m_coreCount(cores) {
        setFlags(ItemIsSelectable);
        setZValue(0.4);
    }
    const core::Cable& cable() const { return m_cable; }

    void setRoute(const QPainterPath& path, QPointF labelAt) {
        setPath(path);
        m_labelAt = labelAt;
    }
    QRectF boundingRect() const override { return QGraphicsPathItem::boundingRect().adjusted(-6, -16, 120, 6); }
    QPainterPath shape() const override {
        QPainterPathStroker s;
        s.setWidth(10);
        return s.createStroke(path());
    }
    void paint(QPainter* p, const QStyleOptionGraphicsItem*, QWidget*) override {
        p->setRenderHint(QPainter::Antialiasing, true);
        const QColor c = isSelected() ? kAccent : kMuted;
        p->setBrush(Qt::NoBrush);
        p->setPen(QPen(c, 4.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p->drawPath(path());
        QFont f = p->font();
        f.setPixelSize(10);
        p->setFont(f);
        p->setPen(c);
        const QString label = QObject::tr("%1, %n core(s)", nullptr, m_coreCount).arg(qs(m_cable.name));
        p->drawText(QRectF(m_labelAt.x() + 6, m_labelAt.y() - 14, 140, 12), Qt::AlignLeft | Qt::AlignBottom, label);
    }

private:
    core::Cable m_cable;
    int m_coreCount;  // with the cores of the cables inside it (NET-06)
    QPointF m_labelAt;
};

// NET-01: junction dots, as in schematic capture: a filled dot where wires joined at the same splice, terminal or pin
// branch (three or more legs meet). Wires that only cross get none.
class JunctionDots final : public QGraphicsItem {
public:
    JunctionDots() {
        setZValue(0.35);  // over the wires, under the cable symbols
        setAcceptedMouseButtons(Qt::NoButton);
    }
    void setDots(std::vector<std::pair<QPointF, QColor>> dots) {
        prepareGeometryChange();
        m_dots = std::move(dots);
        m_bounds = {};
        for (const auto& [at, colour] : m_dots) m_bounds |= QRectF(at - QPointF(kR + 1, kR + 1), QSizeF(2 * kR + 2, 2 * kR + 2));
    }
    const std::vector<std::pair<QPointF, QColor>>& dots() const { return m_dots; }
    QRectF boundingRect() const override { return m_bounds; }
    void paint(QPainter* p, const QStyleOptionGraphicsItem*, QWidget*) override {
        p->setRenderHint(QPainter::Antialiasing, true);
        p->setPen(Qt::NoPen);
        for (const auto& [at, colour] : m_dots) {
            p->setBrush(colour);
            p->drawEllipse(at, kR, kR);
        }
    }

private:
    static constexpr double kR = 3.2;
    std::vector<std::pair<QPointF, QColor>> m_dots;
    QRectF m_bounds;
};

namespace {
// Points where three or more legs of the orthogonal polylines meet (a T or a cross of joined wires), except the
// ends of the polylines (pins and splices have their own symbol).
std::vector<QPointF> junctionPoints(const std::vector<std::vector<QPointF>>& lines) {
    constexpr double kEps = 0.05;
    struct Seg {
        QPointF a, b;
    };
    std::vector<Seg> segs;
    std::vector<QPointF> candidates, ends;
    for (const auto& l : lines) {
        if (l.empty()) continue;
        ends.push_back(l.front());
        ends.push_back(l.back());
        for (std::size_t i = 0; i < l.size(); ++i) {
            candidates.push_back(l[i]);
            if (i + 1 < l.size() && QLineF(l[i], l[i + 1]).length() > kEps) segs.push_back({l[i], l[i + 1]});
        }
    }
    auto near = [&](QPointF u, QPointF v) { return std::abs(u.x() - v.x()) < kEps && std::abs(u.y() - v.y()) < kEps; };
    std::vector<QPointF> out;
    for (const QPointF& pt : candidates) {
        if (std::any_of(ends.begin(), ends.end(), [&](QPointF e) { return near(e, pt); })) continue;
        if (std::any_of(out.begin(), out.end(), [&](QPointF o) { return near(o, pt); })) continue;
        int dirs = 0;  // 1 left, 2 right, 4 up, 8 down
        for (const Seg& s : segs) {
            if (std::abs(s.a.y() - s.b.y()) < kEps && std::abs(pt.y() - s.a.y()) < kEps) {
                const double lo = std::min(s.a.x(), s.b.x()), hi = std::max(s.a.x(), s.b.x());
                if (pt.x() < lo - kEps || pt.x() > hi + kEps) continue;
                if (pt.x() > lo + kEps) dirs |= 1;
                if (pt.x() < hi - kEps) dirs |= 2;
            } else if (std::abs(s.a.x() - s.b.x()) < kEps && std::abs(pt.x() - s.a.x()) < kEps) {
                const double lo = std::min(s.a.y(), s.b.y()), hi = std::max(s.a.y(), s.b.y());
                if (pt.y() < lo - kEps || pt.y() > hi + kEps) continue;
                if (pt.y() > lo + kEps) dirs |= 4;
                if (pt.y() < hi - kEps) dirs |= 8;
            }
        }
        if (std::popcount(static_cast<unsigned>(dirs)) >= 3) out.push_back(pt);
    }
    return out;
}
}  // namespace

// Destination reference at one end of a wire drawn as references: "▸ P2.10  W4" at the end of the stub.
class RefTag final : public QGraphicsItem {
public:
    RefTag(core::Id wire, int end) : m_wire(std::move(wire)), m_end(end) {
        setZValue(1.5);
        setToolTip(QObject::tr("Double-click to go to the other end"));
    }
    const core::Id& wire() const { return m_wire; }
    int end() const { return m_end; }
    QPointF jumpTo() const { return m_jumpTo; }
    void set(const QString& text, QPointF stubEnd, bool towardsLeft, QPointF jumpTo, const QColor& colour) {
        prepareGeometryChange();
        m_text = text;
        m_left = towardsLeft;
        m_jumpTo = jumpTo;
        m_colour = colour;
        setPos(stubEnd);
        QFont f;
        f.setPixelSize(10);
        m_width = QFontMetricsF(f).horizontalAdvance(m_text) + 10;
    }
    QRectF boundingRect() const override { return m_left ? QRectF(-m_width, -7, m_width, 14) : QRectF(0, -7, m_width, 14); }
    void paint(QPainter* p, const QStyleOptionGraphicsItem*, QWidget*) override {
        p->setPen(QPen(m_colour, 1.0));
        p->setBrush(QColor(0xff, 0xff, 0xff, 235));
        p->drawRect(boundingRect().adjusted(0.5, 0.5, -0.5, -0.5));
        QFont f = p->font();
        f.setPixelSize(10);
        p->setFont(f);
        p->setPen(kInk);
        p->drawText(boundingRect(), Qt::AlignCenter, m_text);
    }

private:
    core::Id m_wire;
    int m_end;
    QString m_text;
    bool m_left = false;
    QPointF m_jumpTo;
    QColor m_colour = kMuted;
    double m_width = 40;
};

// NET-09: "twist?" badge next to two single wires whose signals look like a differential pair.
class PairBadge final : public QGraphicsItem {
public:
    PairBadge(core::Id positive, core::Id negative) : m_positive(std::move(positive)), m_negative(std::move(negative)) {
        setZValue(2);
        setCursor(Qt::PointingHandCursor);
        setToolTip(QObject::tr("These wires look like a differential pair: click to twist them, or to reject the suggestion."));
    }
    const core::Id& positive() const { return m_positive; }
    const core::Id& negative() const { return m_negative; }
    QRectF boundingRect() const override { return {-22, -8, 44, 16}; }
    void paint(QPainter* p, const QStyleOptionGraphicsItem*, QWidget*) override {
        p->setRenderHint(QPainter::Antialiasing, true);
        p->setPen(QPen(kAccent, 1.0));
        p->setBrush(QColor(0xff, 0xff, 0xff, 230));
        p->drawRoundedRect(boundingRect().adjusted(0.5, 0.5, -0.5, -0.5), 7, 7);
        QFont f = p->font();
        f.setPixelSize(10);
        p->setFont(f);
        p->drawText(boundingRect(), Qt::AlignCenter, QObject::tr("twist?"));
    }

private:
    core::Id m_positive, m_negative;
};

// ---- scene ---------------------------------------------------------------------------------------------------

NetlistScene::NetlistScene(Session& session, Selection& selection, QObject* parent)
    : QGraphicsScene(parent), m_session(session), m_selection(selection) {
    setItemIndexMethod(QGraphicsScene::NoIndex);
    m_compactFrom = std::max(0, QSettings().value("netlist/compactFrom", kCompactFromDefault).toInt());
    m_refAll = QSettings().value("netlist/references", false).toBool();
    connect(&session, &Session::currentChanged, this, &NetlistScene::scheduleRebuild);
    connect(&session, &Session::harnessChanged, this, &NetlistScene::scheduleRebuild);
    connect(&session, &Session::libraryReloaded, this, &NetlistScene::scheduleRebuild);
    connect(&selection, &Selection::changed, this, &NetlistScene::syncSelectionFromHub);
    connect(this, &QGraphicsScene::selectionChanged, this, &NetlistScene::syncSelectionToHub);
}

NetlistScene::~NetlistScene() {
    // ~QGraphicsScene removes the items and emits selectionChanged; by then this subclass is gone. Clear while
    // the object is still whole, with our own slots disconnected.
    disconnect(this, nullptr, this, nullptr);
    m_rebuilding = true;
    clear();
}

void NetlistScene::scheduleRebuild() {
    if (m_rebuildPending) return;
    m_rebuildPending = true;
    QMetaObject::invokeMethod(this, &NetlistScene::rebuild, Qt::QueuedConnection);
}

void NetlistScene::rebuild() {
    m_rebuildPending = false;
    m_rebuilding = true;
    m_dragFrom.reset();
    m_wireMode = WireMode::None;
    m_preview = nullptr;  // owned by the scene: clear() deletes them
    m_snapRing = nullptr;
    m_hint = nullptr;
    clear();
    m_blocks.clear();
    m_wires.clear();
    m_cableMarks.clear();
    m_jackets.clear();
    m_compact.clear();
    m_coreCable.clear();
    m_absorbed.clear();
    m_pairBadges.clear();
    m_refTags.clear();
    m_junctions = nullptr;  // deleted by clear() above
    m_segDrag.reset();
    m_pickedMarks.clear();  // deleted by clear() above
    m_picked.reset();
    m_multiDrag = false;
    core::HarnessDocument* doc = m_session.current();
    if (!doc) {
        m_rebuilding = false;
        return;
    }
    const core::Harness& h = doc->harness();

    // Wires per cavity, for the signal column.
    std::map<std::pair<core::Id, std::string>, std::vector<const core::Wire*>> inCavity;
    for (const core::Wire& w : h.wires)
        for (const core::Endpoint* e : {&w.from, &w.to})
            if (e->kind == core::Endpoint::Kind::Cavity) inCavity[{e->target, e->cavity}].push_back(&w);

    // Automatic layout of unplaced objects: connectors alternate between two columns, splices and terminals
    // go in the middle column.
    double nextY[3] = {0, 0, 0};
    for (const core::Connector& c : h.connectors)
        if (c.diagram) nextY[0] = std::max(nextY[0], c.diagram->y + 200);
    nextY[2] = nextY[1] = nextY[0];
    int column = 0;

    for (const core::Connector& c : h.connectors) {
        auto* b = new BlockItem(this, BlockItem::Kind::Connector, c.id);
        std::vector<Row> rows;
        std::vector<std::string> names;
        auto part = c.part.empty() ? core::Result<lib::Part>(std::unexpected(core::Error{})) : m_session.library().resolve(c.part);
        if (part && part->connector) {
            for (const lib::Cavity& k : part->connector->cavities) names.push_back(k.name);
        } else {
            std::set<std::string> seen;
            for (const auto& [key, wires] : inCavity)
                if (key.first == c.id) seen.insert(key.second);
            for (const core::CavityUse& u : c.cavities) seen.insert(u.cavity);
            names.assign(seen.begin(), seen.end());
        }
        std::sort(names.begin(), names.end(), [](const std::string& a, const std::string& b) { return core::naturalLess(a, b); });
        for (const std::string& n : names) {
            Row r;
            r.cavity = qs(n);
            if (auto it = inCavity.find({c.id, n}); it != inCavity.end()) {
                QStringList sig;
                for (const core::Wire* w : it->second) sig << (w->signal.empty() ? qs(w->name) : qs(w->signal));
                sig.removeDuplicates();
                r.signal = sig.join(", ");
                r.wired = true;
            }
            for (const core::Cable& cab : h.cables)
                if (cab.shield.present)
                    for (const core::ShieldEnd* se : {&cab.shield.a, &cab.shield.b})
                        if (se->to.kind == core::Endpoint::Kind::Cavity && se->to.target == c.id && se->to.cavity == n) {
                            r.signal += (r.signal.isEmpty() ? "" : ", ") + tr("%1 shield").arg(qs(cab.name));
                            r.wired = true;
                        }
            for (const core::CavityUse& u : c.cavities) {
                if (u.cavity != n) continue;
                if (u.treatment == core::CavityTreatment::Empty || u.treatment == core::CavityTreatment::Plug) r.unusable = true;
                // NET-04: the pin name leads; wire signals that differ from it follow in brackets.
                if (!u.name.empty()) {
                    const QString name = qs(u.name);
                    r.signal = r.signal.isEmpty() || r.signal.compare(name, Qt::CaseInsensitive) == 0 ? name : name + "  (" + r.signal + ")";
                    r.named = true;
                }
                r.direction = u.direction;
            }
            rows.push_back(std::move(r));
        }
        b->setTitle(qs(c.refdes), qs(c.part.mpn));
        b->setRows(std::move(rows));
        QPointF pos;
        if (c.diagram) {
            pos = QPointF(c.diagram->x, c.diagram->y);
        } else {
            const int col = column++ % 2;
            pos = QPointF(col == 0 ? 0 : 520, nextY[col]);
            nextY[col] += b->boundingRect().height() + 40;
        }
        addItem(b);
        b->setPos(pos);
        m_blocks.insert(qs(c.id), b);
    }
    auto addSmall = [&](BlockItem::Kind kind, const core::Id& id, const std::string& name,
                        const std::optional<core::Point2>& diagram) {
        auto* b = new BlockItem(this, kind, id);
        b->setTitle(qs(name), {});
        addItem(b);
        if (diagram) {
            b->setPos(diagram->x, diagram->y);
        } else {
            b->setPos(330, nextY[2] + 20);
            nextY[2] += 60;
        }
        m_blocks.insert(qs(id), b);
    };
    for (const core::Splice& s : h.splices) addSmall(BlockItem::Kind::Splice, s.id, s.name, s.diagram);
    for (const core::Terminal& t : h.terminals) addSmall(BlockItem::Kind::Terminal, t.id, t.name, t.diagram);
    for (const core::Component& c : h.components) {
        addSmall(BlockItem::Kind::Component, c.id, c.name, c.diagram);
        BlockItem* b = m_blocks.value(qs(c.id));
        b->setComponent(c.kind);
        b->setTitle(qs(c.name), qs(c.value));
    }

    // Filled pins on splices, terminals and components that have a wire.
    QHash<QString, QSet<int>> wiredPins;
    for (const core::Wire& w : h.wires)
        for (const core::Endpoint* e : {&w.from, &w.to}) {
            if (e->kind == core::Endpoint::Kind::Splice || e->kind == core::Endpoint::Kind::Terminal) wiredPins[qs(e->target)].insert(0);
            if (e->kind == core::Endpoint::Kind::Component)
                if (BlockItem* b = m_blocks.value(qs(e->target), nullptr)) wiredPins[qs(e->target)].insert(qs(e->cavity) == b->pin(1) ? 1 : 0);
        }
    for (auto it = wiredPins.constBegin(); it != wiredPins.constEnd(); ++it)
        if (BlockItem* b = m_blocks.value(it.key(), nullptr)) b->setWiredPins(it.value());

    // NET-21: cables drawn compact, by the user's choice or from the core-count threshold. A compact cable takes
    // the cores of the cables inside it (NET-06); those are then not drawn on their own.
    std::set<core::Id> compactable;
    for (const core::Cable& c : h.cables) {
        const auto n = std::ssize(allCores(h, c));
        if (c.diagramCompact.value_or(m_compactFrom > 0 && n >= m_compactFrom) && compactLayout(h, c)) compactable.insert(c.id);
    }
    for (const core::Cable& c : h.cables) {
        if (!compactable.contains(c.id)) continue;
        const auto chain = core::outerCables(h, c);
        if (std::any_of(chain.begin(), chain.end(), [&](const core::Cable* o) { return compactable.contains(o->id); })) {
            m_absorbed.insert(qs(c.id));
            continue;
        }
        auto layout = compactLayout(h, c);
        for (const core::Id& core : layout->cores) m_coreCable.insert(qs(core), qs(c.id));
        m_compact.insert(qs(c.id), std::move(*layout));
    }
    for (const core::Cable& c : h.cables) {  // inside a compact cable that is not compactable on its own
        const auto chain = core::outerCables(h, c);
        if (std::any_of(chain.begin(), chain.end(), [&](const core::Cable* o) { return m_compact.contains(qs(o->id)); }))
            m_absorbed.insert(qs(c.id));
    }

    int lane = 0;
    for (const core::Wire& w : h.wires) {
        if (w.from.isOpen() && w.to.isOpen()) continue;  // only in the table
        auto* item = new WireItem(w, lane++);
        addItem(item);
        m_wires.insert(qs(w.id), item);
    }
    computeTrunks();
    for (const core::Wire& w : h.wires)  // in file order, so the reference tags stack the same way every time
        if (WireItem* item = m_wires.value(qs(w.id), nullptr)) routeWire(item);
    for (const core::Cable& c : h.cables)
        if (m_compact.contains(qs(c.id))) {
            auto* j = new CableJacket(c, static_cast<int>(m_compact[qs(c.id)].cores.size()));
            addItem(j);
            m_jackets.push_back(j);
            routeJacket(j);
        }
    addCableMarks(h);
    addPairBadges(h);
    m_junctions = new JunctionDots;
    addItem(m_junctions);
    updateJunctions();
    m_rebuilding = false;
    syncSelectionFromHub(nullptr);
}

QPointF NetlistScene::portPos(const core::Endpoint& e, QPointF towards) const {
    BlockItem* b = block(e.target);
    if (!b) return {};
    const bool right = towards.x() > b->centre().x();
    if (e.kind == core::Endpoint::Kind::Cavity) {
        const int row = b->rowOf(qs(e.cavity));
        if (row < 0) return b->port(0, right) - QPointF(0, kRow / 2 + kHeader / 2);  // unknown cavity: header
        return b->port(row, right);
    }
    if (e.kind == core::Endpoint::Kind::Component) return b->port(qs(e.cavity) == b->pin(1) ? 1 : 0, right);
    return b->port(0, right);
}

std::optional<NetlistScene::Compact> NetlistScene::compactLayout(const core::Harness& h, const core::Cable& c) const {
    const std::vector<core::Id> cores = allCores(h, c);
    if (cores.size() < 2) return std::nullopt;
    Compact out;
    for (const core::Id& id : cores) {
        const core::Wire* w = core::findById(h.wires, id);
        if (!w || w->from.isOpen() || w->to.isOpen() || w->from.target == w->to.target) return std::nullopt;
        if (!block(w->from.target) || !block(w->to.target)) return std::nullopt;
        if (out.cores.empty()) {
            out.blockA = w->from.target;
            out.blockB = w->to.target;
        } else if (!(w->from.target == out.blockA && w->to.target == out.blockB) &&
                   !(w->from.target == out.blockB && w->to.target == out.blockA)) {
            return std::nullopt;  // a breakout to a third block: one line per core
        }
        out.cores.push_back(id);
    }
    return out;
}

std::optional<NetlistScene::Fan> NetlistScene::fan(const Compact& c) const {
    core::HarnessDocument* doc = m_session.current();
    BlockItem* ba = block(c.blockA);
    BlockItem* bb = block(c.blockB);
    if (!doc || !ba || !bb) return std::nullopt;
    constexpr double kFanOut = 60.0;  // fan-out point distance from the pins
    Fan f;
    double sumA = 0, sumB = 0;
    int n = 0;
    for (const core::Id& id : c.cores) {
        const core::Wire* w = core::findById(doc->harness().wires, id);
        if (!w) continue;
        const bool forward = w->from.target == c.blockA;
        const QPointF pa = portPos(forward ? w->from : w->to, bb->centre());
        const QPointF pb = portPos(forward ? w->to : w->from, ba->centre());
        if (n == 0) {
            f.dirA = pa.x() >= ba->centre().x() ? 1 : -1;
            f.dirB = pb.x() >= bb->centre().x() ? 1 : -1;
            f.a.setX(pa.x() + f.dirA * kFanOut);
            f.b.setX(pb.x() + f.dirB * kFanOut);
        }
        sumA += pa.y();
        sumB += pb.y();
        ++n;
    }
    if (n == 0) return std::nullopt;
    f.a.setY(sumA / n);
    f.b.setY(sumB / n);
    return f;
}

void NetlistScene::routeJacket(CableJacket* j) {
    const auto it = m_compact.constFind(qs(j->cable().id));
    const auto f = it == m_compact.constEnd() ? std::nullopt : fan(*it);
    if (!f) {
        j->setRoute({}, {});
        return;
    }
    // Orthogonal like a wire: across from the side each end leaves on, around when both leave on the same side.
    double midX;
    if (f->dirA != f->dirB) midX = (f->a.x() + f->b.x()) / 2;
    else midX = f->dirA > 0 ? std::max(f->a.x(), f->b.x()) + 30 : std::min(f->a.x(), f->b.x()) - 30;
    QPainterPath path(f->a);
    path.lineTo(midX, f->a.y());
    path.lineTo(midX, f->b.y());
    path.lineTo(f->b);
    j->setRoute(path, QPointF(midX, std::min(f->a.y(), f->b.y())));
}

std::optional<QPointF> NetlistScene::jacketPoint(const core::Id& cable) const {
    for (CableJacket* j : m_jackets)
        if (j->cable().id == cable && !j->path().isEmpty()) return j->path().pointAtPercent(0.5);
    return std::nullopt;
}

void NetlistScene::setWireTool(bool on) {
    if (on == m_wireTool) return;
    m_wireTool = on;
    if (!on) {
        cancelWire();
        clearPickedPins();
    }
    emit wireToolChanged(on);
    emit message(on ? tr("Wire tool: drag from a pin to another pin, or click both; Shift+drag picks several pins; Esc leaves it.")
                    : tr("Move tool: drag blocks to move them."));
}

void NetlistScene::setCompactFrom(int cores) {
    m_compactFrom = std::max(0, cores);
    scheduleRebuild();
}

void NetlistScene::toggleCompact(const core::Id& id) {
    core::HarnessDocument* doc = m_session.current();
    const core::Cable* c = doc ? core::findById(doc->harness().cables, id) : nullptr;
    if (!c) return;
    if (m_absorbed.contains(qs(c->id)))  // drawn inside a compact outer cable (NET-06): that one expands
        for (const core::Cable* o : core::outerCables(doc->harness(), *c))
            if (isCompact(o->id)) {
                c = o;
                break;
            }
    const QString name = qs(c->name);
    const bool now = isCompact(c->id);
    if (!now && !compactLayout(doc->harness(), *c)) {
        emit message(tr("%1 cannot be drawn compact: its cores do not all run between the same two blocks.").arg(name));
        return;
    }
    core::Cable changed = *c;
    changed.diagramCompact = !now;
    if (auto r = core::ops::updateCable(*doc, changed); !r) {
        emit message(qs(r.error().message));
        return;
    }
    emit message(now ? tr("%1 drawn with one line per core; double-click it to make it compact again.").arg(name)
                     : tr("%1 drawn compact; double-click it to show every core.").arg(name));
}

// ---- references and manual routing (NET-01) -------------------------------------------------------------------

bool NetlistScene::referenceWanted(const core::Wire& w) const {
    if (w.from.isOpen() || w.to.isOpen() || m_coreCable.contains(qs(w.id))) return false;
    if (const auto it = m_refWires.constFind(qs(w.id)); it != m_refWires.constEnd()) return *it;
    return m_refAll || m_refBlocks.contains(qs(w.from.target)) || m_refBlocks.contains(qs(w.to.target));
}

bool NetlistScene::isReference(const core::Id& wire) const {
    return m_refTags.contains(qs(wire) + "/0");
}

void NetlistScene::setReferencesAll(bool on) {
    m_refAll = on;
    m_refWires.clear();  // the view-wide choice resets the per-wire ones
    scheduleRebuild();
}

void NetlistScene::setBlockReferences(const core::Id& block, bool on) {
    if (on) m_refBlocks.insert(qs(block));
    else m_refBlocks.remove(qs(block));
    if (core::HarnessDocument* doc = m_session.current())
        for (const core::Wire& w : doc->harness().wires)
            if (w.from.target == block || w.to.target == block) m_refWires.remove(qs(w.id));
    scheduleRebuild();
}

void NetlistScene::setWireReference(const core::Id& wire, bool on) {
    m_refWires.insert(qs(wire), on);
    scheduleRebuild();
}

std::optional<QPointF> NetlistScene::referenceTagPos(const core::Id& wire, int end) const {
    if (RefTag* t = m_refTags.value(qs(wire) + (end == 0 ? "/0" : "/1"), nullptr)) return t->mapToScene(t->boundingRect().center());
    return std::nullopt;
}

std::vector<QPointF> NetlistScene::wirePolyline(const core::Id& wire) const {
    std::vector<QPointF> out;
    WireItem* item = m_wires.value(qs(wire), nullptr);
    if (!item) return out;
    const QPainterPath& p = item->path();
    for (int i = 0; i < p.elementCount(); ++i) {
        if (i > 0 && p.elementAt(i).isMoveTo()) return {};  // stubs, a compact core or an open end
        out.push_back(p.elementAt(i));
    }
    return out;
}

std::optional<NetlistScene::SegmentDrag> NetlistScene::segmentAt(QPointF scenePos) const {
    const double r = snapRadius() * 0.4;
    // Wires of one splice share a leg (computeTrunks): a selected wire goes first, so the user picks which one moves.
    QList<QGraphicsItem*> under = items(scenePos);
    std::stable_partition(under.begin(), under.end(), [](QGraphicsItem* it) { return it->isSelected(); });    for (QGraphicsItem* it : under) {
        auto* item = dynamic_cast<WireItem*>(it);
        if (!item) continue;
        const core::Wire& w = item->wire();
        if (w.from.isOpen() || w.to.isOpen()) continue;
        const std::vector<QPointF> pts = wirePolyline(w.id);
        // Inner segments only: the first and last stay on their pins.
        for (int i = 1; i + 2 < static_cast<int>(pts.size()); ++i) {
            const QPointF a = pts[static_cast<std::size_t>(i)], b = pts[static_cast<std::size_t>(i) + 1];
            const QPointF ab = b - a;
            const double len2 = QPointF::dotProduct(ab, ab);
            const double t = len2 > 0 ? std::clamp(QPointF::dotProduct(scenePos - a, ab) / len2, 0.0, 1.0) : 0.0;
            if (QLineF(a + t * ab, scenePos).length() <= r) return SegmentDrag{w.id, -1, pts, i, scenePos, false, pts};
        }
    }
    // NET-07: the inner segments of a drain line move the same way (the nearest one: they can be short).
    std::optional<SegmentDrag> best;
    double bestDistance = r;
    for (CableMark* m : m_cableMarks) {
        const std::vector<QPointF>& pts = m->drain();
        for (int i = 1; i + 2 < static_cast<int>(pts.size()); ++i) {
            const QPointF a = pts[static_cast<std::size_t>(i)], b = pts[static_cast<std::size_t>(i) + 1];
            const QPointF ab = b - a;
            const double len2 = QPointF::dotProduct(ab, ab);
            const double t = len2 > 0 ? std::clamp(QPointF::dotProduct(scenePos - a, ab) / len2, 0.0, 1.0) : 0.0;
            const double d = QLineF(a + t * ab, scenePos).length();
            if (d <= bestDistance) {
                bestDistance = d;
                best = SegmentDrag{m->cable().id, m->end(), pts, i, scenePos, false, pts};
            }
        }
    }
    return best;
}

std::vector<QPointF> NetlistScene::drainPolyline(const core::Id& cable, int end) const {
    const CableMark* m = cableMark(cable, end);
    return m ? m->drain() : std::vector<QPointF>{};
}

int NetlistScene::tidyWires() {
    core::HarnessDocument* doc = m_session.current();
    if (!doc) return 0;
    ensureUpToDate();
    struct Run {
        core::Id wire;
        QPointF p1, p2;  // from and to pins
        double lo, hi;   // free x range between the facing pins
        double yl, yr;   // y at the left and right pin
        core::Id a, b;   // end blocks
    };
    std::vector<Run> runs;
    std::map<core::Id, std::vector<core::Point2>> result;  // new bends per wire (empty: automatic)
    for (const core::Wire& w : doc->harness().wires) {
        if (w.from.isOpen() || w.to.isOpen() || !m_wires.contains(qs(w.id)) || referenceWanted(w) || m_coreCable.contains(qs(w.id)))
            continue;
        BlockItem* a = block(w.from.target);
        BlockItem* b = block(w.to.target);
        if (!a || !b || a == b) {
            result[w.id] = {};
            continue;
        }
        const QPointF p1 = portPos(w.from, b->centre()), p2 = portPos(w.to, a->centre());
        const bool r1 = p1.x() >= a->centre().x(), r2 = p2.x() >= b->centre().x();
        const bool facing = r1 != r2 && (r1 ? p2.x() > p1.x() : p2.x() < p1.x());
        const double lo = std::min(p1.x(), p2.x()) + 20, hi = std::max(p1.x(), p2.x()) - 20;
        if (!facing || hi - lo < kGrid || std::abs(p1.y() - p2.y()) < 0.5) {
            result[w.id] = {};  // around a block, no room or straight: automatic
            continue;
        }
        const bool fromLeft = p1.x() < p2.x();
        runs.push_back({w.id, p1, p2, lo, hi, fromLeft ? p1.y() : p2.y(), fromLeft ? p2.y() : p1.y(), w.from.target, w.to.target});
    }
    // Wires whose free ranges overlap share a channel.
    std::sort(runs.begin(), runs.end(), [](const Run& x, const Run& y) { return x.lo < y.lo; });
    std::vector<std::vector<Run>> channels;
    double channelHi = -1e18;
    for (const Run& r : runs) {
        if (channels.empty() || r.lo > channelHi) {
            channels.push_back({});
            channelHi = r.hi;
        } else {
            channelHi = std::max(channelHi, r.hi);
        }
        channels.back().push_back(r);
    }
    for (std::vector<Run>& ch : channels) {
        // Down-going wires first, the lowest left pin leftmost; then up-going ones, the highest left pin leftmost:
        // wires of one direction then do not cross.
        std::stable_sort(ch.begin(), ch.end(), [](const Run& x, const Run& y) {
            const bool dx = x.yr > x.yl, dy = y.yr > y.yl;
            if (dx != dy) return dx;
            return dx ? x.yl > y.yl : x.yl < y.yl;
        });
        double L = -1e18, R = 1e18;
        for (const Run& r : ch) L = std::max(L, r.lo), R = std::min(R, r.hi);
        const bool shared = R - L >= kGrid * static_cast<double>(ch.size());
        double next = shared ? std::ceil(L / kGrid) * kGrid : 0;
        for (std::size_t k = 0; k < ch.size(); ++k) {
            const Run& r = ch[k];
            const double lo = shared ? next : r.lo, hi = shared ? R : r.hi;
            const double y0 = std::min(r.yl, r.yr), y1 = std::max(r.yl, r.yr);
            auto clear = [&](double x) {
                for (BlockItem* blk : m_blocks) {
                    if (blk->id() == r.a || blk->id() == r.b) continue;
                    const QRectF box = blk->sceneBoundingRect().adjusted(-4, -4, 4, 4);
                    if (x >= box.left() && x <= box.right() && y1 >= box.top() && y0 <= box.bottom()) return false;
                }
                return true;
            };
            double x = std::ceil(lo / kGrid) * kGrid;
            while (x <= hi && !clear(x)) x += kGrid;
            if (x > hi) x = shared ? std::min(next, hi) : snap((r.lo + r.hi) / 2);  // no free lane: best effort
            next = x + kGrid;
            result[r.wire] = {{x, r.p1.y()}, {x, r.p2.y()}};
        }
    }
    int changed = 0;
    doc->beginGroup("Tidy wires");
    for (const auto& [id, bends] : result) {
        const core::Wire* w = core::findById(doc->harness().wires, id);
        if (!w || w->diagramPath == bends) continue;
        core::Wire n = *w;
        n.diagramPath = bends;
        if (core::ops::updateWire(*doc, n)) ++changed;
    }
    doc->endGroup();
    emit message(changed ? tr("%n wire(s) laid out again.", nullptr, changed) : tr("The wires are already tidy."));
    return changed;
}

void NetlistScene::routeWire(WireItem* item) {
    const core::Wire& w = item->wire();
    BlockItem* a = w.from.isOpen() ? nullptr : block(w.from.target);
    BlockItem* b = w.to.isOpen() ? nullptr : block(w.to.target);
    QPainterPath path;
    if (const auto it = m_coreCable.constFind(qs(w.id)); it != m_coreCable.constEnd() && a && b) {
        // NET-21: core of a compact cable: from its pin a short way out, then to the fan-out point of that end.
        const Compact& c = m_compact[*it];
        if (const auto f = fan(c)) {
            const bool forward = w.from.target == c.blockA;
            const QPointF ff = forward ? f->a : f->b, ft = forward ? f->b : f->a;
            const double df = forward ? f->dirA : f->dirB, dt = forward ? f->dirB : f->dirA;
            const QPointF p1 = portPos(w.from, b->centre());
            const QPointF p2 = portPos(w.to, a->centre());
            path.moveTo(p1);
            path.lineTo(p1.x() + df * 20, p1.y());
            path.lineTo(ff);
            path.moveTo(ft);
            path.lineTo(p2.x() + dt * 20, p2.y());
            path.lineTo(p2);
            // A flat cable conductor has no label of its own: its name is on the pin row and the cable is one colour,
            // and 40 or 68 labels would cover the fan-out (NET-21, NET-22).
            const core::HarnessDocument* doc = m_session.current();
            const core::Cable* cab = doc ? core::findById(doc->harness().cables, w.cable) : nullptr;
            item->setRoute(path, p1, df < 0, !(cab && cab->kind == core::CableKind::Flat));
            return;
        }
    }
    if (a && b && referenceWanted(w)) {
        // A stub at each pin and a tag naming the other end.
        const QPointF p1 = portPos(w.from, b->centre()), p2 = portPos(w.to, a->centre());
        const double d1 = p1.x() >= a->centre().x() ? 1 : -1, d2 = p2.x() >= b->centre().x() ? 1 : -1;
        const double stub = w.cable.empty() ? 30.0 : 56.0;  // a core leaves room for the cable symbol
        const QPointF s1(p1.x() + d1 * stub, p1.y()), s2(p2.x() + d2 * stub, p2.y());
        path.moveTo(p1);
        path.lineTo(s1);
        path.moveTo(s2);
        path.lineTo(p2);
        item->setRoute(path, p1, d1 < 0, false);
        core::HarnessDocument* doc = m_session.current();
        const QColor colour = wireColors(qs(w.color), kMuted).base;
        for (int end : {0, 1}) {
            const QString key = qs(w.id) + (end == 0 ? "/0" : "/1");
            RefTag* tag = m_refTags.value(key, nullptr);
            if (!tag) {
                tag = new RefTag(w.id, end);
                addItem(tag);
                m_refTags.insert(key, tag);
            }
            const core::Endpoint& other = end == 0 ? w.to : w.from;
            const QString where = doc ? qs(core::endpointText(doc->harness(), other)) : QString();
            const QString text = QString::fromUtf8("▸ ") + where + "  " + qs(w.name);
            tag->set(text, end == 0 ? s1 : s2, (end == 0 ? d1 : d2) < 0, end == 0 ? p2 : p1, colour);
        }
        return;
    }
    if (a && b && !w.diagramPath.empty()) {
        // NET-01 manual bends: the pins join the first and last bend orthogonally.
        const QPointF first(w.diagramPath.front().x, w.diagramPath.front().y);
        const QPointF last(w.diagramPath.back().x, w.diagramPath.back().y);
        const QPointF p1 = portPos(w.from, first), p2 = portPos(w.to, last);
        std::vector<QPointF> pts{p1, {first.x(), p1.y()}};
        for (const core::Point2& pt : w.diagramPath) pts.emplace_back(pt.x, pt.y);
        pts.emplace_back(last.x(), p2.y());
        pts.push_back(p2);
        if (labelAtTo(w)) item->setRoute(polylinePath(tidyPolyline(pts)), p2, p2.x() < b->centre().x());
        else item->setRoute(polylinePath(tidyPolyline(pts)), p1, p1.x() < a->centre().x());  // also repairs bad bends in a file
        return;
    }
    if (a && b) {
        const QPointF p1 = portPos(w.from, b->centre());
        const QPointF p2 = portPos(w.to, a->centre());
        const double laneOffset = (item->lane() % 9 - 4) * 3.0;
        path.moveTo(p1);
        const bool p1Right = p1.x() >= a->centre().x();
        const bool p2Right = p2.x() >= b->centre().x();
        double midX;
        if (const auto trunk = m_trunkX.constFind(qs(w.id)); trunk != m_trunkX.constEnd()) {
            midX = *trunk;  // shared with the other wires of a splice, terminal or pin
        } else if (p1Right != p2Right) {
            midX = (p1.x() + p2.x()) / 2 + laneOffset;
        } else {  // both leave on the same side: go around, clear of the wire names written beside the pins
            midX = (p1Right ? std::max(p1.x(), p2.x()) + kAroundClear : std::min(p1.x(), p2.x()) - kAroundClear) + laneOffset;
        }
        path.lineTo(midX, p1.y());
        path.lineTo(midX, p2.y());
        path.lineTo(p2);
        // The name beside a connector pin rather than at a splice or terminal, where the wires that leave it would
        // write their names over each other.
        if (labelAtTo(w)) item->setRoute(path, p2, !p2Right);
        else item->setRoute(path, p1, !p1Right);
    } else if (a || b) {  // open end: a short stub with an open circle
        const core::Endpoint& e = a ? w.from : w.to;
        BlockItem* blk = a ? a : b;
        const QPointF p = portPos(e, blk->centre() + QPointF(1000, 0));
        path.moveTo(p);
        path.lineTo(p + QPointF(40, 0));
        path.addEllipse(p + QPointF(44, 0), 4, 4);
        item->setRoute(path, p, false);
    }
}

void NetlistScene::computeTrunks() {
    // Wires routed automatically that meet at one end (a splice, a terminal, a component pin, a double-crimped
    // cavity) would each turn at their own lane and run side by side for a while, drawing small loops. They share
    // one vertical leg instead, taken from the lane of one of them, where it suits all of them: the wires then
    // branch from a single line, as in a schematic, and the junction dots mark the branches.
    m_trunkX.clear();
    struct Leg {
        QString wire;
        QPointF own, other;  // the shared end and the far end
        bool ownRight, otherRight;
        double natural;  // the vertical leg the wire would take alone
    };
    std::vector<WireItem*> items(m_wires.cbegin(), m_wires.cend());
    std::sort(items.begin(), items.end(), [](WireItem* x, WireItem* y) { return x->lane() < y->lane(); });
    std::map<QString, std::vector<Leg>> groups;
    for (WireItem* item : items) {
        const core::Wire& w = item->wire();
        if (w.from.isOpen() || w.to.isOpen() || !w.diagramPath.empty() || m_coreCable.contains(qs(w.id)) || referenceWanted(w))
            continue;
        BlockItem* a = block(w.from.target);
        BlockItem* b = block(w.to.target);
        if (!a || !b || a == b) continue;
        const QPointF p1 = portPos(w.from, b->centre()), p2 = portPos(w.to, a->centre());
        const bool r1 = p1.x() >= a->centre().x(), r2 = p2.x() >= b->centre().x();
        const double laneOffset = (item->lane() % 9 - 4) * 3.0;
        const double natural = r1 != r2 ? (p1.x() + p2.x()) / 2 + laneOffset
                                        : (r1 ? std::max(p1.x(), p2.x()) + kAroundClear : std::min(p1.x(), p2.x()) - kAroundClear) + laneOffset;
        groups[qs(w.from.target) + '/' + qs(w.from.cavity)].push_back({qs(w.id), p1, p2, r1, r2, natural});
        groups[qs(w.to.target) + '/' + qs(w.to.cavity)].push_back({qs(w.id), p2, p1, r2, r1, natural});
    }
    // Can this leg turn at x? Between its pins when they face each other, beyond both when it goes around.
    auto fits = [](const Leg& l, double x) {
        const double lo = std::min(l.own.x(), l.other.x()), hi = std::max(l.own.x(), l.other.x());
        if (l.ownRight != l.otherRight) return x >= lo + 12 && x <= hi - 12;
        const double clear = kAroundClear - 16;  // the lane spread
        return l.ownRight ? x >= hi + clear : x <= lo - clear;
    };
    // The biggest groups first: a wire between two splices follows the busier one.
    std::vector<std::vector<Leg>*> order;
    for (auto& [key, legs] : groups)
        if (legs.size() >= 2) order.push_back(&legs);
    std::stable_sort(order.begin(), order.end(), [](auto* x, auto* y) { return x->size() > y->size(); });
    for (std::vector<Leg>* group : order) {
        std::vector<const Leg*> free;
        for (const Leg& l : *group)
            if (!m_trunkX.contains(l.wire)) free.push_back(&l);
        if (free.size() < 2) continue;
        // The lane that suits the most wires; on a tie the one nearest the shared end.
        std::optional<double> best;
        std::size_t bestCount = 0;
        for (const Leg* c : free) {
            const std::size_t count =
                static_cast<std::size_t>(std::count_if(free.begin(), free.end(), [&](const Leg* l) { return fits(*l, c->natural); }));
            const double dist = std::abs(c->natural - c->own.x());
            if (count > bestCount || (count == bestCount && best && dist < std::abs(*best - c->own.x()))) {
                best = c->natural;
                bestCount = count;
            }
        }
        if (!best || bestCount < 2) continue;
        for (const Leg* l : free)
            if (fits(*l, *best)) m_trunkX.insert(l->wire, *best);
    }
}

void NetlistScene::blockMoved(BlockItem* moved) {
    if (m_rebuilding) return;
    const QHash<QString, double> before = m_trunkX;
    computeTrunks();
    for (WireItem* w : std::as_const(m_wires)) {
        const QString id = qs(w->wire().id);
        if (w->wire().from.target == moved->id() || w->wire().to.target == moved->id() || before.value(id, 1e300) != m_trunkX.value(id, 1e300))
            routeWire(w);
    }
    for (CableJacket* j : std::as_const(m_jackets)) routeJacket(j);
    positionCableMarks();
    positionPairBadges();
    updateJunctions();
    if (m_picked) showPickedPins();
}

void NetlistScene::addPairBadges(const core::Harness& h) {
    for (const checks::PairSuggestion& s : checks::differentialPairs(h)) {
        const bool rejected = std::any_of(h.waivers.begin(), h.waivers.end(),
                                          [&](const core::Waiver& w) { return w.object == s.positive && w.check == "NET-09"; });
        if (rejected) continue;
        auto* b = new PairBadge(s.positive, s.negative);
        addItem(b);
        m_pairBadges.push_back(b);
    }
    positionPairBadges();
}

void NetlistScene::positionPairBadges() {
    for (PairBadge* b : std::as_const(m_pairBadges)) {
        WireItem* p = m_wires.value(qs(b->positive()), nullptr);
        WireItem* n = m_wires.value(qs(b->negative()), nullptr);
        if (!p || !n || p->path().elementCount() < 2 || n->path().elementCount() < 2) {
            b->hide();
            continue;
        }
        const QPointF a = p->path().elementAt(0), next = p->path().elementAt(1);
        const QPointF c = n->path().elementAt(0);
        const double dir = next.x() >= a.x() ? 1 : -1;
        const double room = std::abs(next.x() - a.x());
        b->setPos(a.x() + dir * std::clamp(room / 2, 24.0, 60.0), (a.y() + c.y()) / 2);
        b->setVisible(!m_printing);
    }
}

void NetlistScene::showPickedPins() {
    for (QGraphicsEllipseItem* e : std::as_const(m_pickedMarks)) delete e;
    m_pickedMarks.clear();
    BlockItem* b = m_picked ? block(m_picked->block) : nullptr;
    if (!b) return;
    for (int row : m_picked->rows) {
        auto* e = addEllipse(QRectF(-5, -5, 10, 10), QPen(kAccent, 1.2), QBrush(kAccent));
        e->setPos(b->port(row, m_picked->right));
        e->setZValue(6);
        e->setAcceptedMouseButtons(Qt::NoButton);
        m_pickedMarks.push_back(e);
    }
}

void NetlistScene::clearPickedPins() {
    m_picked.reset();
    m_multiDrag = false;
    showPickedPins();
}

std::optional<NetlistScene::CableForm> NetlistScene::chooseCableForm(const QString& title, int wires) {
    using K = core::CableKind;
    struct Option {
        QString text;
        CableForm form;
    };
    std::vector<Option> options = {{tr("Single wires"), {K::Multicore, false, -1}},
                                   {tr("Multicore cable"), {K::Multicore, false, 0}},
                                   {tr("Shielded multicore cable"), {K::Multicore, true, 0}}};
    if (wires == 2) {
        options.push_back({tr("Twisted pair"), {K::TwistedPair, false, 0}});
        options.push_back({tr("Shielded twisted pair"), {K::TwistedPair, true, 0}});
    } else if (wires % 2 == 0) {
        options.push_back({tr("%1 twisted pairs").arg(wires / 2), {K::TwistedPair, false, 2}});
        options.push_back({tr("%1 shielded twisted pairs").arg(wires / 2), {K::TwistedPair, true, 2}});
    }
    if (wires == 3) options.push_back({tr("Twisted triple"), {K::TwistedTriple, false, 0}});
    if (wires == 4) options.push_back({tr("Twisted quad"), {K::TwistedQuad, false, 0}});
    QList<QPair<QString, bool>> list;
    for (const Option& o : options) list.push_back({o.text, true});
    const int k = choose(title, list);
    if (k < 0 || k >= static_cast<int>(options.size())) return std::nullopt;
    return options[static_cast<std::size_t>(k)].form;
}

void NetlistScene::groupSelectedWires() {
    core::HarnessDocument* doc = m_session.current();
    if (!doc) return;
    std::vector<core::Id> group;  // in table order
    for (const core::Wire& w : doc->harness().wires)
        if (w.cable.empty() && m_selection.contains(w.id)) group.push_back(w.id);
    if (group.size() < 2) {
        emit message(tr("Select two or more single wires first (Ctrl+click in the table or on the diagram), e.g. the two wires "
                        "of a differential signal."));
        return;
    }
    const auto form = chooseCableForm(tr("Group %n wire(s)", nullptr, static_cast<int>(group.size())), static_cast<int>(group.size()));
    if (!form || form->perCable < 0) return;
    doc->beginGroup("Make cable");
    makeCables(*doc, group, *form);
    doc->endGroup();
}

void NetlistScene::makeCables(core::HarnessDocument& doc, const std::vector<core::Id>& wires, const CableForm& form) {
    if (form.perCable < 0) return;  // single wires
    const std::size_t per = form.perCable == 0 ? wires.size() : static_cast<std::size_t>(form.perCable);
    std::vector<core::Id> made;
    for (std::size_t i = 0; i + per <= wires.size(); i += per) {
        core::Cable c;
        c.kind = form.kind;
        c.shield.present = form.shield;
        const std::vector<core::Id> cores(wires.begin() + static_cast<std::ptrdiff_t>(i), wires.begin() + static_cast<std::ptrdiff_t>(i + per));
        if (auto r = core::ops::groupIntoCable(doc, c, cores)) made.push_back(*r);
        else emit message(qs(r.error().message));
    }
    if (!made.empty()) m_selection.set(std::move(made), nullptr);
}

void NetlistScene::finishMultiWire(const PickedPins& picked, const Pin& from, const Pin& target) {
    core::HarnessDocument* doc = m_session.current();
    BlockItem* src = block(picked.block);
    BlockItem* dst = target.endpoint.kind == core::Endpoint::Kind::Cavity ? block(target.endpoint.target) : nullptr;
    if (!doc || !src) return;
    const int n = static_cast<int>(picked.rows.size());
    if (!dst) {
        emit message(tr("Release the %n wire(s) on a connector cavity.", nullptr, n));
        return;
    }
    // Source i goes to the usable cavity at the same offset from the target as the pressed pin has in the group.
    const int pressed = src->rowOf(qs(from.endpoint.cavity));
    const auto at = std::find(picked.rows.begin(), picked.rows.end(), pressed);
    const int k = at == picked.rows.end() ? 0 : static_cast<int>(at - picked.rows.begin());
    std::vector<int> usable;
    for (std::size_t r = 0; r < dst->rows().size(); ++r)
        if (!dst->rows()[r].unusable) usable.push_back(static_cast<int>(r));
    const int targetRow = dst->rowOf(qs(target.endpoint.cavity));
    const auto t = std::find(usable.begin(), usable.end(), targetRow);
    const int first = t == usable.end() ? -1 : static_cast<int>(t - usable.begin()) - k;
    if (first < 0 || first + n > static_cast<int>(usable.size())) {
        const core::Connector* dc = core::findById(doc->harness().connectors, dst->id());
        emit message(tr("%1 has not enough cavities there for %n wire(s).", nullptr, n).arg(dc ? qs(dc->refdes) : QString()));
        return;
    }
    std::vector<std::pair<core::Endpoint, core::Endpoint>> ends;
    for (int i = 0; i < n; ++i) {
        const core::Endpoint a = src->endpoint({picked.rows[static_cast<std::size_t>(i)], picked.right});
        const core::Endpoint b = dst->endpoint({usable[static_cast<std::size_t>(first + i)], false});
        if (a == b) {
            emit message(tr("A wire would start and end on the same pin."));
            return;
        }
        ends.push_back({a, b});
    }
    const core::Harness& h = doc->harness();
    auto range = [&](const core::Endpoint& a, const core::Endpoint& b) {
        const QString x = qs(core::endpointText(h, a)), y = qs(b.cavity);
        return a == b ? x : x + QString::fromUtf8("–") + y;
    };
    const QString title = tr("%n wire(s) · %1 → %2", nullptr, n).arg(range(ends.front().first, ends.back().first), range(ends.front().second, ends.back().second));
    const auto form = chooseCableForm(title, n);
    if (!form) {
        emit message(tr("Wires cancelled."));
        return;
    }
    doc->beginGroup("Add wires");
    std::vector<core::Id> ids;
    for (const auto& [a, b] : ends) {
        core::Wire w;
        w.from = a;
        w.to = b;
        ids.push_back(core::ops::addWire(*doc, w));
    }
    makeCables(*doc, ids, *form);
    doc->endGroup();
    if (form->perCable < 0) m_selection.set(ids, nullptr);
    emit message(tr("%n wire(s) added: %1.", nullptr, n).arg(title.section(QStringLiteral(" · "), 1)));
}

std::optional<QPointF> NetlistScene::pairBadgePos(const core::Id& positiveWire) const {
    for (PairBadge* b : m_pairBadges)
        if (b->positive() == positiveWire && b->isVisible()) return b->pos();
    return std::nullopt;
}

void NetlistScene::pairBadgeClicked(PairBadge* badge) {
    core::HarnessDocument* doc = m_session.current();
    if (!doc) return;
    const core::Harness& h = doc->harness();
    const core::Wire* p = core::findById(h.wires, badge->positive());
    const core::Wire* n = core::findById(h.wires, badge->negative());
    if (!p || !n) return;
    const QString pn = qs(p->name), nn = qs(n->name);
    const core::Id pid = p->id, nid = n->id;
    const int k = choose(tr("%1 (%2) and %3 (%4)").arg(pn, qs(p->signal), nn, qs(n->signal)),
                         {{tr("Twist as a pair"), true}, {tr("Twist as a shielded pair"), true}, {tr("Not a pair"), true}});
    if (k == 0 || k == 1) {
        core::Cable c;
        c.kind = core::CableKind::TwistedPair;
        c.shield.present = k == 1;
        auto r = core::ops::groupIntoCable(*doc, c, {pid, nid});
        if (!r) {
            emit message(qs(r.error().message));
            return;
        }
        m_selection.set({*r}, nullptr);
        emit message(tr("%1 and %2 twisted as a pair.").arg(pn, nn));
    } else if (k == 2) {  // the rejection stays as a waiver of NET-09 on the positive wire
        QString author = qs(h.info.author);
        if (author.isEmpty()) author = qEnvironmentVariable("USERNAME", qEnvironmentVariable("USER"));
        auto r = core::ops::addWaiver(*doc, pid, "NET-09", "not a differential pair", author.toStdString(),
                                      QDate::currentDate().toString(Qt::ISODate).toStdString());
        if (!r) emit message(qs(r.error().message));
        else emit message(tr("%1 and %2 stay single wires; the waiver is in the Problems list.").arg(pn, nn));
    }
}

void NetlistScene::addCableMarks(const core::Harness& h) {
    m_cableMarks.clear();
    for (const core::Cable& c : h.cables) {
        std::vector<core::Id> cores = allCores(h, c);  // with the cores of the cables inside it (NET-06)
        if (cores.size() < 2 && !c.shield.present && c.in.empty()) continue;
        const int depth = innerDepth(h, c);
        for (int end : {0, 1}) {
            auto* m = new CableMark(c, end);
            m->setNesting(cores, depth, m_absorbed.contains(qs(c.id)));
            addItem(m);
            m_cableMarks.push_back(m);
        }
    }
    positionCableMarks();
}

void NetlistScene::updateJunctions() {
    if (!m_junctions) return;
    // Wires joined at one end (the same splice, terminal, component pin or connector cavity) form a group; the dots
    // go where the group's lines branch.
    QHash<QString, std::vector<WireItem*>> groups;
    for (WireItem* w : std::as_const(m_wires))
        for (const core::Endpoint* e : {&w->wire().from, &w->wire().to})
            if (!e->isOpen()) groups[qs(e->target) + '/' + qs(e->cavity)].push_back(w);
    std::vector<std::pair<QPointF, QColor>> dots;
    for (const std::vector<WireItem*>& group : std::as_const(groups)) {
        if (group.size() < 2) continue;
        std::vector<std::vector<QPointF>> lines;
        std::optional<QColor> colour;
        bool mixed = false;
        for (WireItem* w : group) {
            const QPainterPath& path = w->path();
            std::vector<std::vector<QPointF>> own;
            bool curved = false;
            for (int i = 0; i < path.elementCount(); ++i) {
                const QPainterPath::Element el = path.elementAt(i);
                if (el.isMoveTo()) own.emplace_back();
                else if (!el.isLineTo()) curved = true;  // the open-end circle: not a joined wire
                if (!own.empty()) own.back().emplace_back(el.x, el.y);
            }
            if (curved) continue;
            lines.insert(lines.end(), own.begin(), own.end());
            const QColor c = wireColors(qs(w->wire().color), kMuted).base;
            if (colour && *colour != c) mixed = true;
            colour = c;
        }
        const QColor ink = mixed || !colour ? QColor(0x2b, 0x30, 0x38) : *colour;
        for (const QPointF& pt : junctionPoints(lines)) {
            if (std::any_of(dots.begin(), dots.end(), [&](const auto& d) { return QLineF(d.first, pt).length() < 0.05; })) continue;
            dots.emplace_back(pt, ink);
        }
    }
    m_junctions->setDots(std::move(dots));
}

std::vector<QPointF> NetlistScene::junctionDots() const {
    std::vector<QPointF> out;
    if (m_junctions)
        for (const auto& d : m_junctions->dots()) out.push_back(d.first);
    return out;
}

void NetlistScene::positionCableMarks() {
    for (CableMark* m : std::as_const(m_cableMarks)) {
        if (m->absorbed()) {  // drawn as part of a compact outer cable
            m->setGeometry({});
            continue;
        }
        const double pad = 5.0 * m->depth();  // around the symbols of the cables inside it
        // A compact cable (NET-21): the symbol sits on the fan-out point of that end.
        if (const auto it = m_compact.constFind(qs(m->cable().id)); it != m_compact.constEnd()) {
            if (const auto f = fan(*it)) {
                const QPointF at = m->end() == 0 ? f->a : f->b;
                m->setGeometry(QRectF(at.x() - 7, at.y() - 9, 14, 18).adjusted(-pad, -pad, pad, pad));
                m->setDrain(drainRoute(*m));
            } else {
                m->setGeometry({});
            }
            continue;
        }
        // Pin point and direction of each core's route at this end. A core drawn between two pins starts at its
        // "from" pin and ends at its "to" pin; a core with one open end is a stub from the pin it has.
        double minY = 1e18, maxY = -1e18, x = 0, dir = 1, room = 1e18;
        int n = 0;
        for (const core::Id& core : m->cores()) {
            WireItem* w = m_wires.value(qs(core), nullptr);
            if (!w || w->path().elementCount() < 2) continue;
            const core::Wire& wire = w->wire();
            const QPainterPath& path = w->path();
            QPointF pin, next;
            if (!wire.from.isOpen() && !wire.to.isOpen()) {  // QPainterPath drops repeated points: 2 to 4 elements
                const int last = path.elementCount() - 1;
                pin = m->end() == 0 ? path.elementAt(0) : path.elementAt(last);
                next = m->end() == 0 ? path.elementAt(1) : path.elementAt(last - 1);
            } else {
                if (wire.from.isOpen() != (m->end() == 1)) continue;  // the stub is at the other end
                pin = path.elementAt(0);
                next = path.elementAt(1);
            }
            if (n == 0) {
                x = pin.x();
                dir = next.x() >= pin.x() ? 1 : -1;
            }
            room = std::min(room, std::abs(next.x() - pin.x()));
            minY = std::min(minY, pin.y());
            maxY = std::max(maxY, pin.y());
            ++n;
        }
        if (n == 0) {
            m->setGeometry({});
            continue;
        }
        // Beyond the wire names at the pins, closer when the first leg is short so the two ends do not meet.
        const double cx = x + dir * std::clamp(room - 16, 14.0, kCableMarkOut);
        m->setGeometry(QRectF(cx - 7, minY - 8, 14, maxY - minY + 16).adjusted(-pad, -pad, pad, pad), dir < 0);
        m->setDrain(drainRoute(*m));
    }
}

// NET-07: the drain line of a pigtail shield end, from the termination mark to its pin. It enters the pin
// horizontally from a stub outside the block, so it never runs along the pins of a connector. With manual bends
// (ShieldEnd::diagramPath) it leaves the mark vertically to the first bend and joins the pin from the last one;
// otherwise it drops a little below the mark, crosses (below any block in the way) to the stub and goes along it
// to the pin row.
std::vector<QPointF> NetlistScene::drainRoute(const CableMark& m) const {
    const core::ShieldEnd& se = m.shieldEnd();
    if (!m.hasTermination() || se.termination != core::ShieldTermination::Pigtail || se.to.isOpen()) return {};
    BlockItem* target = block(se.to.target);
    if (!target) return {};
    const QPointF t = m.terminationPos();
    const QPointF p = portPos(se.to, t);
    std::vector<QPointF> pts{t};
    if (!se.diagramPath.empty()) {
        const QPointF first(se.diagramPath.front().x, se.diagramPath.front().y);
        const QPointF last(se.diagramPath.back().x, se.diagramPath.back().y);
        pts.emplace_back(t.x(), first.y());
        for (const core::Point2& b : se.diagramPath) pts.emplace_back(b.x, b.y);
        pts.emplace_back(last.x(), p.y());
    } else if (const double side = p.x() >= target->centre().x() ? 1 : -1;
               (t.x() - p.x()) * side > 0 && p.y() > t.y() + 8 && std::none_of(m_blocks.begin(), m_blocks.end(), [&](BlockItem* blk) {
                   const QRectF box = blk->sceneBoundingRect().adjusted(-2, -2, 2, 2);
                   return p.y() >= box.top() && p.y() <= box.bottom() && std::max(t.x(), p.x()) >= box.left() &&
                          std::min(t.x(), p.x()) <= box.right() && !box.contains(p);
               })) {
        // The termination is out on the pin's side: down (or up) to the row of the drain pin, then along that row,
        // which has no other wire nor wire name, instead of across the names written between the rows. A short step
        // towards the pin first leaves an inner leg to drag (NET-07).
        const double xm = t.x() - side * 8;
        pts.emplace_back(t.x(), t.y() + 4);
        pts.emplace_back(xm, t.y() + 4);
        pts.emplace_back(xm, p.y());
    } else {
        const double sx = snap(p.x() + side * 20);
        double y = snap(t.y() + 8);
        const double x0 = std::min(t.x(), sx), x1 = std::max(t.x(), sx);
        for (int pass = 0; pass < 32; ++pass) {  // the crossing goes below the blocks it would cut through
            bool moved = false;
            for (BlockItem* blk : m_blocks) {
                const QRectF box = blk->sceneBoundingRect().adjusted(-4, -4, 4, 4);
                if (y >= box.top() && y <= box.bottom() && x1 >= box.left() && x0 <= box.right()) {
                    y = snap(box.bottom() + 8);
                    moved = true;
                }
            }
            if (!moved) break;
        }
        pts.emplace_back(t.x(), y);
        pts.emplace_back(sx, y);
        pts.emplace_back(sx, p.y());
    }
    pts.push_back(p);
    return tidyPolyline(pts);
}

CableMark* NetlistScene::cableMark(const core::Id& cable, int end) const {
    for (CableMark* m : m_cableMarks)
        if (m->cable().id == cable && m->end() == end) return m;
    return nullptr;
}

std::optional<QPointF> NetlistScene::shieldMarkPos(const core::Id& cable, int end) const {
    for (CableMark* m : m_cableMarks)
        if (m->cable().id == cable && m->end() == end && m->hasTermination()) return m->terminationPos();
    return std::nullopt;
}

CableMark* NetlistScene::shieldMarkAt(QPointF scenePos) const {
    for (CableMark* m : m_cableMarks)
        if (m->hasTermination() && m->terminationZone().contains(scenePos)) return m;
    return nullptr;
}

void NetlistScene::setShieldEnd(const core::Id& cableId, int end, const core::ShieldEnd& value) {
    core::HarnessDocument* doc = m_session.current();
    const core::Cable* c = doc ? core::findById(doc->harness().cables, cableId) : nullptr;
    if (!c) return;
    core::Cable changed = *c;
    (end == 0 ? changed.shield.a : changed.shield.b) = value;
    if (changed == *c) return;
    if (auto r = core::ops::updateCable(*doc, changed); !r) emit message(qs(r.error().message));
}

void NetlistScene::editShieldEnd(const core::Id& cableId, int end) {
    core::HarnessDocument* doc = m_session.current();
    const core::Cable* c = doc ? core::findById(doc->harness().cables, cableId) : nullptr;
    if (!c || !c->shield.present) return;
    const core::ShieldEnd current = end == 0 ? c->shield.a : c->shield.b;
    const QString name = qs(c->name);
    const QString side = end == 0 ? tr("end A") : tr("end B");
    auto item = [&](core::ShieldTermination t, const QString& text) {
        return QPair<QString, bool>((current.termination == t ? QString::fromUtf8("● ") : QStringLiteral("    ")) + text, true);
    };
    QList<QPair<QString, bool>> options{item(core::ShieldTermination::Floating, tr("Floating (insulated)")),
                                        item(core::ShieldTermination::Pigtail, tr("Drain wire to a pin...")),
                                        item(core::ShieldTermination::SolderSleeve, tr("Solder sleeve")),
                                        item(core::ShieldTermination::Band, tr("Band to the backshell (360°)"))};
    const bool routed = current.termination == core::ShieldTermination::Pigtail && !current.diagramPath.empty();
    if (routed) options.push_back({QStringLiteral("    ") + tr("Automatic Route of the Drain Wire"), true});
    const int k = choose(tr("Shield of %1, %2").arg(name, side), options);
    static constexpr core::ShieldTermination kOrder[] = {core::ShieldTermination::Floating, core::ShieldTermination::Pigtail,
                                                         core::ShieldTermination::SolderSleeve, core::ShieldTermination::Band};
    if (routed && k == 4) {  // forget the manual bends
        core::ShieldEnd se = current;
        se.diagramPath.clear();
        setShieldEnd(cableId, end, se);
        return;
    }
    if (k < 0 || k > 3) return;
    if (kOrder[k] == core::ShieldTermination::Pigtail) {  // pick the pin next
        for (CableMark* m : std::as_const(m_cableMarks))
            if (m->cable().id == cableId && m->end() == end) {
                startWire(Pin{core::Endpoint::open(), m->terminationPos(), false}, false, QCursor::pos());
                m_drainFor = DrainEnd{cableId, end};  // startWire() cancels a previous one
                m_wireMode = WireMode::Clicking;
                emit message(tr("Click the pin for the drain wire of %1 (%2); Esc cancels.").arg(name, side));
                return;
            }
        return;
    }
    setShieldEnd(cableId, end, core::ShieldEnd{kOrder[k], core::Endpoint::open()});
}

std::optional<QPointF> NetlistScene::blockPosition(const core::Id& id) const {
    if (BlockItem* b = block(id)) return b->scenePos();
    return std::nullopt;
}

std::optional<QRectF> NetlistScene::blockRect(const core::Id& id) const {
    if (BlockItem* b = block(id)) return b->sceneBoundingRect();
    return std::nullopt;
}

core::Point2 NetlistScene::placeNear(QPointF hint) const {
    QPointF p(snap(hint.x()), snap(hint.y()));
    // Step down until the spot does not overlap an existing block.
    for (int i = 0; i < 200; ++i) {
        const QRectF want(p, QSizeF(kBlockWidth, 120));
        bool clash = false;
        for (BlockItem* b : m_blocks)
            if (b->sceneBoundingRect().adjusted(-20, -20, 20, 20).intersects(want)) {
                clash = true;
                break;
            }
        if (!clash) break;
        p.ry() += 40;
    }
    return {p.x(), p.y()};
}

std::optional<core::Endpoint> NetlistScene::endpointAt(QPointF scenePos) const {
    for (QGraphicsItem* it : items(scenePos)) {
        auto* b = dynamic_cast<BlockItem*>(it);
        if (!b) continue;
        switch (b->kind()) {
            case BlockItem::Kind::Connector: {
                const int r = b->rowAt(b->mapFromScene(scenePos));
                if (r < 0) return std::nullopt;
                return core::Endpoint::atCavity(b->id(), b->rows()[static_cast<std::size_t>(r)].cavity.toStdString());
            }
            case BlockItem::Kind::Splice: return core::Endpoint::atSplice(b->id());
            case BlockItem::Kind::Terminal: return core::Endpoint::atTerminal(b->id());
            case BlockItem::Kind::Component:
                return core::Endpoint::atComponent(b->id(), b->pin(b->mapFromScene(scenePos).x() < 40 ? 0 : 1).toStdString());
        }
    }
    return std::nullopt;
}

void NetlistScene::setPrintMode(bool on) {
    m_printing = on;
    const bool was = m_rebuilding;
    m_rebuilding = true;  // selection changes are not user actions
    if (on) {
        for (QGraphicsItem* it : items()) it->setData(0, it->isSelected());
        for (QGraphicsItem* it : items()) it->setSelected(false);
    } else {
        for (QGraphicsItem* it : items()) it->setSelected(it->data(0).toBool());
    }
    for (PairBadge* b : std::as_const(m_pairBadges)) b->setVisible(!on);  // a suggestion, not part of the drawing
    if (!on) positionPairBadges();
    for (QGraphicsEllipseItem* e : std::as_const(m_pickedMarks)) e->setVisible(!on);
    m_rebuilding = was;
}

void NetlistScene::drawBackground(QPainter* painter, const QRectF& rect) {
    if (m_printing) return;  // transparent: the sheet is white
    painter->fillRect(rect, QColor(0xfb, 0xfc, 0xfd));
    const double step = kGrid * 2;
    const double left = std::floor(rect.left() / step) * step;
    const double top = std::floor(rect.top() / step) * step;
    if (rect.width() / step > 400) return;  // zoomed far out: no grid
    painter->setPen(QPen(QColor(0xe6, 0xe9, 0xee), 0));
    for (double x = left; x < rect.right(); x += step) painter->drawLine(QPointF(x, rect.top()), QPointF(x, rect.bottom()));
    for (double y = top; y < rect.bottom(); y += step) painter->drawLine(QPointF(rect.left(), y), QPointF(rect.right(), y));
}

// ---- wire drawing (NET-02) -----------------------------------------------------------------------------------

double NetlistScene::snapRadius() const {
    double scale = 1.0;
    if (!views().isEmpty()) scale = std::max(0.05, views().first()->transform().m11());
    return kSnapPixels / scale;
}

std::vector<NetlistScene::Pin> NetlistScene::pins() const {
    std::vector<Pin> out;
    for (BlockItem* b : m_blocks)
        for (const auto& [ref, e] : b->allPins()) out.push_back({e, b->mapToScene(b->pinLocal(ref)), b->pinWired(ref)});
    return out;
}

std::optional<NetlistScene::Pin> NetlistScene::snapTarget(QPointF scenePos, double radius) const {
    std::optional<Pin> best;
    double bestDistance = radius;
    for (const Pin& p : pins()) {
        const double d = QLineF(p.pos, scenePos).length();
        if (d <= bestDistance) {
            bestDistance = d;
            best = p;
        }
    }
    if (best) return best;
    // Over a block: the row under the mouse (connector) or the nearest pin of the block.
    for (QGraphicsItem* it : items(scenePos)) {
        auto* b = dynamic_cast<BlockItem*>(it);
        if (!b) continue;
        const QPointF local = b->mapFromScene(scenePos);
        if (b->kind() == BlockItem::Kind::Connector) {
            const auto ref = b->pinZone(local);
            if (!ref) return std::nullopt;
            return Pin{b->endpoint(*ref), b->mapToScene(b->pinLocal(*ref)), b->pinWired(*ref)};
        }
        double nearest = 1e18;
        for (const auto& [ref, e] : b->allPins()) {
            const QPointF pos = b->mapToScene(b->pinLocal(ref));
            const double d = QLineF(pos, scenePos).length();
            if (d < nearest) {
                nearest = d;
                best = Pin{e, pos, b->pinWired(ref)};
            }
        }
        return best;
    }
    return std::nullopt;
}

void NetlistScene::startWire(const Pin& from, bool moveEnds, QPointF screenPos) {
    cancelWire();
    m_dragFrom = from;
    m_moveEnds = moveEnds;
    m_pressScreen = screenPos;
    m_wireMode = WireMode::Pending;
    m_preview = addPath(QPainterPath(), QPen(moveEnds ? kSnapColor : kAccent, 1.6, Qt::DashLine));
    m_snapRing = addEllipse(QRectF(-8, -8, 16, 16), QPen(kSnapColor, 1.6),
                            QBrush(QColor(kSnapColor.red(), kSnapColor.green(), kSnapColor.blue(), 60)));
    m_hint = addSimpleText(QString());
    QFont f = m_hint->font();
    f.setPixelSize(11);
    m_hint->setFont(f);
    m_hint->setBrush(kInk);
    for (QGraphicsItem* it : std::initializer_list<QGraphicsItem*>{m_preview, m_snapRing, m_hint}) {
        it->setAcceptedMouseButtons(Qt::NoButton);
        it->setAcceptHoverEvents(false);
    }
    m_preview->setZValue(5);
    m_snapRing->setZValue(6);
    m_hint->setZValue(7);
    m_snapRing->hide();
}

std::optional<NetlistScene::WireDrop> NetlistScene::wireDropAt(QPointF scenePos) const {
    const double r = snapRadius() * 0.4;  // about 8 screen pixels
    std::optional<WireDrop> best;
    double bestDistance = r;
    for (WireItem* w : m_wires) {
        if (m_dragFrom && (w->wire().from == m_dragFrom->endpoint || w->wire().to == m_dragFrom->endpoint)) continue;
        const QPainterPath& p = w->path();
        for (int i = 1; i < p.elementCount(); ++i) {
            if (p.elementAt(i).isMoveTo()) continue;  // a gap: a compact core has two pieces (NET-21)
            const QPointF a = p.elementAt(i - 1), b = p.elementAt(i);
            const QPointF ab = b - a;
            const double len2 = QPointF::dotProduct(ab, ab);
            const double t = len2 > 0 ? std::clamp(QPointF::dotProduct(scenePos - a, ab) / len2, 0.0, 1.0) : 0.0;
            const QPointF q = a + t * ab;
            const double d = QLineF(q, scenePos).length();
            if (d <= bestDistance) {
                bestDistance = d;
                best = WireDrop{w->wire().id, q};
            }
        }
    }
    return best;
}

std::optional<QPointF> NetlistScene::wirePoint(const core::Id& wire, double percent) const {
    WireItem* item = m_wires.value(qs(wire), nullptr);
    if (!item || item->path().elementCount() < 2) return std::nullopt;
    return item->path().pointAtPercent(std::clamp(percent, 0.0, 1.0));
}

std::optional<NetlistScene::WireDrop> NetlistScene::dropTarget(QPointF scenePos, std::optional<Pin>& target) const {
    if (m_moveEnds || m_drainFor || m_multiDrag) return std::nullopt;  // a drain or a group goes to a pin
    // A pin within the snap radius wins; then a wire under the mouse; the block under the mouse comes last.
    if (target && QLineF(target->pos, scenePos).length() <= snapRadius()) return std::nullopt;
    auto drop = wireDropAt(scenePos);
    if (drop) target.reset();
    return drop;
}

QPointF NetlistScene::besidePin(const core::Id& wire, const core::Endpoint& pin) const {
    WireItem* item = m_wires.value(qs(wire), nullptr);
    if (!item || item->path().elementCount() < 2) return pinPos(pin, QPointF());
    const QPainterPath& p = item->path();
    const double len = p.length();
    const double along = std::min(40.0, len / 2);
    const bool atStart = item->wire().from == pin;
    return p.pointAtPercent(p.percentAtLength(atStart ? along : len - along));
}

std::optional<core::Id> NetlistScene::spliceAt(core::HarnessDocument& doc, const core::Id& wireId, QPointF pos) {
    const core::Harness& h = doc.harness();
    const core::Wire* w = core::findById(h.wires, wireId);
    if (!w) return std::nullopt;
    // A core stays a core over the longer piece; the piece towards the nearer end leaves the cable (decision 7).
    bool keepFromSide = true;
    if (!w->cable.empty()) {
        const double toFrom = QLineF(pos, portPos(w->from, pos)).length();
        const double toTo = QLineF(pos, portPos(w->to, pos)).length();
        keepFromSide = toTo < toFrom;
    }
    const auto gauge = w->cable.empty() ? std::nullopt : checks::partAwg(h, *w, m_session.library());
    auto r = core::ops::spliceWire(doc, wireId, core::Point2{snap(pos.x()), snap(pos.y())}, keepFromSide);
    if (!r) {
        emit message(qs(r.error().message));
        return std::nullopt;
    }
    if (gauge) {  // the piece that left the cable keeps the core's gauge until it gets a part
        const core::Id loose = keepFromSide ? r->toPiece : r->fromPiece;
        if (const core::Wire* lw = core::findById(doc.harness().wires, loose)) {
            core::Wire n = *lw;
            n.gauge = *gauge;
            (void)core::ops::updateWire(doc, n);
        }
    }
    return r->splice;
}

int NetlistScene::choose(const QString& title, const QList<QPair<QString, bool>>& options) {
    if (m_chooser) return m_chooser(title, options);
    if (QGuiApplication::platformName() == "offscreen") return -1;  // no modal menu in headless test runs
    QMenu menu(views().isEmpty() ? nullptr : views().first());
    menu.addSection(title);
    QList<QAction*> actions;
    for (const auto& [text, enabled] : options) {
        QAction* a = menu.addAction(text);
        a->setEnabled(enabled);
        actions << a;
    }
    return static_cast<int>(actions.indexOf(menu.exec(QCursor::pos())));
}

void NetlistScene::updateWirePreview(QPointF scenePos, Qt::KeyboardModifiers mods) {
    core::HarnessDocument* doc = m_session.current();
    if (!m_dragFrom || !m_preview || !doc) return;
    auto target = snapTarget(scenePos, snapRadius());
    if (target && target->endpoint == m_dragFrom->endpoint) target.reset();
    const auto drop = dropTarget(scenePos, target);
    const QPointF a = m_dragFrom->pos;
    const QPointF b = target ? target->pos : drop ? drop->pos : scenePos;
    // Orthogonal preview, as the wire will be drawn.
    QPainterPath path(a);
    const double mid = (a.x() + b.x()) / 2;
    path.lineTo(mid, a.y());
    path.lineTo(mid, b.y());
    path.lineTo(b);
    m_preview->setPath(path);
    const core::Harness& h = doc->harness();
    QString text = m_drainFor ? tr("%1 shield").arg(qs(drainCableName(h))) : qs(core::endpointText(h, m_dragFrom->endpoint));
    text += QString::fromUtf8(" → ");
    if (target) {
        m_snapRing->setPos(target->pos);
        m_snapRing->show();
        text += qs(core::endpointText(h, target->endpoint));
        if (target->wired && !m_moveEnds) text += tr("  (already wired)");
    } else if (drop) {
        m_snapRing->setPos(drop->pos);
        m_snapRing->show();
        const core::Wire* w = core::findById(h.wires, drop->wire);
        const QString name = w ? qs(w->name) : QString();
        text += (mods & Qt::ShiftModifier) ? tr("%1: no splice (Shift)").arg(name) : tr("new splice on %1  (Shift: none)").arg(name);
    } else {
        m_snapRing->hide();
        text += QString::fromUtf8("…");
    }
    if (m_moveEnds) text = tr("Move wire ends: %1").arg(text);
    if (m_multiDrag) text = tr("%n wire(s) from %1", nullptr, pickedPinCount()).arg(text);
    m_hint->setText(text);
    m_hint->setPos(b + QPointF(12, 8));
}

std::string NetlistScene::drainCableName(const core::Harness& h) const {
    const core::Cable* c = m_drainFor ? core::findById(h.cables, m_drainFor->cable) : nullptr;
    return c ? c->name : std::string();
}

void NetlistScene::cancelWire() {
    m_wireMode = WireMode::None;
    m_dragFrom.reset();
    m_drainFor.reset();
    m_multiDrag = false;
    delete m_preview;
    delete m_snapRing;
    delete m_hint;
    m_preview = nullptr;
    m_snapRing = nullptr;
    m_hint = nullptr;
}

void NetlistScene::finishWire(QPointF scenePos, Qt::KeyboardModifiers mods) {
    if (!m_dragFrom) return;
    const Pin from = *m_dragFrom;
    const bool move = m_moveEnds;
    const auto drain = m_drainFor;
    auto target = snapTarget(scenePos, snapRadius());
    if (target && target->endpoint == from.endpoint) target.reset();
    auto drop = dropTarget(scenePos, target);
    if (drop && (mods & Qt::ShiftModifier)) drop.reset();  // Shift over a wire: no splice, and no connection
    const bool multi = m_multiDrag;
    const auto picked = m_picked;
    cancelWire();
    core::HarnessDocument* doc = m_session.current();
    if (!doc) return;
    if (multi && picked) {  // NET-02: the picked pins to consecutive cavities from the target
        clearPickedPins();
        if (!target) emit message(tr("Release the %n wire(s) on a connector cavity.", nullptr, static_cast<int>(picked->rows.size())));
        else finishMultiWire(*picked, from, *target);
        return;
    }
    if (drain) {  // NET-07: the drain wire of a shield end goes to the pin
        if (!target) {
            emit message(tr("Release the drain wire on a pin."));
            return;
        }
        setShieldEnd(drain->cable, drain->end, core::ShieldEnd{core::ShieldTermination::Pigtail, target->endpoint});
        emit message(tr("Drain wire to %1.").arg(qs(core::endpointText(doc->harness(), target->endpoint))));
        return;
    }
    if (drop) {  // NET-06: released on a wire: cut it with a splice and connect to the splice
        const core::Wire* hit = core::findById(doc->harness().wires, drop->wire);
        if (!hit) return;
        const QString name = qs(hit->name);
        const bool core = !hit->cable.empty();
        doc->beginGroup("Splice into " + hit->name);
        const auto splice = spliceAt(*doc, drop->wire, drop->pos);
        core::Id id;
        if (splice) {
            core::Wire w;
            w.from = from.endpoint;
            w.to = core::Endpoint::atSplice(*splice);
            id = core::ops::addWire(*doc, w);
        }
        doc->endGroup();
        if (!splice) return;
        m_selection.set({id}, nullptr);
        const core::Splice* s = core::findById(doc->harness().splices, *splice);
        const QString sp = s ? qs(s->name) : QString();
        emit message(core ? tr("Splice %1 on %2: the core leaves its cable there; check the breakout length.").arg(sp, name)
                          : tr("Splice %1 added on %2.").arg(sp, name));
        return;
    }
    if (!target) {
        emit message(tr("Release the wire on a pin: a cavity, a splice, a terminal or a component pin."));
        return;
    }
    if (move) {
        // Ctrl+drag: every wire end on the pressed pin moves to the target pin, as one undo step.
        std::vector<core::Wire> changed;
        for (core::Wire w : doc->harness().wires) {
            bool hit = false;
            if (w.from == from.endpoint) w.from = target->endpoint, hit = true;
            if (w.to == from.endpoint) w.to = target->endpoint, hit = true;
            if (hit) changed.push_back(std::move(w));
        }
        if (changed.empty()) return;
        std::vector<core::Id> ids;
        doc->beginGroup("Move wire ends");
        for (const core::Wire& w : changed) {
            if (auto r = core::ops::updateWire(*doc, w); !r) emit message(qs(r.error().message));
            ids.push_back(w.id);
        }
        doc->endGroup();
        m_selection.set(std::move(ids), nullptr);
        emit message(tr("%n wire end(s) moved to %1.", nullptr, static_cast<int>(changed.size()))
                         .arg(qs(core::endpointText(doc->harness(), target->endpoint))));
        return;
    }
    // NET-06, CHK-03: a cavity that already has a wire takes another only when its contact allows it (double crimp);
    // otherwise the user gets a splice on the wire that is there.
    const core::Harness& h = doc->harness();
    auto fullCavity = [&](const core::Endpoint& e, core::Id& present) {
        if (e.kind != core::Endpoint::Kind::Cavity) return false;
        int n = 0;
        for (const core::Wire& w : h.wires)
            if (w.from == e || w.to == e) {
                ++n;
                if (present.empty()) present = w.id;
            }
        for (const core::Cable& c : h.cables)
            if (c.shield.present) n += (c.shield.a.to == e) + (c.shield.b.to == e);
        if (n == 0 || present.empty()) return false;
        double maxWires = 1;
        if (const core::Connector* c = core::findById(h.connectors, e.target))
            for (const core::CavityUse& u : c->cavities)
                if (u.cavity == e.cavity && !u.contact.empty())
                    if (auto p = m_session.library().resolve(u.contact)) maxWires = p->attributes.num("max_wires", 1);
        return n + 1 > maxWires;
    };
    struct End {
        core::Endpoint endpoint;
        core::Id present;  // wire to splice into
        QPointF at;
    };
    End ends[2] = {{from.endpoint, {}, {}}, {target->endpoint, {}, {}}};
    for (End& e : ends) {
        if (!fullCavity(e.endpoint, e.present)) {
            e.present.clear();
            continue;
        }
        const core::Wire* w = core::findById(h.wires, e.present);
        const QString where = qs(core::endpointText(h, e.endpoint)), name = w ? qs(w->name) : QString();
        const int c = choose(tr("%1 already has wire %2").arg(where, name),
                             {{tr("Splice on %1 next to %2").arg(name, where), true},
                              {tr("Double crimp in %1 (the contact does not allow it)").arg(where), false},
                              {tr("Cancel"), true}});
        if (c != 0) {
            emit message(tr("Wire cancelled."));
            return;
        }
        e.at = besidePin(e.present, e.endpoint);
    }
    const bool splicing = !ends[0].present.empty() || !ends[1].present.empty();
    if (splicing) doc->beginGroup("Add wire with splice");
    for (End& e : ends)
        if (!e.present.empty()) {
            const auto s = spliceAt(*doc, e.present, e.at);
            if (!s) {
                doc->endGroup();
                return;
            }
            e.endpoint = core::Endpoint::atSplice(*s);
        }
    core::Wire w;
    w.from = ends[0].endpoint;
    w.to = ends[1].endpoint;
    const core::Id id = core::ops::addWire(*doc, w);
    if (splicing) doc->endGroup();
    m_selection.set({id}, nullptr);
}

void NetlistScene::mousePressEvent(QGraphicsSceneMouseEvent* event) {
    m_pressPositions.clear();
    if (m_wireMode == WireMode::Clicking) {  // second click of click-click
        if (event->button() == Qt::LeftButton) {
            finishWire(event->scenePos(), event->modifiers());
        } else {
            cancelWire();
            emit message(tr("Wire cancelled."));
        }
        event->accept();
        return;
    }
    if (event->button() == Qt::LeftButton)
        for (QGraphicsItem* it : items(event->scenePos())) {
            if (auto* badge = dynamic_cast<PairBadge*>(it)) {  // NET-09
                event->accept();
                pairBadgeClicked(badge);
                return;
            }
            if (auto* tag = dynamic_cast<RefTag*>(it)) {  // a reference selects its wire
                if (m_picked) clearPickedPins();
                m_selection.set({tag->wire()}, nullptr);
                event->accept();
                return;
            }
        }
    m_segDrag.reset();
    if (event->button() == Qt::LeftButton && event->modifiers() == Qt::NoModifier) m_segDrag = segmentAt(event->scenePos());
    if (event->button() == Qt::LeftButton && !(event->modifiers() & Qt::AltModifier)) {
        // NET-07: a press on a shield termination mark: a click changes it, a drag draws the drain to a pin.
        if (CableMark* m = shieldMarkAt(event->scenePos())) {
            const DrainEnd d{m->cable().id, m->end()};
            startWire(Pin{core::Endpoint::open(), m->terminationPos(), false}, false, event->screenPos());
            m_drainFor = d;
            updateWirePreview(event->scenePos(), event->modifiers());
            event->accept();
            return;
        }
        // A press on a pin (or the outer half of a cavity row) starts a wire; Ctrl on a wired pin moves its wire
        // ends instead. Alt always moves the block.
        for (QGraphicsItem* it : items(event->scenePos())) {
            auto* b = dynamic_cast<BlockItem*>(it);
            if (!b) continue;
            if (const auto ref = b->pinZone(b->mapFromScene(event->scenePos()))) {
                const Pin from{b->endpoint(*ref), b->mapToScene(b->pinLocal(*ref)), b->pinWired(*ref)};
                const bool ctrl = event->modifiers() & Qt::ControlModifier;
                // Move tool: the press selects and moves the block, except on the pin symbol itself.
                if (!m_wireTool && !ctrl && !b->onPinSymbol(b->mapFromScene(event->scenePos()), *ref)) break;
                // Shift on a connector pin: pick pins for a multi-wire drag.
                if ((event->modifiers() & Qt::ShiftModifier) && !ctrl && b->kind() == BlockItem::Kind::Connector) {
                    clearPickedPins();
                    m_picked = PickedPins{b->id(), ref->right, ref->row, {ref->row}};
                    m_wireMode = WireMode::SelectingPins;
                    showPickedPins();
                    event->accept();
                    return;
                }
                // A press on a picked pin drags the whole group.
                if (m_picked && !ctrl && m_picked->block == b->id() &&
                    std::find(m_picked->rows.begin(), m_picked->rows.end(), ref->row) != m_picked->rows.end()) {
                    startWire(from, false, event->screenPos());
                    m_multiDrag = true;
                    updateWirePreview(event->scenePos(), event->modifiers());
                    event->accept();
                    return;
                }
                if (ctrl && !from.wired) break;  // Ctrl on a free pin: normal selection toggle
                clearPickedPins();
                startWire(from, ctrl, event->screenPos());
                updateWirePreview(event->scenePos(), event->modifiers());
                event->accept();
                return;
            }
            break;
        }
    }
    if (m_picked) clearPickedPins();
    QGraphicsScene::mousePressEvent(event);
    for (QGraphicsItem* it : selectedItems())
        if (auto* b = dynamic_cast<BlockItem*>(it)) m_pressPositions.insert(qs(b->id()), b->pos());
}

void NetlistScene::mouseMoveEvent(QGraphicsSceneMouseEvent* event) {    if (m_wireMode == WireMode::SelectingPins) {  // extend the picked pins to the row under the mouse
        if (BlockItem* b = m_picked ? block(m_picked->block) : nullptr) {
            const QPointF local = b->mapFromScene(event->scenePos());
            const int last = static_cast<int>(b->rows().size()) - 1;
            const int row = std::clamp(static_cast<int>(std::floor((local.y() - kHeader) / kRow)), 0, std::max(0, last));
            m_picked->rows.clear();
            for (int r = std::min(row, m_picked->anchor); r <= std::max(row, m_picked->anchor); ++r)
                if (!b->rows()[static_cast<std::size_t>(r)].unusable) m_picked->rows.push_back(r);
            showPickedPins();
        }
        event->accept();
        return;
    }
    if (m_segDrag && (event->buttons() & Qt::LeftButton) && m_wireMode == WireMode::None) {
        // NET-01: move an inner segment of a wire across, on the grid.
        if (!m_segDrag->active && QLineF(event->scenePos(), m_segDrag->press).length() >= snapRadius() * 0.25) m_segDrag->active = true;
        if (m_segDrag->active) {
            std::vector<QPointF> pts = m_segDrag->points;
            const auto i = static_cast<std::size_t>(m_segDrag->segment);
            const bool vertical = std::abs(pts[i].x() - pts[i + 1].x()) < 0.5;
            if (vertical) {
                const double x = snap(pts[i].x() + event->scenePos().x() - m_segDrag->press.x());
                pts[i].setX(x), pts[i + 1].setX(x);
            } else {
                const double y = snap(pts[i].y() + event->scenePos().y() - m_segDrag->press.y());
                pts[i].setY(y), pts[i + 1].setY(y);
            }
            if (m_segDrag->drainEnd >= 0) {
                if (CableMark* m = cableMark(m_segDrag->wire, m_segDrag->drainEnd)) m->setDrain(tidyPolyline(pts));
            } else if (WireItem* item = m_wires.value(qs(m_segDrag->wire), nullptr)) {
                item->setRoute(polylinePath(tidyPolyline(pts)), pts.front(), pts[1].x() < pts.front().x());
            }
            m_segDrag->current = std::move(pts);
            event->accept();
            return;
        }
    }
    if (m_wireMode != WireMode::None) {
        if (m_wireMode == WireMode::Pending &&
            QLineF(event->screenPos(), m_pressScreen).length() >= QApplication::startDragDistance())
            m_wireMode = WireMode::Dragging;
        updateWirePreview(event->scenePos(), event->modifiers());
        event->accept();
        return;
    }
    QGraphicsScene::mouseMoveEvent(event);
}

void NetlistScene::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Escape && m_picked && m_wireMode == WireMode::None) {
        clearPickedPins();
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_Escape && m_wireTool && m_wireMode == WireMode::None) {  // second Esc: move tool
        setWireTool(false);
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_Escape && m_wireMode != WireMode::None) {
        cancelWire();
        clearPickedPins();
        emit message(tr("Wire cancelled."));
        event->accept();
        return;
    }
    QGraphicsScene::keyPressEvent(event);
}

void NetlistScene::contextMenuEvent(QGraphicsSceneContextMenuEvent* event) {
    for (QGraphicsItem* it : items(event->scenePos())) {
        if (auto* b = dynamic_cast<BlockItem*>(it)) {  // the wires of a block as references or lines
            const core::Id id = b->id();
            const bool on = m_refBlocks.contains(qs(id));
            QMenu menu(event->widget());
            QAction* pinNames = b->kind() == BlockItem::Kind::Connector ? menu.addAction(tr("Pin Names and Directions...")) : nullptr;
            QAction* a = menu.addAction(on ? tr("Wires as Lines") : tr("Wires as References"));
            QAction* chosen = menu.exec(event->screenPos());
            if (chosen && chosen == a) setBlockReferences(id, !on);
            if (chosen && chosen == pinNames) emit pinNamesRequested(id);
            event->accept();
            return;
        }
        if (auto* m = dynamic_cast<CableMark*>(it); m && m->cable().shield.present) {  // NET-07: shield of this end
            m_selection.set({m->cable().id}, nullptr);
            editShieldEnd(m->cable().id, m->end());
            event->accept();
            return;
        }
        auto* item = dynamic_cast<WireItem*>(it);
        if (!item) continue;
        const core::Id id = item->wire().id;
        const QString color = qs(item->wire().color);
        // Several single wires selected, this one among them: they can be grouped into a cable.
        std::vector<core::Id> group;
        if (core::HarnessDocument* doc = m_session.current(); doc && m_selection.contains(id))
            for (const core::Id& s : m_selection.ids())
                if (const core::Wire* w = core::findById(doc->harness().wires, s); w && w->cable.empty()) group.push_back(s);
        if (group.size() < 2 || group.size() != m_selection.ids().size()) {
            group.clear();
            m_selection.set({id}, nullptr);
        }
        QMenu menu(event->widget());
        QAction* colour = menu.addAction(colorIcon(color), tr("Colour..."));
        QAction* cable = group.empty() ? nullptr : menu.addAction(tr("Group %n Wire(s) into a Cable...", nullptr, static_cast<int>(group.size())));
        menu.addSeparator();
        const core::Wire wire = item->wire();
        QAction* automatic = wire.diagramPath.empty() ? nullptr : menu.addAction(tr("Automatic Route"));
        const bool ref = isReference(id);
        QAction* refAction = wire.from.isOpen() || wire.to.isOpen() || m_coreCable.contains(qs(id))
                                 ? nullptr
                                 : menu.addAction(ref ? tr("Show as Line") : tr("Show as Reference"));
        QAction* chosen = menu.exec(event->screenPos());
        if (chosen && chosen == automatic)
            if (core::HarnessDocument* doc = m_session.current()) {
                core::Wire n = wire;
                n.diagramPath.clear();
                if (auto r = core::ops::updateWire(*doc, n); !r) emit message(qs(r.error().message));
            }
        if (chosen && chosen == refAction) setWireReference(id, !ref);
        if (chosen && chosen == cable) {
            if (const auto form = chooseCableForm(tr("Group %n wire(s)", nullptr, static_cast<int>(group.size())), static_cast<int>(group.size()));
                form && form->perCable >= 0)
                if (core::HarnessDocument* doc = m_session.current()) {
                    doc->beginGroup("Make cable");
                    makeCables(*doc, group, *form);
                    doc->endGroup();
                }
        }
        if (chosen == colour) {
            auto* popup = new ColorPopup(event->widget());
            popup->setAttribute(Qt::WA_DeleteOnClose);
            popup->setCode(color);
            connect(popup, &ColorPopup::chosen, this, [this, id](const QString& code) {
                core::HarnessDocument* doc = m_session.current();
                const core::Wire* w = doc ? core::findById(doc->harness().wires, id) : nullptr;
                if (!w || qs(w->color) == code) return;
                core::Wire changed = *w;
                changed.color = code.toStdString();
                if (auto r = core::ops::updateWire(*doc, changed); !r) emit message(qs(r.error().message));
            });
            popup->popup(event->screenPos());
        }
        event->accept();
        return;
    }
    QGraphicsScene::contextMenuEvent(event);
}

void NetlistScene::mouseReleaseEvent(QGraphicsSceneMouseEvent* event) {    if (m_segDrag && m_segDrag->active) {  // NET-01: save the bends, one undo step
        const SegmentDrag d = *m_segDrag;
        m_segDrag.reset();
        m_pressPositions.clear();
        event->accept();
        core::HarnessDocument* doc = m_session.current();
        const std::vector<QPointF> pts = tidyPolyline(d.current);
        if (d.drainEnd >= 0) {  // NET-07: bends of a drain line
            const core::Cable* c = doc ? core::findById(doc->harness().cables, d.wire) : nullptr;
            if (!c || pts.size() < 3) return;
            core::ShieldEnd se = d.drainEnd == 0 ? c->shield.a : c->shield.b;
            se.diagramPath.clear();
            for (std::size_t k = 1; k + 1 < pts.size(); ++k) se.diagramPath.push_back({pts[k].x(), pts[k].y()});
            const QString name = qs(c->name);
            setShieldEnd(d.wire, d.drainEnd, se);  // `c` may be stale afterwards
            emit message(tr("Route of the drain wire of %1 saved; click its shield mark → Automatic Route forgets it.").arg(name));
            return;
        }
        const core::Wire* w = doc ? core::findById(doc->harness().wires, d.wire) : nullptr;
        if (!w || pts.size() < 3) return;
        core::Wire n = *w;
        n.diagramPath.clear();
        for (std::size_t k = 1; k + 1 < pts.size(); ++k) n.diagramPath.push_back({pts[k].x(), pts[k].y()});
        if (n == *w) return;
        if (auto r = core::ops::updateWire(*doc, n); !r) emit message(qs(r.error().message));
        else emit message(tr("Route of %1 saved; right-click → Automatic Route forgets it.").arg(qs(w->name)));
        return;
    }
    m_segDrag.reset();
    if (m_wireMode == WireMode::SelectingPins) {
        m_wireMode = WireMode::None;
        const int n = pickedPinCount();
        if (n < 2) {
            clearPickedPins();
            emit message(tr("Shift+drag over two or more pins of a connector to connect them together."));
        } else {
            emit message(tr("%n pin(s) picked: drag one of them to the first destination pin; Esc cancels.", nullptr, n));
        }
        event->accept();
        return;
    }
    if (m_wireMode == WireMode::Pending && m_drainFor) {  // click on a shield termination: choose another
        const DrainEnd d = *m_drainFor;
        cancelWire();
        event->accept();
        editShieldEnd(d.cable, d.end);
        return;
    }
    if (m_wireMode == WireMode::Pending) {  // click without moving: wait for the second pin
        m_wireMode = WireMode::Clicking;
        emit message(tr("Click the second pin to connect; Esc cancels."));
        event->accept();
        return;
    }
    if (m_wireMode == WireMode::Dragging) {
        finishWire(event->scenePos(), event->modifiers());
        event->accept();
        return;
    }
    QGraphicsScene::mouseReleaseEvent(event);
    // Commit moved blocks as one undo step.
    std::vector<std::pair<core::Id, core::Point2>> moves;
    for (auto it = m_pressPositions.constBegin(); it != m_pressPositions.constEnd(); ++it) {
        BlockItem* b = m_blocks.value(it.key(), nullptr);
        if (b && b->pos() != it.value()) moves.push_back({b->id(), {b->pos().x(), b->pos().y()}});
    }
    m_pressPositions.clear();
    if (!moves.empty())
        if (core::HarnessDocument* doc = m_session.current()) core::ops::moveOnDiagram(*doc, moves);
}

void NetlistScene::mouseDoubleClickEvent(QGraphicsSceneMouseEvent* event) {
    // NET-21: a double-click on a cable (its symbol, its jacket or one of its cores) toggles compact drawing.
    if (m_wireMode == WireMode::None && event->button() == Qt::LeftButton) {
        for (QGraphicsItem* it : items(event->scenePos()))
            if (auto* tag = dynamic_cast<RefTag*>(it)) {  // go to the other end of the reference
                m_selection.set({tag->wire()}, nullptr);
                if (!views().isEmpty()) views().first()->centerOn(tag->jumpTo());
                event->accept();
                return;
            }
        for (QGraphicsItem* it : items(event->scenePos())) {
            core::Id cable;
            if (auto* m = dynamic_cast<CableMark*>(it)) cable = m->cable().id;
            else if (auto* j = dynamic_cast<CableJacket*>(it)) cable = j->cable().id;
            else if (auto* w = dynamic_cast<WireItem*>(it)) {
                const QString owner = m_coreCable.value(qs(w->wire().id));  // a core drawn in a compact outer cable
                cable = owner.isEmpty() ? w->wire().cable : owner.toStdString();
            }
            else if (dynamic_cast<BlockItem*>(it)) break;
            if (cable.empty()) continue;
            event->accept();
            toggleCompact(cable);
            return;
        }
    }
    QGraphicsScene::mouseDoubleClickEvent(event);
}

void NetlistScene::syncSelectionToHub() {
    if (m_rebuilding) return;
    std::vector<core::Id> ids;
    for (QGraphicsItem* it : selectedItems()) {
        if (auto* b = dynamic_cast<BlockItem*>(it)) ids.push_back(b->id());
        else if (auto* w = dynamic_cast<WireItem*>(it)) ids.push_back(w->wire().id);
        else if (auto* c = dynamic_cast<CableMark*>(it)) ids.push_back(c->cable().id);
        else if (auto* j = dynamic_cast<CableJacket*>(it)) ids.push_back(j->cable().id);
    }
    std::vector<core::Id> unique;  // both ends of a cable: once, in order
    for (core::Id& id : ids)
        if (std::find(unique.begin(), unique.end(), id) == unique.end()) unique.push_back(std::move(id));
    ids = std::move(unique);
    m_selection.set(std::move(ids), this);
}

void NetlistScene::syncSelectionFromHub(QObject* source) {
    if (source == this) return;
    const bool was = m_rebuilding;
    m_rebuilding = true;  // no echo back to the hub
    for (QGraphicsItem* it : items()) {
        core::Id id;
        if (auto* b = dynamic_cast<BlockItem*>(it)) id = b->id();
        else if (auto* w = dynamic_cast<WireItem*>(it)) id = w->wire().id;
        else if (auto* c = dynamic_cast<CableMark*>(it)) id = c->cable().id;
        else if (auto* j = dynamic_cast<CableJacket*>(it)) id = j->cable().id;
        else continue;
        it->setSelected(m_selection.contains(id));
    }
    m_rebuilding = was;
}

// ---- view ----------------------------------------------------------------------------------------------------

NetlistView::NetlistView(QGraphicsScene* scene, QWidget* parent) : QGraphicsView(scene, parent) {
    setRenderHint(QPainter::Antialiasing, true);
    setDragMode(QGraphicsView::RubberBandDrag);
    setTransformationAnchor(QGraphicsView::AnchorUnderMouse);
    setViewportUpdateMode(QGraphicsView::BoundingRectViewportUpdate);
}

void NetlistView::dragEnterEvent(QDragEnterEvent* event) {
    if (event->mimeData()->hasFormat(kPartMimeType)) event->acceptProposedAction();
    else QGraphicsView::dragEnterEvent(event);
}

void NetlistView::dragMoveEvent(QDragMoveEvent* event) {
    if (event->mimeData()->hasFormat(kPartMimeType)) event->acceptProposedAction();
    else QGraphicsView::dragMoveEvent(event);
}

void NetlistView::dropEvent(QDropEvent* event) {
    if (!event->mimeData()->hasFormat(kPartMimeType)) {
        QGraphicsView::dropEvent(event);
        return;
    }
    event->acceptProposedAction();
    emit partDropped(QString::fromUtf8(event->mimeData()->data(kPartMimeType)), mapToScene(event->position().toPoint()));
}

void NetlistView::zoomToFit() {
    const QRectF r = scene()->itemsBoundingRect().adjusted(-m_fitMargin, -m_fitMargin, m_fitMargin, m_fitMargin);
    if (r.isEmpty()) return;
    fitInView(r, Qt::KeepAspectRatio);
    if (transform().m11() > m_fitMax) {
        setTransform(QTransform::fromScale(m_fitMax, m_fitMax));
        centerOn(r.center());
    }
}

void NetlistView::wheelEvent(QWheelEvent* event) {
    const double factor = std::pow(1.0015, event->angleDelta().y());
    const double s = transform().m11() * factor;
    if (s < 0.05 || s > 8) return;
    scale(factor, factor);
}

void NetlistView::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::MiddleButton) {
        m_panning = true;
        m_panStart = event->pos();
        setCursor(Qt::ClosedHandCursor);
        event->accept();
        return;
    }
    QGraphicsView::mousePressEvent(event);
}

void NetlistView::mouseMoveEvent(QMouseEvent* event) {
    if (m_panning) {
        const QPoint d = event->pos() - m_panStart;
        m_panStart = event->pos();
        horizontalScrollBar()->setValue(horizontalScrollBar()->value() - d.x());
        verticalScrollBar()->setValue(verticalScrollBar()->value() - d.y());
        event->accept();
        return;
    }
    QGraphicsView::mouseMoveEvent(event);
}

void NetlistView::mouseReleaseEvent(QMouseEvent* event) {
    if (m_panning && event->button() == Qt::MiddleButton) {
        m_panning = false;
        unsetCursor();
        event->accept();
        return;
    }
    QGraphicsView::mouseReleaseEvent(event);
}

}  // namespace lvd::app
