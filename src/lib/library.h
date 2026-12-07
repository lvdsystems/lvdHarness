// SPDX-License-Identifier: Apache-2.0
#pragma once
// Layered part library (SPEC LIB-01..05, LIB-11). See docs/formats/library.md.
//
// A library root is a folder. Below it, every *.json file is a part record file and every *.lua file is a
// generator: a script that returns a table with describe data and the functions decode(pn), encode(options)
// and build(options). Roots are loaded in order (built-in, company, project); a part number or generator id
// defined again in a later root overrides the earlier definition.
//
// Generators run in the sandboxed Lua engine with no file access and tight limits (LIB-05). Results are
// cached per part number. All public methods are thread-safe.

#include <cstddef>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/error.h"
#include "core/harness.h"
#include "core/json.h"
#include "lib/part.h"

namespace lvd::lib {

struct LibraryRoot {
    Layer layer = Layer::Builtin;
    std::filesystem::path dir;
};

struct OptionValue {
    std::string value;  // as used in options tables ("E", "P", "22")
    std::string label;  // shown in the configurator ("Shell E (9 contacts)")
};

// One choice of the part-number configurator (LIB-04).
struct OptionDef {
    std::string key;
    std::string label;
    std::vector<OptionValue> values;
};

struct GeneratorInfo {
    std::string id;  // unique: "dsub", "d38999"
    std::string family;
    std::string description;
    std::string manufacturer;
    PartKind kind = PartKind::Other;
    std::vector<OptionDef> options;
    std::vector<std::string> examples;  // part numbers that must decode and build (checked by selfTest)
    std::string source;                 // Lua text
    std::string data;                   // text of "<name>.data.lua" (a chunk returning a table), may be empty
    std::string file;                   // defining file (for messages)
    Layer layer = Layer::Builtin;
};

struct LoadIssue {
    std::string file;
    std::string message;
};

class GeneratorHost;

// The usual layers: the built-in library found through infra::findDataDir("libraries/builtin"), the company
// library from $LVDHARNESS_COMPANY_LIBRARY (or `companyDir` when given), and the project's library folders
// (relative to `projectFile`).
std::vector<LibraryRoot> standardRoots(const std::filesystem::path& companyDir = {},
                                       const std::filesystem::path& projectFile = {},
                                       std::span<const std::string> projectLibraries = {});

class Library {
public:
    Library();
    ~Library();
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;

    // Replaces the content with the parts and generators found below `roots`. Problems with individual
    // files are collected in issues(); the rest still loads.
    void load(std::span<const LibraryRoot> roots);

    const std::vector<LoadIssue>& issues() const { return m_issues; }
    const std::vector<Part>& records() const { return m_records; }
    const std::vector<GeneratorInfo>& generators() const { return m_generators; }
    const GeneratorInfo* generator(std::string_view id) const;

    // Resolves a part reference: with ref.library naming a generator, that generator decodes and builds the
    // part number; otherwise a record with that part number, otherwise the first generator that decodes it.
    core::Result<Part> resolve(const core::PartRef& ref) const;
    core::Result<Part> find(std::string_view mpn) const { return resolve({{}, std::string(mpn)}); }

    // Direct generator calls. decode() fails with NotFound when the generator does not recognise `pn`.
    core::Result<core::Json> decode(const GeneratorInfo& g, std::string_view pn) const;
    core::Result<std::string> encode(const GeneratorInfo& g, const core::Json& options) const;
    core::Result<Part> build(const GeneratorInfo& g, const core::Json& options) const;

    // LIB-11: every generator's examples decode, build and encode back to themselves, and every combination
    // of its options (up to `maxCombinations` per generator) encodes, decodes to the same options and
    // builds. Returns the problems found (empty = all good).
    std::vector<LoadIssue> selfTest(std::size_t maxCombinations = 5000) const;

private:
    core::Result<core::Json> call(const GeneratorInfo& g, std::string_view op, std::string_view arg) const;
    core::Result<Part> buildChecked(const GeneratorInfo& g, const core::Json& options) const;
    void loadPartFile(const std::filesystem::path& file, Layer layer);
    void loadGenerator(const std::filesystem::path& file, Layer layer);

    std::vector<Part> m_records;
    std::map<std::string, std::size_t, std::less<>> m_recordIndex;  // Part::key() -> m_records index
    std::map<std::string, std::size_t, std::less<>> m_aliasIndex;   // manufacturer part numbers of keyed parts
    std::vector<GeneratorInfo> m_generators;
    std::vector<LoadIssue> m_issues;

    mutable std::mutex m_mutex;  // guards the host and the cache
    mutable std::unique_ptr<GeneratorHost> m_host;
    mutable std::map<std::string, Part> m_cache;  // "<generator>\n<pn>"
};

// ---- user libraries (LIB-12) -----------------------------------------------------------------------------------

// Canonical text of a part file holding `parts`, sorted by key (PRJ-03 style: fixed key order, LF, '.' decimals).
std::string writePartFile(std::vector<Part> parts);

// Saves `part` into a user library folder `dir` (company or project layer), atomically. The part replaces the one
// with key `replaces` (empty: its own key) in `file` when given (editing a record where it is), otherwise it goes to
// "<dir>/<key>.json" (characters not allowed in file names become '_'), next to other parts already in that file.
// The part is checked as a library record first. Returns the file written.
core::Result<std::filesystem::path> savePart(const std::filesystem::path& dir, const Part& part,
                                             const std::filesystem::path& file = {}, const std::string& replaces = {});

// A file name for a part key: letters, digits, '-', '_', '.' kept, anything else '_'; never empty or a dot name.
std::string partFileName(std::string_view key);

// Removes the part with key `key` from the user library file `file`, atomically; the file is deleted when it held
// only that part. Fails when the file does not hold it or is not a part file.
core::Result<void> removePart(const std::filesystem::path& file, const std::string& key);

// The reference a harness stores for a library part: its generator (if any) and its key (LIB-12: the internal part
// number when the part has one).
inline core::PartRef refOf(const Part& p) {
    return {p.generator, p.key()};
}

// AWG from text: "22", "0", "1/0" (= 0) ... "4/0" (= -3). nullopt when not a gauge in range.
std::optional<double> parseAwg(std::string_view text);

// NET-05: the other gauges of the same wire family. For a generated part whose generator has an "awg" option,
// one entry per gauge with the other options (colour, insulation...) kept; empty for anything else.
struct GaugeVariant {
    double awg = 0;
    core::PartRef part;
};
std::vector<GaugeVariant> gaugeVariants(const Library& library, const core::PartRef& ref);

}  // namespace lvd::lib
