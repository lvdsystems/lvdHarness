// SPDX-License-Identifier: Apache-2.0
#pragma once
// Minimal zip reader for OOXML import (IO-01): central directory, stored and deflated entries, CRC-32 check.
// The DEFLATE decoder is written from RFC 1951. Input is hostile: every offset, length and count is checked and
// the output size is limited; no zip64, no encryption.

#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "core/error.h"

namespace lvd::table {

struct ZipReadEntry {
    std::string name;
    std::uint16_t method = 0;  // 0 stored, 8 deflate
    std::uint32_t crc = 0;
    std::uint32_t compressedSize = 0;
    std::uint32_t size = 0;
    std::uint32_t localOffset = 0;
};

class ZipReader {
public:
    static core::Result<ZipReader> open(std::span<const std::uint8_t> data);
    const std::vector<ZipReadEntry>& entries() const { return m_entries; }
    const ZipReadEntry* find(std::string_view name) const;
    core::Result<std::vector<std::uint8_t>> read(const ZipReadEntry& e, std::size_t maxBytes = std::size_t{256} << 20) const;

private:
    std::span<const std::uint8_t> m_data;
    std::vector<ZipReadEntry> m_entries;
};

// Raw DEFLATE stream (RFC 1951) -> bytes; fails beyond `maxBytes` of output.
core::Result<std::vector<std::uint8_t>> inflateRaw(std::span<const std::uint8_t> in, std::size_t maxBytes);

// First worksheet of an XLSX workbook as rows of text (shared strings resolved, numbers as written).
core::Result<std::vector<std::vector<std::string>>> parseXlsx(std::span<const std::uint8_t> data);

// Every worksheet of an XLSX workbook, in workbook order, with its name.
struct XlsxSheet {
    std::string name;
    std::vector<std::vector<std::string>> rows;
};
core::Result<std::vector<XlsxSheet>> parseXlsxSheets(std::span<const std::uint8_t> data);

}  // namespace lvd::table
