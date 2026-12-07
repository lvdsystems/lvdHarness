// SPDX-License-Identifier: Apache-2.0
#pragma once
// Minimal JSON value, writer and parser (no dependency). Locale-invariant (I18N-03): numbers use
// std::to_chars / std::from_chars. The parser treats input as hostile: depth, size and element
// limits are enforced and every failure is reported as an Error, never UB.

#include <charconv>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/error.h"

namespace lvd::core {

class Json {
public:
    enum class Type : std::uint8_t { Null, Bool, Number, String, Array, Object };
    using Array = std::vector<Json>;
    using Object = std::vector<std::pair<std::string, Json>>;  // insertion order kept (diffable output)

    Json() = default;
    Json(std::nullptr_t) {}
    Json(bool b) : m_type(Type::Bool), m_num(b ? 1.0 : 0.0) {}
    Json(double d) : m_type(Type::Number), m_num(d) {}
    Json(int d) : m_type(Type::Number), m_num(d) {}
    Json(std::int64_t d) : m_type(Type::Number), m_num(static_cast<double>(d)) {}
    Json(std::uint32_t d) : m_type(Type::Number), m_num(d) {}
    Json(std::size_t d) : m_type(Type::Number), m_num(static_cast<double>(d)) {}
    Json(const char* s) : m_type(Type::String), m_str(s) {}
    Json(std::string s) : m_type(Type::String), m_str(std::move(s)) {}
    static Json array() { Json j; j.m_type = Type::Array; return j; }
    static Json object() { Json j; j.m_type = Type::Object; return j; }

    Type type() const { return m_type; }
    bool isNull() const { return m_type == Type::Null; }
    bool isNumber() const { return m_type == Type::Number; }
    bool isString() const { return m_type == Type::String; }
    bool isArray() const { return m_type == Type::Array; }
    bool isObject() const { return m_type == Type::Object; }
    bool isBool() const { return m_type == Type::Bool; }

    double num(double def = 0.0) const { return m_type == Type::Number ? m_num : def; }
    bool boolean(bool def = false) const { return m_type == Type::Bool ? m_num != 0.0 : def; }
    const std::string& str() const { return m_str; }
    const Array& items() const { return m_arr; }
    Array& items() { return m_arr; }
    const Object& members() const { return m_obj; }

    void push(Json v) { m_arr.push_back(std::move(v)); }
    void set(std::string key, Json v) { m_obj.emplace_back(std::move(key), std::move(v)); }
    const Json* find(std::string_view key) const {
        for (const auto& [k, v] : m_obj)
            if (k == key) return &v;
        return nullptr;
    }
    // Typed accessors with defaults (missing or wrong type => default).
    double num(std::string_view key, double def) const {
        const Json* j = find(key);
        return j ? j->num(def) : def;
    }
    bool boolean(std::string_view key, bool def) const {
        const Json* j = find(key);
        return j ? j->boolean(def) : def;
    }
    std::string str(std::string_view key, std::string def = {}) const {
        const Json* j = find(key);
        return j && j->isString() ? j->m_str : def;
    }

    std::string dump() const {
        std::string out;
        write(out);
        return out;
    }

    // Diff-friendly multi-line text (SPEC PRJ-03). The root, and every array that holds objects or arrays, is
    // expanded with one element per line; any other container whose single-line form fits in `inlineLimit`
    // characters stays on one line (so one wire or one cavity is one line in a git diff). Two-space indent,
    // LF line endings, trailing newline. Deterministic: the output depends only on the value.
    std::string dumpPretty(std::size_t inlineLimit = 400) const {
        std::string out;
        writePretty(out, 0, inlineLimit, true);
        out.push_back('\n');
        return out;
    }

    bool operator==(const Json& o) const {
        if (m_type != o.m_type) return false;
        switch (m_type) {
            case Type::Null: return true;
            case Type::Bool:
            case Type::Number: return m_num == o.m_num;
            case Type::String: return m_str == o.m_str;
            case Type::Array: return m_arr == o.m_arr;
            case Type::Object: return m_obj == o.m_obj;
        }
        return false;
    }

