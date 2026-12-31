// persist.cpp - implementation of UI state persistence (see persist.hpp).
//
// Core (JSON store + window clamping) depends only on Win32; the ImWindow capture/apply helpers
// at the bottom use ImWindow headers and are compiled out with DNTUI_PERSIST_NO_IMWINDOW.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "persist.hpp"

#include <windows.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <limits>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#ifndef DNTUI_PERSIST_NO_IMWINDOW
#include "ImWindow/ImwContainer.h"
#include "ImWindow/ImwPlatformWindow.h"
#include "ImWindow/ImwWindowManager.h"
#endif

namespace dntui {

namespace {

constexpr std::size_t kMaxStateFileBytes = 64u * 1024u * 1024u;
constexpr int kMaxJsonDepth = 64;

// ============================================================================================
// UTF-8 / UTF-16 / Win32 error text
// ============================================================================================

std::wstring utf8_to_wide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

std::string wide_to_utf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string s(static_cast<std::size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

std::string win32_error_text(DWORD code) {
    wchar_t* buf = nullptr;
    const DWORD n = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                                   nullptr, code, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
                                   reinterpret_cast<wchar_t*>(&buf), 0, nullptr);
    std::wstring msg;
    if (n > 0 && buf != nullptr) msg.assign(buf, n);
    if (buf != nullptr) LocalFree(buf);
    while (!msg.empty() && (msg.back() == L'\r' || msg.back() == L'\n' || msg.back() == L' ' || msg.back() == L'.')) {
        msg.pop_back();
    }
    std::string text = wide_to_utf8(msg);
    if (text.empty()) text = "Win32 error";
    text += " (error " + std::to_string(code) + ")";
    return text;
}

void set_error(std::string* error, std::string msg) {
    if (error != nullptr) *error = std::move(msg);
}

bool get_env_wide(const wchar_t* name, std::wstring& out) {
    const DWORD need = GetEnvironmentVariableW(name, nullptr, 0);
    if (need == 0) return false;
    std::wstring buf(static_cast<std::size_t>(need), L'\0');
    const DWORD n = GetEnvironmentVariableW(name, buf.data(), need);
    if (n == 0 || n >= need) return false;
    buf.resize(n);
    out = std::move(buf);
    return true;
}

// ============================================================================================
// Minimal JSON DOM + parser
// ============================================================================================

struct JsonValue {
    enum class Type { Null, Bool, Number, String, Array, Object };

