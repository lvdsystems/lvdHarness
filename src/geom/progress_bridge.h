// SPDX-License-Identifier: Apache-2.0
#pragma once
// Adapter from core::OpContext (cancel + progress) to OCCT's Message_ProgressIndicator (INF-08).
// Internal to geom/ and the modules allowed to use OCCT.

#include <Message_ProgressIndicator.hxx>
#include <Message_ProgressScope.hxx>

#include "core/progress.h"

namespace lvd::geom {

class ProgressBridge : public Message_ProgressIndicator {
public:
    ProgressBridge(const core::OpContext& ctx, const char* stage) : m_ctx(ctx), m_stage(stage) {}
    bool UserBreak() override { return m_ctx.cancelled(); }
    void Show(const Message_ProgressScope&, const bool) override { m_ctx.report(GetPosition(), m_stage); }

private:
    const core::OpContext& m_ctx;
    const char* m_stage;
};

}  // namespace lvd::geom
