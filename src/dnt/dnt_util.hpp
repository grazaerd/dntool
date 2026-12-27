// Small shared string / encoding helpers for the DNT core.
#pragma once

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifdef _WIN32
#include <windows.h>
#endif

#include "uistring.hpp"

namespace dnt::util {

inline bool isAsciiDigit(char c) { return c >= '0' && c <= '9'; }

inline char asciiLowerChar(char c) { return (c >= 'A' && c <= 'Z') ? char(c - 'A' + 'a') : c; }

inline std::string asciiLower(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = asciiLowerChar(c);
    return out;
}

inline void asciiLowerInPlace(std::string& s) {
    for (char& c : s) c = asciiLowerChar(c);
}

inline bool startsWith(std::string_view s, std::string_view prefix) {
    return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
}

inline bool endsWith(std::string_view s, std::string_view suffix) {
    return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

inline bool equalsIgnoreCase(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (asciiLowerChar(a[i]) != asciiLowerChar(b[i])) return false;
    return true;
}

/** String.trim(): strips leading/trailing chars <= U+0020. */
inline std::string_view trimView(std::string_view s) {
    size_t a = 0, b = s.size();
    while (a < b && (unsigned char)s[a] <= 0x20) ++a;
    while (b > a && (unsigned char)s[b - 1] <= 0x20) --b;
    return s.substr(a, b - a);
}

inline std::string trim(std::string_view s) {
    std::string_view v = trimView(s);
    return std::string(v);
}

/** First `n` bytes plus an ellipsis indicator handled by caller (keeps UTF-8 intact enough for display). */
inline std::string truncateBytes(std::string_view s, size_t maxBytes) {
    if (s.size() <= maxBytes) return std::string(s);
    size_t n = maxBytes;
    // do not split a UTF-8 sequence
    while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80) --n;
    return std::string(s.substr(0, n)) + "\xE2\x80\xA6"; // U+2026
}

inline std::string replaceAll(std::string s, std::string_view from, std::string_view to) {
    if (from.empty()) return s;
    size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::string::npos) {
        s.replace(pos, from.size(), to);
        pos += to.size();
    }
    return s;
}

/** Strict positive decimal integer parse (DntViewer.parseLongStrict): digits only, max 18 chars; -1 on failure. */
inline long long parseLongStrict(std::string_view s) {
    if (s.empty() || s.size() > 18) return -1;
    long long v = 0;
    for (char c : s) {
        if (c < '0' || c > '9') return -1;
        v = v * 10 + (c - '0');
    }
    return v;
}

/** DntViewer.isInteger: optional sign, up to 11 chars. */
inline bool isIntegerToken(std::string_view s) {
    if (s.empty() || s.size() > 11) return false;
    size_t i = 0;
    if (s[0] == '-' || s[0] == '+') {
        if (s.size() == 1) return false;
        i = 1;
    }
    for (; i < s.size(); ++i)
        if (!isAsciiDigit(s[i])) return false;
    return true;
}

inline std::vector<std::string_view> splitCommaViews(std::string_view s) {
    std::vector<std::string_view> out;
    size_t pos = 0;
    for (;;) {
        size_t c = s.find(',', pos);
        if (c == std::string_view::npos) {
            out.push_back(s.substr(pos));
            break;
        }
        out.push_back(s.substr(pos, c - pos));
        pos = c + 1;
    }
    return out;
}

/** Strict UTF-8 validation (no overlongs, surrogates or values > U+10FFFF). */
inline bool isValidUtf8(const uint8_t* p, size_t len) {
    size_t i = 0;
    while (i < len) {
        uint8_t c = p[i];
        if (c < 0x80) { ++i; continue; }
        size_t need;
        uint32_t cp;
        if ((c & 0xE0) == 0xC0) { need = 1; cp = c & 0x1F; }
        else if ((c & 0xF0) == 0xE0) { need = 2; cp = c & 0x0F; }
        else if ((c & 0xF8) == 0xF0) { need = 3; cp = c & 0x07; }
        else return false;
        if (need >= len - i) return false; // need `need` continuation bytes after i
        for (size_t k = 1; k <= need; ++k) {
            uint8_t cc = p[i + k];
            if ((cc & 0xC0) != 0x80) return false;
            cp = (cp << 6) | (cc & 0x3F);
        }
        if (need == 1 && cp < 0x80) return false;
        if (need == 2 && cp < 0x800) return false;
        if (need == 3 && cp < 0x10000) return false;
        if (cp > 0x10FFFF) return false;
        if (cp >= 0xD800 && cp <= 0xDFFF) return false;
        i += need + 1;
    }
    return true;
}

/** Decode legacy CP949 / EUC-KR bytes to UTF-8 using the Win32 code page (code page 949). */
inline std::string cp949ToUtf8(const uint8_t* p, size_t len) {
    if (len == 0) return {};
#ifdef _WIN32
    int wlen = MultiByteToWideChar(949, 0, reinterpret_cast<const char*>(p), int(len), nullptr, 0);
    if (wlen <= 0) return std::string(reinterpret_cast<const char*>(p), len);
    std::wstring wide(size_t(wlen), L'\0');
    MultiByteToWideChar(949, 0, reinterpret_cast<const char*>(p), int(len), wide.data(), wlen);
    int ulen = WideCharToMultiByte(CP_UTF8, 0, wide.data(), wlen, nullptr, 0, nullptr, nullptr);
    if (ulen <= 0) return std::string(reinterpret_cast<const char*>(p), len);
    std::string out(size_t(ulen), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), wlen, out.data(), ulen, nullptr, nullptr);
    return out;
#else
    return std::string(reinterpret_cast<const char*>(p), len);
#endif
}

