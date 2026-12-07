// SPDX-License-Identifier: Apache-2.0
#include "draw/dxf_reader.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <map>
#include <optional>

namespace lvd::draw {

namespace {

constexpr std::size_t kMaxBytes = 32u << 20;
constexpr std::size_t kMaxEntities = 500000;
constexpr int kMaxDepth = 8;
constexpr double kPi = 3.14159265358979323846;

struct Group {
    int code = 0;
    std::string value;
};

struct Entity {
    std::string type;
    std::vector<Group> groups;
    std::vector<Entity> vertices;  // POLYLINE

    const std::string* str(int code) const {
        for (const Group& g : groups)
            if (g.code == code) return &g.value;
        return nullptr;
    }
    double num(int code, double def = 0.0) const {
        const std::string* s = str(code);
        if (!s) return def;
        double v = def;
        const auto r = std::from_chars(s->data(), s->data() + s->size(), v);
        return r.ec == std::errc() && std::isfinite(v) ? v : def;
    }
};

struct Block {
    DxfPoint base;
    std::vector<Entity> entities;
};

// 2D affine transform: p' = (a c; b d) p + (e, f).
struct Xform {
    double a = 1, b = 0, c = 0, d = 1, e = 0, f = 0;
    DxfPoint apply(DxfPoint p) const { return {a * p.x + c * p.y + e, b * p.x + d * p.y + f}; }
    Xform then(const Xform& o) const {  // this, then o
        return {o.a * a + o.c * b, o.b * a + o.d * b, o.a * c + o.c * d, o.b * c + o.d * d, o.a * e + o.c * f + o.e, o.b * e + o.d * f + o.f};
    }
    double scale() const { return std::sqrt(std::fabs(a * d - b * c)); }
    bool uniform() const { return std::fabs(a - d) < 1e-9 && std::fabs(b + c) < 1e-9; }  // rotation and scale, no mirror
    double angle() const { return std::atan2(b, a) * 180.0 / kPi; }
};

core::Error bad(const std::string& msg) {
    return core::Error{core::ErrorCode::InvalidFormat, "DXF: " + msg};
}

std::string trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
    return std::string(s);
}

void appendUtf8(std::string& out, unsigned cp) {
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x110000) {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

bool validUtf8(std::string_view s) {
    for (std::size_t i = 0; i < s.size();) {
        const auto c = static_cast<unsigned char>(s[i]);
        std::size_t n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
        if (n == 0 || i + n > s.size()) return false;
        for (std::size_t k = 1; k < n; ++k)
            if ((static_cast<unsigned char>(s[i + k]) & 0xC0) != 0x80) return false;
        i += n;
    }
    return true;
}

// DXF text to UTF-8: \U+XXXX escapes, %%c %%d %%p %%%, control codes %%u %%o removed; older files in a single-byte
// code page are read as Latin-1.
std::string decodeText(std::string_view raw) {
    std::string s;
    if (validUtf8(raw)) {
        s = std::string(raw);
    } else {
        for (const char ch : raw) appendUtf8(s, static_cast<unsigned char>(ch));
    }
    std::string out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 6 < s.size() && (s[i + 1] == 'U' || s[i + 1] == 'u') && s[i + 2] == '+') {
            unsigned cp = 0;
            const auto r = std::from_chars(s.data() + i + 3, s.data() + std::min(s.size(), i + 7), cp, 16);
            if (r.ec == std::errc() && r.ptr == s.data() + i + 7) {
                appendUtf8(out, cp);
                i += 6;
                continue;
            }
        }
        if (s[i] == '%' && i + 2 < s.size() && s[i + 1] == '%') {
            const char k = static_cast<char>(std::tolower(static_cast<unsigned char>(s[i + 2])));
            if (k == 'c') out += "\xC3\x98";
            else if (k == 'd') out += "\xC2\xB0";
            else if (k == 'p') out += "\xC2\xB1";
            else if (k == '%') out += '%';
            if (k == 'c' || k == 'd' || k == 'p' || k == '%' || k == 'u' || k == 'o') {
                i += 2;
                continue;
            }
        }
        out += s[i];
    }
    return out;
}