    Type type = Type::Null;
    bool boolean = false;
    bool is_integral = false;
    long long integer = 0;
    double number = 0.0;
    std::string text;
    std::vector<JsonValue> items;
    std::vector<std::pair<std::string, JsonValue>> members;
};

int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

void append_utf8(std::string& out, std::uint32_t cp) {
    if (cp <= 0x7F) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

class JsonParser {
public:
    explicit JsonParser(std::string_view input) : m_begin(input.data()), m_p(input.data()), m_end(input.data() + input.size()) {}

    bool parse(JsonValue& out, std::string& err) {
        // Tolerate a UTF-8 BOM (some editors add one when hand-editing state.json).
        if (m_end - m_p >= 3 && static_cast<unsigned char>(m_p[0]) == 0xEF && static_cast<unsigned char>(m_p[1]) == 0xBB &&
            static_cast<unsigned char>(m_p[2]) == 0xBF) {
            m_p += 3;
        }
        skip_ws();
        if (m_p >= m_end) return fail(m_p, "unexpected end of input, expected a JSON value", err);
        if (!parse_value(out, 0, err)) return false;
        skip_ws();
        if (m_p != m_end) return fail(m_p, "unexpected trailing characters after JSON value", err);
        return true;
    }

private:
    const char* m_begin;
    const char* m_p;
    const char* m_end;

    bool fail(const char* pos, const std::string& msg, std::string& err) const {
        std::size_t line = 1;
        std::size_t col = 1;
        for (const char* q = m_begin; q < pos && q < m_end; ++q) {
            if (*q == '\n') {
                ++line;
                col = 1;
            } else {
                ++col;
            }
        }
        err = "JSON parse error at line " + std::to_string(line) + ", column " + std::to_string(col) + " (byte offset " +
              std::to_string(static_cast<long long>(pos - m_begin)) + "): " + msg;
        return false;
    }

    static std::string describe_char(char c) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (u >= 0x20 && u < 0x7F) return std::string("'") + c + "'";
        char buf[16];
        std::snprintf(buf, sizeof(buf), "0x%02X", static_cast<unsigned>(u));
        return buf;
    }

    void skip_ws() {
        while (m_p < m_end && (*m_p == ' ' || *m_p == '\t' || *m_p == '\n' || *m_p == '\r')) ++m_p;
    }

    bool parse_value(JsonValue& out, int depth, std::string& err) {
        if (depth > kMaxJsonDepth) return fail(m_p, "nesting too deep", err);
        if (m_p >= m_end) return fail(m_p, "unexpected end of input, expected a value", err);
        const char c = *m_p;
        if (c == '{') return parse_object(out, depth, err);
        if (c == '[') return parse_array(out, depth, err);
        if (c == '"') {
            out.type = JsonValue::Type::String;
            return parse_string(out.text, err);
        }
        if (c == 't') return parse_literal("true", out, JsonValue::Type::Bool, true, err);
        if (c == 'f') return parse_literal("false", out, JsonValue::Type::Bool, false, err);
        if (c == 'n') return parse_literal("null", out, JsonValue::Type::Null, false, err);
        if (c == '-' || (c >= '0' && c <= '9')) return parse_number(out, err);
        return fail(m_p, "unexpected character " + describe_char(c), err);
    }

    bool parse_literal(const char* literal, JsonValue& out, JsonValue::Type type, bool bool_value, std::string& err) {
        const std::size_t len = std::strlen(literal);
        if (static_cast<std::size_t>(m_end - m_p) < len || std::memcmp(m_p, literal, len) != 0) {
            return fail(m_p, std::string("invalid literal, expected '") + literal + "'", err);
        }
        m_p += len;
        out.type = type;
        out.boolean = bool_value;
        return true;
    }

    bool parse_hex4(std::uint32_t& out, const char* escape_pos, std::string& err) {
        if (m_end - m_p < 4) return fail(escape_pos, "incomplete \\u escape (expected 4 hex digits)", err);
        std::uint32_t v = 0;
        for (int i = 0; i < 4; ++i) {
            const int d = hex_digit(m_p[i]);
            if (d < 0) return fail(escape_pos, "invalid \\u escape (expected 4 hex digits)", err);
            v = (v << 4) | static_cast<std::uint32_t>(d);
        }
        m_p += 4;
        out = v;
        return true;
    }

    bool parse_string(std::string& out, std::string& err) {
        const char* const open_pos = m_p;
        ++m_p; // opening quote
        out.clear();
        while (true) {
            if (m_p >= m_end) return fail(open_pos, "unterminated string", err);
            const unsigned char c = static_cast<unsigned char>(*m_p);
            if (c == '"') {
                ++m_p;
                return true;
            }
            if (c == '\\') {
                const char* const esc_pos = m_p;
                ++m_p;
                if (m_p >= m_end) return fail(open_pos, "unterminated string escape", err);
                const char e = *m_p++;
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
                    std::uint32_t cp = 0;
                    if (!parse_hex4(cp, esc_pos, err)) return false;
                    if (cp >= 0xD800 && cp <= 0xDBFF) {
                        // High surrogate: must be followed by \uXXXX low surrogate.
                        if (m_end - m_p < 2 || m_p[0] != '\\' || m_p[1] != 'u') {
                            return fail(esc_pos, "invalid \\u surrogate pair (high surrogate not followed by \\uXXXX)", err);
                        }
                        m_p += 2;
                        std::uint32_t lo = 0;
                        if (!parse_hex4(lo, esc_pos, err)) return false;
                        if (lo < 0xDC00 || lo > 0xDFFF) return fail(esc_pos, "invalid \\u surrogate pair (bad low surrogate)", err);
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                        return fail(esc_pos, "invalid \\u escape (unexpected low surrogate)", err);
                    }
                    append_utf8(out, cp);
                    break;
                }
                default:
                    return fail(esc_pos, std::string("invalid escape sequence '\\") + e + "'", err);
                }
                continue;
            }
            if (c < 0x20) return fail(m_p, "unescaped control character " + describe_char(static_cast<char>(c)) + " in string", err);
            out.push_back(static_cast<char>(c));
            ++m_p;
        }
    }

    bool parse_number(JsonValue& out, std::string& err) {
        const char* const start = m_p;
        if (*m_p == '-') ++m_p;
        if (m_p >= m_end) return fail(start, "invalid number", err);
        if (*m_p == '0') {
            ++m_p;
            if (m_p < m_end && *m_p >= '0' && *m_p <= '9') return fail(start, "invalid number (leading zero)", err);
        } else if (*m_p >= '1' && *m_p <= '9') {
            while (m_p < m_end && *m_p >= '0' && *m_p <= '9') ++m_p;
        } else {
            return fail(start, "invalid number", err);
        }
        bool is_float = false;
        if (m_p < m_end && *m_p == '.') {
            is_float = true;
            ++m_p;
            if (m_p >= m_end || *m_p < '0' || *m_p > '9') return fail(start, "invalid number (expected digits after '.')", err);
            while (m_p < m_end && *m_p >= '0' && *m_p <= '9') ++m_p;
        }
        if (m_p < m_end && (*m_p == 'e' || *m_p == 'E')) {
            is_float = true;
            ++m_p;
            if (m_p < m_end && (*m_p == '+' || *m_p == '-')) ++m_p;
            if (m_p >= m_end || *m_p < '0' || *m_p > '9') return fail(start, "invalid number (expected digits in exponent)", err);
            while (m_p < m_end && *m_p >= '0' && *m_p <= '9') ++m_p;
        }

        const std::string_view token(start, static_cast<std::size_t>(m_p - start));
        out.type = JsonValue::Type::Number;
        out.is_integral = false;
        out.integer = 0;
        out.number = 0.0;

        if (!is_float) {
            // Integer token: exact int64 when it fits, otherwise fall back to double.
            const bool neg = token[0] == '-';
            unsigned long long acc = 0;
            bool overflow = false;
            for (std::size_t i = neg ? 1 : 0; i < token.size(); ++i) {
                const unsigned d = static_cast<unsigned>(token[i] - '0');
                if (acc > (std::numeric_limits<unsigned long long>::max() - d) / 10) {
                    overflow = true;
                    break;
                }
                acc = acc * 10 + d;
            }
            if (!overflow) {
                constexpr unsigned long long kMaxPos = static_cast<unsigned long long>(std::numeric_limits<long long>::max());
                if (!neg && acc <= kMaxPos) {
                    out.integer = static_cast<long long>(acc);
                    out.is_integral = true;
                } else if (neg && acc <= kMaxPos + 1ULL) {
                    out.integer = (acc == kMaxPos + 1ULL) ? std::numeric_limits<long long>::min() : -static_cast<long long>(acc);
                    out.is_integral = true;
                } else {
                    overflow = true;
                }
            }
            if (!overflow) {
                out.number = static_cast<double>(out.integer);
                return true;
            }
        }

        double v = 0.0;
        const auto res = std::from_chars(token.data(), token.data() + token.size(), v);
        if (res.ec != std::errc() || res.ptr != token.data() + token.size() || !std::isfinite(v)) {
            return fail(start, "number out of range", err);
        }
        out.number = v;
        out.is_integral = false;
        return true;
    }

