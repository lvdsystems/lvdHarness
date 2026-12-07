// SPDX-License-Identifier: Apache-2.0
#include "app/viewport3d.h"

#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPalette>
#include <QWheelEvent>

#include <cmath>

#include "infra/log.h"
#include "render/renderer.h"

namespace lvd::app {

namespace {

constexpr float kOrbitRadPerPixel = 0.01f;

std::uint32_t toRgba(const QColor& c) {
    return (static_cast<std::uint32_t>(c.red()) << 24) | (static_cast<std::uint32_t>(c.green()) << 16) |
           (static_cast<std::uint32_t>(c.blue()) << 8) | 0xFFu;
}

}  // namespace

// Transparent child widget with the labels and handles drawn over the rendered frame.
class Viewport3dOverlay final : public QWidget {
public:
    explicit Viewport3dOverlay(Viewport3d* owner) : QWidget(owner), m_owner(owner) {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_NoSystemBackground);
        setAttribute(Qt::WA_TranslucentBackground);
        setFocusPolicy(Qt::NoFocus);
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        if (m_owner->m_overlayPainter) m_owner->m_overlayPainter(p, *m_owner);
        if (!m_owner->m_title.isEmpty()) {
            QFont f = p.font();
            f.setBold(true);
            p.setFont(f);
            p.setPen(palette().color(QPalette::WindowText));
            p.drawText(QRectF(8, 4, width() - 16, 20), Qt::AlignLeft | Qt::AlignVCenter, m_owner->m_title);
        }
    }

private:
    Viewport3d* m_owner;
};

Viewport3d::Viewport3d(QWidget* parent)
    : QRhiWidget(parent), m_scene(std::make_shared<render::Scene>()), m_renderer(std::make_unique<render::Renderer>()) {
    setObjectName(QStringLiteral("viewport3d"));
    setMinimumSize(160, 120);
    setSampleCount(4);
    setFocusPolicy(Qt::ClickFocus);
    // Diagnostics (English, environment): LVDH_RHI_API = opengl|d3d11|d3d12|vulkan|null.
    const QByteArray api = qgetenv("LVDH_RHI_API").toLower();
    if (api == "opengl") setApi(Api::OpenGL);
    else if (api == "d3d11") setApi(Api::Direct3D11);
    else if (api == "d3d12") setApi(Api::Direct3D12);
    else if (api == "vulkan") setApi(Api::Vulkan);
    else if (api == "null") setApi(Api::Null);
    m_camera.setStandardView(render::StandardView::Isometric);
    m_overlay = new Viewport3dOverlay(this);
    m_overlay->setGeometry(rect());
    m_overlay->raise();
}

Viewport3d::~Viewport3d() = default;

void Viewport3d::setScene(std::shared_ptr<render::Scene> scene, bool fit) {
    m_scene = scene ? std::move(scene) : std::make_shared<render::Scene>();
    m_depthScene = nullptr;
    if (fit) fitNow();
    update();
    m_overlay->update();
}

void Viewport3d::sceneChanged() {
    update();
    m_overlay->update();
}

void Viewport3d::setLockedView(std::optional<render::StandardView> view, const QString& title) {
    m_locked = view;
    m_title = title;
    m_camera.setPerspective(!view);
    m_camera.setStandardView(view.value_or(render::StandardView::Isometric));
    fitNow();
    update();
    m_overlay->update();
}

void Viewport3d::setOverlayPainter(OverlayPainter painter) {
    m_overlayPainter = std::move(painter);
    m_overlay->update();
}

void Viewport3d::updateOverlay() {
    m_overlay->update();
}

void Viewport3d::initialize(QRhiCommandBuffer*) {
    if (!m_renderer->initialize(rhi(), renderTarget()->renderPassDescriptor(), renderTarget()->sampleCount()))
        LVD_LOG_ERROR("render", "renderer initialisation failed; the 3D view stays empty");
}

void Viewport3d::releaseResources() {
    m_renderer->releaseResources();
}

void Viewport3d::updateDepthRange() {
    // The depth range covers the whole scene, not the last zoom box, so that turning never clips the model.
    if (m_depthScene == m_scene.get() && m_depthRevision == m_scene->revision()) return;
    m_depthScene = m_scene.get();
    m_depthRevision = m_scene->revision();
    const core::Aabb wb = m_scene->worldBounds();
    if (!wb.valid) return;
    const render::Vec3 lo{wb.min[0], wb.min[1], wb.min[2]}, hi{wb.max[0], wb.max[1], wb.max[2]};
    m_camera.setSceneSphere((lo + hi) * 0.5f, std::max(1.0f, length(hi - lo) * 0.5f));
}

void Viewport3d::fitNow() {
    m_camera.setViewportSize(std::max(1, width()), std::max(1, height()));
    const core::Aabb b = m_scene->worldBounds();
    m_needsFit = !b.valid || width() < 2;
    if (b.valid) m_camera.zoomToBox(b);
    m_depthScene = nullptr;
    updateDepthRange();
}

void Viewport3d::render(QRhiCommandBuffer* cb) {
    if (!m_renderer->isInitialized()) return;
    m_camera.setViewportSize(width(), height());
    if (m_needsFit) fitNow();
    updateDepthRange();
    render::FrameParams fp;
    fp.scene = m_scene.get();
    fp.camera = &m_camera;
    fp.style = render::DisplayStyle::ShadedWithEdges;
    fp.background = toRgba(palette().color(QPalette::Base));
    m_renderer->render(cb, renderTarget(), fp);
    if (m_renderer->stats().pendingUploads > 0) update();  // large contexts appear progressively
}

