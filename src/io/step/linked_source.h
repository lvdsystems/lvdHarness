// SPDX-License-Identifier: Apache-2.0
#pragma once
// XC-02 / LNK-01: an imported file stays a linked source, recorded as relative path + SHA-256
// content hash + size. Paths are stored with '/' separators (locale- and OS-invariant).

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "core/error.h"

namespace lvd::io::step_iges {

// UTF-8 text of a path with '/' separators; never throws on non-ANSI characters.
inline std::string pathToUtf8(const std::filesystem::path& p) {
    const std::u8string u = p.generic_u8string();
    return std::string(u.begin(), u.end());
}

struct LinkedSource {
    std::string relativePath;      // relative to the document directory, '/' separators
    std::string absolutePath;      // optional fallback only (LNK-01); may be empty
    std::string sha256;            // lower-case hex of the file content
    std::uint64_t sizeBytes = 0;
    bool pathIsRelative = false;   // false when no relative path exists (e.g. different drive)
};

enum class LinkStatus { Unchanged, Changed, Missing };

// `documentDir` is the directory of the native document that will own the link.
core::Result<LinkedSource> makeLinkedSource(const std::filesystem::path& file,
                                            const std::filesystem::path& documentDir);

// Same link seen from another document location: the content hash is kept, only the relative path is
// recomputed from the absolute path against `documentDir` (Save As into another folder). Unchanged when
// no absolute path is known.
LinkedSource rebaseLinkedSource(const LinkedSource& src, const std::filesystem::path& documentDir);

// Looks for a file whose content hash equals the link's among `candidates` (LNK-02/03 relink by hash).
// Returns the first match.
std::optional<std::filesystem::path> relocateBySha256(const LinkedSource& src,
                                                      const std::vector<std::filesystem::path>& candidates);

// Re-hashes the file the link points at (relative path first, absolute fallback second).
LinkStatus checkLinkedSource(const LinkedSource& src, const std::filesystem::path& documentDir,
                             std::filesystem::path* resolvedOut = nullptr);

}  // namespace lvd::io::step_iges
