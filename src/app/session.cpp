// SPDX-License-Identifier: Apache-2.0
#include "app/session.h"

#include <cstdlib>
#include <system_error>

#include "core/harness_io.h"
#include "core/uuid.h"
#include "core/validate.h"

namespace lvd::app {

namespace fs = std::filesystem;

Session::Session(QObject* parent) : QObject(parent), m_library(std::make_unique<lib::Library>()) {
    reloadLibrary();
}

Session::~Session() = default;

core::HarnessDocument* Session::harness(int index) {
    if (index < 0 || index >= harnessCount()) return nullptr;
    return m_harnesses[static_cast<std::size_t>(index)].doc.get();
}

const fs::path& Session::harnessFile(int index) const {
    static const fs::path kEmpty;
    if (index < 0 || index >= harnessCount()) return kEmpty;
    return m_harnesses[static_cast<std::size_t>(index)].file;
}

void Session::setCurrentIndex(int index) {
    if (index < 0 || index >= harnessCount() || index == m_current) return;
    m_current = index;
    emit currentChanged(index);
}

bool Session::modified() const {
    if (m_projectModified) return true;
    for (const Open& o : m_harnesses)
        if (o.doc->modified()) return true;
    return false;
}

QString Session::displayName() const {
    if (m_project) return QString::fromStdString(m_project->name);
    if (!m_harnesses.empty()) return QString::fromStdWString(m_harnesses.front().file.filename().wstring());
    return {};
}

void Session::setCompanyLibrary(const QString& dir) {
    if (dir == m_companyLibrary) return;
    m_companyLibrary = dir;
    reloadLibrary();
}

fs::path Session::companyLibraryDir() const {
    if (!m_companyLibrary.isEmpty()) return fs::path(m_companyLibrary.toStdWString());
    if (const char* env = std::getenv("LVDHARNESS_COMPANY_LIBRARY"); env && *env) return fs::path(env);
    return {};
}

core::Result<fs::path> Session::projectLibraryDir() {
    if (!m_project) return core::fail(core::ErrorCode::Unsupported, "a project library needs a project: open or create a project");
    if (m_project->libraries.empty()) {
        m_project->libraries.push_back("library");
        m_projectModified = true;
        emit projectChanged();
        emitModified();
    }
    const fs::path dir = (m_projectFile.parent_path() / fs::path(m_project->libraries.front())).lexically_normal();
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (ec) return core::fail(core::ErrorCode::Io, "cannot create " + dir.generic_string() + ": " + ec.message());
    return dir;
}

void Session::reloadLibrary() {
    const fs::path company = m_companyLibrary.isEmpty() ? fs::path{} : fs::path(m_companyLibrary.toStdWString());
    std::vector<std::string> projectLibs = m_project ? m_project->libraries : std::vector<std::string>{};
    m_library->load(lib::standardRoots(company, m_projectFile, projectLibs));
    emit libraryReloaded();
}

void Session::attach(Open& o) {
    core::HarnessDocument* doc = o.doc.get();
    doc->addObserver([this, doc](std::span<const core::Change> changes) {
        if (current() == doc) emit harnessChanged(std::vector<core::Change>(changes.begin(), changes.end()));
        emitModified();
    });
}

void Session::emitModified() {
    const bool m = modified();
    if (m != m_lastModified) {
        m_lastModified = m;
        emit modifiedChanged(m);
    }
}

void Session::close() {
    m_harnesses.clear();
    m_project.reset();
    m_projectFile.clear();
    m_projectModified = false;
    m_current = -1;
    reloadLibrary();
    emit sessionChanged();
    emit currentChanged(-1);
    emitModified();
}

core::Result<void> Session::newProject(const fs::path& projectFile) {
    const fs::path dir = projectFile.parent_path();
    std::error_code ec;
    if (fs::exists(projectFile, ec)) return core::fail(core::ErrorCode::Io, "the project file already exists");
    fs::create_directories(dir / "harnesses", ec);
    fs::create_directories(dir / "libraries", ec);
    if (ec) return core::fail(core::ErrorCode::Io, "cannot create the project folders: " + ec.message());
    core::Harness h;
    h.id = core::newUuid();
    h.info.title = "W1";
    core::Project p;
    p.id = core::newUuid();
    p.name = projectFile.stem().string();
    p.libraries = {"libraries"};
    p.harnesses = {"harnesses/W1" + std::string(core::kHarnessExtension)};
    if (auto r = core::saveHarnessFile(dir / p.harnesses[0], h); !r) return r;
    if (auto r = core::saveProjectFile(projectFile, p); !r) return r;
    return open(projectFile);
}

core::Result<void> Session::open(const fs::path& file) {
    if (core::hasExtension(file, core::kProjectExtension)) return openProject(file);
    return openHarnessOnly(file);
}

core::Result<void> Session::openProject(const fs::path& file) {
    auto p = core::loadProjectFile(file);
    if (!p) return std::unexpected(p.error());
    std::vector<Open> opened;
    for (const std::string& rel : p->harnesses) {
        const fs::path hf = (file.parent_path() / rel).lexically_normal();
        auto h = core::loadHarnessFile(hf);
        if (!h) return core::fail(h.error().code, rel + ": " + h.error().message);
        opened.push_back({hf, std::make_unique<core::HarnessDocument>(std::move(*h))});
    }
    close();
    m_project = std::make_unique<core::Project>(std::move(*p));
    m_projectFile = fs::absolute(file).lexically_normal();
    m_harnesses = std::move(opened);
    for (Open& o : m_harnesses) attach(o);
    reloadLibrary();
    m_current = m_harnesses.empty() ? -1 : 0;
    emit sessionChanged();
    emit currentChanged(m_current);
    emitModified();
    return {};
}

core::Result<void> Session::openHarnessOnly(const fs::path& file) {
    auto h = core::loadHarnessFile(file);
    if (!h) return std::unexpected(h.error());
    close();
    m_harnesses.push_back({fs::absolute(file).lexically_normal(), std::make_unique<core::HarnessDocument>(std::move(*h))});
    attach(m_harnesses.back());
    m_current = 0;
    emit sessionChanged();
    emit currentChanged(0);
    emitModified();
    return {};
}

core::Result<void> Session::setUnits(std::vector<core::Unit> units) {
    if (!m_project) return core::fail(core::ErrorCode::Unsupported, "units belong to a project: open or create a project");
    core::Project p = *m_project;
    p.units = std::move(units);
    for (core::Unit& u : p.units) {
        if (u.id.empty()) u.id = core::newUuid();
        for (core::UnitConnector& c : u.connectors)
            if (c.id.empty()) c.id = core::newUuid();
    }
    for (const core::Issue& i : core::validate(p))
        if (i.severity == core::Severity::Error) return core::fail(core::ErrorCode::InvalidFormat, i.message);
    if (p == *m_project) return {};
    *m_project = std::move(p);
    m_projectModified = true;
    emit projectChanged();
    emitModified();
    return {};
}

core::Result<void> Session::setProjectSettings(const core::ProjectSettings& settings) {
    if (!m_project) return core::fail(core::ErrorCode::Unsupported, "display units belong to a project: open or create a project");
    if ((settings.lengthUnit != "mm" && settings.lengthUnit != "in") || (settings.gaugeDisplay != "awg" && settings.gaugeDisplay != "mm2"))
        return core::fail(core::ErrorCode::InvalidFormat, "unknown display unit");
    if (settings == m_project->settings) return {};
    m_project->settings = settings;
    m_projectModified = true;
    emit projectChanged();
    emitModified();
    return {};
}

core::Result<void> Session::save() {
    if (m_project && m_projectModified) {
        if (auto r = core::saveProjectFile(m_projectFile, *m_project); !r) return r;
        m_projectModified = false;
    }
    for (Open& o : m_harnesses) {
        if (!o.doc->modified()) continue;
        if (auto r = core::saveHarnessFile(o.file, o.doc->harness()); !r)
            return core::fail(r.error().code, o.file.filename().string() + ": " + r.error().message);
        o.doc->markSaved();
    }
    discardAutosaves();  // PRJ-09: everything is in the files now
    emitModified();
    return {};
}

// ---- PRJ-09: autosave and recovery ------------------------------------------------------------------------------

fs::path Session::autosavePath(const fs::path& file) {
    fs::path p = file;
    p += ".autosave";
    return p;
}

core::Result<int> Session::autosave() {
    int written = 0;
    std::error_code ec;
    if (m_project && m_projectModified) {
        if (auto r = core::writeTextFileAtomic(autosavePath(m_projectFile), core::writeProject(*m_project)); !r) return std::unexpected(r.error());
        ++written;
    }
    for (const Open& o : m_harnesses) {
        const fs::path a = autosavePath(o.file);
        if (!o.doc->modified()) {
            fs::remove(a, ec);  // back to the saved state (undo): nothing to recover
            continue;
        }
        if (auto r = core::writeTextFileAtomic(a, core::writeHarness(o.doc->harness())); !r) return std::unexpected(r.error());
        ++written;
    }
    return written;
}

void Session::discardAutosaves() {
    std::error_code ec;
    if (!m_projectFile.empty()) fs::remove(autosavePath(m_projectFile), ec);
    for (const Open& o : m_harnesses) fs::remove(autosavePath(o.file), ec);
}

std::vector<fs::path> Session::recoverableFiles() const {
    std::vector<fs::path> out;
    auto newer = [](const fs::path& f) {
        std::error_code e1, e2;
        const fs::path a = autosavePath(f);
        if (!fs::exists(a, e1)) return false;
        const auto ta = fs::last_write_time(a, e1), tf = fs::last_write_time(f, e2);
        return !e1 && (e2 || ta > tf);
    };
    if (!m_projectFile.empty() && newer(m_projectFile)) out.push_back(m_projectFile);
    for (const Open& o : m_harnesses)
        if (newer(o.file)) out.push_back(o.file);
    return out;
}

core::Result<int> Session::recoverAutosaves() {
    int recovered = 0;
    std::string problems;
    for (const fs::path& f : recoverableFiles()) {
        const fs::path a = autosavePath(f);
        if (f == m_projectFile) {
            auto p = core::loadProjectFile(a);  // checked like any file (IO-07)
            if (!p) {
                problems += a.filename().string() + ": " + p.error().message + "; ";
                continue;
            }
            *m_project = std::move(*p);
            m_projectModified = true;
            ++recovered;
            continue;
        }
        for (Open& o : m_harnesses) {
            if (o.file != f) continue;
            auto h = core::loadHarnessFile(a);
            if (!h) {
                problems += a.filename().string() + ": " + h.error().message + "; ";
                break;
            }
            o.doc = std::make_unique<core::HarnessDocument>(std::move(*h));
            o.doc->markUnsaved();
            attach(o);
            ++recovered;
        }
    }
    if (recovered) {
        reloadLibrary();
        emit sessionChanged();
        emit currentChanged(m_current);
        emit projectChanged();
        emitModified();
    }
    if (!problems.empty()) return core::fail(core::ErrorCode::InvalidFormat, "not recovered: " + problems);
    return recovered;
}

core::Result<void> Session::addHarness(const QString& name) {
    if (!m_project) return core::fail(core::ErrorCode::Unsupported, "harnesses can only be added to a project");
    const std::string base = name.trimmed().toStdString();
    if (base.empty() || base.find_first_of("/\\:*?\"<>|") != std::string::npos)
        return core::fail(core::ErrorCode::InvalidFormat, "the name cannot be used as a file name");
    const std::string rel = "harnesses/" + base + std::string(core::kHarnessExtension);
    for (const std::string& existing : m_project->harnesses)
        if (existing == rel) return core::fail(core::ErrorCode::InvalidFormat, "a harness with this name exists");
    const fs::path file = (m_projectFile.parent_path() / rel).lexically_normal();
    std::error_code ec;
    if (fs::exists(file, ec)) return core::fail(core::ErrorCode::Io, "the file " + rel + " already exists");
    fs::create_directories(file.parent_path(), ec);
    core::Harness h;
    h.id = core::newUuid();
    h.info.title = base;
    if (auto r = core::saveHarnessFile(file, h); !r) return r;
    m_project->harnesses.push_back(rel);
    m_projectModified = true;
    m_harnesses.push_back({file, std::make_unique<core::HarnessDocument>(std::move(h))});
    attach(m_harnesses.back());
    emit sessionChanged();
    setCurrentIndex(harnessCount() - 1);
    emitModified();
    return {};
}

}  // namespace lvd::app