    bool parse_array(JsonValue& out, int depth, std::string& err) {
        out.type = JsonValue::Type::Array;
        ++m_p; // '['
        skip_ws();
        if (m_p < m_end && *m_p == ']') {
            ++m_p;
            return true;
        }
        while (true) {
            skip_ws();
            JsonValue item;
            if (!parse_value(item, depth + 1, err)) return false;
            out.items.push_back(std::move(item));
            skip_ws();
            if (m_p >= m_end) return fail(m_p, "unexpected end of input in array (expected ',' or ']')", err);
            if (*m_p == ',') {
                ++m_p;
                continue;
            }
            if (*m_p == ']') {
                ++m_p;
                return true;
            }
            return fail(m_p, "expected ',' or ']' in array", err);
        }
    }

    bool parse_object(JsonValue& out, int depth, std::string& err) {
        out.type = JsonValue::Type::Object;
        ++m_p; // '{'
        skip_ws();
        if (m_p < m_end && *m_p == '}') {
            ++m_p;
            return true;
        }
        while (true) {
            skip_ws();
            if (m_p >= m_end) return fail(m_p, "unexpected end of input in object (expected a string key)", err);
            if (*m_p != '"') return fail(m_p, "expected string key in object, found " + describe_char(*m_p), err);
            std::string key;
            if (!parse_string(key, err)) return false;
            skip_ws();
            if (m_p >= m_end) return fail(m_p, "unexpected end of input in object (expected ':')", err);
            if (*m_p != ':') return fail(m_p, "expected ':' after object key, found " + describe_char(*m_p), err);
            ++m_p;
            skip_ws();
            JsonValue value;
            if (!parse_value(value, depth + 1, err)) return false;
            out.members.emplace_back(std::move(key), std::move(value));
            skip_ws();
            if (m_p >= m_end) return fail(m_p, "unexpected end of input in object (expected ',' or '}')", err);
            if (*m_p == ',') {
                ++m_p;
                continue;
            }
            if (*m_p == '}') {
                ++m_p;
                return true;
            }
            return fail(m_p, "expected ',' or '}' in object, found " + describe_char(*m_p), err);
        }
    }
};

// ============================================================================================
// JSON writer
// ============================================================================================

void append_json_string(std::string& out, std::string_view s) {
    static constexpr char kHex[] = "0123456789abcdef";
    out.push_back('"');
    for (const char ch : s) {
        const unsigned char c = static_cast<unsigned char>(ch);
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                out += "\\u00";
                out.push_back(kHex[c >> 4]);
                out.push_back(kHex[c & 0x0F]);
            } else {
                // UTF-8 continuation/lead bytes and printable ASCII are emitted verbatim.
                out.push_back(static_cast<char>(c));
            }
            break;
        }
    }
    out.push_back('"');
}

void append_json_bool(std::string& out, bool v) { out += v ? "true" : "false"; }

void append_json_int(std::string& out, int v) { out += std::to_string(v); }

void append_json_float(std::string& out, float v) {
    if (!std::isfinite(v)) v = 0.0f; // never emit NaN/Infinity (not valid JSON)
    char buf[64];
    const auto res = std::to_chars(buf, buf + sizeof(buf), v);
    if (res.ec == std::errc()) {
        out.append(buf, res.ptr);
    } else {
        out += "0";
    }
}

void append_json_string_array(std::string& out, const std::vector<std::string>& items) {
    out.push_back('[');
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (i != 0) out += ", ";
        append_json_string(out, items[i]);
    }
    out.push_back(']');
}

// ============================================================================================
// JSON -> PersistedState
// ============================================================================================

const JsonValue* find_member(const JsonValue& obj, std::string_view key) {
    if (obj.type != JsonValue::Type::Object) return nullptr;
    for (auto it = obj.members.rbegin(); it != obj.members.rend(); ++it) {
        if (it->first == key) return &it->second; // duplicate keys: last one wins
    }
    return nullptr;
}

std::string field_name(std::string_view section, std::string_view key) {
    std::string s;
    if (!section.empty()) {
        s.assign(section);
        s.push_back('.');
    }
    s.append(key);
    return s;
}

bool read_object_field(const JsonValue& parent, std::string_view section, const char* key, const JsonValue*& out, std::string& err) {
    out = nullptr;
    const JsonValue* v = find_member(parent, key);
    if (v == nullptr) return true;
    if (v->type != JsonValue::Type::Object) {
        err = "field '" + field_name(section, key) + "' must be an object";
        return false;
    }
    out = v;
    return true;
}

bool read_bool_field(const JsonValue& obj, std::string_view section, const char* key, bool& dst, std::string& err) {
    const JsonValue* v = find_member(obj, key);
    if (v == nullptr) return true;
    if (v->type != JsonValue::Type::Bool) {
        err = "field '" + field_name(section, key) + "' must be a boolean";
        return false;
    }
    dst = v->boolean;
    return true;
}

