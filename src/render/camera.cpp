// SPDX-License-Identifier: Apache-2.0
#include "render/camera.h"

#include <algorithm>

namespace lvd::render {

Camera::Camera() { setStandardView(StandardView::Isometric); }

void Camera::setViewportSize(int width, int height) {
    m_width = std::max(1, width);
    m_height = std::max(1, height);
}

void Camera::setSceneSphere(const Vec3& centre, float radius) {
    m_sceneCentre = centre;
    m_sceneRadius = radius > 0 ? radius : 0;
}

void Camera::lookNormalTo(const Vec3& normal, const Vec3& upHint) {
    Vec3 b = normalized(normal);
    if (length(b) == 0) return;
    Vec3 u = upHint;
    if (length(cross(u, b)) < 1e-4f) u = std::fabs(b.y) < 0.9f ? Vec3{0, 1, 0} : Vec3{1, 0, 0};
    const Vec3 r = normalized(cross(u, b));
    m_back = b;
    m_right = r;
    m_up = cross(b, r);
}

void Camera::setStandardView(StandardView view) {
    switch (view) {
        case StandardView::Front:  // viewer at -Y looking +Y
            m_right = {1, 0, 0}; m_up = {0, 0, 1}; m_back = {0, -1, 0}; break;
        case StandardView::Back:
            m_right = {-1, 0, 0}; m_up = {0, 0, 1}; m_back = {0, 1, 0}; break;
        case StandardView::Left:  // viewer at -X
            m_right = {0, -1, 0}; m_up = {0, 0, 1}; m_back = {-1, 0, 0}; break;
        case StandardView::Right:  // viewer at +X
            m_right = {0, 1, 0}; m_up = {0, 0, 1}; m_back = {1, 0, 0}; break;
        case StandardView::Top:
            m_right = {1, 0, 0}; m_up = {0, 1, 0}; m_back = {0, 0, 1}; break;
        case StandardView::Bottom:
            m_right = {1, 0, 0}; m_up = {0, -1, 0}; m_back = {0, 0, -1}; break;
        case StandardView::Isometric:  // viewer at (+X, -Y, +Z): front-right-top
            lookNormalTo({1, -1, 1}, {0, 0, 1});
            break;
    }
}

void Camera::rotateBasis(const Vec3& axis, float angle) {
    const Mat4 r = Mat4::rotation(axis, angle);
    m_right = r.transformDir(m_right);
    m_up = r.transformDir(m_up);
    m_back = r.transformDir(m_back);
}

void Camera::setState(const CameraState& s) {
    auto finite = [](const Vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); };
    if (!finite(s.target) || !finite(s.right) || !finite(s.up) || !finite(s.back) || !std::isfinite(s.distance) ||
        !std::isfinite(s.fovY) || s.fovY <= 0.01f || s.fovY >= 3.0f || length(cross(s.up, s.back)) < 1e-4f)
        return;
    m_target = s.target;
    setDistance(s.distance);
    m_fovY = s.fovY;
    m_perspective = s.perspective;
    m_up = s.up;
    m_back = s.back;
    m_right = s.right;
    orthonormalize();
}

void Camera::orthonormalize() {
    m_back = normalized(m_back);
    m_right = normalized(cross(m_up, m_back));
    m_up = cross(m_back, m_right);
}

void Camera::orbit(float dxRad, float dyRad) {
    rotateBasis(m_up, -dxRad);
    rotateBasis(m_right, -dyRad);
    orthonormalize();
}

float Camera::halfHeightAtTarget() const { return m_distance * std::tan(m_fovY * 0.5f); }

void Camera::panNdc(float dxNdc, float dyNdc) {
    const float hh = halfHeightAtTarget();
    const float hw = hh * aspect();
    m_target -= m_right * (dxNdc * hw) + m_up * (dyNdc * hh);
}

void Camera::zoomAt(float factor, float ndcX, float ndcY) {
    factor = std::clamp(factor, 1e-3f, 1e3f);
    const float hh0 = halfHeightAtTarget();
    const float hw0 = hh0 * aspect();
    const Vec3 before = m_target + m_right * (ndcX * hw0) + m_up * (ndcY * hh0);
    m_distance = std::max(m_distance * factor, 1e-6f);
    const float hh1 = halfHeightAtTarget();
    const float hw1 = hh1 * aspect();
    const Vec3 after = m_target + m_right * (ndcX * hw1) + m_up * (ndcY * hh1);
    m_target += before - after;
}