// MTEXT formatting codes out: \P line break, \~ space, \X...; codes, braces.
std::string plainMtext(const std::string& s) {
    std::string out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (c == '{' || c == '}') continue;
        if (c == '\\' && i + 1 < s.size()) {
            const char k = s[i + 1];
            if (k == 'P') {
                out += '\n';
                ++i;
            } else if (k == '~') {
                out += ' ';
                ++i;
            } else if (k == '\\' || k == '{' || k == '}') {
                out += k;
                ++i;
            } else if (std::string_view("LlOoKk").find(k) != std::string_view::npos) {
                ++i;
            } else if (std::string_view("ACFfHQTWpS").find(k) != std::string_view::npos) {
                const std::size_t end = s.find(';', i);
                if (end == std::string::npos) break;
                if (k == 'S') {  // stacked text a^b: keep "a/b"
                    std::string st = s.substr(i + 2, end - i - 2);
                    std::replace(st.begin(), st.end(), '^', '/');
                    std::replace(st.begin(), st.end(), '#', '/');
                    out += st;
                }
                i = end;
            } else {
                out += c;
            }
            continue;
        }
        out += c;
    }
    return out;
}

class Reader {
public:
    explicit Reader(std::string_view t) : m_text(t) {}

    core::Result<DxfDrawing> run() {
        std::vector<Group> all;
        if (auto r = tokenize(all); !r) return std::unexpected(r.error());
        std::size_t i = 0;
        while (i < all.size()) {
            if (all[i].code == 0 && all[i].value == "SECTION" && i + 1 < all.size() && all[i + 1].code == 2) {
                const std::string name = all[i + 1].value;
                i += 2;
                const std::size_t end = findEnd(all, i);
                if (name == "HEADER") header(all, i, end);
                else if (name == "BLOCKS") blocks(all, i, end);
                else if (name == "ENTITIES") m_entities = entities(all, i, end);
                i = end + 1;
            } else {
                ++i;
            }
        }
        Xform unit;
        unit.a = unit.d = m_unit;
        for (const Entity& e : m_entities)
            if (auto r = emit(e, unit, 0); !r) return std::unexpected(r.error());
        if (m_out.empty()) return std::unexpected(bad("no lines, arcs or texts in the ENTITIES section"));
        return std::move(m_out);
    }

private:
    core::Result<void> tokenize(std::vector<Group>& out) {
        std::size_t pos = 0;
        auto nextLine = [&](std::string& line) {
            if (pos >= m_text.size()) return false;
            std::size_t e = m_text.find('\n', pos);
            if (e == std::string_view::npos) e = m_text.size();
            line = std::string(m_text.substr(pos, e - pos));
            if (!line.empty() && line.back() == '\r') line.pop_back();
            pos = e + 1;
            return true;
        };
        std::string codeLine, value;
        while (nextLine(codeLine)) {
            const std::string c = trim(codeLine);
            if (c.empty() && pos >= m_text.size()) break;
            int code = 0;
            const auto r = std::from_chars(c.data(), c.data() + c.size(), code);
            if (r.ec != std::errc() || r.ptr != c.data() + c.size() || code < 0 || code > 1071)
                return std::unexpected(bad("group code expected, found \"" + c.substr(0, 20) + "\" (line " + std::to_string(out.size() * 2 + 1) + ")"));
            if (!nextLine(value)) return std::unexpected(bad("the file ends inside a group"));
            if (value.size() > 4096) return std::unexpected(bad("a value longer than 4096 characters"));
            out.push_back({code, code == 1 || code == 3 ? value : trim(value)});
            if (out.size() > kMaxEntities * 8) return std::unexpected(bad("too many groups"));
            if (code == 0 && out.back().value == "EOF") break;
        }
        return {};
    }

