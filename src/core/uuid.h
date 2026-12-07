// SPDX-License-Identifier: Apache-2.0
#pragma once
// Random (version 4) UUID in canonical lower-case text form. Locale-invariant.

#include <array>
#include <cstdint>
#include <random>
#include <string>

namespace lvd::core {

inline std::string newUuid() {
    std::random_device rd;
    std::mt19937_64 gen(std::uniform_int_distribution<std::uint64_t>()(rd) ^
                        (std::uint64_t{rd()} << 32));
    std::array<std::uint8_t, 16> b{};
    for (std::size_t i = 0; i < 16; i += 8) {
        std::uint64_t v = gen();
        for (std::size_t j = 0; j < 8; ++j) b[i + j] = static_cast<std::uint8_t>(v >> (8 * j));
    }
    b[6] = static_cast<std::uint8_t>((b[6] & 0x0F) | 0x40);
    b[8] = static_cast<std::uint8_t>((b[8] & 0x3F) | 0x80);
    static constexpr char kHex[] = "0123456789abcdef";
    std::string s;
    s.reserve(36);
    for (std::size_t i = 0; i < 16; ++i) {
        if (i == 4 || i == 6 || i == 8 || i == 10) s.push_back('-');
        s.push_back(kHex[b[i] >> 4]);
        s.push_back(kHex[b[i] & 0x0F]);
    }
    return s;
}

}  // namespace lvd::core