bool read_string_field(const JsonValue& obj, std::string_view section, const char* key, std::string& dst, std::string& err) {
    const JsonValue* v = find_member(obj, key);
    if (v == nullptr) return true;
    if (v->type != JsonValue::Type::String) {
        err = "field '" + field_name(section, key) + "' must be a string";
        return false;
    }
    dst = v->text;
    return true;
}

bool json_to_int(const JsonValue& v, int& out) {
    if (v.type != JsonValue::Type::Number) return false;
    long long iv = 0;
    if (v.is_integral) {
        iv = v.integer;
    } else {
        if (!std::isfinite(v.number) || std::trunc(v.number) != v.number || v.number < -9.0e15 || v.number > 9.0e15) return false;
        iv = static_cast<long long>(v.number);
    }
    if (iv < std::numeric_limits<int>::min() || iv > std::numeric_limits<int>::max()) return false;
    out = static_cast<int>(iv);
    return true;
}

bool read_int_field(const JsonValue& obj, std::string_view section, const char* key, int& dst, std::string& err) {
    const JsonValue* v = find_member(obj, key);
    if (v == nullptr) return true;
    int iv = 0;
    if (!json_to_int(*v, iv)) {
        err = "field '" + field_name(section, key) + "' must be a 32-bit integer";
        return false;
    }
    dst = iv;
    return true;
}

bool read_row_height_field(const JsonValue& obj, std::string_view section, const char* key, float& dst, std::string& err) {
    const JsonValue* v = find_member(obj, key);
    if (v == nullptr) return true;
    if (v->type != JsonValue::Type::Number) {
        err = "field '" + field_name(section, key) + "' must be a number";
        return false;
    }
    const double d = v->is_integral ? static_cast<double>(v->integer) : v->number;
    if (!std::isfinite(d)) {
        err = "field '" + field_name(section, key) + "' must be a finite number";
        return false;
    }
    dst = static_cast<float>(std::clamp(d, static_cast<double>(kMinRowHeight), static_cast<double>(kMaxRowHeight)));
    return true;
}

bool read_string_array_field(const JsonValue& obj, std::string_view section, const char* key, std::vector<std::string>& dst, std::string& err) {
    const JsonValue* v = find_member(obj, key);
    if (v == nullptr) return true;
    if (v->type != JsonValue::Type::Array) {
        err = "field '" + field_name(section, key) + "' must be an array of strings";
        return false;
    }
    std::vector<std::string> tmp;
    tmp.reserve(v->items.size());
    for (std::size_t i = 0; i < v->items.size(); ++i) {
        if (v->items[i].type != JsonValue::Type::String) {
            err = "field '" + field_name(section, key) + "[" + std::to_string(i) + "]' must be a string";
            return false;
        }
        tmp.push_back(v->items[i].text);
    }
    dst = std::move(tmp);
    return true;
}

bool map_state_json(const JsonValue& root, PersistedState& out, std::string& err) {
    if (root.type != JsonValue::Type::Object) {
        err = "top-level JSON value must be an object";
        return false;
    }
    out = PersistedState{};

    if (const JsonValue* v = find_member(root, "version")) {
        int ver = 0;
        if (!json_to_int(*v, ver)) {
            err = "field 'version' must be an integer";
            return false;
        }
        if (ver < 1) {
            err = "field 'version' must be >= 1";
            return false;
        }
        out.version = ver;
    }

    if (!read_string_field(root, "", "layout", out.layout_json, err)) return false;

    const JsonValue* window = nullptr;
    if (!read_object_field(root, "", "window", window, err)) return false;
    if (window != nullptr) {
        if (!read_int_field(*window, "window", "x", out.win_x, err)) return false;
        if (!read_int_field(*window, "window", "y", out.win_y, err)) return false;
        if (!read_int_field(*window, "window", "w", out.win_w, err)) return false;
        if (!read_int_field(*window, "window", "h", out.win_h, err)) return false;
        if (!read_bool_field(*window, "window", "maximized", out.win_maximized, err)) return false;
        if (out.win_w < 0 || out.win_h < 0) {
            err = "fields 'window.w' and 'window.h' must not be negative";
            return false;
        }
    }

    const JsonValue* files = nullptr;
    if (!read_object_field(root, "", "files", files, err)) return false;
    if (files != nullptr) {
        // Legacy keys "lastPaks" and "lastFile" (what was opened last session) are no longer
        // loaded: old state.json files still parse, the keys are ignored and out.last_paks /
        // out.last_file stay empty. Only the dialog MRU directories are restored.
        if (!read_string_array_field(*files, "files", "lastDirs", out.last_dirs, err)) return false;
    }

    const JsonValue* viewer = nullptr;
    if (!read_object_field(root, "", "viewer", viewer, err)) return false;
    if (viewer != nullptr) {
        if (!read_bool_field(*viewer, "viewer", "connectIds", out.connect_ids, err)) return false;
        if (!read_bool_field(*viewer, "viewer", "autoFitAll", out.auto_fit_all, err)) return false;
        if (!read_row_height_field(*viewer, "viewer", "rowHeight", out.row_height, err)) return false;
        if (!read_bool_field(*viewer, "viewer", "logWrap", out.log_wrap, err)) return false;
        if (!read_bool_field(*viewer, "viewer", "meshGrid", out.mesh_grid, err)) return false;
        if (!read_bool_field(*viewer, "viewer", "repackMultiThread", out.repack_multi_thread, err)) return false;
    }

    // Unknown fields (root or nested) are ignored on purpose: forward compatible.
    return true;
}

