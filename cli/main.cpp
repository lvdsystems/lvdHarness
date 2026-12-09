// SPDX-License-Identifier: Apache-2.0
// lvdharness-cli: headless checks, conversions and scripting (SPEC SCR-03).
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

#include "bom/bom.h"
#include "checks/checks.h"
#include "exchange/production.h"
#include "exchange/connection_list.h"
#include "exchange/wirelist.h"
#include "table/table.h"
#include "core/compare.h"
#include "core/harness_io.h"
#include "core/units.h"
#include "core/uuid.h"
#include "core/validate.h"
#include "infra/log.h"
#include "lib/library.h"
#include "lvd/version.h"
#include "mcp/agent_session.h"
#include "mcp/harness_tools.h"
#include "mcp/lua_tools.h"
#include "mcp/reference.h"
#include "mcp/pipe_relay.h"
#include "mcp/server.h"
#include "core/document.h"
#ifdef LVD_CLI_DRAWING
#include "drawing_cmd.h"
#endif
#include "route3d/harness3d.h"
#include "route3d/step_export.h"
#include "script/api_docs.h"
#include "script/api_json.h"
#include "script/engine.h"

namespace fs = std::filesystem;
using namespace lvd;

namespace {

int g_argc = 0;         // for Qt, started by the drawing commands only
char** g_argv = nullptr;
constexpr int kOk = 0;
constexpr int kFailed = 1;  // the command ran and found problems
constexpr int kUsage = 2;   // bad command line or unreadable input

void usage() {
    std::cout << "lvdharness-cli " LVD_VERSION_FULL "\n\n"
                 "Usage:\n"
                 "  lvdharness-cli version\n"
                 "  lvdharness-cli new <folder> <name>            create a project with one empty harness\n"
                 "  lvdharness-cli check <file.lvdhp|file.lvdhw>   validate files and part references\n"
                 "  lvdharness-cli resave <file> [--check]         rewrite in canonical form (--check: only report)\n"
                 "  lvdharness-cli resave <file.lvdhw> --lengths-from-3d [--project p]  ... with free segment lengths from 3D (R3D-08)\n"
                 "  lvdharness-cli lib list                        list generators and part records\n"
                 "  lvdharness-cli lib show <part number>          resolve a part and print its definition\n"
                 "  lvdharness-cli lib test                        run the library self test (LIB-11)\n"
                 "  lvdharness-cli bom <file.lvdhw> [--out f.xlsx|f.csv|f.json] [--template engineering|purchasing|file.json]\n"
                 "                                                 derived BOM (BOM-01..07)\n"
                 "  lvdharness-cli bom <project.lvdhp> [--out ...]  project BOM, quantities per harness (BOM-08)\n"
                 "  lvdharness-cli diff <old.lvdhw> <new.lvdhw> [--out f.csv|f.xlsx]  revision compare (PRJ-07)\n"
                 "  lvdharness-cli wirelist <file.lvdhw> [--out f.xlsx|f.csv]  wire list export (IO-02)\n"
                 "  lvdharness-cli cutlist <file.lvdhw> [--out f.xlsx|f.csv]   cut list with strip and tools (DRW-05)\n"
                 "  lvdharness-cli pinout <file.lvdhw> [--out f.xlsx|f.csv]    pin-out table per connector (DRW-06)\n"
                 "  lvdharness-cli connlist <file.lvdhw> [--out f.xlsx|f.csv] [--no-unused]\n"
                 "                                                 connection list workbook, free pins as N.C. rows unless --no-unused (IO-08)\n"
                 "  lvdharness-cli step <file.lvdhw> <out.step> [--with-context] [--wires]\n"
                 "                                                 STEP AP242 of the harness in 3D, optionally with its context (STP-01..04)\n"
                 "  lvdharness-cli drawing <file.lvdhw|file.lvdhp> --out <f.pdf|f.svg|f.dxf|f.png|folder> [--format pdf|svg|dxf|png]\n"
                 "                 [--sheet 1,3-4] [--size A3] [--dpi 150] [--harness <name|pn>]\n"
                 "                                                 drawing sheets as in the Drawings stage; svg, dxf, png: one file\n"
                 "                                                 per sheet; a project gives one set per harness in a folder (DRW-11)\n"
                 "  lvdharness-cli import-wirelist <file.lvdhw> <list.csv> [--apply]\n"
                 "                                                 preview, or apply and save, a wire list import (IO-01)\n"
                 "  lvdharness-cli script <file.lua> [args...]     run a Lua script\n"
                 "    [--project <file.lvdhp>]                     with lvd.tool: the harness tools on the project\n"
                 "  lvdharness-cli script --eval <code>\n"
                 "  lvdharness-cli luadoc [--check <file>]         print or check the Lua API reference\n"
                 "  lvdharness-cli mcpdoc [--check <file>]         print or check the MCP tool reference (AI-08)\n"
                 "  lvdharness-cli mcp <file.lvdhp|file.lvdhw>     MCP server on stdin/stdout for AI agents (AI-02)\n"
                 "  lvdharness-cli mcp --connect <socket> --token <t>  the same on the documents open in the application (AI-06)\n"
                 "  lvdharness-cli mcp --connect auto               the same, found by itself while the application lets agents connect (AI-12)\n\n"
                 "Library options (check, lib): --company <folder>  --project <file.lvdhp>\n"
                 "Units of bom, wirelist, cutlist, pinout, connlist (PRJ-10): those of --project, or --inches (BOM lengths in feet)\n"
                 "  and --mm2 (wire sizes as cross-sections); millimetres and AWG otherwise\n";
}

struct Args {
    std::vector<std::string> positional;
    std::string company;
    std::string project;
    bool check = false;
    std::string checkFile;
    std::string eval;
    std::string out;
    std::string templ;  // --template
    bool apply = false;
    bool withContext = false;  // step
    bool wires = false;        // step: bundles as individual wires (STP-03)
    bool noUnused = false;     // connlist: without the N.C. rows of the free pins
    bool inches = false;       // PRJ-10: lengths in inches (BOM in feet)
    bool mm2 = false;          // PRJ-10: wire sizes in mm²
    std::string connect;       // mcp: the running application's local socket (AI-06)
    std::string token;         // mcp: its session token
    bool lengthsFrom3d = false;  // resave: free segment lengths from the 3D paths (R3D-08)
    std::string format;          // drawing: pdf, svg, dxf, png (DRW-11)
    std::string sheets;          // drawing: "1,3-4"
    std::string size;            // drawing: sheet size
    std::string dpi;             // drawing: png resolution
    std::string harness;         // drawing: one harness of a project
};

std::optional<Args> parseArgs(int argc, char** argv, int first) {
    Args a;
    for (int i = first; i < argc; ++i) {
        const std::string_view s = argv[i];
        auto value = [&](std::string& out) {
            if (i + 1 >= argc) return false;
            out = argv[++i];
            return true;
        };
        if (s == "--company") {
            if (!value(a.company)) return std::nullopt;
        } else if (s == "--project") {
            if (!value(a.project)) return std::nullopt;
        } else if (s == "--eval") {
            if (!value(a.eval)) return std::nullopt;
        } else if (s == "--out") {
            if (!value(a.out)) return std::nullopt;
        } else if (s == "--template") {
            if (!value(a.templ)) return std::nullopt;
        } else if (s == "--connect") {
            if (!value(a.connect)) return std::nullopt;
        } else if (s == "--token") {
            if (!value(a.token)) return std::nullopt;
        } else if (s == "--format") {
            if (!value(a.format)) return std::nullopt;
        } else if (s == "--sheet") {
            if (!value(a.sheets)) return std::nullopt;
        } else if (s == "--size") {
            if (!value(a.size)) return std::nullopt;
        } else if (s == "--dpi") {
            if (!value(a.dpi)) return std::nullopt;
        } else if (s == "--harness") {
            if (!value(a.harness)) return std::nullopt;
        } else if (s == "--apply") {
            a.apply = true;
        } else if (s == "--with-context") {
            a.withContext = true;
        } else if (s == "--no-unused") {
            a.noUnused = true;
        } else if (s == "--wires") {
            a.wires = true;
        } else if (s == "--inches") {
            a.inches = true;
        } else if (s == "--mm2") {
            a.mm2 = true;
        } else if (s == "--lengths-from-3d") {
            a.lengthsFrom3d = true;
        } else if (s == "--check") {
            a.check = true;
            if (i + 1 < argc && std::string_view(argv[i + 1]).substr(0, 2) != "--") a.checkFile = argv[++i];
        } else {
            a.positional.emplace_back(s);
        }
    }
    return a;
}

void printIssues(const std::string& file, const std::vector<core::Issue>& issues, int& errors, int& warnings) {
    for (const core::Issue& i : issues) {
        const bool err = i.severity == core::Severity::Error;
        if (!i.waived.empty()) {  // CHK-11: listed, not counted
            std::cout << file << ": waived: " << i.message << " [" << i.code << "] (" << i.waived << ")\n";
            continue;
        }
        (err ? errors : warnings)++;
        std::cout << file << ": " << (err ? "error" : "warning") << ": " << i.message;
        if (!i.code.empty()) std::cout << " [" << i.code << "]";
        std::cout << "\n";
    }
}

// PRJ-10: the units of the outputs: those of --project (or of `project`), then --inches and --mm2.
core::Units unitsOf(const Args& a, const core::Project* project = nullptr) {
    core::Units u;
    std::optional<core::Project> loaded;
    if (!project && !a.project.empty())
        if (auto p = core::loadProjectFile(a.project)) loaded = std::move(*p);
    if (project || loaded) u = core::Units::of((project ? *project : *loaded).settings);
    if (a.inches) u.inches = true;
    if (a.mm2) u.mm2 = true;
    return u;
}

void loadLibrary(lib::Library& library, const Args& a, const core::Project* project, const fs::path& projectFile) {
    std::vector<std::string> libs = project ? project->libraries : std::vector<std::string>{};
    library.load(lib::standardRoots(a.company, projectFile, libs));
    for (const lib::LoadIssue& i : library.issues()) std::cout << i.file << ": library: " << i.message << "\n";
}

int cmdCheck(const Args& a) {
    if (a.positional.size() != 1) return usage(), kUsage;
    const fs::path file = a.positional[0];
    int errors = 0, warnings = 0;
    lib::Library library;
    std::optional<core::Project> project;
    fs::path projectFile;
    std::vector<fs::path> harnessFiles;

    auto loadProject = [&](const fs::path& pf) -> bool {
        core::ReadReport rep;
        auto p = core::loadProjectFile(pf, &rep);
        if (!p) {
            std::cout << pf.generic_string() << ": error: " << p.error().message << "\n";
            return false;
        }
        for (const std::string& w : rep.warnings) std::cout << pf.generic_string() << ": warning: " << w << "\n";
        warnings += static_cast<int>(rep.warnings.size());
        printIssues(pf.generic_string(), core::validate(*p), errors, warnings);
        project = std::move(*p);
        projectFile = pf;
        return true;
    };

    if (core::hasExtension(file, core::kProjectExtension)) {
        if (!loadProject(file)) return kFailed;
        for (const std::string& rel : project->harnesses) harnessFiles.push_back(file.parent_path() / rel);
    } else {
        if (!a.project.empty() && !loadProject(a.project)) return kFailed;
        harnessFiles.push_back(file);
    }
    loadLibrary(library, a, project ? &*project : nullptr, projectFile);

    for (const fs::path& hf : harnessFiles) {
        core::ReadReport hr;
        auto h = core::loadHarnessFile(hf, &hr);
        if (!h) {
            ++errors;
            std::cout << hf.generic_string() << ": error: " << h.error().message << "\n";
            continue;
        }
        for (const std::string& w : hr.warnings) std::cout << hf.generic_string() << ": warning: " << w << "\n";
        warnings += static_cast<int>(hr.warnings.size());
        printIssues(hf.generic_string(), checks::run(*h, library, project ? &*project : nullptr), errors, warnings);
    }
    std::cout << errors << " error(s), " << warnings << " warning(s)\n";
    return errors ? kFailed : kOk;
}

// Loads a harness and the library (with the project's layers when --project is given).
std::optional<core::Harness> loadForOutput(const Args& a, const fs::path& file, lib::Library& library) {
    auto h = core::loadHarnessFile(file);
    if (!h) {
        std::cout << file.generic_string() << ": error: " << h.error().message << "\n";
        return std::nullopt;
    }
    std::optional<core::Project> project;
    if (!a.project.empty())
        if (auto p = core::loadProjectFile(a.project)) project = std::move(*p);
    loadLibrary(library, a, project ? &*project : nullptr, a.project);
    return std::move(*h);
}

// Prints the sheet as CSV, or writes it to --out (.csv or .xlsx).
int emitSheet(const Args& a, const table::Sheet& sheet) {
    if (a.out.empty()) {
#ifdef _WIN32
        // The CSV already ends its lines with CRLF: text mode would write CR CR LF to a redirected file.
        std::cout.flush();
        _setmode(_fileno(stdout), _O_BINARY);
#endif
        std::cout << table::toCsv(sheet);
        std::cout.flush();
        return kOk;
    }
    const fs::path out = a.out;
    core::Result<void> r;
    if (out.extension() == ".xlsx") {
        auto x = table::toXlsx({sheet});
        if (!x) r = std::unexpected(x.error());
        else r = table::writeBinaryFileAtomic(out.generic_string(), *x);
    } else {
        r = core::writeTextFileAtomic(out, table::toCsv(sheet));
    }
    if (!r) {
        std::cout << "error: " << r.error().message << "\n";
        return kFailed;
    }
    std::cout << "wrote " << out.generic_string() << "\n";
    return kOk;
}

// --template: a built-in name ("engineering", "purchasing") or a template file (BOM-06).
std::optional<bom::Template> bomTemplate(const std::string& spec) {
    for (const bom::Template& t : bom::builtinTemplates())
        if (t.name == (spec.empty() ? "engineering" : spec)) return t;
    auto text = core::readTextFile(fs::path(spec));
    if (!text) {
        std::cout << "error: " << spec << " is not a built-in template (engineering, purchasing) nor a readable file\n";
        return std::nullopt;
    }
    auto t = bom::templateFromJson(*text);
    if (!t) {
        std::cout << spec << ": error: " << t.error().message << "\n";
        return std::nullopt;
    }
    return *t;
}

int cmdBom(const Args& a) {
    if (a.positional.size() != 1) return usage(), kUsage;
    const auto tpl = bomTemplate(a.templ);
    if (!tpl) return kUsage;
    const fs::path file = a.positional[0];
    lib::Library library;
    if (core::hasExtension(file, core::kProjectExtension)) {  // BOM-08: project BOM, one quantity column per harness
        auto p = core::loadProjectFile(file);
        if (!p) {
            std::cout << file.generic_string() << ": error: " << p.error().message << "\n";
            return kFailed;
        }
        loadLibrary(library, a, &*p, file);
        bom::Options options;
        options.feet = unitsOf(a, &*p).inches;
        std::vector<std::pair<std::string, bom::Bom>> all;
        for (const std::string& rel : p->harnesses) {
            auto h = core::loadHarnessFile(file.parent_path() / rel);
            if (!h) {
                std::cout << rel << ": error: " << h.error().message << "\n";
                return kFailed;
            }
            all.emplace_back(h->info.partNumber.empty() ? fs::path(rel).stem().string() : h->info.partNumber, bom::derive(*h, library, options));
        }
        return emitSheet(a, bom::projectSheet(all));
    }
    auto h = loadForOutput(a, file, library);
    if (!h) return kFailed;
    bom::Options options;
    options.feet = unitsOf(a).inches;
    const bom::Bom b = bom::derive(*h, library, options);
    for (const std::string& w : b.warnings) std::cerr << "warning: " << w << "\n";
    if (!a.out.empty() && fs::path(a.out).extension() == ".json") {  // BOM-07
        if (auto r = core::writeTextFileAtomic(a.out, bom::toJson(b, h->info.partNumber)); !r) {
            std::cout << "error: " << r.error().message << "\n";
            return kFailed;
        }
        std::cout << "wrote " << a.out << "\n";
        return kOk;
    }
    return emitSheet(a, bom::toSheet(b, *tpl));
}

// PRJ-07: what changed from the first harness file to the second. Exit 0 when equal, 1 when different.
int cmdDiff(const Args& a) {
    if (a.positional.size() != 2) return usage(), kUsage;
    auto older = core::loadHarnessFile(a.positional[0]);
    auto newer = core::loadHarnessFile(a.positional[1]);
    for (const auto* h : {&older, &newer})
        if (!*h) {
            std::cout << "error: " << h->error().message << "\n";
            return kUsage;
        }
    const auto diffs = core::compare(*older, *newer);
    table::Sheet s;
    s.name = "Changes";
    s.headers = {"Change", "Object", "Name", "Details"};
    for (const core::Difference& d : diffs)
        s.rows.push_back({table::Cell::of(std::string(core::toString(d.kind))), table::Cell::of(d.object), table::Cell::of(d.name),
                          table::Cell::of(d.detail)});
    if (a.out.empty() && diffs.empty()) std::cout << "no differences\n";
    else if (const int rc = emitSheet(a, s); rc != kOk) return rc;
    return diffs.empty() ? kOk : kFailed;
}

int cmdWirelist(const Args& a) {
    if (a.positional.size() != 1) return usage(), kUsage;
    lib::Library library;
    auto h = loadForOutput(a, a.positional[0], library);
    if (!h) return kFailed;
    return emitSheet(a, exchange::wireListSheet(*h, &library, unitsOf(a)));
}

// STP-01..04: the harness in 3D as a STEP AP242 assembly; --with-context adds the mechanical context it links, --wires
// writes every bundle as its individual wires (STP-03).
int cmdStep(const Args& a) {
    if (a.positional.size() != 2) return usage(), kUsage;
    lib::Library library;
    const fs::path harnessFile = a.positional[0];
    auto h = loadForOutput(a, a.positional[0], library);
    if (!h) return kFailed;
    route3d::StepExportOptions opt;
    opt.individualWires = a.wires;
    if (a.withContext) {
        if (!h->context) {
            std::cout << "error: the harness has no mechanical context\n";
            return kFailed;
        }
        const std::string& rel = h->context->file;
        opt.context = (harnessFile.parent_path() / fs::path(std::u8string(rel.begin(), rel.end()))).lexically_normal();
    }
    const fs::path out = a.positional[1];
    auto r = route3d::exportHarnessStep(*h, &library, out, opt);
    if (!r) {
        std::cout << "error: " << r.error().message << "\n";
        return kFailed;
    }
    std::cout << "wrote " << out.generic_string() << ": " << r->bundles << " bundle(s), ";
    if (a.wires) std::cout << r->wires << " wire(s), ";
    std::cout << r->coverings << " covering(s), " << r->bodies << " bod" << (r->bodies == 1 ? "y" : "ies") << (r->withContext ? ", with the mechanical context" : "") << "\n";
    return kOk;
}

int cmdCutlist(const Args& a) {
    if (a.positional.size() != 1) return usage(), kUsage;
    lib::Library library;
    auto h = loadForOutput(a, a.positional[0], library);
    if (!h) return kFailed;
    return emitSheet(a, exchange::cutListSheet(*h, &library, unitsOf(a)));
}

// One worksheet per connector in XLSX; in CSV the tables follow each other, each after a line with its name.
int cmdPinout(const Args& a) {
    if (a.positional.size() != 1) return usage(), kUsage;
    lib::Library library;
    auto h = loadForOutput(a, a.positional[0], library);
    if (!h) return kFailed;
    const std::vector<table::Sheet> sheets = exchange::pinoutSheets(*h, &library, unitsOf(a));
    const fs::path out = a.out;
    if (!a.out.empty() && out.extension() == ".xlsx") {
        auto x = table::toXlsx(sheets);
        core::Result<void> r = x ? table::writeBinaryFileAtomic(out.generic_string(), *x) : core::Result<void>(std::unexpected(x.error()));
        if (!r) {
            std::cout << "error: " << r.error().message << "\n";
            return kFailed;
        }
        std::cout << "wrote " << out.generic_string() << "\n";
        return kOk;
    }
    table::Sheet all;
    all.name = "Pin-out";
    for (const table::Sheet& s : sheets) {
        if (all.headers.empty()) all.headers = s.headers;
        else all.rows.push_back({});
        all.rows.push_back({table::Cell::of(s.name)});
        all.rows.insert(all.rows.end(), s.rows.begin(), s.rows.end());
    }
    return emitSheet(a, all);
}

// IO-08: the connection list workbook (HEADER and connections sheets); CSV gets the connections sheet only.
int cmdConnlist(const Args& a) {
    if (a.positional.size() != 1) return usage(), kUsage;
    lib::Library library;
    auto h = loadForOutput(a, a.positional[0], library);
    if (!h) return kFailed;
    exchange::ConnectionListInfo info;
    info.unusedPins = !a.noUnused;
    if (!a.project.empty())
        if (auto p = core::loadProjectFile(a.project)) info.project = p->name;
    const std::vector<table::Sheet> sheets = exchange::connectionListSheets(*h, &library, unitsOf(a), info);
    const fs::path out = a.out;
    if (!a.out.empty() && out.extension() == ".xlsx") {
        auto x = table::toXlsx(sheets, {.title = h->info.partNumber});
        core::Result<void> r = x ? table::writeBinaryFileAtomic(out.generic_string(), *x) : core::Result<void>(std::unexpected(x.error()));
        if (!r) {
            std::cout << "error: " << r.error().message << "\n";
            return kFailed;
        }
        std::cout << "wrote " << out.generic_string() << "\n";
        return kOk;
    }
    return emitSheet(a, sheets.back());
}

int cmdImportWirelist(const Args& a) {
    if (a.positional.size() != 2) return usage(), kUsage;
    const fs::path harnessFile = a.positional[0];
    lib::Library library;
    auto h = loadForOutput(a, harnessFile, library);
    if (!h) return kFailed;
    auto rows = table::readRowsFile(fs::path(a.positional[1]));
    if (!rows || rows->empty()) {
        std::cout << a.positional[1] << ": error: " << (rows ? std::string("empty file") : rows.error().message) << "\n";
        return kFailed;
    }
    const exchange::ColumnMap map = exchange::guessColumns(rows->front());
    rows->erase(rows->begin());
    const exchange::ImportPlan plan = exchange::planImport(*h, *rows, map, &library);
    std::cout << plan.added.size() << " wire(s) to add, " << plan.changed.size() << " to change, " << plan.unchanged
              << " unchanged, " << plan.newConnectors.size() << " connector(s) to create, " << plan.errors.size()
              << " row(s) rejected\n";
    for (const exchange::RowError& e : plan.errors) std::cout << "  row " << e.row << ": " << e.message << "\n";
    if (!a.apply) return plan.errors.empty() ? kOk : kFailed;
    core::HarnessDocument doc(std::move(*h));
    exchange::applyImport(doc, plan);
    if (auto r = core::saveHarnessFile(harnessFile, doc.harness()); !r) {
        std::cout << "error: " << r.error().message << "\n";
        return kFailed;
    }
    std::cout << "saved " << harnessFile.generic_string() << "\n";
    return plan.errors.empty() ? kOk : kFailed;
}

int cmdResave(const Args& a) {
    if (a.positional.size() != 1) return usage(), kUsage;
    const fs::path file = a.positional[0];
    auto original = core::readTextFile(file);
    if (!original) {
        std::cout << file.generic_string() << ": error: " << original.error().message << "\n";
        return kUsage;
    }
    std::string canonical;
    if (core::hasExtension(file, core::kProjectExtension)) {
        auto p = core::readProject(*original);
        if (!p) {
            std::cout << file.generic_string() << ": error: " << p.error().message << "\n";
            return kFailed;
        }
        canonical = core::writeProject(*p);
    } else {
        auto h = core::readHarness(*original);
        if (!h) {
            std::cout << file.generic_string() << ": error: " << h.error().message << "\n";
            return kFailed;
        }
        if (a.lengthsFrom3d) {  // R3D-08: free segment lengths and Auto wire lengths as the 3D paths give them now
            lib::Library library;
            std::optional<core::Project> project;
            if (!a.project.empty())
                if (auto p = core::loadProjectFile(a.project)) project = std::move(*p);
            loadLibrary(library, a, project ? &*project : nullptr, a.project);
            core::HarnessDocument doc(std::move(*h));
            for (const std::string& n : route3d::updateLengthsFrom3d(doc, &library)) std::cout << file.generic_string() << ": " << n << " length from 3D\n";
            h = doc.harness();
        }
        canonical = core::writeHarness(*h);
    }
    if (canonical == *original) {
        std::cout << file.generic_string() << ": already canonical\n";
        return kOk;
    }
    if (a.check) {
        std::cout << file.generic_string() << ": not in canonical form\n";
        return kFailed;
    }
    if (auto w = core::writeTextFileAtomic(file, canonical); !w) {
        std::cout << file.generic_string() << ": error: " << w.error().message << "\n";
        return kFailed;
    }
    std::cout << file.generic_string() << ": rewritten\n";
    return kOk;
}

int cmdNew(const Args& a) {
    if (a.positional.size() != 2) return usage(), kUsage;
    const fs::path dir = a.positional[0];
    const std::string name = a.positional[1];
    std::error_code ec;
    if (fs::exists(dir / (name + std::string(core::kProjectExtension)), ec)) {
        std::cout << "error: the project file already exists\n";
        return kFailed;
    }
    fs::create_directories(dir / "harnesses", ec);
    fs::create_directories(dir / "libraries", ec);
    if (ec) {
        std::cout << "error: cannot create the project folders: " << ec.message() << "\n";
        return kFailed;
    }
    core::Harness h;
    h.id = core::newUuid();
    h.info.title = "W1";
    core::Project p;
    p.id = core::newUuid();
    p.name = name;
    p.libraries = {"libraries"};
    p.harnesses = {"harnesses/W1" + std::string(core::kHarnessExtension)};
    if (auto r = core::saveHarnessFile(dir / p.harnesses[0], h); !r) {
        std::cout << "error: " << r.error().message << "\n";
        return kFailed;
    }
    if (auto r = core::saveProjectFile(dir / (name + std::string(core::kProjectExtension)), p); !r) {
        std::cout << "error: " << r.error().message << "\n";
        return kFailed;
    }
    std::cout << "created " << (dir / (name + std::string(core::kProjectExtension))).generic_string() << "\n";
    return kOk;
}

int cmdLib(const Args& a) {
    if (a.positional.empty()) return usage(), kUsage;
    const std::string& sub = a.positional[0];
    std::optional<core::Project> project;
    if (!a.project.empty()) {
        auto p = core::loadProjectFile(a.project);
        if (!p) {
            std::cout << a.project << ": error: " << p.error().message << "\n";
            return kUsage;
        }
        project = std::move(*p);
    }
    lib::Library library;
    loadLibrary(library, a, project ? &*project : nullptr, a.project);

    if (sub == "list" && a.positional.size() == 1) {
        for (const lib::GeneratorInfo& g : library.generators()) {
            std::cout << "generator " << g.id << "  [" << lib::toString(g.layer) << "] " << lib::toString(g.kind) << "  "
                      << g.family << " - " << g.description << "\n";
            for (const lib::OptionDef& o : g.options) {
                std::cout << "    " << o.key << ":";
                for (const lib::OptionValue& v : o.values) std::cout << " " << v.value;
                std::cout << "\n";
            }
        }
        for (const lib::Part& p : library.records())
            std::cout << "part " << p.mpn << "  [" << lib::toString(p.layer) << "] " << lib::toString(p.kind) << "  "
                      << p.description << "\n";
        return library.issues().empty() ? kOk : kFailed;
    }
    if (sub == "show" && a.positional.size() == 2) {
        auto p = library.find(a.positional[1]);
        if (!p) {
            std::cout << "error: " << p.error().message << "\n";
            return kFailed;
        }
        core::Json j = lib::toJson(*p);
        if (!p->generator.empty()) j.set("generator", p->generator);
        j.set("layer", std::string(lib::toString(p->layer)));
        std::cout << j.dumpPretty();
        return kOk;
    }
    if (sub == "test" && a.positional.size() == 1) {
        const auto issues = library.selfTest();
        for (const lib::LoadIssue& i : issues) std::cout << i.file << ": " << i.message << "\n";
        std::cout << library.generators().size() << " generator(s), " << library.records().size() << " record(s), "
                  << (issues.size() + library.issues().size()) << " problem(s)\n";
        return issues.empty() && library.issues().empty() ? kOk : kFailed;
    }
    usage();
    return kUsage;
}

int cmdScript(const Args& a) {
    script::RunRequest req;
    script::EngineConfig cfg;
    cfg.appVersion = LVD_VERSION_FULL;
    cfg.apis = {&script::jsonApi(), &mcp::toolsLuaApi()};
    // SCR-02, AI-08: with a project, lvd.tool runs the harness tools on its files.
    std::unique_ptr<mcp::FileWorkspace> ws;
    std::optional<mcp::Server> server;
    if (!a.project.empty()) {
        mcp::FileWorkspace::Options options;
        options.companyLibrary = a.company;
        auto opened = mcp::FileWorkspace::open(a.project, options);
        if (!opened) {
            std::cerr << a.project << ": error: " << opened.error().message << "\n";
            return kUsage;
        }
        ws = std::move(*opened);
        for (const lib::LoadIssue& i : ws->libraryIssues()) std::cerr << i.file << ": library: " << i.message << "\n";
        server.emplace("lvdharness", LVD_VERSION_FULL);
        mcp::addHarnessTools(*server, *ws);
#ifdef LVD_CLI_DRAWING
        addCliDrawingTools(*server, *ws, a.company, g_argc, g_argv);  // AI-07
#endif
        cfg.hostContext = &*server;
    }
    std::error_code ec;
    if (!a.eval.empty()) {
        req.source = a.eval;
        req.chunkName = "eval";
        req.replMode = true;
        req.args = a.positional;
        cfg.files = script::FileAccess::underRoots({fs::current_path(ec)}, {fs::current_path(ec)});
    } else {
        if (a.positional.empty()) return usage(), kUsage;
        const fs::path file = a.positional[0];
        auto text = core::readTextFile(file, std::size_t{4} << 20);
        if (!text) {
            std::cout << file.generic_string() << ": error: " << text.error().message << "\n";
            return kUsage;
        }
        req.source = std::move(*text);
        req.chunkName = file.filename().string();
        req.args.assign(a.positional.begin() + 1, a.positional.end());
        const fs::path dir = fs::absolute(file, ec).parent_path();
        cfg.files = script::FileAccess::underRoots({dir, fs::current_path(ec)}, {fs::current_path(ec)});
    }
    req.onOutput = [](std::string_view text) { std::cout << text << std::flush; };
    script::Engine engine(std::move(cfg));
    auto out = engine.run(req);
    if (!out) {
        std::cerr << out.error().format() << "\n";
        for (const std::string& t : out.error().traceback) std::cerr << "    " << t << "\n";
        return kFailed;
    }
    for (const std::string& r : out->results) std::cout << r << "\n";
    return kOk;
}

int cmdLuadoc(const Args& a) {
    const script::ApiSet* sets[] = {&script::jsonApi(), &mcp::toolsLuaApi()};
    const std::string doc = script::generateReference(sets);
    if (a.check) {
        if (a.checkFile.empty()) return usage(), kUsage;
        auto cur = core::readTextFile(a.checkFile);
        std::string text = cur ? *cur : std::string{};
        std::erase(text, '\r');
        if (!cur || text != doc + "\n") {
            std::cout << a.checkFile << " is out of date: run `lvdharness-cli luadoc > " << a.checkFile << "`\n";
            return kFailed;
        }
        std::cout << a.checkFile << " is up to date\n";
        return kOk;
    }
    std::fwrite(doc.data(), 1, doc.size(), stdout);
    std::fputc('\n', stdout);
    return kOk;
}

// AI-08: the MCP tool reference, from the same registry the server uses.
int cmdMcpdoc(const Args& a) {
    const std::string doc = mcp::fullToolReference();
    if (a.check) {
        if (a.checkFile.empty()) return usage(), kUsage;
        auto cur = core::readTextFile(a.checkFile);
        std::string text = cur ? *cur : std::string{};
        std::erase(text, '\r');
        if (!cur || text != doc) {
            std::cout << a.checkFile << " is out of date: run `lvdharness-cli mcpdoc > " << a.checkFile << "`\n";
            return kFailed;
        }
        std::cout << a.checkFile << " is up to date\n";
        return kOk;
    }
#ifdef _WIN32
    _setmode(_fileno(stdout), _O_BINARY);  // LF line ends, as in the repository
#endif
    std::fwrite(doc.data(), 1, doc.size(), stdout);
    return kOk;
}

// AI-02: Model Context Protocol server on standard input and output, one JSON message per line. Standard output
// carries the protocol only; everything else goes to standard error.
int cmdMcp(const Args& a) {
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);  // LF-delimited messages, no CRLF translation
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    if (a.connect == "auto") {  // AI-12: the running application found through the session file, whenever it runs
        if (!a.positional.empty()) return usage(), kUsage;
        const std::shared_ptr<mcp::Server> offline = mcp::offlineServer();
        mcp::relayAuto(mcp::agentSessionFile(), [offline](std::string_view m) { return offline->handle(m); }, std::cin, std::cout);
        return kOk;
    }
    if (!a.connect.empty()) {  // AI-06: relay to the open document of the running application
        if (!a.positional.empty()) return usage(), kUsage;
        if (auto r = mcp::relayStdio(a.connect, a.token, std::cin, std::cout); !r) {
            std::cerr << "error: " << r.error().message << "\n";
            return kFailed;
        }
        return kOk;
    }
    if (a.positional.size() != 1) return usage(), kUsage;
    mcp::FileWorkspace::Options options;
    options.companyLibrary = a.company;
    auto ws = mcp::FileWorkspace::open(a.positional[0], options);
    if (!ws) {
        std::cerr << a.positional[0] << ": error: " << ws.error().message << "\n";
        return kUsage;
    }
    for (const lib::LoadIssue& i : (*ws)->libraryIssues()) std::cerr << i.file << ": library: " << i.message << "\n";
    mcp::Server server("lvdharness", LVD_VERSION_FULL, mcp::harnessInstructions());
    mcp::addHarnessTools(server, **ws);
#ifdef LVD_CLI_DRAWING
    addCliDrawingTools(server, **ws, a.company, g_argc, g_argv);  // AI-07
#endif
    std::string line;
    while (std::getline(std::cin, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.find_first_not_of(" \t") == std::string::npos) continue;
        if (auto reply = server.handle(line)) {
            std::cout << *reply << '\n';
            std::cout.flush();
        }
    }
    return kOk;
}

}  // namespace