void Camera::zoomToSphere(const Vec3& centre, float radius) {
    m_target = centre;
    const float half = std::atan(std::tan(m_fovY * 0.5f) * std::min(1.0f, aspect()));
    m_distance = std::max(radius, 1e-6f) / std::sin(half) * 1.05f;
    setSceneSphere(centre, radius);
}

void Camera::zoomToBox(const core::Aabb& box) {
    if (!box.valid) return;
    const Vec3 lo{box.min[0], box.min[1], box.min[2]}, hi{box.max[0], box.max[1], box.max[2]};
    const Vec3 c = (lo + hi) * 0.5f;
    float ex = 0, ey = 0, ez = 0;
    for (int i = 0; i < 8; ++i) {
        const Vec3 p{(i & 1) ? hi.x : lo.x, (i & 2) ? hi.y : lo.y, (i & 4) ? hi.z : lo.z};
        const Vec3 d = p - c;
        ex = std::max(ex, std::fabs(dot(d, m_right)));
        ey = std::max(ey, std::fabs(dot(d, m_up)));
        ez = std::max(ez, std::fabs(dot(d, m_back)));
    }
    const float t = std::tan(m_fovY * 0.5f);
    float dist = std::max(ey / t, ex / (t * aspect()));
    if (m_perspective) dist += ez;
    m_target = c;
    m_distance = std::max(dist * 1.05f, 1e-6f);
    setSceneSphere(c, length(hi - lo) * 0.5f);
}

void Camera::nearFar(float& zNear, float& zFar) const {
    if (m_perspective) {
        if (m_sceneRadius > 0) {
            const float dc = dot(m_sceneCentre - eye(), forward());
            zFar = std::max(dc + m_sceneRadius * 1.05f, 1e-3f);
            zNear = std::max(dc - m_sceneRadius * 1.05f, zFar * 1e-4f);
        } else {
            zNear = m_distance * 0.01f;
            zFar = m_distance * 100.0f;
        }
    } else {
        if (m_sceneRadius > 0) {
            const float dc = dot(m_sceneCentre - eye(), forward());
            zNear = dc - m_sceneRadius * 1.05f;
            zFar = dc + m_sceneRadius * 1.05f;
        } else {
            zNear = -m_distance * 100.0f;
            zFar = m_distance * 100.0f;
        }
    }
}

Mat4 Camera::view() const { return Mat4::lookFromBasis(eye(), m_right, m_up, m_back); }

Mat4 Camera::projection() const {
    float zn = 0, zf = 1;
    nearFar(zn, zf);
    if (m_perspective) return Mat4::perspective(m_fovY, aspect(), zn, zf);
    const float hh = halfHeightAtTarget();
    return Mat4::orthographic(hh * aspect(), hh, zn, zf);
}

Ray Camera::pickRay(float ndcX, float ndcY) const {
    const float hh = halfHeightAtTarget();
    const float hw = hh * aspect();
    if (m_perspective) {
        // Point on the target plane under the cursor; ray from the eye through it.
        const Vec3 p = m_target + m_right * (ndcX * hw) + m_up * (ndcY * hh);
        const Vec3 e = eye();
        return {e, normalized(p - e)};
    }
    const Vec3 p = eye() + m_right * (ndcX * hw) + m_up * (ndcY * hh);
    return {p, forward()};
}

void Camera::pixelToNdc(float px, float py, float& ndcX, float& ndcY) const {
    ndcX = 2.0f * px / static_cast<float>(m_width) - 1.0f;
    ndcY = 1.0f - 2.0f * py / static_cast<float>(m_height);
}

float Camera::projectedDiameterPx(const Vec3& centre, float radius) const {
    const float h = static_cast<float>(m_height);
    if (!m_perspective) return 2.0f * radius / (2.0f * halfHeightAtTarget()) * h;
    const float d = std::max(dot(centre - eye(), forward()), 1e-6f);
    return 2.0f * radius / (2.0f * d * std::tan(m_fovY * 0.5f)) * h;
}

}  // namespace lvd::render
