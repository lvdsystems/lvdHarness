// SPDX-License-Identifier: Apache-2.0
#include "table/unzip.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <string_view>

#include "table/zip.h"

namespace lvd::table {

namespace {

using core::ErrorCode;
using core::fail;

std::uint16_t u16(std::span<const std::uint8_t> d, std::size_t o) {
    return static_cast<std::uint16_t>(d[o] | (d[o + 1] << 8));
}
std::uint32_t u32(std::span<const std::uint8_t> d, std::size_t o) {
    return static_cast<std::uint32_t>(d[o]) | (static_cast<std::uint32_t>(d[o + 1]) << 8) |
           (static_cast<std::uint32_t>(d[o + 2]) << 16) | (static_cast<std::uint32_t>(d[o + 3]) << 24);
}

// ---- inflate (RFC 1951) ---------------------------------------------------------------------------------------

struct Bits {
    std::span<const std::uint8_t> in;
    std::size_t pos = 0;
    std::uint32_t buf = 0;
    int count = 0;
    bool overrun = false;

    int need(int n) {  // n <= 16
        while (count < n) {
            if (pos >= in.size()) {
                overrun = true;
                return 0;
            }
            buf |= static_cast<std::uint32_t>(in[pos++]) << count;
            count += 8;
        }
        const int v = static_cast<int>(buf & ((1u << n) - 1));
        buf >>= n;
        count -= n;
        return v;
    }
};

// Canonical Huffman decoding table: counts per length and symbols sorted by code.
struct Huffman {
    std::array<std::uint16_t, 16> count{};
    std::vector<std::uint16_t> symbol;

    // Returns false for an over-subscribed code (an incomplete code is allowed, as in RFC 1951 for one distance).
    bool build(const std::uint8_t* lengths, int n) {
        count.fill(0);
        for (int i = 0; i < n; ++i) ++count[lengths[i]];
        if (count[0] == n) {
            symbol.clear();
            return true;
        }
        int left = 1;
        for (int len = 1; len < 16; ++len) {
            left <<= 1;
            left -= count[len];
            if (left < 0) return false;
        }
        std::array<std::uint16_t, 16> offs{};
        for (int len = 1; len < 15; ++len) offs[len + 1] = static_cast<std::uint16_t>(offs[len] + count[len]);
        symbol.assign(static_cast<std::size_t>(n), 0);
        for (int i = 0; i < n; ++i)
            if (lengths[i]) symbol[offs[lengths[i]]++] = static_cast<std::uint16_t>(i);
        return true;
    }

