// SPDX-License-Identifier: Apache-2.0
#pragma once
// Cancellation and progress plumbing for long operations (INF-08). Thread-safe, no OCCT/Qt types.

#include <atomic>
#include <functional>
#include <memory>
#include <string_view>

namespace lvd::core {

// Copyable handle to a shared cancellation flag. Default-constructed tokens can never cancel
// until they are copied from one created with CancelToken::create().
class CancelToken {
public:
    CancelToken() = default;
    static CancelToken create() {
        CancelToken t;
        t.m_flag = std::make_shared<std::atomic<bool>>(false);
        return t;
    }
    void cancel() const {
        if (m_flag) m_flag->store(true, std::memory_order_relaxed);
    }
    bool cancelled() const { return m_flag && m_flag->load(std::memory_order_relaxed); }

private:
    std::shared_ptr<std::atomic<bool>> m_flag;
};

// fraction in [0,1]; stage is a short English identifier (not user-visible text).
using ProgressFn = std::function<void(double fraction, std::string_view stage)>;

// Passed by const reference to every potentially long operation. Both members are optional.
struct OpContext {
    CancelToken cancel;
    ProgressFn progress;

    bool cancelled() const { return cancel.cancelled(); }
    void report(double fraction, std::string_view stage) const {
        if (progress) progress(fraction < 0 ? 0 : (fraction > 1 ? 1 : fraction), stage);
    }
};

}  // namespace lvd::core