// ============================================================================================
// File I/O
// ============================================================================================

bool read_file_bytes(const std::string& path, std::string& out, bool& absent, std::string& err) {
    absent = false;
    const std::wstring wpath = utf8_to_wide(path);
    if (wpath.empty()) {
        err = "invalid UTF-8 state path '" + path + "'";
        return false;
    }
    HANDLE h = CreateFileW(wpath.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        const DWORD e = GetLastError();
        if (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND) {
            absent = true;
            return false;
        }
        err = "cannot open state file '" + path + "': " + win32_error_text(e);
        return false;
    }
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(h, &size)) {
        const DWORD e = GetLastError();
        CloseHandle(h);
        err = "cannot query size of state file '" + path + "': " + win32_error_text(e);
        return false;
    }
    if (size.QuadPart > static_cast<LONGLONG>(kMaxStateFileBytes)) {
        CloseHandle(h);
        err = "state file '" + path + "' is too large (" + std::to_string(size.QuadPart) + " bytes; limit " +
              std::to_string(kMaxStateFileBytes) + " bytes)";
        return false;
    }
    out.clear();
    out.resize(static_cast<std::size_t>(size.QuadPart));
    std::size_t done = 0;
    while (done < out.size()) {
        const DWORD want = static_cast<DWORD>(std::min<std::size_t>(out.size() - done, 1u << 20));
        DWORD got = 0;
        if (!ReadFile(h, out.data() + done, want, &got, nullptr)) {
            const DWORD e = GetLastError();
            CloseHandle(h);
            out.clear();
            err = "cannot read state file '" + path + "': " + win32_error_text(e);
            return false;
        }
        if (got == 0) break; // file shrank while reading
        done += got;
    }
    CloseHandle(h);
    out.resize(done);
    return true;
}

bool write_file_atomic(const std::string& path, const std::string& bytes, std::string& err) {
    const std::wstring wpath = utf8_to_wide(path);
    if (wpath.empty()) {
        err = "invalid UTF-8 state path '" + path + "'";
        return false;
    }
    const std::filesystem::path target(wpath);
    const std::filesystem::path parent = target.parent_path();
    if (!parent.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(parent, ec);
        if (ec) {
            err = "cannot create state directory '" + wide_to_utf8(parent.wstring()) + "': " + ec.message();
            return false;
        }
    }

    // Temp file in the same directory (same volume) so MoveFileExW is an atomic replace.
    std::filesystem::path temp;
    HANDLE h = INVALID_HANDLE_VALUE;
    const std::wstring suffix = L".tmp." + std::to_wstring(GetCurrentProcessId()) + L"." + std::to_wstring(GetTickCount64());
    DWORD create_error = 0;
    for (int attempt = 0; attempt < 32; ++attempt) {
        temp = target;
        temp += suffix + L"." + std::to_wstring(attempt);
        h = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) break;
        create_error = GetLastError();
        if (create_error != ERROR_FILE_EXISTS && create_error != ERROR_ALREADY_EXISTS) break;
    }
    if (h == INVALID_HANDLE_VALUE) {
        if (create_error == 0) create_error = ERROR_ACCESS_DENIED;
        err = "cannot create temporary state file in '" + wide_to_utf8(parent.wstring()) + "': " + win32_error_text(create_error);
        return false;
    }

    std::size_t done = 0;
    DWORD werr = 0;
    bool ok = true;
    while (done < bytes.size()) {
        const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(bytes.size() - done, 1u << 20));
        DWORD wrote = 0;
        if (!WriteFile(h, bytes.data() + done, chunk, &wrote, nullptr) || wrote == 0) {
            werr = GetLastError();
            if (werr == 0) werr = ERROR_WRITE_FAULT;
            ok = false;
            break;
        }
        done += wrote;
    }
    // Note: do NOT FlushFileBuffers or MOVEFILE_WRITE_THROUGH here. On slow/network volumes a
    // forced flush blocks the UI thread for ~330 ms, which produces visible frame hitches during
    // the 1 s autosave. CloseHandle + atomic MoveFileExW already gives a consistent file for
    // process crashes without synchronous disk rotation.
    CloseHandle(h);
    if (!ok) {
        DeleteFileW(temp.c_str());
        err = "cannot write temporary state file '" + wide_to_utf8(temp.wstring()) + "': " + win32_error_text(werr);
        return false;
    }
    if (!MoveFileExW(temp.c_str(), wpath.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        const DWORD e = GetLastError();
        DeleteFileW(temp.c_str());
        err = "cannot replace state file '" + path + "': " + win32_error_text(e);
        return false;
    }
    return true;
}

// ============================================================================================
// Monitor enumeration + clamping
// ============================================================================================

bool valid_work_area(const WorkArea& a) { return a.w > 0 && a.h > 0; }

long long intersection_area(const WindowRect& r, const WorkArea& a) {
    const long long rw = r.w > 0 ? r.w : 0;
    const long long rh = r.h > 0 ? r.h : 0;
    const long long x1 = std::max<long long>(r.x, a.x);
    const long long y1 = std::max<long long>(r.y, a.y);
    const long long x2 = std::min<long long>(static_cast<long long>(r.x) + rw, static_cast<long long>(a.x) + a.w);
    const long long y2 = std::min<long long>(static_cast<long long>(r.y) + rh, static_cast<long long>(a.y) + a.h);
    if (x2 <= x1 || y2 <= y1) return 0;
    return (x2 - x1) * (y2 - y1);
}

