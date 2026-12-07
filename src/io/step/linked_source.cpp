// SPDX-License-Identifier: Apache-2.0
#include "io/step/linked_source.h"

#include <system_error>

#include "io/step/sha256.h"

namespace lvd::io::step_iges {
namespace fs = std::filesystem;

namespace {
fs::path pathFromUtf8(const std::string& s) {
    return fs::path(std::u8string(s.begin(), s.end()));
}
}  // namespace

core::Result<LinkedSource> makeLinkedSource(const fs::path& file, const fs::path& documentDir) {
    std::error_code ec;
    const fs::path abs = fs::absolute(file, ec);
    if (ec) return core::fail(core::ErrorCode::Io, "cannot resolve source path");
    LinkedSource out;
    auto hash = sha256File(abs, &out.sizeBytes);
    if (!hash) return std::unexpected(hash.error());
    out.sha256 = *hash;
    out.absolutePath = pathToUtf8(abs);

    const fs::path base = fs::absolute(documentDir, ec);
    if (!ec) {
        const fs::path rel = abs.lexically_relative(base);
        if (!rel.empty()) {
            out.relativePath = pathToUtf8(rel);
            out.pathIsRelative = true;
        }
    }
    if (!out.pathIsRelative) out.relativePath = pathToUtf8(abs.filename());
    return out;
}

LinkedSource rebaseLinkedSource(const LinkedSource& src, const fs::path& documentDir) {
    LinkedSource out = src;
    std::error_code ec;
    const fs::path abs = src.absolutePath.empty() ? fs::path() : pathFromUtf8(src.absolutePath);
    if (abs.empty()) return out;
    out.absolutePath = pathToUtf8(abs);
    const fs::path base = fs::absolute(documentDir, ec);
    const fs::path rel = ec ? fs::path() : abs.lexically_relative(base);
    out.pathIsRelative = !rel.empty();
    out.relativePath = pathToUtf8(rel.empty() ? abs.filename() : rel);
    return out;
}

std::optional<fs::path> relocateBySha256(const LinkedSource& src, const std::vector<fs::path>& candidates) {
    std::error_code ec;
    for (const fs::path& p : candidates) {
        if (!fs::is_regular_file(p, ec)) continue;
        std::uint64_t size = 0;
        auto h = sha256File(p, &size);
        if (h && *h == src.sha256 && size == src.sizeBytes) return p;
    }
    return std::nullopt;
}

LinkStatus checkLinkedSource(const LinkedSource& src, const fs::path& documentDir, fs::path* resolvedOut) {
    std::error_code ec;
    fs::path candidates[2];
    if (src.pathIsRelative && !src.relativePath.empty())
        candidates[0] = (documentDir / pathFromUtf8(src.relativePath)).lexically_normal();
    if (!src.absolutePath.empty()) candidates[1] = pathFromUtf8(src.absolutePath);
    for (const fs::path& p : candidates) {
        if (p.empty() || !fs::is_regular_file(p, ec)) continue;
        if (resolvedOut) *resolvedOut = p;
        std::uint64_t size = 0;
        auto h = sha256File(p, &size);
        if (!h) return LinkStatus::Missing;
        return (*h == src.sha256 && size == src.sizeBytes) ? LinkStatus::Unchanged : LinkStatus::Changed;
    }
    return LinkStatus::Missing;
}

}  // namespace lvd::io::step_iges
