// SPDX-License-Identifier: Apache-2.0
#pragma once
// Help for a new user (UI-05): the user manual read inside the application, the example projects, the recent files
// and the welcome page shown while no project is open. Everything is local: the manual and the examples are
// installed next to the program (doc/manual, samples/) or found in the source tree during development (NFR-04).

#include <QDialog>
#include <QStringList>
#include <QWidget>

#include <filesystem>
#include <utility>
#include <vector>

class QLineEdit;
class QListWidget;
class QTextBrowser;

namespace lvd::app {

// The user manual (user-manual.md), empty if it is not installed.
std::filesystem::path manualFile();
// Example projects: {display name, .lvdhp file}, sorted by folder name.
std::vector<std::pair<QString, std::filesystem::path>> exampleProjects();

// Recently opened files, newest first (setting "recent/files", at most kMaxRecent).
constexpr int kMaxRecent = 8;
QStringList recentFiles();
void addRecentFile(const QString& file);
void removeRecentFile(const QString& file);
void clearRecentFiles();

// The manual in a text browser with a find field.
class ManualDialog final : public QDialog {
    Q_OBJECT

public:
    explicit ManualDialog(QWidget* parent = nullptr);
    // Moves to the first heading containing `text`; false if none.
    bool showSection(const QString& text);
    QTextBrowser* browser() const { return m_browser; }

private:
    QTextBrowser* m_browser = nullptr;
    QLineEdit* m_find = nullptr;
};

// Start page: new, open, recent files, examples, manual.
class WelcomePage final : public QWidget {
    Q_OBJECT

public:
    explicit WelcomePage(QWidget* parent = nullptr);
    void refresh();  // re-reads the recent files

signals:
    void newProjectRequested();
    void openRequested();
    void openFileRequested(const QString& file);
    void manualRequested();

private:
    QListWidget* m_recent = nullptr;
    QListWidget* m_examples = nullptr;
};

}  // namespace lvd::app