bool work_area_contains(const WorkArea& a, long long px, long long py) {
    return px >= a.x && px < static_cast<long long>(a.x) + a.w && py >= a.y && py < static_cast<long long>(a.y) + a.h;
}

struct MonitorEnumCtx {
    std::vector<WorkArea> areas;
    bool has_primary = false;
    WorkArea primary{};
};

BOOL CALLBACK monitor_enum_proc(HMONITOR monitor, HDC, LPRECT, LPARAM lparam) {
    auto* ctx = reinterpret_cast<MonitorEnumCtx*>(lparam);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(monitor, &mi)) {
        const WorkArea a{mi.rcWork.left, mi.rcWork.top, mi.rcWork.right - mi.rcWork.left, mi.rcWork.bottom - mi.rcWork.top};
        if (valid_work_area(a)) {
            ctx->areas.push_back(a);
            if (!ctx->has_primary && (mi.dwFlags & MONITORINFOF_PRIMARY) != 0) {
                ctx->primary = a;
                ctx->has_primary = true;
            }
        }
    }
    return TRUE;
}

} // namespace

// ============================================================================================
// Public: JSON helpers
// ============================================================================================

std::string serialize_state(const PersistedState& st) {
    std::string out;
    out.reserve(512 + st.layout_json.size() * 2 + st.last_dirs.size() * 64);
    out += "{\n";

    out += "  \"version\": ";
    out += std::to_string(st.version >= 1 ? st.version : 1);
    out += ",\n";

    out += "  \"layout\": ";
    append_json_string(out, st.layout_json);
    out += ",\n";

    out += "  \"window\": {\n";
    out += "    \"x\": ";
    append_json_int(out, st.win_x);
    out += ",\n    \"y\": ";
    append_json_int(out, st.win_y);
    out += ",\n    \"w\": ";
    append_json_int(out, st.win_w);
    out += ",\n    \"h\": ";
    append_json_int(out, st.win_h);
    out += ",\n    \"maximized\": ";
    append_json_bool(out, st.win_maximized);
    out += "\n  },\n";

    // "lastPaks"/"lastFile" (what was opened last session) are intentionally not written:
    // loaded states always have empty last_paks/last_file and old keys are ignored on parse.
    out += "  \"files\": {\n";
    out += "    \"lastDirs\": ";
    append_json_string_array(out, st.last_dirs);
    out += "\n  },\n";

    out += "  \"viewer\": {\n";
    out += "    \"connectIds\": ";
    append_json_bool(out, st.connect_ids);
    out += ",\n    \"autoFitAll\": ";
    append_json_bool(out, st.auto_fit_all);
    out += ",\n    \"rowHeight\": ";
    // Keep the file canonical: non-finite values fall back to the 26 px default and the value
    // is clamped to the same range the loader enforces, so save -> load always round-trips.
    append_json_float(out, std::clamp(std::isfinite(st.row_height) ? st.row_height : 26.0f, kMinRowHeight, kMaxRowHeight));
    out += ",\n    \"logWrap\": ";
    append_json_bool(out, st.log_wrap);
    out += ",\n    \"meshGrid\": ";
    append_json_bool(out, st.mesh_grid);
    out += ",\n    \"repackMultiThread\": ";
    append_json_bool(out, st.repack_multi_thread);
    out += "\n  }\n";

    out += "}\n";
    return out;
}

bool parse_state(const std::string& json, PersistedState& out, std::string* error) {
    out = PersistedState{};
    if (error != nullptr) error->clear();
    JsonValue root;
    std::string err;
    JsonParser parser(json);
    if (!parser.parse(root, err)) {
        set_error(error, err);
        return false;
    }
    if (!map_state_json(root, out, err)) {
        out = PersistedState{};
        set_error(error, err);
        return false;
    }
    return true;
}

// ============================================================================================
// Public: state file path + load/save
// ============================================================================================

std::string state_file_path() {
    std::wstring path;
    std::wstring dir;
    if (get_env_wide(L"DNTOOL_STATE_FILE", path) && !path.empty()) {
        // Explicit override (tests / portable setups): used verbatim.
    } else {
        if ((get_env_wide(L"APPDATA", dir) && !dir.empty()) || (get_env_wide(L"LOCALAPPDATA", dir) && !dir.empty())) {
            path = dir;
            if (path.back() != L'\\' && path.back() != L'/') path.push_back(L'\\');
            path += L"dntool\\state.json";
        } else {
            wchar_t buf[32768];
            const DWORD n = GetModuleFileNameW(nullptr, buf, 32768);
            std::wstring exe_dir;
            if (n > 0 && n < 32768) {
                exe_dir.assign(buf, n);
                const std::size_t slash = exe_dir.find_last_of(L"\\/");
                exe_dir = (slash == std::wstring::npos) ? L"." : exe_dir.substr(0, slash);
            } else {
                exe_dir = L".";
            }
            path = exe_dir + L"\\dntool\\state.json";
        }
    }
    // Create the directory when possible; save_state_file() reports failures with a clear error.
    const std::filesystem::path parent = std::filesystem::path(path).parent_path();
    if (!parent.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(parent, ec);
    }
    return wide_to_utf8(path);
}

