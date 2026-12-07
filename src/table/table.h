// SPDX-License-Identifier: Apache-2.0
#pragma once
// Plain tables for spreadsheet exchange (BOM-07, IO-01, IO-02): CSV (RFC 4180) in both directions and XLSX
// (OOXML on the own zip writer) for export. Locale-invariant: numbers are written with '.'.

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "core/error.h"

namespace lvd::table {

// Look of a cell in XLSX (ignored by CSV). The default is a plain cell.
struct CellStyle {
    enum class Align { General, Left, Center, Right };
    enum class Border { None, Bottom, All };  // thin lines
    bool bold = false;
    double size = 0;          // font size in points; 0 = 11
    std::uint32_t fill = 0;   // solid fill 0xRRGGBB; 0 = none
    Border border = Border::None;
    Align align = Align::General;
    bool wrap = false;
    bool operator==(const CellStyle&) const = default;
};

struct Cell {
    enum class Kind { Empty, Text, Number };
    Kind kind = Kind::Empty;
    std::string text;
    double number = 0.0;
    int decimals = -1;  // number format in XLSX; -1 = general
    CellStyle style{};

    static Cell empty() { return {}; }
    static Cell of(std::string t) { return t.empty() ? Cell{} : Cell{Kind::Text, std::move(t), 0.0, -1}; }
    static Cell num(double v, int decimals = -1) { return {Kind::Number, {}, v, decimals}; }
    Cell styled(const CellStyle& s) const {
        Cell c = *this;
        c.style = s;
        return c;
    }
    std::string display() const;  // text, or the number as written to CSV
};

// Cells merged into one in XLSX: rows and columns 0-based in the written grid (row 0 is the header row when the
// sheet has headers), inclusive.
struct Merge {
    int row0 = 0, col0 = 0, row1 = 0, col1 = 0;
};

struct Sheet {
    std::string name;  // worksheet name (max 31 characters in XLSX)
    std::vector<std::string> headers;  // empty: a free-form sheet, the rows start at row 1 and nothing is frozen
    std::vector<double> widths;  // XLSX column widths in characters; empty or 0 = automatic
    std::vector<std::vector<Cell>> rows;
    std::vector<Merge> merges;  // XLSX only, at most 10000
};

struct CsvOptions {
    char delimiter = ',';
    bool utf8Bom = false;           // helps spreadsheet programs that guess the code page
    bool neutraliseFormulas = true;  // text starting with = + - @ gets a leading apostrophe (formula injection)
};

std::string toCsv(const Sheet& sheet, const CsvOptions& options = {});

struct XlsxOptions {
    std::string creator = "lvdHarness";
    std::string title;
};

core::Result<std::vector<std::uint8_t>> toXlsx(const std::vector<Sheet>& sheets, const XlsxOptions& options = {});

// Parses CSV text into rows of strings (the first row is not treated specially). The delimiter is detected
// among ',', ';' and TAB from the first line when `delimiter` is 0. Hostile input: limits on size and counts.
core::Result<std::vector<std::vector<std::string>>> parseCsv(std::string_view text, char delimiter = 0);

// Reads a spreadsheet file as rows of text: .xlsx (first worksheet) or CSV/TSV/TXT.
core::Result<std::vector<std::vector<std::string>>> readRowsFile(const std::filesystem::path& path);

// Every sheet of a spreadsheet file: each worksheet of an .xlsx, or one sheet named after a CSV/TSV/TXT file.
struct NamedSheet {
    std::string name;
    std::vector<std::vector<std::string>> rows;
};
core::Result<std::vector<NamedSheet>> readSheetsFile(const std::filesystem::path& path);

// Writes bytes through a temporary file renamed over the target.
core::Result<void> writeBinaryFileAtomic(const std::string& utf8Path, const std::vector<std::uint8_t>& data);

}  // namespace lvd::table
