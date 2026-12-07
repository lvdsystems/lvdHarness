// SPDX-License-Identifier: Apache-2.0
#include "table/table.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <map>
#include <unordered_map>

#include "core/harness_io.h"
#include "table/unzip.h"
#include "table/zip.h"

#include <cctype>

namespace lvd::table {

namespace {

constexpr std::size_t kMaxRows = 1'048'576, kMaxCols = 16'384, kMaxCellChars = 32'767;

std::string numText(double v, int decimals = -1) {
    if (!std::isfinite(v)) return "0";
    char buf[64];
    std::to_chars_result r;
    if (decimals >= 0)
        r = std::to_chars(buf, buf + sizeof buf, v, std::chars_format::fixed, decimals);
    else
        r = std::to_chars(buf, buf + sizeof buf, v);
    return std::string(buf, r.ptr);
}

// Valid XML 1.0 text from possibly invalid UTF-8 (from lvdCAD export_xlsx.cpp).
std::string xmlSafe(std::string_view s, bool attribute = false) {
    std::string out;
    out.reserve(s.size() + 8);
    std::size_t i = 0;
    auto cont = [&](std::size_t k) { return k < s.size() && (static_cast<unsigned char>(s[k]) & 0xC0) == 0x80; };
    while (i < s.size()) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        std::uint32_t cp = 0;
        std::size_t len = 1;
        if (c < 0x80) {
            cp = c;
        } else if ((c & 0xE0) == 0xC0 && cont(i + 1)) {
            cp = ((c & 0x1Fu) << 6) | (static_cast<unsigned char>(s[i + 1]) & 0x3Fu);
            len = 2;
            if (cp < 0x80) cp = 0xFFFD;
        } else if ((c & 0xF0) == 0xE0 && cont(i + 1) && cont(i + 2)) {
            cp = ((c & 0x0Fu) << 12) | ((static_cast<unsigned char>(s[i + 1]) & 0x3Fu) << 6) | (static_cast<unsigned char>(s[i + 2]) & 0x3Fu);
            len = 3;
            if (cp < 0x800 || (cp >= 0xD800 && cp < 0xE000)) cp = 0xFFFD;
        } else if ((c & 0xF8) == 0xF0 && cont(i + 1) && cont(i + 2) && cont(i + 3)) {
            cp = ((c & 0x07u) << 18) | ((static_cast<unsigned char>(s[i + 1]) & 0x3Fu) << 12) |
                 ((static_cast<unsigned char>(s[i + 2]) & 0x3Fu) << 6) | (static_cast<unsigned char>(s[i + 3]) & 0x3Fu);
            len = 4;
            if (cp < 0x10000 || cp > 0x10FFFF) cp = 0xFFFD;
        } else {
            cp = 0xFFFD;
        }
        const bool legal = cp == 0x9 || cp == 0xA || cp == 0xD || (cp >= 0x20 && cp != 0xFFFE && cp != 0xFFFF);
        if (legal) {
            if (cp == 0xFFFD && len == 1) out += "\xEF\xBF\xBD";
            else if (cp == '&') out += "&amp;";
            else if (cp == '<') out += "&lt;";
            else if (cp == '>') out += "&gt;";
            else if (cp == '"' && attribute) out += "&quot;";
            else out.append(s.substr(i, len));
        }
        i += len;
    }
    return out;
}

std::string colName(std::size_t c) {  // 0-based
    std::string s;
    for (std::size_t n = c + 1; n > 0; n = (n - 1) / 26) s.insert(s.begin(), static_cast<char>('A' + (n - 1) % 26));
    return s;
}

// Fonts, fills, borders and cell formats, created as the cells need them (xf 0: plain, xf 1: the header row).
struct Styles {
    std::vector<std::string> fonts{"<font><sz val=\"11\"/><name val=\"Calibri\"/><family val=\"2\"/></font>"};
    std::vector<std::string> fills{"<fill><patternFill patternType=\"none\"/></fill>", "<fill><patternFill patternType=\"gray125\"/></fill>"};
    std::vector<std::string> borders{"<border><left/><right/><top/><bottom/><diagonal/></border>"};
    std::vector<std::string> xfs;
    std::map<std::string, int> xfIndex;
    std::vector<std::string> numFmts;
    std::map<int, int> fmtByDecimals;
    int nextFmt = 164;

