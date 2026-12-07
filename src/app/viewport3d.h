// SPDX-License-Identifier: Apache-2.0
#pragma once
// 3D view of the 3D stage (R3D-01, R3D-03): a QRhiWidget that draws a render::Scene with render::Renderer (both from
// lvdCAD). Free view: left drag turns, right or middle drag pans (a right click asks for a menu), the wheel zooms about the cursor, a click picks an
// instance (its userId). Locked view (top, front, right): orthographic, a left drag pans instead of turning. A tool
// sees the mouse first (editing in the route editor); an overlay painter draws labels and handles on top.
// Adapted from lvdCAD app/viewport_widget (no sections, measures or sketch handlers).

#include <QPoint>
#include <QRhiWidget>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>

#include "render/camera.h"
#include "render/picking.h"
#include "render/scene.h"

class QPainter;

namespace lvd::render {
class Renderer;
}

namespace lvd::app {

class Viewport3d;

// Gets the mouse and keys before the camera does; returns true when it used the event.
class Viewport3dTool {
public:
    virtual ~Viewport3dTool() = default;
    virtual bool press(Viewport3d& view, QMouseEvent* e) = 0;
    virtual bool move(Viewport3d& view, QMouseEvent* e) = 0;
    virtual bool release(Viewport3d& view, QMouseEvent* e) = 0;
    virtual bool doubleClick(Viewport3d& view, QMouseEvent* e) = 0;
    virtual bool key(Viewport3d& view, QKeyEvent* e) = 0;
};

class Viewport3d final : public QRhiWidget {
    Q_OBJECT

public:
    using OverlayPainter = std::function<void(QPainter&, const Viewport3d&)>;

    explicit Viewport3d(QWidget* parent = nullptr);
    ~Viewport3d() override;

    // Shows `scene` (an empty scene for nullptr). `fit` frames it.
    void setScene(std::shared_ptr<render::Scene> scene, bool fit = true);
    const std::shared_ptr<render::Scene>& scene() const { return m_scene; }
    // Call after changing instances of the scene (visibility, colour, selection).
    void sceneChanged();

    // Orthographic view from a fixed direction; nullopt: free (perspective) view.
    void setLockedView(std::optional<render::StandardView> view, const QString& title = {});
    std::optional<render::StandardView> lockedView() const { return m_locked; }
    void setTool(Viewport3dTool* tool) { m_tool = tool; }
    void setOverlayPainter(OverlayPainter painter);
    void updateOverlay();

    void zoomToFit();
    void setStandardView(render::StandardView view);
    // The camera sized to the widget.
    render::Camera camera() const;
    // Widget position of a world point; nullopt behind the camera.
    std::optional<QPointF> toPixel(const render::Vec3& p) const;
    // World length of one pixel at the target (orthographic views).
    float worldPerPixel() const;
    // Nearest hit under a widget position.
    std::optional<render::PickResult> pickAt(const QPointF& pos) const;
    // userId of the instance under a widget position, if any.
    std::optional<std::uint32_t> pick(const QPointF& pos) const;
    const QString& title() const { return m_title; }

signals:
    void picked(std::uint32_t userId, bool additive);
    void pickedNothing();
    // A right click without a drag (UI-04): `pos` in the widget, `global` on the screen.
    void contextMenuWanted(QPointF pos, QPoint global);

protected:
    void initialize(QRhiCommandBuffer* cb) override;
    void render(QRhiCommandBuffer* cb) override;
    void releaseResources() override;
    void resizeEvent(QResizeEvent* event) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void mouseDoubleClickEvent(QMouseEvent* e) override;
    void keyPressEvent(QKeyEvent* e) override;
    void wheelEvent(QWheelEvent* e) override;

private:
    friend class Viewport3dOverlay;
    enum class Drag { None, Click, RightClick, Rotate, Pan, Tool };
    void updateDepthRange();
    void fitNow();
    void viewMoved();

    std::shared_ptr<render::Scene> m_scene;
    std::unique_ptr<render::Renderer> m_renderer;
    render::Camera m_camera;
    bool m_needsFit = true;
    const render::Scene* m_depthScene = nullptr;
    std::uint64_t m_depthRevision = ~std::uint64_t{0};
    Drag m_drag = Drag::None;
    QPoint m_pressPos, m_lastPos;
    std::optional<render::StandardView> m_locked;
    QString m_title;
    Viewport3dTool* m_tool = nullptr;
    OverlayPainter m_overlayPainter;
    class Viewport3dOverlay* m_overlay = nullptr;
};

}  // namespace lvd::app
