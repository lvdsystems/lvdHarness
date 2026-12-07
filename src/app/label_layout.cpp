// SPDX-License-Identifier: Apache-2.0
#include "app/label_layout.h"

namespace lvd::app {

std::vector<std::optional<QRectF>> layoutLabels(const std::vector<LabelRequest>& requests, const std::vector<QRectF>& reserved,
                                                const QRectF& bounds, double gap) {
    std::vector<QRectF> taken = reserved;
    constexpr double kPoint = 4.0;  // half size of the area kept clear around every point
    for (const LabelRequest& r : requests) taken.emplace_back(r.anchor - QPointF(kPoint, kPoint), QSizeF(2 * kPoint, 2 * kPoint));
    std::vector<std::optional<QRectF>> out;
    out.reserve(requests.size());
    for (const LabelRequest& r : requests) {
        const double w = r.size.width(), h = r.size.height();
        const QPointF a = r.anchor;
        auto box = [&](double dx, double dy) { return QRectF(a.x() + dx, a.y() + dy, w, h); };
        // Upper right first (where the labels always were), then the other corners, above, below, then further out.
        std::vector<QRectF> candidates;
        for (const double far : {1.0, 2.2}) {
            const double d = gap * far + 3.0;
            candidates.push_back(box(d, -h - d + 6.0));
            candidates.push_back(box(d, d - 4.0));
            candidates.push_back(box(-w - d, -h - d + 6.0));
            candidates.push_back(box(-w - d, d - 4.0));
            candidates.push_back(box(-w / 2, -h - d));
            candidates.push_back(box(-w / 2, d));
        }
        std::optional<QRectF> chosen;
        for (const QRectF& c : candidates) {
            bool clear = bounds.isEmpty() || bounds.contains(c);
            for (const QRectF& t : taken)
                if (clear && c.intersects(t)) {
                    clear = false;
                    break;
                }
            if (clear) {
                chosen = c;
                break;
            }
        }
        if (!chosen && !r.optional) {  // crowded: its usual place, moved inside the view
            QRectF c = candidates.front();
            if (!bounds.isEmpty()) {
                if (c.right() > bounds.right()) c.moveRight(bounds.right());
                if (c.left() < bounds.left()) c.moveLeft(bounds.left());
                if (c.bottom() > bounds.bottom()) c.moveBottom(bounds.bottom());
                if (c.top() < bounds.top()) c.moveTop(bounds.top());
            }
            chosen = c;
        }
        if (chosen) taken.push_back(*chosen);
        out.push_back(chosen);
    }
    return out;
}

}  // namespace lvd::app