/**
 * Decode a DNT string value: ASCII fast path, strict UTF-8 when valid, otherwise CP949 fallback
 * (mirrors DntTable.decodeString in the viewer).
 */
inline std::string decodeDntString(const uint8_t* p, size_t len) {
    if (len == 0) return {};
    bool ascii = true;
    for (size_t i = 0; i < len; ++i) {
        if (p[i] >= 0x80) { ascii = false; break; }
    }
    if (ascii) return std::string(reinterpret_cast<const char*>(p), len);
    if (isValidUtf8(p, len)) return std::string(reinterpret_cast<const char*>(p), len);
    return cp949ToUtf8(p, len);
}

/**
 * replaceAll("[\\r\\n]+", " ").trim() used for uistring labels.
 */
inline std::string oneLineLabel(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    bool inBreak = false;
    for (char c : s) {
        if (c == '\r' || c == '\n') {
            if (!inBreak) {
                out.push_back(' ');
                inBreak = true;
            }
        } else {
            out.push_back(c);
            inBreak = false;
        }
    }
    return trim(out);
}

/** DntViewer.oneLine: replace \r and \n with spaces, trim, truncate with ellipsis. */
inline std::string oneLine(std::string_view s, size_t maxChars) {
    std::string t;
    t.reserve(s.size());
    for (char c : s) t.push_back((c == '\r' || c == '\n') ? ' ' : c);
    t = trim(t);
    if (t.size() > maxChars) {
        size_t n = maxChars;
        while (n > 0 && ((unsigned char)t[n] & 0xC0) == 0x80) --n;
        t.resize(n);
        t += "\xE2\x80\xA6";
    }
    return t;
}

/** Shortest float representation is not needed; this matches %.6g formatting with trailing zeros. */
inline std::string formatG6(float f) {
    if (f != f) return "NaN";
    if (f == 0.0f) return "0"; // handled by integral branch in format()
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.5e", double(f));
    const char* p = buf;
    bool neg = false;
    if (*p == '-') { neg = true; ++p; }
    char digits[6];
    int nd = 0;
    if (*p) digits[nd++] = *p++;
    if (*p == '.') {
        ++p;
        while (*p && *p != 'e' && *p != 'E' && nd < 6) digits[nd++] = *p++;
    }
    while (nd < 6) digits[nd++] = '0';
    int exp = (*p == 'e' || *p == 'E') ? std::atoi(p + 1) : 0;
    std::string out;
    out.reserve(24);
    if (neg) out.push_back('-');
    if (exp < -4 || exp >= 6) {
        out.push_back(digits[0]);
        out.push_back('.');
        out.append(digits + 1, 5);
        out.push_back('e');
        out.push_back(exp < 0 ? '-' : '+');
        int ae = exp < 0 ? -exp : exp;
        char eb[8];
        std::snprintf(eb, sizeof(eb), "%02d", ae);
        out += eb;
    } else if (exp >= 0) {
        int intDigits = exp + 1;
        out.append(digits, size_t(intDigits));
        out.push_back('.');
        out.append(digits + intDigits, size_t(6 - intDigits));
    } else {
        out += "0.";
        out.append(size_t(-exp - 1), '0');
        out.append(digits, 6);
    }
    return out;
}

/**
 * DntRelations.replacePlaceholders: replaces every {digits} token (up to 10 digits) for which
 * the uistring has a message (even an empty one); unresolvable tokens are kept verbatim.
 */
inline std::string replacePlaceholdersAll(const UiStringLookup* ui, std::string_view s) {
    if (!ui || s.find('{') == std::string_view::npos) return std::string(s);
    std::string out;
    out.reserve(s.size());
    size_t pos = 0;
    while (pos < s.size()) {
        size_t ob = s.find('{', pos);
        if (ob == std::string_view::npos) break;
        size_t cb = s.find('}', ob + 1);
        if (cb == std::string_view::npos) break;
        out.append(s.substr(pos, ob - pos));
        std::string_view tok = trimView(s.substr(ob + 1, cb - ob - 1));
        bool digits = !tok.empty() && tok.size() <= 10;
        for (char c : tok)
            if (!isAsciiDigit(c)) { digits = false; break; }
        auto repl = digits ? ui->lookup(std::atoi(std::string(tok).c_str())) : std::nullopt;
        if (repl.has_value()) out += *repl;
        else out.append(s.substr(ob, cb - ob + 1));
        pos = cb + 1;
    }
    out.append(s.substr(pos));
    return out;
}

/**
 * DntViewer.translatePlaceholders: replaces {id} tokens (isInteger, id > 0) present in uistring;
 * returns the original string unchanged when nothing was replaced.
 */
inline std::string translatePlaceholdersAny(const UiStringLookup* ui, std::string_view s) {
    if (!ui || s.find('{') == std::string_view::npos) return std::string(s);
    std::string out;
    out.reserve(s.size() + 16);
    size_t pos = 0;
    bool any = false;
    while (pos < s.size()) {
        size_t ob = s.find('{', pos);
        if (ob == std::string_view::npos) break;
        size_t cb = s.find('}', ob + 1);
        if (cb == std::string_view::npos) break;
        std::string_view tok = trimView(s.substr(ob + 1, cb - ob - 1));
        std::optional<std::string> repl;
        if (isIntegerToken(tok) && tok.size() <= 10) {
            int id = std::atoi(std::string(tok).c_str());
            if (id > 0) repl = ui->lookup(id);
        }
        out.append(s.substr(pos, ob - pos));
        if (repl.has_value()) {
            out += *repl;
            any = true;
        } else {
            out.append(s.substr(ob, cb - ob + 1));
        }
        pos = cb + 1;
    }
    out.append(s.substr(pos));
    return any ? out : std::string(s);
}

} // namespace dnt::util