    Styles() {
        xf({}, -1);
        xf({.bold = true, .fill = 0xD9E1F2, .border = CellStyle::Border::Bottom}, -1);
    }
    static int indexIn(std::vector<std::string>& list, const std::string& item) {
        for (std::size_t i = 0; i < list.size(); ++i)
            if (list[i] == item) return static_cast<int>(i);
        list.push_back(item);
        return static_cast<int>(list.size() - 1);
    }
    int numFmt(int decimals) {
        if (decimals < 0) return 0;
        if (auto it = fmtByDecimals.find(decimals); it != fmtByDecimals.end()) return it->second;
        const int fmt = nextFmt++;
        std::string code = "0";
        if (decimals > 0) code += "." + std::string(static_cast<std::size_t>(decimals), '0');
        numFmts.push_back("<numFmt numFmtId=\"" + std::to_string(fmt) + "\" formatCode=\"" + code + "\"/>");
        return fmtByDecimals[decimals] = fmt;
    }
    int xf(const CellStyle& s, int decimals) {
        const int fmt = numFmt(decimals);
        const double size = s.size > 0 ? std::clamp(s.size, 6.0, 72.0) : 11.0;
        const int font = indexIn(fonts, std::string("<font>") + (s.bold ? "<b/>" : "") + "<sz val=\"" + numText(size) +
                                            "\"/><name val=\"Calibri\"/><family val=\"2\"/></font>");
        int fill = 0;
        if (s.fill) {
            char rgb[9];
            std::snprintf(rgb, sizeof rgb, "FF%06X", static_cast<unsigned>(s.fill & 0xFFFFFF));
            fill = indexIn(fills, std::string("<fill><patternFill patternType=\"solid\"><fgColor rgb=\"") + rgb +
                                      "\"/><bgColor indexed=\"64\"/></patternFill></fill>");
        }
        int border = 0;
        const char* thin = "style=\"thin\"><color auto=\"1\"/>";
        if (s.border == CellStyle::Border::Bottom)
            border = indexIn(borders, std::string("<border><left/><right/><top/><bottom ") + thin + "</bottom><diagonal/></border>");
        else if (s.border == CellStyle::Border::All)
            border = indexIn(borders, std::string("<border><left ") + thin + "</left><right " + thin + "</right><top " + thin + "</top><bottom " +
                                          thin + "</bottom><diagonal/></border>");
        std::string align;
        if (s.align != CellStyle::Align::General || s.wrap) {
            static const char* names[] = {"general", "left", "center", "right"};
            align = std::string("<alignment horizontal=\"") + names[static_cast<int>(s.align)] + "\" vertical=\"center\"" +
                    (s.wrap ? " wrapText=\"1\"" : "") + "/>";
        }
        std::string x = "<xf numFmtId=\"" + std::to_string(fmt) + "\" fontId=\"" + std::to_string(font) + "\" fillId=\"" +
                        std::to_string(fill) + "\" borderId=\"" + std::to_string(border) + "\" xfId=\"0\"" +
                        (fmt ? " applyNumberFormat=\"1\"" : "") + (font ? " applyFont=\"1\"" : "") + (fill ? " applyFill=\"1\"" : "") +
                        (border ? " applyBorder=\"1\"" : "") + (align.empty() ? "/>" : " applyAlignment=\"1\">" + align + "</xf>");
        if (auto it = xfIndex.find(x); it != xfIndex.end()) return it->second;
        xfs.push_back(x);
        return xfIndex[x] = static_cast<int>(xfs.size() - 1);
    }
    std::string xml() const {
        std::string s = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
                        "<styleSheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">";
        if (!numFmts.empty()) {
            s += "<numFmts count=\"" + std::to_string(numFmts.size()) + "\">";
            for (const std::string& f : numFmts) s += f;
            s += "</numFmts>";
        }
        auto list = [&](const char* tag, const std::vector<std::string>& items) {
            s += std::string("<") + tag + " count=\"" + std::to_string(items.size()) + "\">";
            for (const std::string& i : items) s += i;
            s += std::string("</") + tag + ">";
        };
        list("fonts", fonts);
        list("fills", fills);
        list("borders", borders);
        s += "<cellStyleXfs count=\"1\"><xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\"/></cellStyleXfs>";
        list("cellXfs", xfs);
        s += "<cellStyles count=\"1\"><cellStyle name=\"Normal\" xfId=\"0\" builtinId=\"0\"/></cellStyles></styleSheet>";
        return s;
    }
};

std::size_t columnCount(const Sheet& sh) {
    std::size_t n = sh.headers.size();
    if (sh.headers.empty())
        for (const auto& row : sh.rows) n = std::max(n, row.size());
    return n;
}

struct Shared {
    std::unordered_map<std::string, int> index;
    std::vector<std::string> strings;
    std::size_t refs = 0;
    int add(const std::string& s) {
        ++refs;
        if (auto it = index.find(s); it != index.end()) return it->second;
        const int id = static_cast<int>(strings.size());
        index.emplace(s, id);
        strings.push_back(s);
        return id;
    }
};

std::string sheetXml(const Sheet& sh, Styles& st, Shared& ss) {
    const std::size_t cols = columnCount(sh);
    const bool header = !sh.headers.empty();
    const std::size_t first = header ? 2 : 1;  // number of the first data row
    std::string x = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
                    "<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" "
                    "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">";
    x += "<dimension ref=\"A1:" + colName(cols ? cols - 1 : 0) + std::to_string(std::max<std::size_t>(sh.rows.size() + first - 1, 1)) + "\"/>";
    if (header)
        x += "<sheetViews><sheetView workbookViewId=\"0\"><pane ySplit=\"1\" topLeftCell=\"A2\" activePane=\"bottomLeft\" state=\"frozen\"/>"
             "</sheetView></sheetViews>";
    else
        x += "<sheetViews><sheetView workbookViewId=\"0\"/></sheetViews>";
    x += "<sheetFormatPr defaultRowHeight=\"15\"/>";
    if (cols) {
        x += "<cols>";
        for (std::size_t c = 0; c < cols; ++c) {
            std::size_t m = c < sh.headers.size() ? sh.headers[c].size() : 0;
            for (const auto& row : sh.rows)
                if (c < row.size()) m = std::max(m, std::min<std::size_t>(row[c].display().size(), 80));
            const double w = c < sh.widths.size() && sh.widths[c] > 0 ? sh.widths[c] : std::clamp(static_cast<double>(m) + 2, 6.0, 60.0);
            x += "<col min=\"" + std::to_string(c + 1) + "\" max=\"" + std::to_string(c + 1) + "\" width=\"" + numText(w) + "\" customWidth=\"1\"/>";
        }
        x += "</cols>";
    }
    x += "<sheetData>";
    if (header) {
        x += "<row r=\"1\">";
        for (std::size_t c = 0; c < cols; ++c)
            x += "<c r=\"" + colName(c) + "1\" s=\"1\" t=\"s\"><v>" + std::to_string(ss.add(sh.headers[c].substr(0, kMaxCellChars))) + "</v></c>";
        x += "</row>";
    }
    for (std::size_t r = 0; r < sh.rows.size(); ++r) {
        const std::string rn = std::to_string(r + first);
        x += "<row r=\"" + rn + "\">";
        for (std::size_t c = 0; c < cols && c < sh.rows[r].size(); ++c) {
            const Cell& cell = sh.rows[r][c];
            const std::string ref = colName(c) + rn;
            const int s = st.xf(cell.style, cell.kind == Cell::Kind::Number ? cell.decimals : -1);
            const std::string sAttr = s ? " s=\"" + std::to_string(s) + "\"" : "";
            if (cell.kind == Cell::Kind::Number)
                x += "<c r=\"" + ref + "\"" + sAttr + "><v>" + numText(cell.number) + "</v></c>";
            else if (cell.kind == Cell::Kind::Text)
                x += "<c r=\"" + ref + "\"" + sAttr + " t=\"s\"><v>" + std::to_string(ss.add(cell.text.substr(0, kMaxCellChars))) + "</v></c>";
            else if (s)
                x += "<c r=\"" + ref + "\"" + sAttr + "/>";  // an empty cell with a border or a fill
        }
        x += "</row>";
    }
    x += "</sheetData>";
    // Merged ranges: inside the sheet, at least two cells, not overlapping an earlier one (Excel refuses overlaps).
    std::vector<Merge> merges;
    const int lastRow = static_cast<int>(sh.rows.size() + first - 2);
    for (const Merge& m : sh.merges) {
        if (merges.size() >= 10000) break;
        if (m.row0 < 0 || m.col0 < 0 || m.row1 < m.row0 || m.col1 < m.col0 || m.row1 > lastRow || m.col1 >= static_cast<int>(cols)) continue;
        if (m.row0 == m.row1 && m.col0 == m.col1) continue;
        const bool overlaps = std::any_of(merges.begin(), merges.end(), [&](const Merge& o) {
            return m.row0 <= o.row1 && o.row0 <= m.row1 && m.col0 <= o.col1 && o.col0 <= m.col1;
        });
        if (!overlaps) merges.push_back(m);
    }
    if (!merges.empty()) {
        x += "<mergeCells count=\"" + std::to_string(merges.size()) + "\">";
        for (const Merge& m : merges)
            x += "<mergeCell ref=\"" + colName(static_cast<std::size_t>(m.col0)) + std::to_string(m.row0 + 1) + ":" +
                 colName(static_cast<std::size_t>(m.col1)) + std::to_string(m.row1 + 1) + "\"/>";
        x += "</mergeCells>";
    }
    x += "<pageMargins left=\"0.7\" right=\"0.7\" top=\"0.75\" bottom=\"0.75\" header=\"0.3\" footer=\"0.3\"/>"
         "<pageSetup orientation=\"landscape\" fitToHeight=\"0\"/></worksheet>";
    return x;
}

std::vector<std::uint8_t> bytes(const std::string& s) {
    return {s.begin(), s.end()};
}

}  // namespace