int main(int argc, char** argv) {
    g_argc = argc;
    g_argv = argv;
    infra::LogConfig log;
    log.toStdout = false;  // command output only; LVDHARNESS_LOG is not implemented yet
    infra::initLogging(log);
    if (argc < 2) {
        usage();
        return kUsage;
    }
    const std::string_view cmd = argv[1];
    auto args = parseArgs(argc, argv, 2);
    if (!args) {
        usage();
        return kUsage;
    }
    int rc = kUsage;
    if (cmd == "version") {
        std::cout << "lvdharness-cli " LVD_VERSION_FULL " (" << script::luaRelease() << ")\n";
        rc = kOk;
    } else if (cmd == "check") {
        rc = cmdCheck(*args);
    } else if (cmd == "resave") {
        rc = cmdResave(*args);
    } else if (cmd == "new") {
        rc = cmdNew(*args);
    } else if (cmd == "bom") {
        rc = cmdBom(*args);
    } else if (cmd == "wirelist") {
        rc = cmdWirelist(*args);
    } else if (cmd == "diff") {
        rc = cmdDiff(*args);
    } else if (cmd == "cutlist") {
        rc = cmdCutlist(*args);
    } else if (cmd == "pinout") {
        rc = cmdPinout(*args);
    } else if (cmd == "connlist") {
        rc = cmdConnlist(*args);
    } else if (cmd == "step") {
        rc = cmdStep(*args);
#ifdef LVD_CLI_DRAWING
    } else if (cmd == "drawing") {
        if (args->positional.size() != 1) {
            usage();
        } else {
            const DrawingArgs d{args->positional[0], args->out, args->format, args->sheets, args->size, args->dpi, args->harness, args->company};
            rc = runDrawing(d, argc, argv);
        }
#endif
    } else if (cmd == "import-wirelist") {
        rc = cmdImportWirelist(*args);
    } else if (cmd == "lib") {
        rc = cmdLib(*args);
    } else if (cmd == "script") {
        rc = cmdScript(*args);
    } else if (cmd == "luadoc") {
        rc = cmdLuadoc(*args);
    } else if (cmd == "mcpdoc") {
        rc = cmdMcpdoc(*args);
    } else if (cmd == "mcp") {
        rc = cmdMcp(*args);
    } else {
        usage();
    }
    infra::shutdownLogging();
    return rc;
}