    static std::size_t findEnd(const std::vector<Group>& g, std::size_t from) {
        for (std::size_t i = from; i < g.size(); ++i)
            if (g[i].code == 0 && g[i].value == "ENDSEC") return i;
        return g.size();
    }

    void header(const std::vector<Group>& g, std::size_t from, std::size_t end) {
        for (std::size_t i = from; i + 1 < end; ++i)
            if (g[i].code == 9 && g[i].value == "$INSUNITS" && g[i + 1].code == 70) {
                int u = 0;
                std::from_chars(g[i + 1].value.data(), g[i + 1].value.data() + g[i + 1].value.size(), u);
                m_unit = u == 1 ? 25.4 : u == 2 ? 304.8 : u == 5 ? 10.0 : u == 6 ? 1000.0 : u == 8 ? 25.4e-6 : u == 9 ? 0.0254 : 1.0;
            }
    }

    // Entities between `from` and `end`, a POLYLINE gathering its VERTEX entities.
    std::vector<Entity> entities(const std::vector<Group>& g, std::size_t from, std::size_t end) {
        std::vector<Entity> out;
        Entity* poly = nullptr;
        for (std::size_t i = from; i < end; ++i) {
            if (g[i].code != 0) continue;
            Entity e;
            e.type = g[i].value;
            std::size_t k = i + 1;
            for (; k < end && g[k].code != 0; ++k) e.groups.push_back(g[k]);
            i = k - 1;
            if (e.type == "VERTEX" && poly) {
                poly->vertices.push_back(std::move(e));
            } else if (e.type == "SEQEND") {
                poly = nullptr;
            } else {
                out.push_back(std::move(e));
                poly = out.back().type == "POLYLINE" ? &out.back() : nullptr;
            }
        }
        return out;
    }

    void blocks(const std::vector<Group>& g, std::size_t from, std::size_t end) {
        for (std::size_t i = from; i < end; ++i) {
            if (g[i].code != 0 || g[i].value != "BLOCK") continue;
            std::string name;
            DxfPoint base;
            std::size_t k = i + 1;
            for (; k < end && g[k].code != 0; ++k) {
                if (g[k].code == 2) name = g[k].value;
                if (g[k].code == 10) base.x = std::strtod(g[k].value.c_str(), nullptr);
                if (g[k].code == 20) base.y = std::strtod(g[k].value.c_str(), nullptr);
            }
            std::size_t stop = k;
            while (stop < end && !(g[stop].code == 0 && g[stop].value == "ENDBLK")) ++stop;
            if (!name.empty()) m_blocks[name] = {base, entities(g, k, stop)};
            i = stop;
        }
    }

    void grow(DxfPoint p) {
        m_out.min = {std::min(m_out.min.x, p.x), std::min(m_out.min.y, p.y)};
        m_out.max = {std::max(m_out.max.x, p.x), std::max(m_out.max.y, p.y)};
    }

    core::Result<void> count() {
        if (++m_count > kMaxEntities) return std::unexpected(bad("more than 500000 entities (with the blocks expanded)"));
        return {};
    }

    void polyline(std::vector<DxfPoint> pts, bool closed, const Xform& x) {
        if (pts.size() < 2) return;
        for (DxfPoint& p : pts) {
            p = x.apply(p);
            grow(p);
        }
        m_out.lines.push_back({std::move(pts), closed});
    }