void Viewport3d::resizeEvent(QResizeEvent* event) {
    QRhiWidget::resizeEvent(event);
    m_camera.setViewportSize(std::max(1, width()), std::max(1, height()));
    m_overlay->setGeometry(rect());
    if (m_needsFit) fitNow();
}

void Viewport3d::zoomToFit() {
    fitNow();
    viewMoved();
}

void Viewport3d::setStandardView(render::StandardView view) {
    if (m_locked) return;  // the locked views keep their direction
    m_camera.setStandardView(view);
    zoomToFit();
}

void Viewport3d::viewMoved() {
    update();
    m_overlay->update();
}

render::Camera Viewport3d::camera() const {
    render::Camera cam = m_camera;
    cam.setViewportSize(std::max(1, width()), std::max(1, height()));
    return cam;
}

std::optional<QPointF> Viewport3d::toPixel(const render::Vec3& p) const {
    const render::Camera cam = camera();
    float w = 0;
    const render::Vec3 n = cam.viewProjection().project(p, &w);
    if (w <= 1e-6f) return std::nullopt;
    return QPointF((n.x * 0.5 + 0.5) * width(), (0.5 - n.y * 0.5) * height());
}

float Viewport3d::worldPerPixel() const {
    return 2.0f * camera().halfHeightAtTarget() / static_cast<float>(std::max(1, height()));
}

std::optional<render::PickResult> Viewport3d::pickAt(const QPointF& pos) const {
    const render::Camera cam = camera();
    float nx = 0, ny = 0;
    cam.pixelToNdc(static_cast<float>(pos.x()), static_cast<float>(pos.y()), nx, ny);
    return render::pick(*m_scene, cam.pickRay(nx, ny), static_cast<const render::SectionSet*>(nullptr));
}

std::optional<std::uint32_t> Viewport3d::pick(const QPointF& pos) const {
    const auto hit = pickAt(pos);
    if (!hit) return std::nullopt;
    return hit->userId;
}

void Viewport3d::mousePressEvent(QMouseEvent* e) {
    m_lastPos = m_pressPos = e->pos();
    if (m_tool && e->button() == Qt::LeftButton && m_tool->press(*this, e)) {
        m_drag = Drag::Tool;
        e->accept();
        return;
    }
    if (e->button() == Qt::LeftButton) m_drag = Drag::Click;  // turns (free view) or pans (locked) once the mouse moves
    else if (e->button() == Qt::RightButton) m_drag = Drag::RightClick;  // pans once the mouse moves; a click: menu
    else if (e->button() == Qt::MiddleButton) m_drag = Drag::Pan;
    else {
        QRhiWidget::mousePressEvent(e);
        return;
    }
    e->accept();
}

void Viewport3d::mouseMoveEvent(QMouseEvent* e) {
    if (m_drag == Drag::Tool) {
        if (m_tool) m_tool->move(*this, e);
        e->accept();
        return;
    }
    if (m_drag == Drag::None) {
        if (m_tool) m_tool->move(*this, e);
        QRhiWidget::mouseMoveEvent(e);
        return;
    }
    if (m_drag == Drag::Click || m_drag == Drag::RightClick) {
        if ((e->pos() - m_pressPos).manhattanLength() <= 4) return;
        m_drag = m_drag == Drag::RightClick || m_locked ? Drag::Pan : Drag::Rotate;
    }
    const QPoint d = e->pos() - m_lastPos;
    m_lastPos = e->pos();
    m_camera.setViewportSize(std::max(1, width()), std::max(1, height()));
    if (m_drag == Drag::Rotate) {
        m_camera.orbit(static_cast<float>(d.x()) * kOrbitRadPerPixel, static_cast<float>(d.y()) * kOrbitRadPerPixel);
    } else {
        m_camera.panNdc(2.0f * static_cast<float>(d.x()) / static_cast<float>(std::max(1, width())),
                        -2.0f * static_cast<float>(d.y()) / static_cast<float>(std::max(1, height())));
    }
    viewMoved();
    e->accept();
}

void Viewport3d::mouseReleaseEvent(QMouseEvent* e) {
    if (m_drag == Drag::Tool) {
        if (m_tool) m_tool->release(*this, e);
    } else if (m_drag == Drag::Click && e->button() == Qt::LeftButton) {
        if (const auto id = pick(e->position())) emit picked(*id, (e->modifiers() & Qt::ControlModifier) != 0);
        else emit pickedNothing();
    } else if (m_drag == Drag::RightClick && e->button() == Qt::RightButton) {
        m_drag = Drag::None;
        emit contextMenuWanted(e->position(), e->globalPosition().toPoint());
    }
    m_drag = Drag::None;
    e->accept();
}

void Viewport3d::mouseDoubleClickEvent(QMouseEvent* e) {
    if (m_tool && e->button() == Qt::LeftButton && m_tool->doubleClick(*this, e)) {
        e->accept();
        return;
    }
    QRhiWidget::mouseDoubleClickEvent(e);
}

void Viewport3d::keyPressEvent(QKeyEvent* e) {
    if (m_tool && m_tool->key(*this, e)) {
        e->accept();
        return;
    }
    QRhiWidget::keyPressEvent(e);
}

void Viewport3d::wheelEvent(QWheelEvent* e) {
    const float steps = static_cast<float>(e->angleDelta().y()) / 120.0f;
    if (steps == 0.0f) return;
    float nx = 0, ny = 0;
    m_camera.setViewportSize(std::max(1, width()), std::max(1, height()));
    m_camera.pixelToNdc(static_cast<float>(e->position().x()), static_cast<float>(e->position().y()), nx, ny);
    m_camera.zoomAt(std::pow(0.85f, steps), nx, ny);
    viewMoved();
    e->accept();
}

}  // namespace lvd::app