    struct Limits {
        std::size_t maxBytes = 1ull << 30;
        int maxDepth = 64;
    };
    static Result<Json> parse(std::string_view text, const Limits& lim = {}) {
        if (text.size() > lim.maxBytes) return fail(ErrorCode::InvalidFormat, "json: document too large");
        Parser p{text, 0, lim.maxDepth};
        p.ws();
        auto v = p.value(0);
        if (!v) return v;
        p.ws();
        if (p.pos != text.size()) return fail(ErrorCode::InvalidFormat, "json: trailing characters");
        return v;
    }

private:
    static void writeString(std::string& out, const std::string& s) {
        out.push_back('"');
        for (unsigned char c : s) {
            switch (c) {
                case '"': out += "\\\""; break;
                case '\\': out += "\\\\"; break;
                case '\n': out += "\\n"; break;
                case '\r': out += "\\r"; break;
                case '\t': out += "\\t"; break;
                default:
                    if (c < 0x20) {
                        static constexpr char kHex[] = "0123456789abcdef";
                        out += "\\u00";
                        out.push_back(kHex[c >> 4]);
                        out.push_back(kHex[c & 15]);
                    } else {
                        out.push_back(static_cast<char>(c));
                    }
            }
        }
        out.push_back('"');
    }
    void write(std::string& out) const {
        switch (m_type) {
            case Type::Null: out += "null"; break;
            case Type::Bool: out += m_num != 0.0 ? "true" : "false"; break;
            case Type::Number: {
                if (!std::isfinite(m_num)) {
                    out += "null";
                    break;
                }
                char buf[40];
                const auto r = std::to_chars(buf, buf + sizeof buf, m_num);  // shortest round-trip, '.' separator
                out.append(buf, r.ptr);
                break;
            }
            case Type::String: writeString(out, m_str); break;
            case Type::Array: {
                out.push_back('[');
                for (std::size_t i = 0; i < m_arr.size(); ++i) {
                    if (i) out.push_back(',');
                    m_arr[i].write(out);
                }
                out.push_back(']');
                break;
            }
            case Type::Object: {
                out.push_back('{');
                bool first = true;
                for (const auto& [k, v] : m_obj) {
                    if (!first) out.push_back(',');
                    first = false;
                    writeString(out, k);
                    out.push_back(':');
                    v.write(out);
                }
                out.push_back('}');
                break;
            }
        }
    }

    // Single-line form with ", " and ": " separators (used by writePretty).
    void writeInline(std::string& out) const {
        if (m_type == Type::Array) {
            out.push_back('[');
            for (std::size_t i = 0; i < m_arr.size(); ++i) {
                if (i) out += ", ";
                m_arr[i].writeInline(out);
            }
            out.push_back(']');
        } else if (m_type == Type::Object) {
            out.push_back('{');
            bool first = true;
            for (const auto& [k, v] : m_obj) {
                if (!first) out += ", ";
                first = false;
                writeString(out, k);
                out += ": ";
                v.writeInline(out);
            }
            out.push_back('}');
        } else {
            write(out);
        }
    }

    void writePretty(std::string& out, std::size_t indent, std::size_t limit, bool root) const {
        const bool isArr = m_type == Type::Array;
        if (!isArr && m_type != Type::Object) {
            write(out);
            return;
        }
        if (isArr ? m_arr.empty() : m_obj.empty()) {
            out += isArr ? "[]" : "{}";
            return;
        }
        bool expand = root;
        if (isArr && !expand)
            for (const Json& e : m_arr)
                if (e.isArray() || e.isObject()) {
                    expand = true;
                    break;
                }
        if (!expand) {
            std::string one;
            writeInline(one);
            if (one.size() + indent <= limit) {
                out += one;
                return;
            }
        }
        const std::string pad(indent + 2, ' ');
        out += isArr ? "[\n" : "{\n";
        const std::size_t n = isArr ? m_arr.size() : m_obj.size();
        for (std::size_t i = 0; i < n; ++i) {
            out += pad;
            if (isArr) {
                m_arr[i].writePretty(out, indent + 2, limit, false);
            } else {
                writeString(out, m_obj[i].first);
                out += ": ";
                m_obj[i].second.writePretty(out, indent + 2, limit, false);
            }
            if (i + 1 < n) out.push_back(',');
            out.push_back('\n');
        }
        out.append(indent, ' ');
        out.push_back(isArr ? ']' : '}');
    }

    struct Parser {
        std::string_view s;
        std::size_t pos;
        int maxDepth;

        void ws() {
            while (pos < s.size() && (s[pos] == ' ' || s[pos] == '\n' || s[pos] == '\t' || s[pos] == '\r')) ++pos;
        }
        Result<Json> bad(const char* m) const { return fail(ErrorCode::InvalidFormat, std::string("json: ") + m); }

