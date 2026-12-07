// SPDX-License-Identifier: Apache-2.0
#include "draw/dxf_writer.h"

#include <charconv>
#include <cmath>

namespace lvd::draw {

std::string dxfNumber(double v) {
    if (!std::isfinite(v)) v = 0.0;
    double r = std::round(v * 10000.0) / 10000.0;
    if (r == 0.0) r = 0.0;  // no "-0"
    char buf[64];
    const auto res = std::to_chars(buf, buf + sizeof buf, r, std::chars_format::fixed, 4);
    std::string s(buf, res.ptr);
    while (!s.empty() && s.back() == '0') s.pop_back();
    if (!s.empty() && s.back() == '.') s.pop_back();
    return s;
}

std::string toCp1252(const std::string& utf8) {
    std::string out;
    out.reserve(utf8.size());
    for (std::size_t i = 0; i < utf8.size();) {
        const auto c = static_cast<unsigned char>(utf8[i]);
        unsigned cp = 0;
        std::size_t n = 1;
        if (c < 0x80) cp = c;
        else if ((c & 0xE0) == 0xC0) cp = c & 0x1F, n = 2;
        else if ((c & 0xF0) == 0xE0) cp = c & 0x0F, n = 3;
        else if ((c & 0xF8) == 0xF0) cp = c & 0x07, n = 4;
        else cp = '?';
        if (n > 1) {
            if (i + n > utf8.size()) {
                cp = '?';
                n = utf8.size() - i;
            } else {
                for (std::size_t k = 1; k < n; ++k) {
                    const auto cc = static_cast<unsigned char>(utf8[i + k]);
                    if ((cc & 0xC0) != 0x80) {
                        cp = '?';
                        n = k;
                        break;
                    }
                    cp = (cp << 6) | (cc & 0x3F);
                }
            }
        }
        i += n;
        if (cp < 0x20) out += ' ';
        else if (cp < 0x80 || (cp >= 0xA0 && cp < 0x100)) out += static_cast<char>(cp);
        else if (cp == 0x20AC) out += static_cast<char>(0x80);  // euro sign
        else out += '?';
    }
    return out;
}

void DxfWriter::g(int code, const std::string& v) {
    m_entities += std::to_string(code);
    m_entities += "\r\n";
    m_entities += v;
    m_entities += "\r\n";
}

void DxfWriter::layer(const std::string& name, int colour) {
    for (auto& [n, c] : m_layers)
        if (n == name) {
            c = colour;
            return;
        }
    m_layers.emplace_back(name, colour);
}

void DxfWriter::ensure(const std::string& name) {
    for (const auto& [n, c] : m_layers)
        if (n == name) return;
    m_layers.emplace_back(name, 7);
}

void DxfWriter::line(const std::string& layer, Pt a, Pt b) {
    ensure(layer);
    ++m_count;
    g(0, "LINE");
    g(8, layer);
    g(10, dxfNumber(a.x));
    g(20, dxfNumber(a.y));
    g(30, "0");
    g(11, dxfNumber(b.x));
    g(21, dxfNumber(b.y));
    g(31, "0");
}

void DxfWriter::polyline(const std::string& layer, const std::vector<Pt>& pts, bool closed) {
    if (pts.size() < 2) return;
    if (pts.size() == 2 && !closed) {
        line(layer, pts[0], pts[1]);
        return;
    }
    ensure(layer);
    ++m_count;
    g(0, "POLYLINE");
    g(8, layer);
    g(66, "1");
    g(10, "0");
    g(20, "0");
    g(30, "0");
    g(70, closed ? "1" : "0");
    for (const Pt& p : pts) {
        g(0, "VERTEX");
        g(8, layer);
        g(10, dxfNumber(p.x));
        g(20, dxfNumber(p.y));
        g(30, "0");
    }
    g(0, "SEQEND");
    g(8, layer);
}

void DxfWriter::circle(const std::string& layer, Pt c, double r) {
    ensure(layer);
    ++m_count;
    g(0, "CIRCLE");
    g(8, layer);
    g(10, dxfNumber(c.x));
    g(20, dxfNumber(c.y));
    g(30, "0");
    g(40, dxfNumber(r));
}

void DxfWriter::text(const std::string& layer, Pt at, double height, const std::string& utf8, double rotationDeg) {
    const std::string t = toCp1252(utf8);
    if (t.find_first_not_of(' ') == std::string::npos || height <= 0) return;
    ensure(layer);
    ++m_count;
    g(0, "TEXT");
    g(8, layer);
    g(10, dxfNumber(at.x));
    g(20, dxfNumber(at.y));
    g(30, "0");
    g(40, dxfNumber(height));
    g(1, t);
    if (std::fabs(rotationDeg) > 1e-6) g(50, dxfNumber(rotationDeg));
}

std::string DxfWriter::finish() const {
    std::string s;
    auto put = [&](int code, const std::string& v) {
        s += std::to_string(code);
        s += "\r\n";
        s += v;
        s += "\r\n";
    };
    put(0, "SECTION");
    put(2, "HEADER");
    put(9, "$ACADVER");
    put(1, "AC1009");
    put(9, "$DWGCODEPAGE");
    put(3, "ANSI_1252");
    put(0, "ENDSEC");
    put(0, "SECTION");
    put(2, "TABLES");
    put(0, "TABLE");
    put(2, "LAYER");
    put(70, std::to_string(m_layers.size()));
    for (const auto& [n, c] : m_layers) {
        put(0, "LAYER");
        put(2, n);
        put(70, "0");
        put(62, std::to_string(c));
        put(6, "CONTINUOUS");
    }
    put(0, "ENDTAB");
    put(0, "ENDSEC");
    put(0, "SECTION");
    put(2, "ENTITIES");
    s += m_entities;
    put(0, "ENDSEC");
    put(0, "EOF");
    return s;
}

}  // namespace lvd::draw
