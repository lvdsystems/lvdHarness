// SPDX-License-Identifier: Apache-2.0
#pragma once
// Command palette (UI-03): every action of the main window in one list, filtered as you type (all words must
// match, in any order), run with Enter or a double click. Disabled actions are listed greyed and cannot run.
// The caller can add commands that are not actions of the window, such as the buttons of the stage pages.

#include <QDialog>
#include <QList>

class QAction;
class QLineEdit;
class QListWidget;

namespace lvd::app {

class CommandPalette final : public QDialog {
    Q_OBJECT

public:
    // `extra`: more commands (owned by the caller), listed with those of the window.
    explicit CommandPalette(QWidget* window, const QList<QAction*>& extra = {});

    // The actions of `window` with a text, without separators, submenu holders and actions whose property
    // kSkipProperty is true, one per text, sorted.
    static QList<QAction*> commands(QWidget* window);
    static constexpr const char* kSkipProperty = "lvdPaletteSkip";
    // Display text of an action: its text without '&' and the trailing "...".
    static QString label(const QAction* a);

    void setFilter(const QString& text);
    int visibleCount() const;
    // Runs the current (or the first visible) enabled command; false when none.
    bool runCurrent();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    QWidget* m_window;
    QLineEdit* m_filter = nullptr;
    QListWidget* m_list = nullptr;
    QList<QAction*> m_actions;
};

}  // namespace lvd::app