bool load_state_file(const std::string& utf8_path, PersistedState& out, std::string* error) {
    out = PersistedState{};
    if (error != nullptr) error->clear();
    std::string bytes;
    bool absent = false;
    std::string err;
    if (!read_file_bytes(utf8_path, bytes, absent, err)) {
        if (!absent) set_error(error, err);
        return false; // absent: defaults, no error
    }
    if (!parse_state(bytes, out, &err)) {
        set_error(error, "state file '" + utf8_path + "': " + err);
        return false;
    }
    return true;
}

bool save_state_file(const std::string& utf8_path, const PersistedState& st, std::string* error) {
    if (error != nullptr) error->clear();
    std::string err;
    if (!write_file_atomic(utf8_path, serialize_state(st), err)) {
        set_error(error, err);
        return false;
    }
    return true;
}

bool load_state(PersistedState& out, std::string* error) {
    return load_state_file(state_file_path(), out, error);
}

bool save_state(const PersistedState& st, std::string* error) {
    return save_state_file(state_file_path(), st, error);
}

// ============================================================================================
// Public: window rectangle clamping
// ============================================================================================

std::vector<WorkArea> desktop_work_areas(std::size_t* primary_index) {
    if (primary_index != nullptr) *primary_index = 0;
    MonitorEnumCtx ctx;
    EnumDisplayMonitors(nullptr, nullptr, monitor_enum_proc, reinterpret_cast<LPARAM>(&ctx));
    if (ctx.areas.empty()) {
        RECT wa{};
        if (SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0)) {
            const WorkArea a{wa.left, wa.top, wa.right - wa.left, wa.bottom - wa.top};
            if (valid_work_area(a)) ctx.areas.push_back(a);
        }
    }
    if (ctx.has_primary && primary_index != nullptr) {
        for (std::size_t i = 0; i < ctx.areas.size(); ++i) {
            const WorkArea& a = ctx.areas[i];
            if (a.x == ctx.primary.x && a.y == ctx.primary.y && a.w == ctx.primary.w && a.h == ctx.primary.h) {
                *primary_index = i;
                break;
            }
        }
    }
    return ctx.areas;
}

WindowRect clamp_window_rect(const WindowRect& desired, const std::vector<WorkArea>& monitors, std::size_t primary_index) {
    // Resolve the primary work area (invalid primary_index -> first valid monitor).
    const WorkArea* primary = nullptr;
    if (primary_index < monitors.size() && valid_work_area(monitors[primary_index])) {
        primary = &monitors[primary_index];
    } else {
        for (const WorkArea& m : monitors) {
            if (valid_work_area(m)) {
                primary = &m;
                break;
            }
        }
    }
    if (primary == nullptr) {
        // No monitor information at all: keep the position, enforce the minimum size.
        WindowRect r = desired;
        if (r.w < kMinWindowWidth) r.w = kMinWindowWidth;
        if (r.h < kMinWindowHeight) r.h = kMinWindowHeight;
        return r;
    }

    // 1) Monitor with the largest overlap with the desired rectangle.
    const WorkArea* chosen = nullptr;
    long long best = 0;
    for (const WorkArea& m : monitors) {
        if (!valid_work_area(m)) continue;
        const long long area = intersection_area(desired, m);
        if (area > best) {
            best = area;
            chosen = &m;
        }
    }
    // 2) No overlap (e.g. the monitor it was on was removed): monitor containing the top-left
    //    corner, then the centre, else the primary monitor.
    if (chosen == nullptr) {
        for (const WorkArea& m : monitors) {
            if (valid_work_area(m) && work_area_contains(m, desired.x, desired.y)) {
                chosen = &m;
                break;
            }
        }
    }
    if (chosen == nullptr) {
        const long long cx = static_cast<long long>(desired.x) + (desired.w > 0 ? desired.w : 0) / 2;
        const long long cy = static_cast<long long>(desired.y) + (desired.h > 0 ? desired.h : 0) / 2;
        for (const WorkArea& m : monitors) {
            if (valid_work_area(m) && work_area_contains(m, cx, cy)) {
                chosen = &m;
                break;
            }
        }
    }
    if (chosen == nullptr) chosen = primary;

    const WorkArea& a = *chosen;
    const int min_w = std::min(kMinWindowWidth, a.w);
    const int min_h = std::min(kMinWindowHeight, a.h);
    const int w = std::clamp(desired.w < min_w ? min_w : desired.w, min_w, a.w);
    const int h = std::clamp(desired.h < min_h ? min_h : desired.h, min_h, a.h);
    const long long max_x = static_cast<long long>(a.x) + a.w - w;
    const long long max_y = static_cast<long long>(a.y) + a.h - h;
    const int x = static_cast<int>(std::clamp<long long>(desired.x, a.x, max_x));
    const int y = static_cast<int>(std::clamp<long long>(desired.y, a.y, max_y));
    return WindowRect{x, y, w, h};
}

WindowRect clamp_window_rect_to_desktop(const WindowRect& desired) {
    std::size_t primary = 0;
    const std::vector<WorkArea> areas = desktop_work_areas(&primary);
    return clamp_window_rect(desired, areas, primary);
}

// ============================================================================================
// ImWindow helpers
// ============================================================================================

#ifndef DNTUI_PERSIST_NO_IMWINDOW