std::string Cell::display() const {
    switch (kind) {
        case Kind::Empty: return {};
        case Kind::Text: return text;
        case Kind::Number: return numText(number, decimals);
    }
    return {};
}

std::string toCsv(const Sheet& sheet, const CsvOptions& o) {
    std::string out;
    if (o.utf8Bom) out += "\xEF\xBB\xBF";
    auto field = [&](const std::string& raw, bool isText) {
        std::string v = raw;
        if (isText && o.neutraliseFormulas && !v.empty() && (v[0] == '=' || v[0] == '+' || v[0] == '-' || v[0] == '@' || v[0] == '\t' || v[0] == '\r'))
            v.insert(v.begin(), '\'');
        const bool quote = v.find_first_of(std::string("\"\r\n") + o.delimiter) != std::string::npos;
        if (!quote) return v;
        std::string q = "\"";
        for (char ch : v) {
            if (ch == '"') q += '"';
            q += ch;
        }
        return q + "\"";
    };
    const std::size_t cols = columnCount(sheet);
    if (!sheet.headers.empty()) {
        for (std::size_t c = 0; c < cols; ++c) {
            if (c) out += o.delimiter;
            out += field(sheet.headers[c], true);
        }
        out += "\r\n";
    }
    for (const auto& row : sheet.rows) {
        for (std::size_t c = 0; c < cols; ++c) {
            if (c) out += o.delimiter;
            if (c < row.size()) out += field(row[c].display(), row[c].kind == Cell::Kind::Text);
        }
        out += "\r\n";
    }
    return out;
}