    void arc(DxfPoint c, double r, double a0, double a1, const Xform& x) {
        if (!(r > 0)) return;
        if (x.uniform()) {
            DxfArc out{x.apply(c), r * x.scale(), a0 + x.angle(), a1 + x.angle()};
            grow({out.centre.x - out.radius, out.centre.y - out.radius});
            grow({out.centre.x + out.radius, out.centre.y + out.radius});
            m_out.arcs.push_back(out);
            return;
        }
        // Mirrored or stretched: as a polyline.
        double sweep = a1 - a0;
        while (sweep <= 0) sweep += 360;
        const int n = std::max(4, static_cast<int>(std::ceil(sweep / 10)));
        std::vector<DxfPoint> pts;
        for (int i = 0; i <= n; ++i) {
            const double t = (a0 + sweep * i / n) * kPi / 180.0;
            pts.push_back({c.x + r * std::cos(t), c.y + r * std::sin(t)});
        }
        polyline(std::move(pts), false, x);
    }

    core::Result<void> emit(const Entity& e, const Xform& x, int depth) {
        const std::string& t = e.type;
        if (t == "LINE") {
            if (auto r = count(); !r) return r;
            polyline({{e.num(10), e.num(20)}, {e.num(11), e.num(21)}}, false, x);
        } else if (t == "LWPOLYLINE") {
            if (auto r = count(); !r) return r;
            std::vector<DxfPoint> pts;
            std::optional<double> px;
            for (const Group& g : e.groups) {
                if (g.code == 10) px = std::strtod(g.value.c_str(), nullptr);
                if (g.code == 20 && px) {
                    pts.push_back({*px, std::strtod(g.value.c_str(), nullptr)});
                    px.reset();
                }
            }
            polyline(std::move(pts), (static_cast<int>(e.num(70)) & 1) != 0, x);
        } else if (t == "POLYLINE") {
            if (auto r = count(); !r) return r;
            std::vector<DxfPoint> pts;
            for (const Entity& v : e.vertices) pts.push_back({v.num(10), v.num(20)});
            polyline(std::move(pts), (static_cast<int>(e.num(70)) & 1) != 0, x);
        } else if (t == "CIRCLE") {
            if (auto r = count(); !r) return r;
            arc({e.num(10), e.num(20)}, e.num(40), 0, 360, x);
        } else if (t == "ARC") {
            if (auto r = count(); !r) return r;
            arc({e.num(10), e.num(20)}, e.num(40), e.num(50), e.num(51), x);
        } else if (t == "TEXT" || t == "ATTDEF" || t == "ATTRIB") {
            if (t == "ATTDEF") return {};  // a definition shows its tag, not text: the ATTRIB of the INSERT has the value
            if (auto r = count(); !r) return r;
            const std::string* s = e.str(1);
            if (!s || s->empty()) return {};
            DxfText out;
            out.hAlign = std::clamp(static_cast<int>(e.num(72)), 0, 5);
            out.vAlign = std::clamp(static_cast<int>(e.num(t == "TEXT" ? 73 : 74)), 0, 3);
            if (out.hAlign == 3 || out.hAlign == 5) out.hAlign = 0;  // aligned / fit: from the start point
            if (out.hAlign == 4) out.hAlign = 1, out.vAlign = 2;     // middle
            const bool aligned = out.hAlign != 0 || out.vAlign != 0;
            out.at = x.apply(aligned && e.str(11) ? DxfPoint{e.num(11), e.num(21)} : DxfPoint{e.num(10), e.num(20)});
            out.height = std::max(0.1, e.num(40, 2.5) * x.scale());
            out.rotationDeg = e.num(50) + x.angle();
            out.text = decodeText(*s);
            textBounds(out);
            m_out.texts.push_back(std::move(out));
        } else if (t == "MTEXT") {
            if (auto r = count(); !r) return r;
            std::string raw;
            for (const Group& g : e.groups)
                if (g.code == 3) raw += g.value;
            if (const std::string* s = e.str(1)) raw += *s;
            if (raw.empty()) return {};
            DxfText out;
            const int attach = std::clamp(static_cast<int>(e.num(71, 1)), 1, 9);
            out.hAlign = (attach - 1) % 3;
            out.vAlign = attach <= 3 ? 3 : attach <= 6 ? 2 : 1;
            out.at = x.apply({e.num(10), e.num(20)});
            out.height = std::max(0.1, e.num(40, 2.5) * x.scale());
            out.rotationDeg = e.num(50) + x.angle();
            out.text = plainMtext(decodeText(raw));
            textBounds(out);
            m_out.texts.push_back(std::move(out));
        } else if (t == "INSERT") {
            if (depth >= kMaxDepth) return std::unexpected(bad("blocks nested more than 8 deep"));
            const std::string* name = e.str(2);
            const auto b = name ? m_blocks.find(*name) : m_blocks.end();
            if (b == m_blocks.end()) return {};
            const double sx = e.num(41, 1.0), sy = e.num(42, 1.0), rot = e.num(50) * kPi / 180.0;
            Xform local;  // move the base point to the origin, scale, rotate, move to the insertion point
            local.e = -b->second.base.x;
            local.f = -b->second.base.y;
            Xform s{sx, 0, 0, sy, 0, 0};
            Xform r{std::cos(rot), std::sin(rot), -std::sin(rot), std::cos(rot), e.num(10), e.num(20)};
            const Xform total = local.then(s).then(r).then(x);
            for (const Entity& inner : b->second.entities)  // (its ATTRIBs follow as entities of their own)
                if (auto res = emit(inner, total, depth + 1); !res) return res;
        } else {
            ++m_out.skipped;
        }
        return {};
    }

