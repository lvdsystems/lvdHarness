// SPDX-License-Identifier: Apache-2.0
#pragma once
// Small self-contained SHA-256 (FIPS 180-4) for linked-source content hashes (XC-02, LNK-01).
// No external dependency. Streaming interface plus one-shot helpers.

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

#include "core/error.h"

namespace lvd::io::step_iges {

class Sha256 {
public:
    Sha256() { reset(); }
    void reset();
    void update(const void* data, std::size_t size);
    // Finalises; the object must be reset() before reuse.
    std::array<std::uint8_t, 32> finish();

private:
    void block(const std::uint8_t* p);
    std::array<std::uint32_t, 8> m_h{};
    std::array<std::uint8_t, 64> m_buf{};
    std::size_t m_bufLen = 0;
    std::uint64_t m_total = 0;
};

std::string toHex(const std::array<std::uint8_t, 32>& digest);
std::string sha256Hex(std::string_view data);
// Streams the file in chunks; reports Io errors. Returns lower-case hex.
core::Result<std::string> sha256File(const std::filesystem::path& file, std::uint64_t* sizeOut = nullptr);

}  // namespace lvd::io::step_iges
