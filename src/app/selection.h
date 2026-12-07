// SPDX-License-Identifier: Apache-2.0
#pragma once
// Shared selection of harness objects by id (NET-21 cross-probing): the canvas, the tables and the
// properties panel all read and write it. `source` lets a view ignore the echo of its own change.

#include <QObject>

#include <algorithm>
#include <vector>

#include "core/harness.h"

namespace lvd::app {

class Selection : public QObject {
    Q_OBJECT

public:
    using QObject::QObject;

    const std::vector<core::Id>& ids() const { return m_ids; }
    bool contains(const core::Id& id) const { return std::find(m_ids.begin(), m_ids.end(), id) != m_ids.end(); }
    bool isEmpty() const { return m_ids.empty(); }

    void set(std::vector<core::Id> ids, QObject* source) {
        if (ids == m_ids) return;
        m_ids = std::move(ids);
        emit changed(source);
    }
    void clear(QObject* source) { set({}, source); }

signals:
    void changed(QObject* source);

private:
    std::vector<core::Id> m_ids;
};

}  // namespace lvd::app