    void textBounds(const DxfText& t) {
        std::size_t longest = 0, lines = 1, cur = 0;
        for (const char c : t.text) {
            if (c == '\n') {
                ++lines;
                cur = 0;
            } else if ((static_cast<unsigned char>(c) & 0xC0) != 0x80) {
                longest = std::max(longest, ++cur);
            }
        }
        const double w = 0.6 * t.height * static_cast<double>(longest), h = t.height * 1.4 * static_cast<double>(lines);
        const double x0 = t.hAlign == 0 ? 0 : t.hAlign == 1 ? -w / 2 : -w;
        const double y0 = t.vAlign == 3 ? -h : t.vAlign == 2 ? -h / 2 : 0;
        const double a = t.rotationDeg * kPi / 180.0;
        for (const auto [u, v] : {std::pair{x0, y0}, std::pair{x0 + w, y0}, std::pair{x0, y0 + h}, std::pair{x0 + w, y0 + h}})
            grow({t.at.x + u * std::cos(a) - v * std::sin(a), t.at.y + u * std::sin(a) + v * std::cos(a)});
    }

    std::string_view m_text;
    double m_unit = 1.0;
    std::map<std::string, Block> m_blocks;
    std::vector<Entity> m_entities;
    std::size_t m_count = 0;
    DxfDrawing m_out;
};

}  // namespace

core::Result<DxfDrawing> readDxf(std::string_view text) {
    if (text.size() > kMaxBytes) return std::unexpected(bad("the file is larger than 32 MiB"));
    if (text.starts_with("AutoCAD Binary DXF")) return std::unexpected(bad("binary DXF is not read: save it as ASCII DXF"));
    if (text.size() >= 6 && text.substr(0, 2) == "AC" && std::isdigit(static_cast<unsigned char>(text[2])))
        return std::unexpected(bad("this is a DWG file: save the drawing as DXF"));
    return Reader(text).run();
}

core::Result<DxfDrawing> readDxfFile(const std::filesystem::path& file) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(file, ec);
    if (ec) return core::fail(core::ErrorCode::Io, "cannot read " + file.generic_string() + ": " + ec.message());
    if (size > kMaxBytes) return std::unexpected(bad("the file is larger than 32 MiB"));
    std::ifstream in(file, std::ios::binary);
    if (!in) return core::fail(core::ErrorCode::Io, "cannot open " + file.generic_string());
    std::string text(static_cast<std::size_t>(size), '\0');
    in.read(text.data(), static_cast<std::streamsize>(size));
    return readDxf(text);
}

}  // namespace lvd::draw
