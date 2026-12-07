// SPDX-License-Identifier: Apache-2.0
#pragma once
// Labels of points on a view that do not cover each other (UI-02): each label tries a few places around its point and
// takes the first one clear of the labels already placed, of the other points and of the reserved areas.

#include <QPointF>
#include <QRectF>
#include <QSizeF>

#include <optional>
#include <vector>

namespace lvd::app {

struct LabelRequest {
    QPointF anchor;         // the point the label names (pixels)
    QSizeF size;            // the text box
    bool optional = false;  // dropped when there is no free place (a branch point); otherwise drawn at its first place
};

// The text box for each request, in the order given (requests earlier in the list are placed first, so put the most
// important ones first); empty for an optional label without a free place. `reserved` are areas no label covers
// (titles); every anchor is also kept clear by a few pixels. A place must lie inside `bounds` when it is not empty.
std::vector<std::optional<QRectF>> layoutLabels(const std::vector<LabelRequest>& requests, const std::vector<QRectF>& reserved = {},
                                                const QRectF& bounds = {}, double gap = 4.0);

}  // namespace lvd::app
