// SPDX-License-Identifier: Apache-2.0
#include "table/zip.h"

#include <algorithm>
#include <array>

namespace lvd::table {

using core::ErrorCode;
using core::fail;

namespace {

const std::array<std::uint32_t, 256>& crcTable() {
    static const std::array<std::uint32_t, 256> t = [] {
        std::array<std::uint32_t, 256> a{};
        for (std::uint32_t i = 0; i < 256; ++i) {
            std::uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            a[i] = c;
        }
        return a;
    }();
    return t;
}

class BitWriter {
public:
    explicit BitWriter(std::vector<std::uint8_t>& out) : m_out(out) {}
    void bits(std::uint32_t value, int count) {  // LSB first
        m_acc |= static_cast<std::uint64_t>(value) << m_n;
        m_n += count;
        while (m_n >= 8) {
            m_out.push_back(static_cast<std::uint8_t>(m_acc & 0xFF));
            m_acc >>= 8;
            m_n -= 8;
        }
    }
    // Huffman codes are packed starting with the most significant bit of the code.
    void code(std::uint32_t code, int length) {
        std::uint32_t r = 0;
        for (int i = 0; i < length; ++i) r |= ((code >> i) & 1u) << (length - 1 - i);
        bits(r, length);
    }
    void flush() {
        if (m_n > 0) {
            m_out.push_back(static_cast<std::uint8_t>(m_acc & 0xFF));
            m_acc = 0;
            m_n = 0;
        }
    }

private:
    std::vector<std::uint8_t>& m_out;
    std::uint64_t m_acc = 0;
    int m_n = 0;
};

constexpr std::uint16_t kLenBase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
constexpr std::uint8_t kLenExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
constexpr std::uint16_t kDistBase[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
constexpr std::uint8_t kDistExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

void fixedSymbol(BitWriter& w, unsigned sym) {
    if (sym <= 143) w.code(0x30 + sym, 8);
    else if (sym <= 255) w.code(0x190 + (sym - 144), 9);
    else if (sym <= 279) w.code(sym - 256, 7);
    else w.code(0xC0 + (sym - 280), 8);
}

void putLength(BitWriter& w, unsigned len) {
    int i = 28;
    while (kLenBase[i] > len) --i;
    fixedSymbol(w, 257 + static_cast<unsigned>(i));
    if (kLenExtra[i]) w.bits(len - kLenBase[i], kLenExtra[i]);
}

void putDistance(BitWriter& w, unsigned dist) {
    int i = 29;
    while (kDistBase[i] > dist) --i;
    w.code(static_cast<std::uint32_t>(i), 5);
    if (kDistExtra[i]) w.bits(dist - kDistBase[i], kDistExtra[i]);
}

void le16(std::vector<std::uint8_t>& o, std::uint32_t v) {
    o.push_back(static_cast<std::uint8_t>(v));
    o.push_back(static_cast<std::uint8_t>(v >> 8));
}
void le32(std::vector<std::uint8_t>& o, std::uint32_t v) {
    le16(o, v & 0xFFFF);
    le16(o, v >> 16);
}

bool validName(const std::string& n) {
    if (n.empty() || n.size() > 255 || n.front() == '/' || n.back() == '/') return false;
    for (unsigned char c : n)
        if (c < 0x20 || c > 0x7E || c == '\\') return false;
    std::size_t p = 0;
    while (p <= n.size()) {
        const std::size_t q = n.find('/', p);
        const std::string seg = n.substr(p, q == std::string::npos ? std::string::npos : q - p);
        if (seg.empty() || seg == "..") return false;
        if (q == std::string::npos) break;
        p = q + 1;
    }
    return true;
}

}  // namespace

std::uint32_t crc32(std::span<const std::uint8_t> data, std::uint32_t previous) {
    std::uint32_t c = ~previous;
    const auto& t = crcTable();
    for (std::uint8_t b : data) c = t[(c ^ b) & 0xFF] ^ (c >> 8);
    return ~c;
}

std::vector<std::uint8_t> deflateRaw(std::span<const std::uint8_t> data) {
    std::vector<std::uint8_t> out;
    out.reserve(data.size() / 3 + 64);
    BitWriter w(out);
    w.bits(1, 1);  // BFINAL
    w.bits(1, 2);  // BTYPE = fixed Huffman
    constexpr std::size_t kWindow = 32768, kHashBits = 15, kMaxChain = 48, kMinMatch = 3, kMaxMatch = 258;
    std::vector<std::int32_t> head(std::size_t{1} << kHashBits, -1);
    std::vector<std::int32_t> prev(kWindow, -1);
    const std::size_t n = data.size();
    auto hash = [&](std::size_t i) {
        return ((static_cast<std::uint32_t>(data[i]) << 10) ^ (static_cast<std::uint32_t>(data[i + 1]) << 5) ^ data[i + 2]) & ((1u << kHashBits) - 1);
    };
    auto insert = [&](std::size_t i) {
        if (i + kMinMatch > n) return;
        const std::uint32_t h = hash(i);
        prev[i & (kWindow - 1)] = head[h];
        head[h] = static_cast<std::int32_t>(i);
    };
    std::size_t i = 0;
    while (i < n) {
        std::size_t bestLen = 0, bestDist = 0;
        if (i + kMinMatch <= n) {
            std::int32_t cand = head[hash(i)];
            std::size_t chain = 0;
            while (cand >= 0 && chain++ < kMaxChain) {
                const std::size_t c = static_cast<std::size_t>(cand);
                if (i - c > kWindow - 1 || c >= i) break;
                std::size_t l = 0;
                const std::size_t maxl = std::min(kMaxMatch, n - i);
                while (l < maxl && data[c + l] == data[i + l]) ++l;
                if (l > bestLen) {
                    bestLen = l;
                    bestDist = i - c;
                    if (l == maxl) break;
                }
                const std::int32_t nx = prev[c & (kWindow - 1)];
                if (nx >= cand) break;  // stale ring entry
                cand = nx;
            }
        }
        if (bestLen >= kMinMatch) {
            putLength(w, static_cast<unsigned>(bestLen));
            putDistance(w, static_cast<unsigned>(bestDist));
            for (std::size_t k = 0; k < bestLen; ++k) insert(i + k);
            i += bestLen;
        } else {
            fixedSymbol(w, data[i]);
            insert(i);
            ++i;
        }
    }
    fixedSymbol(w, 256);
    w.flush();
    return out;
}

core::Result<std::vector<std::uint8_t>> writeZip(const std::vector<ZipEntry>& entries) {
    if (entries.size() > 65535) return fail(ErrorCode::Unsupported, "too many zip entries");
    struct Rec {
        std::string name;
        std::uint32_t crc, csize, usize, offset;
        std::uint16_t method;
    };
    std::vector<Rec> recs;
    std::vector<std::uint8_t> out;
    constexpr std::uint32_t kTime = 0, kDate = 0x0021;  // 1980-01-01
    for (const ZipEntry& e : entries) {
        if (!validName(e.name)) return fail(ErrorCode::InvalidFormat, "invalid zip entry name");
        if (e.data.size() >= 0xFFFFFFFFull || out.size() >= 0xF0000000ull) return fail(ErrorCode::Unsupported, "zip64 is not supported");
        Rec r{e.name, crc32(e.data), 0, static_cast<std::uint32_t>(e.data.size()), static_cast<std::uint32_t>(out.size()), 0};
        std::vector<std::uint8_t> packed;
        if (e.compress && !e.data.empty()) {
            packed = deflateRaw(e.data);
            if (packed.size() < e.data.size()) r.method = 8;
        }
        const std::vector<std::uint8_t>& body = r.method == 8 ? packed : e.data;
        r.csize = static_cast<std::uint32_t>(body.size());
        le32(out, 0x04034b50);
        le16(out, 20);
        le16(out, 0);  // flags: names are ASCII
        le16(out, r.method);
        le16(out, kTime);
        le16(out, kDate);
        le32(out, r.crc);
        le32(out, r.csize);
        le32(out, r.usize);
        le16(out, static_cast<std::uint32_t>(r.name.size()));
        le16(out, 0);
        out.insert(out.end(), r.name.begin(), r.name.end());
        out.insert(out.end(), body.begin(), body.end());
        recs.push_back(std::move(r));
    }
    const std::uint32_t cdOffset = static_cast<std::uint32_t>(out.size());
    for (const Rec& r : recs) {
        le32(out, 0x02014b50);
        le16(out, 20);
        le16(out, 20);
        le16(out, 0);
        le16(out, r.method);
        le16(out, kTime);
        le16(out, kDate);
        le32(out, r.crc);
        le32(out, r.csize);
        le32(out, r.usize);
        le16(out, static_cast<std::uint32_t>(r.name.size()));
        le16(out, 0);
        le16(out, 0);
        le16(out, 0);
        le16(out, 0);
        le32(out, 0);
        le32(out, r.offset);
        out.insert(out.end(), r.name.begin(), r.name.end());
    }
    const std::uint32_t cdSize = static_cast<std::uint32_t>(out.size()) - cdOffset;
    le32(out, 0x06054b50);
    le16(out, 0);
    le16(out, 0);
    le16(out, static_cast<std::uint32_t>(recs.size()));
    le16(out, static_cast<std::uint32_t>(recs.size()));
    le32(out, cdSize);
    le32(out, cdOffset);
    le16(out, 0);
    return out;
}

}  // namespace lvd::table