core::Result<std::vector<std::uint8_t>> toXlsx(const std::vector<Sheet>& sheets, const XlsxOptions& o) {
    if (sheets.empty()) return core::fail(core::ErrorCode::InvalidFormat, "nothing to export");
    for (const Sheet& s : sheets)
        if (s.rows.size() + 1 > kMaxRows || columnCount(s) > kMaxCols)
            return core::fail(core::ErrorCode::Unsupported, "the table is larger than a worksheet");
    Styles st;
    Shared ss;
    std::vector<ZipEntry> z;
    auto add = [&](const std::string& name, const std::string& content) { z.push_back({name, bytes(content), true}); };
    std::string ct = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
                     "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
                     "<Default Extension=\"xml\" ContentType=\"application/xml\"/>"
                     "<Override PartName=\"/xl/workbook.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml\"/>";
    for (std::size_t i = 0; i < sheets.size(); ++i)
        ct += "<Override PartName=\"/xl/worksheets/sheet" + std::to_string(i + 1) +
              ".xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml\"/>";
    ct += "<Override PartName=\"/xl/styles.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.styles+xml\"/>"
          "<Override PartName=\"/xl/sharedStrings.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.sharedStrings+xml\"/>"
          "<Override PartName=\"/docProps/core.xml\" ContentType=\"application/vnd.openxmlformats-package.core-properties+xml\"/></Types>";
    add("[Content_Types].xml", ct);
    add("_rels/.rels",
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
        "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"xl/workbook.xml\"/>"
        "<Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/package/2006/relationships/metadata/core-properties\" Target=\"docProps/core.xml\"/>"
        "</Relationships>");
    add("docProps/core.xml",
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<cp:coreProperties xmlns:cp=\"http://schemas.openxmlformats.org/package/2006/metadata/core-properties\" "
        "xmlns:dc=\"http://purl.org/dc/elements/1.1/\"><dc:title>" + xmlSafe(o.title) + "</dc:title><dc:creator>" + xmlSafe(o.creator) +
            "</dc:creator></cp:coreProperties>");
    std::string wb = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<workbook xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" "
                     "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\"><sheets>";
    std::string rels = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">";
    std::vector<std::string> used;  // sheet names must be unique, case-insensitive
    auto lowerAscii = [](std::string s) {
        for (char& ch : s)
            if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
        return s;
    };
    // Cut to at most `n` bytes without splitting a UTF-8 sequence.
    auto cut = [](std::string s, std::size_t n) {
        if (s.size() <= n) return s;
        while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) --n;
        return s.substr(0, n);
    };
    for (std::size_t i = 0; i < sheets.size(); ++i) {
        std::string name = sheets[i].name.empty() ? "Sheet" + std::to_string(i + 1) : cut(sheets[i].name, 31);
        for (char& ch : name)
            if (std::string_view("[]:*?/\\").find(ch) != std::string_view::npos) ch = '_';
        const std::string base = name;
        for (int n = 2; std::find(used.begin(), used.end(), lowerAscii(name)) != used.end(); ++n) {
            const std::string suffix = "~" + std::to_string(n);
            name = cut(base, 31 - suffix.size()) + suffix;
        }
        used.push_back(lowerAscii(name));
        wb += "<sheet name=\"" + xmlSafe(name, true) + "\" sheetId=\"" + std::to_string(i + 1) + "\" r:id=\"rId" + std::to_string(i + 1) + "\"/>";
        rels += "<Relationship Id=\"rId" + std::to_string(i + 1) +
                "\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet\" Target=\"worksheets/sheet" +
                std::to_string(i + 1) + ".xml\"/>";
    }
    wb += "</sheets></workbook>";
    rels += "<Relationship Id=\"rId" + std::to_string(sheets.size() + 1) +
            "\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles\" Target=\"styles.xml\"/>"
            "<Relationship Id=\"rId" + std::to_string(sheets.size() + 2) +
            "\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/sharedStrings\" Target=\"sharedStrings.xml\"/></Relationships>";
    add("xl/workbook.xml", wb);
    add("xl/_rels/workbook.xml.rels", rels);
    std::vector<std::string> sheetXmls;
    for (const Sheet& s : sheets) sheetXmls.push_back(sheetXml(s, st, ss));
    add("xl/styles.xml", st.xml());
    std::string sst = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<sst xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" count=\"" +
                      std::to_string(ss.refs) + "\" uniqueCount=\"" + std::to_string(ss.strings.size()) + "\">";
    for (const std::string& s : ss.strings) sst += "<si><t xml:space=\"preserve\">" + xmlSafe(s) + "</t></si>";
    sst += "</sst>";
    add("xl/sharedStrings.xml", sst);
    for (std::size_t i = 0; i < sheetXmls.size(); ++i) add("xl/worksheets/sheet" + std::to_string(i + 1) + ".xml", sheetXmls[i]);
    return writeZip(z);
}

