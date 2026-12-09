// SPDX-License-Identifier: Apache-2.0
#pragma once
// The lvdHarness tools of the MCP server (SPEC AI-03..05) and the workspace they act on.
//
// A Workspace gives the tools the harness documents, the library and the project. FileWorkspace works on the files
// (lvdharness-cli mcp, AI-02); the application gives its open documents instead (AI-06). Every editing tool runs as
// one undo step of core::HarnessDocument through core/ops.h (PRJ-08) and then calls Workspace::changed().

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "core/document.h"
#include "core/error.h"
#include "core/harness.h"
#include "lib/library.h"
#include "mcp/server.h"

namespace lvd::mcp {

class Workspace {
public:
    virtual ~Workspace() = default;
    virtual const lib::Library& library() const = 0;
    virtual const core::Project* project() const = 0;
    // Names a tool call can use for a harness (title, else the file name), in project order.
    virtual std::vector<std::string> harnessNames() const = 0;
    // The document of the harness called `name` (title, part number or file name; empty: the only one, or the
    // current one when the workspace has a notion of it).
    virtual core::Result<core::HarnessDocument*> document(const std::string& name) = 0;
    // A tool changed `doc` or took a step back: the file workspace saves it. The text names where it went.
    virtual core::Result<std::string> changed(core::HarnessDocument& doc) = 0;

    // The project folder (or the folder of the harness file); relative paths given to the tools are inside it.
    virtual std::filesystem::path folder() const = 0;
    // Project edits (AI-08). The defaults say they are not possible here.
    // A new harness "harnesses/<fileName>.lvdhw" in the project; returns the name to give the tools for it.
    virtual core::Result<std::string> createHarness(const std::string& fileName);
    // Replaces the units of the project (PRJ-04), checked first; the text names where it went.
    virtual core::Result<std::string> setUnits(std::vector<core::Unit> units);
    // The project's own library folder (created, and added to the project, when it has none) (LIB-12).
    virtual core::Result<std::filesystem::path> projectLibraryDir();
    // Reads the library again after a part record was saved.
    virtual core::Result<void> reloadLibrary();
};

// Harnesses of a project file (.lvdhp) or one harness file (.lvdhw), saved after every change. A file changed on
// disk since it was read is read again before the next call (its undo history is then gone).
class FileWorkspace final : public Workspace {
public:
    struct Options {
        std::filesystem::path companyLibrary;           // empty: $LVDHARNESS_COMPANY_LIBRARY
        std::vector<lib::LibraryRoot> libraryRoots;     // empty: the standard roots (built-in, company, project)
    };
    static core::Result<std::unique_ptr<FileWorkspace>> open(const std::filesystem::path& file, const Options& options);

    const lib::Library& library() const override { return m_library; }
    const core::Project* project() const override { return m_project ? &*m_project : nullptr; }
    std::vector<std::string> harnessNames() const override;
    core::Result<core::HarnessDocument*> document(const std::string& name) override;
    core::Result<std::string> changed(core::HarnessDocument& doc) override;
    std::filesystem::path folder() const override;
    core::Result<std::string> createHarness(const std::string& fileName) override;
    core::Result<std::string> setUnits(std::vector<core::Unit> units) override;
    core::Result<std::filesystem::path> projectLibraryDir() override;
    core::Result<void> reloadLibrary() override;
    // The file given to open() and the harness file of `doc` (empty if not one of ours), for the drawing tools (AI-07).
    const std::filesystem::path& inputFile() const { return m_input; }
    std::filesystem::path fileOf(const core::HarnessDocument& doc) const;
    // Problems found when loading the library (shown on standard error by the CLI).
    const std::vector<lib::LoadIssue>& libraryIssues() const { return m_library.issues(); }

private:
    struct Entry {
        std::string name;
        std::filesystem::path file;
        std::unique_ptr<core::HarnessDocument> doc;
        std::filesystem::file_time_type stamp{};
    };
    FileWorkspace() = default;
    core::Result<void> load(Entry& e);

    core::Result<void> saveProject();

    lib::Library m_library;
    std::filesystem::path m_input;
    std::filesystem::path m_companyLibrary;
    std::vector<lib::LibraryRoot> m_fixedRoots;  // Options::libraryRoots
    std::optional<core::Project> m_project;
    std::vector<Entry> m_entries;
};

// Registers the harness tools on `server`. The workspace must outlive the server.
void addHarnessTools(Server& server, Workspace& workspace);

// What the server tells the model about lvdHarness (MCP "instructions").
std::string harnessInstructions();

}  // namespace lvd::mcp
