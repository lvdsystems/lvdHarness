// SPDX-License-Identifier: Apache-2.0
#pragma once
// Editable harness with unlimited undo/redo and change notification (SPEC PRJ-08, NET-03).
//
// Every edit is a list of commands executed as one undo step. Commands act on one object each (add, remove,
// replace), so undo restores the exact previous state, including the position of objects in their lists
// (which keeps saved files stable). Views never modify the Harness directly: they build commands (normally
// through core/ops.h) and listen to the Change lists that the document publishes after every execute, undo
// and redo. This is what keeps the netlist canvas and the wire table in sync in milestone M1.

#include <cstddef>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "core/harness.h"

namespace lvd::core {

enum class EntityKind { Info, Connector, Splice, Terminal, Component, Cable, Wire, Node, Segment, Covering, Tie, RoutingAid, Label, Item, Waiver };
enum class ChangeType { Added, Removed, Modified };

struct Change {
    EntityKind kind;
    ChangeType type;
    Id id;  // empty for EntityKind::Info

    bool operator==(const Change&) const = default;
};

class Command {
public:
    virtual ~Command() = default;
    virtual void apply(Harness& h, std::vector<Change>& changes) = 0;
    virtual void revert(Harness& h, std::vector<Change>& changes) = 0;
};

using CommandList = std::vector<std::unique_ptr<Command>>;

// ---- typed access to the object lists ----------------------------------------------------------------------

template <typename T>
struct Entity;
#define LVD_ENTITY(Type, member, Kind)                                       \
    template <>                                                              \
    struct Entity<Type> {                                                    \
        static constexpr EntityKind kind = EntityKind::Kind;                 \
        static std::vector<Type>& list(Harness& h) { return h.member; }      \
        static const std::vector<Type>& list(const Harness& h) { return h.member; } \
    };
LVD_ENTITY(Connector, connectors, Connector)
LVD_ENTITY(Splice, splices, Splice)
LVD_ENTITY(Terminal, terminals, Terminal)
LVD_ENTITY(Component, components, Component)
LVD_ENTITY(Cable, cables, Cable)
LVD_ENTITY(Wire, wires, Wire)
LVD_ENTITY(Node, nodes, Node)
LVD_ENTITY(Segment, segments, Segment)
LVD_ENTITY(Covering, coverings, Covering)
LVD_ENTITY(Tie, ties, Tie)
LVD_ENTITY(RoutingAid, aids, RoutingAid)
LVD_ENTITY(Label, labels, Label)
LVD_ENTITY(Item, items, Item)
LVD_ENTITY(Waiver, waivers, Waiver)
#undef LVD_ENTITY

// ---- generic commands --------------------------------------------------------------------------------------

// Inserts `item` at `index` (clamped to the list size; npos = append).
template <typename T>
class AddCommand final : public Command {
public:
    explicit AddCommand(T item, std::size_t index = static_cast<std::size_t>(-1))
        : m_item(std::move(item)), m_index(index) {}
    void apply(Harness& h, std::vector<Change>& changes) override {
        auto& list = Entity<T>::list(h);
        m_index = m_index > list.size() ? list.size() : m_index;
        list.insert(list.begin() + static_cast<std::ptrdiff_t>(m_index), m_item);
        changes.push_back({Entity<T>::kind, ChangeType::Added, m_item.id});
    }
    void revert(Harness& h, std::vector<Change>& changes) override {
        auto& list = Entity<T>::list(h);
        if (m_index < list.size() && list[m_index].id == m_item.id) {
            list.erase(list.begin() + static_cast<std::ptrdiff_t>(m_index));
            changes.push_back({Entity<T>::kind, ChangeType::Removed, m_item.id});
        }
    }

private:
    T m_item;
    std::size_t m_index;
};

template <typename T>
class RemoveCommand final : public Command {
public:
    explicit RemoveCommand(Id id) : m_id(std::move(id)) {}
    void apply(Harness& h, std::vector<Change>& changes) override {
        auto& list = Entity<T>::list(h);
        for (std::size_t i = 0; i < list.size(); ++i) {
            if (list[i].id != m_id) continue;
            m_saved = std::move(list[i]);
            m_index = i;
            m_done = true;
            list.erase(list.begin() + static_cast<std::ptrdiff_t>(i));
            changes.push_back({Entity<T>::kind, ChangeType::Removed, m_id});
            return;
        }
        m_done = false;
    }
    void revert(Harness& h, std::vector<Change>& changes) override {
        if (!m_done) return;
        auto& list = Entity<T>::list(h);
        const std::size_t at = m_index > list.size() ? list.size() : m_index;
        list.insert(list.begin() + static_cast<std::ptrdiff_t>(at), m_saved);
        changes.push_back({Entity<T>::kind, ChangeType::Added, m_id});
    }

private:
    Id m_id;
    T m_saved{};
    std::size_t m_index = 0;
    bool m_done = false;
};

// Replaces the object with the same id by `after`.
template <typename T>
class UpdateCommand final : public Command {
public:
    explicit UpdateCommand(T after) : m_after(std::move(after)) {}
    void apply(Harness& h, std::vector<Change>& changes) override {
        if (T* cur = findById(Entity<T>::list(h), m_after.id)) {
            m_before = *cur;
            *cur = m_after;
            m_done = true;
            changes.push_back({Entity<T>::kind, ChangeType::Modified, m_after.id});
        } else {
            m_done = false;
        }
    }
    void revert(Harness& h, std::vector<Change>& changes) override {
        if (!m_done) return;
        if (T* cur = findById(Entity<T>::list(h), m_after.id)) {
            *cur = m_before;
            changes.push_back({Entity<T>::kind, ChangeType::Modified, m_after.id});
        }
    }

private:
    T m_after;
    T m_before{};
    bool m_done = false;
};

class SetBoardCommand final : public Command {
public:
    explicit SetBoardCommand(BoardSettings after) : m_after(after) {}
    void apply(Harness& h, std::vector<Change>& changes) override {
        m_before = h.board;
        h.board = m_after;
        changes.push_back({EntityKind::Info, ChangeType::Modified, {}});
    }
    void revert(Harness& h, std::vector<Change>& changes) override {
        h.board = m_before;
        changes.push_back({EntityKind::Info, ChangeType::Modified, {}});
    }

private:
    BoardSettings m_after;
    BoardSettings m_before;
};

class SetLabelRulesCommand final : public Command {
public:
    explicit SetLabelRulesCommand(LabelSettings after) : m_after(std::move(after)) {}
    void apply(Harness& h, std::vector<Change>& changes) override {
        m_before = h.labelRules;
        h.labelRules = m_after;
        changes.push_back({EntityKind::Info, ChangeType::Modified, {}});
    }
    void revert(Harness& h, std::vector<Change>& changes) override {
        h.labelRules = m_before;
        changes.push_back({EntityKind::Info, ChangeType::Modified, {}});
    }

private:
    LabelSettings m_after;
    LabelSettings m_before;
};

class SetSheetLayoutCommand final : public Command {
public:
    explicit SetSheetLayoutCommand(std::vector<ViewPlacement> after) : m_after(std::move(after)) {}
    void apply(Harness& h, std::vector<Change>& changes) override {
        m_before = h.sheetLayout;
        h.sheetLayout = m_after;
        changes.push_back({EntityKind::Info, ChangeType::Modified, {}});
    }
    void revert(Harness& h, std::vector<Change>& changes) override {
        h.sheetLayout = m_before;
        changes.push_back({EntityKind::Info, ChangeType::Modified, {}});
    }

private:
    std::vector<ViewPlacement> m_after;
    std::vector<ViewPlacement> m_before;
};

class SetContextCommand final : public Command {
public:
    explicit SetContextCommand(std::optional<MechanicalContext> after) : m_after(std::move(after)) {}
    void apply(Harness& h, std::vector<Change>& changes) override {
        m_before = h.context;
        h.context = m_after;
        changes.push_back({EntityKind::Info, ChangeType::Modified, {}});
    }
    void revert(Harness& h, std::vector<Change>& changes) override {
        h.context = m_before;
        changes.push_back({EntityKind::Info, ChangeType::Modified, {}});
    }

private:
    std::optional<MechanicalContext> m_after;
    std::optional<MechanicalContext> m_before;
};

class SetInfoCommand final : public Command {
public:
    explicit SetInfoCommand(HarnessInfo after) : m_after(std::move(after)) {}
    void apply(Harness& h, std::vector<Change>& changes) override {
        m_before = h.info;
        h.info = m_after;
        changes.push_back({EntityKind::Info, ChangeType::Modified, {}});
    }
    void revert(Harness& h, std::vector<Change>& changes) override {
        h.info = m_before;
        changes.push_back({EntityKind::Info, ChangeType::Modified, {}});
    }

private:
    HarnessInfo m_after;
    HarnessInfo m_before;
};

template <typename T>
std::unique_ptr<Command> makeAdd(T item, std::size_t index = static_cast<std::size_t>(-1)) {
    return std::make_unique<AddCommand<T>>(std::move(item), index);
}
template <typename T>
std::unique_ptr<Command> makeRemove(Id id) {
    return std::make_unique<RemoveCommand<T>>(std::move(id));
}
template <typename T>
std::unique_ptr<Command> makeUpdate(T after) {
    return std::make_unique<UpdateCommand<T>>(std::move(after));
}

// ---- document ----------------------------------------------------------------------------------------------

class HarnessDocument {
public:
    using Observer = std::function<void(std::span<const Change>)>;

