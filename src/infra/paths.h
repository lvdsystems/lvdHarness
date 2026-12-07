// SPDX-License-Identifier: Apache-2.0
#pragma once
// Runtime resource lookup (installed layout and development layout). Qt-free so that core libraries and the
// CLI can use it.
//
// Data root search order (first match wins), used for the built-in libraries (data/libraries/builtin) and
// drawing templates:
//   1. $LVDHARNESS_DATA                     explicit override
//   2. <exe dir>/data                       Windows installer layout, portable zip
//   3. <exe dir>/../share/lvdharness/data   Linux prefix layout (<prefix>/bin/lvdharness)
//   4. <current dir>/data                   development builds only (cmake option LVD_DEV_DATA_FALLBACK=ON,
//   the default)
//   5. <source tree>/data                   development builds only (same option)
// Release builds (presets *-release set LVD_DEV_DATA_FALLBACK=OFF) never look at the current directory or the
// source tree.

#include <filesystem>
#include <string_view>
#include <vector>

namespace lvd::infra {

// Directory of the running executable; empty if it cannot be determined.
std::filesystem::path executableDir();

// Candidate data roots in the order above (existing or not).
std::vector<std::filesystem::path> dataRoots();

// First existing regular file <root>/<relative> over dataRoots(); empty if none. `relative` uses '/'
// separators.
std::filesystem::path findDataFile(std::string_view relative);

// First existing directory <root>/<relative> over dataRoots(); empty if none.
std::filesystem::path findDataDir(std::string_view relative);

}  // namespace lvd::infra