core::Result<std::vector<std::vector<std::string>>> parseCsv(std::string_view text, char delimiter) {
    if (text.size() > (std::size_t{64} << 20)) return core::fail(core::ErrorCode::InvalidFormat, "CSV file too large");
    if (text.size() >= 3 && text.substr(0, 3) == "\xEF\xBB\xBF") text.remove_prefix(3);
    if (delimiter == 0) {
        const std::string_view first = text.substr(0, text.find('\n'));
        const std::size_t commas = static_cast<std::size_t>(std::count(first.begin(), first.end(), ','));
        const std::size_t semis = static_cast<std::size_t>(std::count(first.begin(), first.end(), ';'));
        const std::size_t tabs = static_cast<std::size_t>(std::count(first.begin(), first.end(), '\t'));
        delimiter = tabs > commas && tabs > semis ? '\t' : (semis > commas ? ';' : ',');
    }
    std::vector<std::vector<std::string>> rows;
    std::vector<std::string> row;
    std::string field;
    bool quoted = false, fieldStarted = false;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (quoted) {
            if (c == '"') {
                if (i + 1 < text.size() && text[i + 1] == '"') {
                    field += '"';
                    ++i;
                } else {
                    quoted = false;
                }
            } else {
                field += c;
            }
            continue;
        }
        if (c == '"' && !fieldStarted) {
            quoted = fieldStarted = true;
        } else if (c == delimiter) {
            row.push_back(std::move(field));
            field.clear();
            fieldStarted = false;
        } else if (c == '\n' || c == '\r') {
            if (c == '\r' && i + 1 < text.size() && text[i + 1] == '\n') ++i;
            row.push_back(std::move(field));
            field.clear();
            fieldStarted = false;
            rows.push_back(std::move(row));
            row.clear();
            if (rows.size() > 1'000'000) return core::fail(core::ErrorCode::InvalidFormat, "CSV has too many rows");
        } else {
            field += c;
            fieldStarted = true;
        }
        if (row.size() > 10'000) return core::fail(core::ErrorCode::InvalidFormat, "CSV has too many columns");
    }
    if (quoted) return core::fail(core::ErrorCode::InvalidFormat, "CSV ends inside a quoted field");
    if (fieldStarted || !row.empty()) {
        row.push_back(std::move(field));
        rows.push_back(std::move(row));
    }
    return rows;
}

