// SPDX-License-Identifier: Apache-2.0
#include "infra/paths.h"

#include <cstdlib>
#include <string>
#include <system_error>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace lvd::infra {

namespace fs = std::filesystem;

fs::path executableDir() {
#ifdef _WIN32
    std::wstring buf(32768, L'\0');
    const DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    if (n == 0 || n >= buf.size()) return {};
    buf.resize(n);
    return fs::path(buf).parent_path();
#else
    std::error_code ec;
    const fs::path p = fs::read_symlink("/proc/self/exe", ec);
    return ec ? fs::path{} : p.parent_path();
#endif
}

std::vector<fs::path> dataRoots() {
    std::vector<fs::path> roots;
    std::error_code ec;
    if (const char* d = std::getenv("LVDHARNESS_DATA"); d && *d) roots.emplace_back(d);
    if (const fs::path exe = executableDir(); !exe.empty()) {
        roots.push_back(exe / "data");
        roots.push_back(exe / ".." / "share" / "lvdharness" / "data");
    }
#ifdef LVD_DEV_DATA_FALLBACK
    roots.push_back(fs::current_path(ec) / "data");
    roots.emplace_back(LVD_SOURCE_DATA_DIR);
#endif
    return roots;
}

fs::path findDataFile(std::string_view relative) {
    std::error_code ec;
    for (const fs::path& r : dataRoots()) {
        fs::path p = r / fs::path(std::string(relative));
        if (fs::is_regular_file(p, ec)) return p.lexically_normal();
    }
    return {};
}

fs::path findDataDir(std::string_view relative) {
    std::error_code ec;
    for (const fs::path& r : dataRoots()) {
        fs::path p = r / fs::path(std::string(relative));
        if (fs::is_directory(p, ec)) return p.lexically_normal();
    }
    return {};
}

}  // namespace lvd::infra