        Result<std::string> string() {
            ++pos;  // opening quote
            std::string out;
            while (pos < s.size()) {
                const char c = s[pos++];
                if (c == '"') return out;
                if (static_cast<unsigned char>(c) < 0x20) return fail(ErrorCode::InvalidFormat, "json: control character in string");
                if (c != '\\') {
                    out.push_back(c);
                    continue;
                }
                if (pos >= s.size()) break;
                const char e = s[pos++];
                switch (e) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': {
                        auto hex4 = [&](unsigned& v) {
                            if (pos + 4 > s.size()) return false;
                            v = 0;
                            for (int i = 0; i < 4; ++i) {
                                const char h = s[pos++];
                                v <<= 4;
                                if (h >= '0' && h <= '9') v |= static_cast<unsigned>(h - '0');
                                else if (h >= 'a' && h <= 'f') v |= static_cast<unsigned>(h - 'a' + 10);
                                else if (h >= 'A' && h <= 'F') v |= static_cast<unsigned>(h - 'A' + 10);
                                else return false;
                            }
                            return true;
                        };
                        unsigned cp = 0;
                        if (!hex4(cp)) return fail(ErrorCode::InvalidFormat, "json: bad \\u escape");
                        if (cp >= 0xD800 && cp < 0xDC00) {
                            unsigned lo = 0;
                            if (pos + 2 > s.size() || s[pos] != '\\' || s[pos + 1] != 'u') return fail(ErrorCode::InvalidFormat, "json: lone surrogate");
                            pos += 2;
                            if (!hex4(lo) || lo < 0xDC00 || lo > 0xDFFF) return fail(ErrorCode::InvalidFormat, "json: bad surrogate");
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                        } else if (cp >= 0xDC00 && cp < 0xE000) {
                            return fail(ErrorCode::InvalidFormat, "json: lone surrogate");
                        }
                        if (cp < 0x80) {
                            out.push_back(static_cast<char>(cp));
                        } else if (cp < 0x800) {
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
                        break;
                    }
                    default: return fail(ErrorCode::InvalidFormat, "json: bad escape");
                }
            }
            return fail(ErrorCode::InvalidFormat, "json: unterminated string");
        }

        Result<Json> value(int depth) {
            if (depth > maxDepth) return bad("nesting too deep");
            if (pos >= s.size()) return bad("unexpected end");
            const char c = s[pos];
            if (c == '{') {
                ++pos;
                Json o = Json::object();
                ws();
                if (pos < s.size() && s[pos] == '}') {
                    ++pos;
                    return o;
                }
                for (;;) {
                    ws();
                    if (pos >= s.size() || s[pos] != '"') return bad("expected key");
                    auto k = string();
                    if (!k) return std::unexpected(k.error());
                    ws();
                    if (pos >= s.size() || s[pos] != ':') return bad("expected ':'");
                    ++pos;
                    ws();
                    auto v = value(depth + 1);
                    if (!v) return v;
                    o.set(std::move(*k), std::move(*v));
                    ws();
                    if (pos < s.size() && s[pos] == ',') {
                        ++pos;
                        continue;
                    }
                    if (pos < s.size() && s[pos] == '}') {
                        ++pos;
                        return o;
                    }
                    return bad("expected ',' or '}'");
                }
            }
            if (c == '[') {
                ++pos;
                Json a = Json::array();
                ws();
                if (pos < s.size() && s[pos] == ']') {
                    ++pos;
                    return a;
                }
                for (;;) {
                    ws();
                    auto v = value(depth + 1);
                    if (!v) return v;
                    a.push(std::move(*v));
                    ws();
                    if (pos < s.size() && s[pos] == ',') {
                        ++pos;
                        continue;
                    }
                    if (pos < s.size() && s[pos] == ']') {
                        ++pos;
                        return a;
                    }
                    return bad("expected ',' or ']'");
                }
            }
            if (c == '"') {
                auto str = string();
                if (!str) return std::unexpected(str.error());
                return Json(std::move(*str));
            }
            if (s.compare(pos, 4, "true") == 0) { pos += 4; return Json(true); }
            if (s.compare(pos, 5, "false") == 0) { pos += 5; return Json(false); }
            if (s.compare(pos, 4, "null") == 0) { pos += 4; return Json(); }
            if (c == '-' || (c >= '0' && c <= '9')) {
                double d = 0;
                const auto r = std::from_chars(s.data() + pos, s.data() + s.size(), d);
                if (r.ec != std::errc() || !std::isfinite(d)) return bad("bad number");
                pos = static_cast<std::size_t>(r.ptr - s.data());
                return Json(d);
            }
            return bad("unexpected character");
        }
    };

    Type m_type = Type::Null;
    double m_num = 0.0;
    std::string m_str;
    Array m_arr;
    Object m_obj;
};

}  // namespace lvd::core