core::Result<std::vector<std::vector<std::string>>> readRowsFile(const std::filesystem::path& path) {
    auto bytes = core::readTextFile(path, std::size_t{64} << 20);
    if (!bytes) return std::unexpected(bytes.error());
    std::string ext = path.extension().string();
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (ext == ".xlsx" || ext == ".xlsm")
        return parseXlsx(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(bytes->data()), bytes->size()));
    return parseCsv(*bytes);
}

core::Result<std::vector<NamedSheet>> readSheetsFile(const std::filesystem::path& path) {
    auto bytes = core::readTextFile(path, std::size_t{64} << 20);
    if (!bytes) return std::unexpected(bytes.error());
    std::string ext = path.extension().string();
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    std::vector<NamedSheet> out;
    if (ext == ".xlsx" || ext == ".xlsm") {
        auto sheets = parseXlsxSheets(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(bytes->data()), bytes->size()));
        if (!sheets) return std::unexpected(sheets.error());
        for (XlsxSheet& s : *sheets) out.push_back({std::move(s.name), std::move(s.rows)});
        return out;
    }
    auto rows = parseCsv(*bytes);
    if (!rows) return std::unexpected(rows.error());
    const std::u8string stem = path.stem().u8string();
    out.push_back({std::string(stem.begin(), stem.end()), std::move(*rows)});
    return out;
}

core::Result<void> writeBinaryFileAtomic(const std::string& utf8Path, const std::vector<std::uint8_t>& data) {
    const std::filesystem::path p(std::u8string(utf8Path.begin(), utf8Path.end()));
    return core::writeTextFileAtomic(p, std::string_view(reinterpret_cast<const char*>(data.data()), data.size()));
}

}  // namespace lvd::table
