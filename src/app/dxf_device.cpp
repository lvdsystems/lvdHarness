// SPDX-License-Identifier: Apache-2.0
#include "app/dxf_device.h"

#include <QPainterPath>
#include <QTextItem>
#include <QTransform>

#include <cmath>

namespace lvd::app {

class DxfPaintEngine final : public QPaintEngine {
public:
    explicit DxfPaintEngine(DxfPaintDevice& device) : QPaintEngine(QPaintEngine::AllFeatures), m_dev(device) {}

    bool begin(QPaintDevice*) override { return true; }
    bool end() override { return true; }
    Type type() const override { return QPaintEngine::User; }

    void updateState(const QPaintEngineState& s) override {
        if (s.state() & QPaintEngine::DirtyTransform) m_t = s.transform();
        if (s.state() & QPaintEngine::DirtyPen) m_pen = s.pen();
        if (s.state() & QPaintEngine::DirtyFont) m_font = s.font();
    }

    void drawPath(const QPainterPath& path) override {
        if (m_pen.style() == Qt::NoPen || m_pen.color().alpha() == 0) return;
        for (const QPolygonF& poly : path.toSubpathPolygons(m_t)) stroke(poly, poly.isClosed() && poly.size() > 2);
    }
    void drawPolygon(const QPointF* pts, int n, PolygonDrawMode mode) override {
        if (m_pen.style() == Qt::NoPen || m_pen.color().alpha() == 0 || n < 2) return;
        QPolygonF poly;
        for (int i = 0; i < n; ++i) poly << m_t.map(pts[i]);
        stroke(poly, mode != PolylineMode);
    }
    void drawLines(const QLineF* lines, int n) override {
        if (m_pen.style() == Qt::NoPen) return;
        for (int i = 0; i < n; ++i) stroke(QPolygonF{m_t.map(lines[i].p1()), m_t.map(lines[i].p2())}, false);
    }
    void drawRects(const QRectF* rects, int n) override {
        for (int i = 0; i < n; ++i) {
            QPainterPath p;
            p.addRect(rects[i]);
            drawPath(p);
        }
    }
    void drawEllipse(const QRectF& r) override {
        QPainterPath p;
        p.addEllipse(r);
        drawPath(p);
    }
    void drawTextItem(const QPointF& p, const QTextItem& ti) override {
        const QString text = ti.text();
        if (text.trimmed().isEmpty()) return;
        const QFont f = ti.font();
        double px = f.pixelSize() > 0 ? f.pixelSize() : f.pointSizeF() * 96.0 / 72.0;
        const double scale = std::sqrt(std::fabs(m_t.determinant()));
        // Cap height is about 0.72 of the em size for Arial-like fonts; DXF text height is the cap height.
        const double heightMm = px * scale * 0.72 / m_dev.unitsPerMm();
        const QPointF at = m_t.map(p);
        const double rot = -std::atan2(m_t.m12(), m_t.m11()) * 180.0 / 3.14159265358979;
        m_dev.writer().text(layer(), mm(at), heightMm, text.toStdString(), rot);
    }
    void drawPixmap(const QRectF&, const QPixmap&, const QRectF&) override {}
    void drawImage(const QRectF&, const QImage&, const QRectF&, Qt::ImageConversionFlags) override {}

private:
    draw::Pt mm(QPointF d) const { return {d.x() / m_dev.unitsPerMm(), m_dev.heightMm() - d.y() / m_dev.unitsPerMm()}; }
    // Layers by ink: black/grey strokes on DRAWING, coloured ones on COLOUR, so they can be switched off.
    std::string layer() const {
        const QColor c = m_pen.color();
        return c.saturation() < 40 ? "DRAWING" : "COLOUR";
    }
    void stroke(const QPolygonF& poly, bool closed) {
        std::vector<draw::Pt> pts;
        pts.reserve(static_cast<std::size_t>(poly.size()));
        for (const QPointF& q : poly) {
            const draw::Pt p = mm(q);
            if (!pts.empty() && std::fabs(pts.back().x - p.x) < 1e-4 && std::fabs(pts.back().y - p.y) < 1e-4) continue;
            pts.push_back(p);
        }
        if (closed && pts.size() > 2 && std::fabs(pts.front().x - pts.back().x) < 1e-4 && std::fabs(pts.front().y - pts.back().y) < 1e-4)
            pts.pop_back();
        if (pts.size() >= 2) m_dev.writer().polyline(layer(), pts, closed);
    }

    DxfPaintDevice& m_dev;
    QTransform m_t;
    QPen m_pen;
    QFont m_font;
};

DxfPaintDevice::DxfPaintDevice(double widthMm, double heightMm, double unitsPerMm)
    : m_w(widthMm), m_h(heightMm), m_k(unitsPerMm), m_engine(std::make_unique<DxfPaintEngine>(*this)) {
    m_writer.layer("DRAWING", 7);
    m_writer.layer("COLOUR", 5);
}

DxfPaintDevice::~DxfPaintDevice() = default;

QPaintEngine* DxfPaintDevice::paintEngine() const {
    return m_engine.get();
}

int DxfPaintDevice::metric(PaintDeviceMetric m) const {
    const double dpi = m_k * 25.4;
    switch (m) {
        case PdmWidth: return static_cast<int>(std::lround(m_w * m_k));
        case PdmHeight: return static_cast<int>(std::lround(m_h * m_k));
        case PdmWidthMM: return static_cast<int>(std::lround(m_w));
        case PdmHeightMM: return static_cast<int>(std::lround(m_h));
        case PdmNumColors: return 0x7fffffff;
        case PdmDepth: return 32;
        case PdmDpiX:
        case PdmDpiY:
        case PdmPhysicalDpiX:
        case PdmPhysicalDpiY: return static_cast<int>(std::lround(dpi));
        default: return QPaintDevice::metric(m);
    }
}

}  // namespace lvd::app
