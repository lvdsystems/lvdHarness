// SPDX-License-Identifier: Apache-2.0
#pragma once
// Barcode symbols for labels (SPEC LBL-03): Code 128, QR code and Data Matrix, encoded by zxing-cpp. A symbol
// is a grid of modules (dark = true), without quiet zone; Code 128 has one row. Drawing is left to the caller so
// that PDF and DXF stay vector.

#include <cstdint>
#include <string>
#include <vector>

#include "core/error.h"
#include "core/harness.h"

namespace lvd::label {

struct Symbol {
    int width = 0;   // modules
    int height = 0;  // modules; 1 for Code 128
    std::vector<std::uint8_t> modules;  // row-major, 1 = dark

    bool dark(int x, int y) const { return modules[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)] != 0; }
    bool linear() const { return height == 1; }
};

// Fails with a message for empty or too long data (max 512 bytes) and for data the symbology cannot hold
// (Code 128: printable ASCII only). QR and Data Matrix take UTF-8.
core::Result<Symbol> encode(core::BarcodeKind kind, const std::string& data);

}  // namespace lvd::label
