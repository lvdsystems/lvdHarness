// SPDX-License-Identifier: Apache-2.0
#pragma once
// Orbit / pan / zoom camera with standard views (SPEC §6.4 F1: "Standard views, normal-to, zoom to
// fit/selection"). Pure CPU maths, unit-tested without a GPU. Z is up in document space.
//
// The camera stores a target point, a distance and an orthonormal basis (right, up, back); it looks
// along -back. Perspective and orthographic projections share the same framing: the half height of the
// view at the target is distance * tan(fovY / 2), so toggling the projection does not change the zoom.

#include <cstdint>

#include "core/mesh.h"
#include "render/math.h"

namespace lvd::render {

enum class StandardView { Front, Back, Left, Right, Top, Bottom, Isometric };

struct Ray {
    Vec3 origin;
    Vec3 dir;  // normalised
};

// Everything that defines where the camera is and how it projects (saved views, SPEC §6.4 F1).
struct CameraState {
    Vec3 target{0, 0, 0};
    float distance = 1000.0f;
    Vec3 right{1, 0, 0}, up{0, 0, 1}, back{0, -1, 0};
    float fovY = degToRad(45.0f);
    bool perspective = true;
};

class Camera {
public:
    Camera();

    // Viewport in pixels (aspect ratio and projected-size computations).
    void setViewportSize(int width, int height);
    int viewportWidth() const { return m_width; }
    int viewportHeight() const { return m_height; }
    float aspect() const { return m_height > 0 ? static_cast<float>(m_width) / static_cast<float>(m_height) : 1.0f; }

    void setPerspective(bool perspective) { m_perspective = perspective; }
    bool isPerspective() const { return m_perspective; }
    float fovY() const { return m_fovY; }
    void setFovY(float radians) { m_fovY = radians; }

    // Bounding sphere of what is visible; drives the near/far planes only.
    void setSceneSphere(const Vec3& centre, float radius);

    // --- orientation ---
    void setStandardView(StandardView view);
    // Looks at the target from direction `normal` (the camera sits on the normal side, i.e. the surface
    // with that outward normal faces the viewer). `upHint` is the preferred screen-up (Z by default).
    void lookNormalTo(const Vec3& normal, const Vec3& upHint = {0, 0, 1});
    // Trackball orbit about the screen axes, angles in radians. dxRad>0 follows a mouse drag to the
    // right, dyRad>0 a drag downwards: the model turns with the cursor.
    void orbit(float dxRad, float dyRad);

    // --- state (saved views) ---
    CameraState state() const { return {m_target, m_distance, m_right, m_up, m_back, m_fovY, m_perspective}; }
    // Re-orthonormalises the basis; ignores non-finite input.
    void setState(const CameraState& s);

    // --- framing ---
    void setTarget(const Vec3& t) { m_target = t; }
    void setDistance(float d) { m_distance = d > 1e-6f ? d : 1e-6f; }
    // Pan by a normalised-device-coordinate delta (x right, y up, range of a full viewport = 2).
    void panNdc(float dxNdc, float dyNdc);
    // Scales the view by `factor` (<1 zooms in) keeping the point under (ndcX, ndcY) fixed.
    void zoomAt(float factor, float ndcX, float ndcY);
    // Frames a box (zoom to fit); also a selection's bounds (zoom to selection).
    void zoomToBox(const core::Aabb& box);
    void zoomToSphere(const Vec3& centre, float radius);

    // --- matrices / queries ---
    Vec3 eye() const { return m_target + m_back * m_distance; }
    Vec3 target() const { return m_target; }
    float distance() const { return m_distance; }
    Vec3 right() const { return m_right; }
    Vec3 up() const { return m_up; }
    Vec3 back() const { return m_back; }
    Vec3 forward() const { return -m_back; }
    float halfHeightAtTarget() const;

    Mat4 view() const;
    Mat4 projection() const;  // OpenGL clip depth [-1, 1]
    Mat4 viewProjection() const { return projection() * view(); }
    void nearFar(float& zNear, float& zFar) const;

    // Ray through a normalised device coordinate (x right, y up, both in [-1, 1]).
    Ray pickRay(float ndcX, float ndcY) const;
    // Pixel position (origin top-left) to NDC.
    void pixelToNdc(float px, float py, float& ndcX, float& ndcY) const;

    // Approximate on-screen diameter in pixels of a sphere of `radius` at `centre` (LOD selection).
    float projectedDiameterPx(const Vec3& centre, float radius) const;

private:
    void orthonormalize();
    void rotateBasis(const Vec3& axis, float angle);

    Vec3 m_target{0, 0, 0};
    float m_distance = 1000.0f;
    Vec3 m_right{1, 0, 0}, m_up{0, 0, 1}, m_back{0, -1, 0};  // Front view
    float m_fovY = degToRad(45.0f);
    bool m_perspective = true;
    int m_width = 1, m_height = 1;
    Vec3 m_sceneCentre{0, 0, 0};
    float m_sceneRadius = 0.0f;
};

}  // namespace lvd::render
