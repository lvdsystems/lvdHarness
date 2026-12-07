// SPDX-License-Identifier: Apache-2.0
#pragma once
// The open project (or single harness file), its harness documents and the part library (PRJ-01, PRJ-05).
// All editing of the current harness goes through current() (a core::HarnessDocument); the session turns
// document notifications into the Qt signal harnessChanged() so that every view can follow (NET-03).

#include <QObject>
#include <QString>

#include <filesystem>
#include <memory>
#include <vector>

#include "core/document.h"
#include "core/error.h"
#include "lib/library.h"

namespace lvd::app {

class Session : public QObject {
    Q_OBJECT

public:
    explicit Session(QObject* parent = nullptr);
    ~Session() override;

    // Creates <dir>/<name>.lvdhp with one empty harness W1 and opens it.
    core::Result<void> newProject(const std::filesystem::path& projectFile);
    // Opens a project (.lvdhp) or a single harness (.lvdhw) by extension.
    core::Result<void> open(const std::filesystem::path& file);
    // Writes the project file and every modified harness (atomic saves, PRJ-09).
    core::Result<void> save();
    // Adds a new empty harness file to the project and makes it current.
    core::Result<void> addHarness(const QString& name);
    // Replaces the project's units and their connectors (PRJ-04); empty ids get new UUIDs. Checked with
    // core::validate(Project); saved with the project. Not part of the harness undo history.
    core::Result<void> setUnits(std::vector<core::Unit> units);
    // PRJ-10: display units of the project (length "mm"/"in", gauge "awg"/"mm2"); saved with the project.
    core::Result<void> setProjectSettings(const core::ProjectSettings& settings);
    void close();

    bool isOpen() const { return !m_harnesses.empty(); }
    bool hasProject() const { return m_project != nullptr; }
    const core::Project* project() const { return m_project.get(); }
    const std::filesystem::path& projectFile() const { return m_projectFile; }

    int harnessCount() const { return static_cast<int>(m_harnesses.size()); }
    core::HarnessDocument* harness(int index);
    const std::filesystem::path& harnessFile(int index) const;
    int currentIndex() const { return m_current; }
    void setCurrentIndex(int index);
    core::HarnessDocument* current() { return m_current >= 0 ? harness(m_current) : nullptr; }

    bool modified() const;
    QString displayName() const;  // project name, or the harness file name

    // ---- PRJ-09: autosave and recovery. The user's files are never written by these. ----
    // "<file>.autosave" beside a harness or project file.
    static std::filesystem::path autosavePath(const std::filesystem::path& file);
    // Writes every modified harness (and the project) to its autosave file; removes autosaves left by harnesses that
    // are no longer modified. Returns how many were written.
    core::Result<int> autosave();
    // Deletes the autosave files of the open files (after a save, or when changes are discarded on close).
    void discardAutosaves();
    // Files of the session with an autosave newer than themselves: work not saved when the program stopped.
    std::vector<std::filesystem::path> recoverableFiles() const;
    // Replaces the open harnesses (and project) that have a newer autosave with its content, marked as not saved;
    // a broken autosave is reported and left alone. Returns how many were recovered.
    core::Result<int> recoverAutosaves();

    lib::Library& library() { return *m_library; }
    void reloadLibrary();
    QString companyLibrary() const { return m_companyLibrary; }
    void setCompanyLibrary(const QString& dir);
    // LIB-12: the shared company library folder (setting, else $LVDHARNESS_COMPANY_LIBRARY); empty when none.
    std::filesystem::path companyLibraryDir() const;
    // LIB-12: the project's own library folder for custom parts: its first library folder, else "library" next to
    // the project file, added to the project (saved with it) and created. Fails without a project.
    core::Result<std::filesystem::path> projectLibraryDir();

signals:
    void sessionChanged();  // opened, closed, harness list changed
    void currentChanged(int index);
    // The current harness changed (edits, undo, redo). Not emitted for other harnesses.
    void harnessChanged(const std::vector<lvd::core::Change>& changes);
    void modifiedChanged(bool modified);
    void libraryReloaded();
    void projectChanged();  // units edited

private:
    struct Open {
        std::filesystem::path file;
        std::unique_ptr<core::HarnessDocument> doc;
    };
    core::Result<void> openProject(const std::filesystem::path& file);
    core::Result<void> openHarnessOnly(const std::filesystem::path& file);
    void attach(Open& o);
    void emitModified();

    std::unique_ptr<core::Project> m_project;
    std::filesystem::path m_projectFile;
    bool m_projectModified = false;
    std::vector<Open> m_harnesses;
    int m_current = -1;
    bool m_lastModified = false;
    std::unique_ptr<lib::Library> m_library;
    QString m_companyLibrary;
};

}  // namespace lvd::app
