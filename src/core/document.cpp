// SPDX-License-Identifier: Apache-2.0
#include "core/document.h"

namespace lvd::core {

namespace {
constexpr std::size_t kUnreachable = static_cast<std::size_t>(-1);
}

HarnessDocument::HarnessDocument(Harness h) : m_harness(std::move(h)) {}

void HarnessDocument::execute(std::string text, CommandList commands) {
    if (commands.empty()) return;
    std::vector<Change> changes;
    for (auto& c : commands) c->apply(m_harness, changes);
    if (m_groupDepth > 0 && m_groupOpen) {
        // Append to the step of the open group.
        auto& dst = m_steps.back().commands;
        for (auto& c : commands) dst.push_back(std::move(c));
    } else {
        if (m_cleanIndex > m_index && m_cleanIndex != kUnreachable) m_cleanIndex = kUnreachable;  // redo branch lost
        m_steps.resize(m_index);
        m_steps.push_back({m_groupDepth > 0 ? m_groupText : std::move(text), std::move(commands)});
        m_index = m_steps.size();
        if (m_groupDepth > 0) m_groupOpen = true;
    }
    notify(changes);
}

void HarnessDocument::beginGroup(std::string text) {
    if (m_groupDepth++ == 0) {
        m_groupText = std::move(text);
        m_groupOpen = false;
    }
}

void HarnessDocument::endGroup() {
    if (m_groupDepth == 0) return;
    if (--m_groupDepth == 0) m_groupOpen = false;
}

std::string HarnessDocument::undoText() const {
    return canUndo() ? m_steps[m_index - 1].text : std::string{};
}

std::string HarnessDocument::redoText() const {
    return canRedo() ? m_steps[m_index].text : std::string{};
}

void HarnessDocument::undo() {
    if (!canUndo()) return;
    std::vector<Change> changes;
    Step& s = m_steps[--m_index];
    for (auto it = s.commands.rbegin(); it != s.commands.rend(); ++it) (*it)->revert(m_harness, changes);
    notify(changes);
}

void HarnessDocument::redo() {
    if (!canRedo()) return;
    std::vector<Change> changes;
    Step& s = m_steps[m_index++];
    for (auto& c : s.commands) c->apply(m_harness, changes);
    notify(changes);
}

int HarnessDocument::addObserver(Observer fn) {
    const int handle = m_nextObserver++;
    m_observers.emplace_back(handle, std::move(fn));
    return handle;
}

void HarnessDocument::removeObserver(int handle) {
    std::erase_if(m_observers, [handle](const auto& p) { return p.first == handle; });
}

void HarnessDocument::notify(const std::vector<Change>& changes) {
    if (changes.empty()) return;
    const auto observers = m_observers;  // an observer may remove itself
    for (const auto& [h, fn] : observers)
        if (fn) fn(changes);
}

}  // namespace lvd::core