    int decode(Bits& b) const {
        int code = 0, first = 0, index = 0;
        for (int len = 1; len < 16; ++len) {
            code |= b.need(1);
            if (b.overrun) return -1;
            const int c = count[len];
            if (code - c < first) return symbol[static_cast<std::size_t>(index + (code - first))];
            index += c;
            first += c;
            first <<= 1;
            code <<= 1;
        }
        return -1;
    }
};

constexpr std::uint16_t kLenBase[] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
constexpr std::uint8_t kLenExtra[] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
constexpr std::uint16_t kDistBase[] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
constexpr std::uint8_t kDistExtra[] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

bool codes(Bits& b, std::vector<std::uint8_t>& out, const Huffman& lit, const Huffman& dist, std::size_t maxBytes, std::string& err) {
    for (;;) {
        int sym = lit.decode(b);
        if (sym < 0) {
            err = "bad literal/length code";
            return false;
        }
        if (sym < 256) {
            if (out.size() >= maxBytes) {
                err = "inflated data too large";
                return false;
            }
            out.push_back(static_cast<std::uint8_t>(sym));
        } else if (sym == 256) {
            return true;
        } else {
            sym -= 257;
            if (sym >= 29) {
                err = "bad length symbol";
                return false;
            }
            const std::size_t len = kLenBase[sym] + static_cast<std::size_t>(b.need(kLenExtra[sym]));
            const int ds = dist.decode(b);
            if (ds < 0 || ds >= 30) {
                err = "bad distance code";
                return false;
            }
            const std::size_t d = kDistBase[ds] + static_cast<std::size_t>(b.need(kDistExtra[ds]));
            if (b.overrun || d > out.size()) {
                err = "distance too far back";
                return false;
            }
            if (out.size() + len > maxBytes) {
                err = "inflated data too large";
                return false;
            }
            const std::size_t from = out.size() - d;
            for (std::size_t i = 0; i < len; ++i) out.push_back(out[from + i]);
        }
    }
}

}  // namespace

core::Result<std::vector<std::uint8_t>> inflateRaw(std::span<const std::uint8_t> in, std::size_t maxBytes) {
    Bits b{in};
    std::vector<std::uint8_t> out;
    std::string err;
    int last = 0;
    do {
        last = b.need(1);
        const int type = b.need(2);
        if (b.overrun) return fail(ErrorCode::InvalidFormat, "deflate: truncated stream");
        if (type == 0) {  // stored
            b.buf = 0;
            b.count = 0;
            if (b.pos + 4 > in.size()) return fail(ErrorCode::InvalidFormat, "deflate: truncated stored block");
            const std::uint16_t len = u16(in, b.pos), nlen = u16(in, b.pos + 2);
            b.pos += 4;
            if (static_cast<std::uint16_t>(~nlen) != len) return fail(ErrorCode::InvalidFormat, "deflate: bad stored length");
            if (b.pos + len > in.size()) return fail(ErrorCode::InvalidFormat, "deflate: truncated stored block");
            if (out.size() + len > maxBytes) return fail(ErrorCode::InvalidFormat, "inflated data too large");
            out.insert(out.end(), in.begin() + static_cast<std::ptrdiff_t>(b.pos), in.begin() + static_cast<std::ptrdiff_t>(b.pos + len));
            b.pos += len;
        } else if (type == 1) {  // fixed Huffman
            std::array<std::uint8_t, 288> l{};
            int i = 0;
            for (; i < 144; ++i) l[static_cast<std::size_t>(i)] = 8;
            for (; i < 256; ++i) l[static_cast<std::size_t>(i)] = 9;
            for (; i < 280; ++i) l[static_cast<std::size_t>(i)] = 7;
            for (; i < 288; ++i) l[static_cast<std::size_t>(i)] = 8;
            Huffman lit, dist;
            lit.build(l.data(), 288);
            std::array<std::uint8_t, 30> d{};
            d.fill(5);
            dist.build(d.data(), 30);
            if (!codes(b, out, lit, dist, maxBytes, err)) return fail(ErrorCode::InvalidFormat, "deflate: " + err);
        } else if (type == 2) {  // dynamic Huffman
            const int nlen = b.need(5) + 257, ndist = b.need(5) + 1, ncode = b.need(4) + 4;
            if (b.overrun || nlen > 286 || ndist > 30) return fail(ErrorCode::InvalidFormat, "deflate: bad code counts");
            static constexpr std::uint8_t kOrder[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
            std::array<std::uint8_t, 320> lengths{};
            for (int i = 0; i < ncode; ++i) lengths[kOrder[i]] = static_cast<std::uint8_t>(b.need(3));
            Huffman lencode;
            if (!lencode.build(lengths.data(), 19)) return fail(ErrorCode::InvalidFormat, "deflate: bad code length code");
            int index = 0;
            while (index < nlen + ndist) {
                int sym = lencode.decode(b);
                if (sym < 0) return fail(ErrorCode::InvalidFormat, "deflate: bad code length");
                if (sym < 16) {
                    lengths[static_cast<std::size_t>(index++)] = static_cast<std::uint8_t>(sym);
                    continue;
                }
                std::uint8_t value = 0;
                int repeat = 0;
                if (sym == 16) {
                    if (index == 0) return fail(ErrorCode::InvalidFormat, "deflate: repeat without length");
                    value = lengths[static_cast<std::size_t>(index - 1)];
                    repeat = 3 + b.need(2);
                } else if (sym == 17) {
                    repeat = 3 + b.need(3);
                } else {
                    repeat = 11 + b.need(7);
                }
                if (index + repeat > nlen + ndist) return fail(ErrorCode::InvalidFormat, "deflate: too many lengths");
                while (repeat--) lengths[static_cast<std::size_t>(index++)] = value;
            }
            if (lengths[256] == 0) return fail(ErrorCode::InvalidFormat, "deflate: no end-of-block code");
            Huffman lit, dist;
            if (!lit.build(lengths.data(), nlen) || !dist.build(lengths.data() + nlen, ndist))
                return fail(ErrorCode::InvalidFormat, "deflate: bad Huffman code");
            if (!codes(b, out, lit, dist, maxBytes, err)) return fail(ErrorCode::InvalidFormat, "deflate: " + err);
        } else {
            return fail(ErrorCode::InvalidFormat, "deflate: bad block type");
        }
        if (b.overrun) return fail(ErrorCode::InvalidFormat, "deflate: truncated stream");
    } while (!last);
    return out;
}

// ---- zip ------------------------------------------------------------------------------------------------------

core::Result<ZipReader> ZipReader::open(std::span<const std::uint8_t> d) {
    if (d.size() < 22) return fail(ErrorCode::InvalidFormat, "not a zip file");
    // End of central directory: last 22 bytes plus a comment of up to 65535 bytes.
    std::size_t eocd = std::string::npos;
    const std::size_t lowest = d.size() > 22 + 65535 ? d.size() - 22 - 65535 : 0;
    for (std::size_t i = d.size() - 22 + 1; i-- > lowest;)
        if (u32(d, i) == 0x06054b50) {
            eocd = i;
            break;
        }
    if (eocd == std::string::npos) return fail(ErrorCode::InvalidFormat, "not a zip file (no central directory)");
    const std::size_t count = u16(d, eocd + 10);
    const std::size_t cdSize = u32(d, eocd + 12), cdOffset = u32(d, eocd + 16);
    if (cdOffset > d.size() || cdSize > d.size() - cdOffset || count > 20000)
        return fail(ErrorCode::InvalidFormat, "zip: bad central directory");
    ZipReader z;
    z.m_data = d;
    std::size_t p = cdOffset;
    for (std::size_t i = 0; i < count; ++i) {
        if (p + 46 > cdOffset + cdSize || u32(d, p) != 0x02014b50) return fail(ErrorCode::InvalidFormat, "zip: bad directory entry");
        ZipReadEntry e;
        if (u16(d, p + 8) & 1) return fail(ErrorCode::Unsupported, "zip: encrypted entries are not supported");
        e.method = u16(d, p + 10);
        e.crc = u32(d, p + 16);
        e.compressedSize = u32(d, p + 20);
        e.size = u32(d, p + 24);
        const std::size_t nameLen = u16(d, p + 28), extraLen = u16(d, p + 30), commentLen = u16(d, p + 32);
        e.localOffset = u32(d, p + 42);
        if (p + 46 + nameLen > d.size()) return fail(ErrorCode::InvalidFormat, "zip: bad entry name");
        e.name.assign(reinterpret_cast<const char*>(d.data() + p + 46), nameLen);
        z.m_entries.push_back(std::move(e));
        p += 46 + nameLen + extraLen + commentLen;
    }
    return z;
}

const ZipReadEntry* ZipReader::find(std::string_view name) const {
    for (const ZipReadEntry& e : m_entries)
        if (e.name == name) return &e;
    return nullptr;
}

core::Result<std::vector<std::uint8_t>> ZipReader::read(const ZipReadEntry& e, std::size_t maxBytes) const {
    const auto d = m_data;
    const std::size_t lo = e.localOffset;
    if (lo + 30 > d.size() || u32(d, lo) != 0x04034b50) return fail(ErrorCode::InvalidFormat, "zip: bad local header");
    const std::size_t start = lo + 30 + u16(d, lo + 26) + u16(d, lo + 28);
    if (start > d.size() || e.compressedSize > d.size() - start) return fail(ErrorCode::InvalidFormat, "zip: entry outside the file");
    if (e.size > maxBytes) return fail(ErrorCode::InvalidFormat, "zip: entry too large");
    const auto raw = d.subspan(start, e.compressedSize);
    std::vector<std::uint8_t> out;
    if (e.method == 0) {
        out.assign(raw.begin(), raw.end());
    } else if (e.method == 8) {
        auto r = inflateRaw(raw, std::min<std::size_t>(maxBytes, e.size));
        if (!r) return r;
        out = std::move(*r);
    } else {
        return fail(ErrorCode::Unsupported, "zip: compression method " + std::to_string(e.method) + " is not supported");
    }
    if (out.size() != e.size || crc32(out) != e.crc) return fail(ErrorCode::InvalidFormat, "zip: entry " + e.name + " is corrupt");
    return out;
}

// ---- XLSX -----------------------------------------------------------------------------------------------------

namespace {

std::string decodeEntities(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '&') {
            out.push_back(s[i]);
            continue;
        }
        const std::size_t semi = s.find(';', i);
        if (semi == std::string_view::npos || semi - i > 10) {
            out.push_back('&');
            continue;
        }
        const std::string_view ent = s.substr(i + 1, semi - i - 1);
        std::uint32_t cp = 0;
        if (ent == "amp") cp = '&';
        else if (ent == "lt") cp = '<';
        else if (ent == "gt") cp = '>';
        else if (ent == "quot") cp = '"';
        else if (ent == "apos") cp = '\'';
        else if (ent.size() > 1 && ent[0] == '#') {
            const bool hex = ent[1] == 'x' || ent[1] == 'X';
            for (char ch : ent.substr(hex ? 2 : 1)) {
                const int v = (ch >= '0' && ch <= '9') ? ch - '0' : (hex && ch >= 'a' && ch <= 'f') ? ch - 'a' + 10 : (hex && ch >= 'A' && ch <= 'F') ? ch - 'A' + 10 : -1;
                if (v < 0 || cp > 0x10FFFF) {
                    cp = 0xFFFD;
                    break;
                }
                cp = cp * (hex ? 16 : 10) + static_cast<std::uint32_t>(v);
            }
        } else {
            out.push_back('&');
            continue;
        }
        if (cp > 0x10FFFF || (cp >= 0xD800 && cp < 0xE000)) cp = 0xFFFD;
        if (cp < 0x80) out.push_back(static_cast<char>(cp));
        else if (cp < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
        i = semi;
    }
    return out;
}

// Text of every <t>...</t> (or <t .../>) inside [begin, end) concatenated: rich text runs of one string.
std::string textRuns(std::string_view x) {
    std::string out;
    std::size_t p = 0;
    while ((p = x.find("<t", p)) != std::string_view::npos) {
        const char after = p + 2 < x.size() ? x[p + 2] : '\0';
        if (after != '>' && after != ' ') {  // <tc>, <tabColor>...
            p += 2;
            continue;
        }
        const std::size_t gt = x.find('>', p);
        if (gt == std::string_view::npos) break;
        if (x[gt - 1] == '/') {
            p = gt + 1;
            continue;
        }
        const std::size_t close = x.find("</t>", gt);
        if (close == std::string_view::npos) break;
        out += decodeEntities(x.substr(gt + 1, close - gt - 1));
        p = close + 4;
    }
    return out;
}

std::string attr(std::string_view tag, std::string_view name) {
    const std::string key = " " + std::string(name) + "=\"";
    const std::size_t p = tag.find(key);
    if (p == std::string_view::npos) return {};
    const std::size_t e = tag.find('"', p + key.size());
    return e == std::string_view::npos ? std::string{} : std::string(tag.substr(p + key.size(), e - p - key.size()));
}

int columnOf(const std::string& ref) {  // "C12" -> 2
    int c = 0;
    for (char ch : ref) {
        if (ch < 'A' || ch > 'Z') break;
        c = c * 26 + (ch - 'A' + 1);
        if (c > 16384) return -1;
    }
    return c - 1;
}

}  // namespace

namespace {

core::Result<std::vector<std::string>> sharedStrings(const ZipReader& z) {
    std::vector<std::string> shared;
    const ZipReadEntry* ss = z.find("xl/sharedStrings.xml");
    if (!ss) return shared;
    auto sx = z.read(*ss);
    if (!sx) return std::unexpected(sx.error());
    const std::string_view x(reinterpret_cast<const char*>(sx->data()), sx->size());
    std::size_t p = 0;
    while ((p = x.find("<si", p)) != std::string_view::npos) {
        const std::size_t e = x.find("</si>", p);
        if (e == std::string_view::npos) break;
        shared.push_back(textRuns(x.substr(p, e - p)));
        if (shared.size() > 2'000'000) return fail(ErrorCode::InvalidFormat, "xlsx: too many strings");
        p = e + 5;
    }
    return shared;
}

struct SheetRef {
    std::string name;
    std::string path;
};

// Worksheets in workbook order with their part paths; sheet1.xml alone when the workbook has no usable list.
core::Result<std::vector<SheetRef>> worksheets(const ZipReader& z) {
    std::vector<SheetRef> out;
    const ZipReadEntry* wb = z.find("xl/workbook.xml");
    const ZipReadEntry* re = z.find("xl/_rels/workbook.xml.rels");
    if (wb && re) {
        auto wbx = z.read(*wb, std::size_t{16} << 20);
        if (!wbx) return std::unexpected(wbx.error());  // a damaged workbook is an error, not a reason to guess
        auto rels = z.read(*re, std::size_t{16} << 20);
        if (!rels) return std::unexpected(rels.error());
        const std::string_view w(reinterpret_cast<const char*>(wbx->data()), wbx->size());
        const std::string_view r(reinterpret_cast<const char*>(rels->data()), rels->size());
        std::size_t s = 0;
        while ((s = w.find("<sheet ", s)) != std::string_view::npos) {
            const std::size_t end = w.find('>', s);
            if (end == std::string_view::npos) break;
            const std::string_view tag = w.substr(s, end - s);
            s = end;
            const std::string rid = attr(tag, "r:id");
            const std::size_t q = rid.empty() ? std::string_view::npos : r.find("Id=\"" + rid + "\"");
            if (q == std::string_view::npos) continue;
            const std::size_t a = r.rfind('<', q), b = r.find('>', q);
            if (a == std::string_view::npos || b == std::string_view::npos) continue;
            const std::string target = attr(r.substr(a, b - a), "Target");
            if (target.empty()) continue;
            out.push_back({decodeEntities(attr(tag, "name")), target[0] == '/' ? target.substr(1) : "xl/" + target});
            if (out.size() > 1024) return fail(ErrorCode::InvalidFormat, "xlsx: too many worksheets");
        }
    }
    if (out.empty()) out.push_back({"Sheet1", "xl/worksheets/sheet1.xml"});
    return out;
}

core::Result<std::vector<std::vector<std::string>>> sheetRows(const ZipReader& z, const std::string& sheetPath,
                                                              const std::vector<std::string>& shared) {
    const ZipReadEntry* se = z.find(sheetPath);
    if (!se) return fail(ErrorCode::InvalidFormat, "xlsx: worksheet " + sheetPath + " not found");
    auto sx = z.read(*se);
    if (!sx) return std::unexpected(sx.error());
    const std::string_view x(reinterpret_cast<const char*>(sx->data()), sx->size());
    std::vector<std::vector<std::string>> rows;
    std::size_t p = 0;
    while ((p = x.find("<row", p)) != std::string_view::npos) {
        const std::size_t rowEnd = x.find("</row>", p);
        const std::size_t tagEnd = x.find('>', p);
        if (tagEnd == std::string_view::npos) break;
        const std::string rnText = attr(x.substr(p, tagEnd - p), "r");
        std::size_t rowIndex = rows.size();
        if (!rnText.empty()) {
            const long long rn = std::atoll(rnText.c_str());
            if (rn < 1 || rn > 1'048'576) return fail(ErrorCode::InvalidFormat, "xlsx: bad row number");
            rowIndex = static_cast<std::size_t>(rn - 1);
        }
        if (rowIndex >= rows.size()) rows.resize(rowIndex + 1);
        if (x[tagEnd - 1] == '/' || rowEnd == std::string_view::npos) {
            p = tagEnd + 1;
            continue;
        }
        const std::string_view row = x.substr(tagEnd + 1, rowEnd - tagEnd - 1);
        std::size_t c = 0;
        int nextCol = 0;
        while ((c = row.find("<c", c)) != std::string_view::npos) {
            if (c + 2 < row.size() && row[c + 2] != ' ' && row[c + 2] != '>') {
                c += 2;
                continue;
            }
            const std::size_t cTagEnd = row.find('>', c);
            if (cTagEnd == std::string_view::npos) break;
            const std::string_view tag = row.substr(c, cTagEnd - c);
            const std::string ref = attr(tag, "r"), type = attr(tag, "t");
            const int col = ref.empty() ? nextCol : columnOf(ref);
            if (col < 0) return fail(ErrorCode::InvalidFormat, "xlsx: bad cell reference");
            nextCol = col + 1;
            std::string value;
            std::size_t next = cTagEnd + 1;
            if (row[cTagEnd - 1] != '/') {
                const std::size_t cEnd = row.find("</c>", cTagEnd);
                if (cEnd == std::string_view::npos) break;
                const std::string_view body = row.substr(cTagEnd + 1, cEnd - cTagEnd - 1);
                next = cEnd + 4;
                if (type == "inlineStr") {
                    value = textRuns(body);
                } else {
                    const std::size_t v = body.find("<v>"), ve = body.find("</v>");
                    if (v != std::string_view::npos && ve != std::string_view::npos && ve > v)
                        value = decodeEntities(body.substr(v + 3, ve - v - 3));
                    if (type == "s") {
                        const long long i = std::atoll(value.c_str());
                        value = (i >= 0 && static_cast<std::size_t>(i) < shared.size()) ? shared[static_cast<std::size_t>(i)] : std::string{};
                    } else if (type == "b") {
                        value = value == "1" ? "TRUE" : "FALSE";
                    }
                }
            }
            auto& r = rows[rowIndex];
            if (static_cast<std::size_t>(col) >= r.size()) r.resize(static_cast<std::size_t>(col) + 1);
            r[static_cast<std::size_t>(col)] = std::move(value);
            c = next;
        }
        p = rowEnd + 6;
    }
    return rows;
}

}  // namespace

core::Result<std::vector<std::vector<std::string>>> parseXlsx(std::span<const std::uint8_t> data) {
    auto z = ZipReader::open(data);
    if (!z) return std::unexpected(z.error());
    auto sheets = worksheets(*z);
    if (!sheets) return std::unexpected(sheets.error());
    auto shared = sharedStrings(*z);
    if (!shared) return std::unexpected(shared.error());
    if (!z->find(sheets->front().path)) return fail(ErrorCode::InvalidFormat, "xlsx: no worksheet found");
    return sheetRows(*z, sheets->front().path, *shared);
}

core::Result<std::vector<XlsxSheet>> parseXlsxSheets(std::span<const std::uint8_t> data) {
    auto z = ZipReader::open(data);
    if (!z) return std::unexpected(z.error());
    auto sheets = worksheets(*z);
    if (!sheets) return std::unexpected(sheets.error());
    auto shared = sharedStrings(*z);
    if (!shared) return std::unexpected(shared.error());
    std::vector<XlsxSheet> out;
    for (const SheetRef& s : *sheets) {
        if (!z->find(s.path)) continue;  // a chart sheet or a missing part: not a table
        auto rows = sheetRows(*z, s.path, *shared);
        if (!rows) return std::unexpected(rows.error());
        out.push_back({s.name.empty() ? "Sheet" + std::to_string(out.size() + 1) : s.name, std::move(*rows)});
    }
    if (out.empty()) return fail(ErrorCode::InvalidFormat, "xlsx: no worksheet found");
    return out;
}

}  // namespace lvd::table