    explicit HarnessDocument(Harness h = {});

    const Harness& harness() const { return m_harness; }

    // Runs `commands` in order as one undo step described by `text` (English, e.g. "Add wire"). Clears the redo
    // history. Empty lists are ignored. Observers receive all changes of the step at once.
    void execute(std::string text, CommandList commands);

    // Everything executed between beginGroup() and the matching endGroup() becomes one undo step named `text`
    // (e.g. deleting a multiple selection). Groups nest; only the outermost one counts. Observers are still
    // notified after each execute.
    void beginGroup(std::string text);
    void endGroup();

    bool canUndo() const { return m_index > 0; }
    bool canRedo() const { return m_index < m_steps.size(); }
    std::string undoText() const;
    std::string redoText() const;
    void undo();
    void redo();
    std::size_t undoCount() const { return m_index; }

    // Saved-state tracking: modified() is false right after markSaved() and again after undo/redo back to it.
    bool modified() const { return m_cleanIndex != m_index; }
    void markSaved() { m_cleanIndex = m_index; }
    // The content differs from the file although no step was done here (e.g. recovered from an autosave, PRJ-09).
    void markUnsaved() { m_cleanIndex = static_cast<std::size_t>(-1); }

    int addObserver(Observer fn);
    void removeObserver(int handle);

private:
    struct Step {
        std::string text;
        CommandList commands;
    };
    void notify(const std::vector<Change>& changes);

    Harness m_harness;
    std::vector<Step> m_steps;
    std::size_t m_index = 0;  // number of applied steps
    std::size_t m_cleanIndex = 0;  // npos when the saved state is no longer reachable
    std::vector<std::pair<int, Observer>> m_observers;
    int m_nextObserver = 1;
    int m_groupDepth = 0;
    bool m_groupOpen = false;  // the open group already has a step on the stack
    std::string m_groupText;
};

}  // namespace lvd::core
