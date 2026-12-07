// SPDX-License-Identifier: Apache-2.0
#pragma once
// Minimal zip writer for OOXML (own writer, no dependency; copied from lvdCAD, docs/PROVENANCE.md). Entries are stored or compressed with an own
// DEFLATE encoder (LZ77 with hash chains and the fixed Huffman code of RFC 1951, written from the RFC). Output is deterministic:
// the entry time is fixed to 1980-01-01 00:00:00, entries keep their order, no extra fields. No zip64: a file or archive of 4 GiB or
// more, or more than 65535 entries, is refused.

#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "core/error.h"

namespace lvd::table {

struct ZipEntry {
    std::string name;                 // '/' separators, printable ASCII, no leading '/', no ".." segment
    std::vector<std::uint8_t> data;
    bool compress = true;             // deflate when it makes the entry smaller
};

core::Result<std::vector<std::uint8_t>> writeZip(const std::vector<ZipEntry>& entries);

// Raw DEFLATE (RFC 1951) stream of `data`.
std::vector<std::uint8_t> deflateRaw(std::span<const std::uint8_t> data);
// CRC-32 (IEEE), continuing from `previous`.
std::uint32_t crc32(std::span<const std::uint8_t> data, std::uint32_t previous = 0);

}  // namespace lvd::table
