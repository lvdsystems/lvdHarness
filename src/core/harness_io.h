// SPDX-License-Identifier: Apache-2.0
#pragma once
// Native file format (SPEC PRJ-01, PRJ-03, PRJ-11; format description: docs/formats/native.md).
//
//   <project>.lvdhp   project: units, library folders, list of harness files     format "lvdharness.project"
//   <harness>.lvdhw   one harness                                               format "lvdharness.harness"
//
// Both are UTF-8 JSON written by Json::dumpPretty: fixed key order, LF line endings, '.' decimal separator,
// so that saving an unchanged document produces identical bytes and git diffs show one object per line.
// Every file carries "format" and "version". Older versions are migrated on read; a newer version is refused
// with ErrorCode::SchemaVersion. Input is hostile: every field is type-checked and errors name the JSON path.

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "core/error.h"
#include "core/harness.h"
#include "core/json.h"

namespace lvd::core {

inline constexpr std::string_view kHarnessFormat = "lvdharness.harness";
inline constexpr std::string_view kProjectFormat = "lvdharness.project";
inline constexpr int kHarnessFormatVersion = 3;  // 2: generic parts renamed GEN-... (LIB-13); 3: flat cables (NET-22)
inline constexpr int kProjectFormatVersion = 1;
inline constexpr std::string_view kHarnessExtension = ".lvdhw";
inline constexpr std::string_view kProjectExtension = ".lvdhp";

// LIB-13: the GEN- number of a generic built-in part known by its number before format version 2 (GC-... becomes
// GEN-CONN-..., GW-... GEN-WIRE-..., PET-EXP-03 GEN-PET-EXP-03, TB-19 GEN-TB-19 ...); empty for any other number.
// Used by the harness file migration and by the library to resolve the old numbers.
std::string renamedGenericPart(std::string_view mpn);

// True when `path` ends in `extension` (".lvdhp"), ignoring ASCII case: DEMO.LVDHP is a project too.
inline bool hasExtension(const std::filesystem::path& path, std::string_view extension) {
    // native(): no conversion, so an extension that is not ASCII cannot throw; it simply does not match.
    const std::filesystem::path::string_type e = path.extension().native();
    if (e.size() != extension.size()) return false;
    const auto lower = [](auto c) { return c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c; };
    for (std::size_t i = 0; i < e.size(); ++i)
        if (lower(static_cast<unsigned long>(e[i])) != lower(static_cast<unsigned long>(static_cast<unsigned char>(extension[i])))) return false;
    return true;
}

// Non-fatal findings while reading (unknown keys are ignored but reported).
struct ReadReport {
    std::vector<std::string> warnings;
};

// Why a mechanical context record is not acceptable (empty when it is): the path must be relative and not empty,
// the hash empty or 64 hex digits, the component paths not empty (IO-07).
std::string contextProblem(const MechanicalContext& c);

Json toJson(const Harness& h);
Result<Harness> harnessFromJson(const Json& doc, ReadReport* report = nullptr);
std::string writeHarness(const Harness& h);
Result<Harness> readHarness(std::string_view text, ReadReport* report = nullptr);

Json toJson(const Project& p);
Result<Project> projectFromJson(const Json& doc, ReadReport* report = nullptr);
std::string writeProject(const Project& p);
Result<Project> readProject(std::string_view text, ReadReport* report = nullptr);

// File helpers. Saving writes a temporary file next to the target and renames it over the target, so a
// failed save never leaves a truncated file (PRJ-09).
Result<std::string> readTextFile(const std::filesystem::path& path, std::size_t maxBytes = std::size_t{256} << 20);
Result<void> writeTextFileAtomic(const std::filesystem::path& path, std::string_view text);

Result<Harness> loadHarnessFile(const std::filesystem::path& path, ReadReport* report = nullptr);
Result<void> saveHarnessFile(const std::filesystem::path& path, const Harness& h);
Result<Project> loadProjectFile(const std::filesystem::path& path, ReadReport* report = nullptr);
Result<void> saveProjectFile(const std::filesystem::path& path, const Project& p);

// Enum <-> file text (also used by the Lua API and the CLI).
std::string_view toString(CavityTreatment v);
std::string_view toString(SpliceKind v);
std::string_view toString(TerminalKind v);
std::string_view toString(Endpoint::Kind v);
std::string_view toString(WireKind v);
std::string_view toString(LengthMode v);
std::string_view toString(ShieldTermination v);
std::string_view toString(CableKind v);
std::string_view toString(NodeKind v);
std::string_view toString(HarnessStatus v);
std::string_view toString(BarcodeKind v);
std::string_view toString(LabelKind v);
std::string_view toString(ComponentKind v);

}  // namespace lvd::core