namespace {

bool apply_clamped_rect(ImWindow::ImwPlatformWindow& window, const WindowRect& desired, bool maximized) {
    const WindowRect r = clamp_window_rect_to_desktop(desired);
    // SetPosition/SetSize on a maximized/minimized EasyWindow would only change the restore
    // bounds or be ignored, so always return to the normal state first.
    if (window.IsWindowMaximized()) window.SetWindowMaximized(false);
    if (window.IsWindowMinimized()) window.SetWindowMinimized(false);
    window.SetSize(r.w, r.h);
    window.SetPosition(r.x, r.y);
    if (maximized) window.SetWindowMaximized(true);
    return true;
}

} // namespace

bool capture_window_rect(ImWindow::ImwPlatformWindow& window, PersistedState& st) {
    if (window.IsWindowMinimized()) return false; // keep last known normal rect + maximized flag
    const bool maximized = window.IsWindowMaximized();
    if (!maximized) {
        // Same accessors ImwPlatformWindow::Save uses: GetNormalPosition/GetNormalSize
        // (on ImwPlatformWindowEasyWindow these map to EasyWindow::GetClientPosition/GetClientSize;
        //  the custom frame is borderless, so client rect == window rect).
        const ImVec2 pos = window.GetNormalPosition();
        const ImVec2 size = window.GetNormalSize();
        const int w = static_cast<int>(std::lround(size.x));
        const int h = static_cast<int>(std::lround(size.y));
        if (w <= 0 || h <= 0) return false;
        st.win_x = static_cast<int>(std::lround(pos.x));
        st.win_y = static_cast<int>(std::lround(pos.y));
        st.win_w = w;
        st.win_h = h;
    }
    // When maximized EasyWindow reports the maximized bounds, not the restore bounds, so keep
    // the previously recorded normal rectangle and only update the flag.
    st.win_maximized = maximized;
    return true;
}

bool apply_window_rect(ImWindow::ImwPlatformWindow& window, const PersistedState& st) {
    if (!has_window_rect(st)) {
        if (!st.win_maximized) return false;
        if (window.IsWindowMinimized()) window.SetWindowMinimized(false);
        window.SetWindowMaximized(true);
        return true;
    }
    return apply_clamped_rect(window, WindowRect{st.win_x, st.win_y, st.win_w, st.win_h}, st.win_maximized);
}

bool capture_layout(ImWindow::ImwWindowManager& mgr, PersistedState& st) {
    ImWindow::ImwPlatformWindow* const main = mgr.GetMainPlatformWindow();
    // ImwContainer::Save dereferences m_pSplits[0] on an empty leaf container -> never call
    // SaveLayoutToString before dock actions were processed (first mgr.Run(false)).
    if (main == nullptr || main->GetContainer() == nullptr || main->GetContainer()->IsEmpty()) return false;
    for (ImWindow::ImwPlatformWindow* pw : mgr.GetSecondariesPlatformWindows()) {
        if (pw == nullptr || pw->GetContainer() == nullptr || pw->GetContainer()->IsEmpty()) return false;
    }
    // Fails (returns false, no crash) when ClassNameFunctions are not installed.
    std::string layout;
    if (!mgr.SaveLayoutToString(layout, false)) return false;
    if (layout.empty()) return false;
    st.layout_json = std::move(layout);
    return true;
}

bool apply_layout(ImWindow::ImwWindowManager& mgr, const PersistedState& st) {
    if (st.layout_json.empty()) return false;
    if (mgr.GetMainPlatformWindow() == nullptr) return false;
    return mgr.LoadLayoutFromString(st.layout_json.c_str());
}

bool capture_state(ImWindow::ImwWindowManager& mgr, PersistedState& st) {
    bool ok = false;
    if (ImWindow::ImwPlatformWindow* const main = mgr.GetMainPlatformWindow()) {
        ok = capture_window_rect(*main, st) || ok;
    }
    ok = capture_layout(mgr, st) || ok;
    return ok;
}

bool apply_state(ImWindow::ImwWindowManager& mgr, const PersistedState& st, bool* layout_applied) {
    if (layout_applied != nullptr) *layout_applied = false;
    bool applied = false;
    if (!st.layout_json.empty()) {
        const bool ok = apply_layout(mgr, st);
        if (layout_applied != nullptr) *layout_applied = ok;
        applied = ok || applied;
    }

    ImWindow::ImwPlatformWindow* const main = mgr.GetMainPlatformWindow();
    if (main == nullptr) return applied;

    if (has_window_rect(st)) {
        applied = apply_window_rect(*main, st) || applied;
    } else if (applied) {
        // Layout JSON carried its own window bounds; re-apply them clamped to the current desktop.
        PersistedState tmp;
        if (capture_window_rect(*main, tmp) && has_window_rect(tmp)) {
            apply_window_rect(*main, tmp);
        }
    } else if (st.win_maximized) {
        applied = apply_window_rect(*main, st) || applied;
    }
    return applied;
}

#else // DNTUI_PERSIST_NO_IMWINDOW

bool capture_window_rect(ImWindow::ImwPlatformWindow&, PersistedState&) { return false; }
bool apply_window_rect(ImWindow::ImwPlatformWindow&, const PersistedState&) { return false; }
bool capture_layout(ImWindow::ImwWindowManager&, PersistedState&) { return false; }
bool apply_layout(ImWindow::ImwWindowManager&, const PersistedState&) { return false; }
bool capture_state(ImWindow::ImwWindowManager&, PersistedState&) { return false; }
bool apply_state(ImWindow::ImwWindowManager&, const PersistedState&, bool* layout_applied) {
    if (layout_applied != nullptr) *layout_applied = false;
    return false;
}

#endif // DNTUI_PERSIST_NO_IMWINDOW

} // namespace dntui
