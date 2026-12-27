// text_view.cpp - virtualized read-only text viewer (see text_view.hpp).
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#  define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>

#include "text_view.hpp"
#include "theme.hpp"

namespace dntui {

namespace {

constexpr std::size_t kNpos = static_cast<std::size_t>(-1);

inline bool is_cont(unsigned char c) { return (c & 0xC0) == 0x80; }

// Strict UTF-8 validation (BOM already handled by callers).
bool is_valid_utf8(const char* p, std::size_t n) {
    const unsigned char* s = reinterpret_cast<const unsigned char*>(p);
    std::size_t i = 0;
    while (i < n) {
        unsigned char c = s[i];
        if (c < 0x80) { ++i; continue; }
        std::size_t len = 0;
        unsigned int cp = 0;
        if ((c & 0xE0) == 0xC0) { len = 2; cp = c & 0x1Fu; }
        else if ((c & 0xF0) == 0xE0) { len = 3; cp = c & 0x0Fu; }
        else if ((c & 0xF8) == 0xF0) { len = 4; cp = c & 0x07u; }
        else return false;
        if (i + len > n) return false;
        for (std::size_t k = 1; k < len; ++k) {
            if (!is_cont(s[i + k])) return false;
            cp = (cp << 6) | (s[i + k] & 0x3Fu);
        }
        if (len == 2 && cp < 0x80u) return false;
        if (len == 3 && (cp < 0x800u || (cp >= 0xD800u && cp <= 0xDFFFu))) return false;
        if (len == 4 && (cp < 0x10000u || cp > 0x10FFFFu)) return false;
        i += len;
    }
    return true;
}

// Sanitizes a UTF-8 slice for single-line display: invalid sequences -> '?', tabs -> 4 spaces,
// other C0 controls / DEL -> space.  Stops after max_chars code points (max_chars == 0 = no cap).
// *consumed = bytes of input consumed; *truncated = input remained after the cap.
std::string sanitize_utf8_prefix(const char* p, std::size_t n, std::size_t max_chars,
                                 std::size_t& consumed, bool& truncated) {
    std::string out;
    out.reserve(std::min<std::size_t>(n, max_chars ? max_chars * 2 + 16 : n));
    const unsigned char* s = reinterpret_cast<const unsigned char*>(p);
    std::size_t i = 0, emitted = 0;
    truncated = false;
    while (i < n) {
        if (max_chars != 0 && emitted >= max_chars) { truncated = true; break; }
        unsigned char c = s[i];
        if (c < 0x80) {
            ++i;
            ++emitted;
            if (c == '\t') out.append("    ");
            else if (c < 0x20 || c == 0x7F) out.push_back(' ');
            else out.push_back(static_cast<char>(c));
            continue;
        }
        std::size_t len = 0;
        unsigned int cp = 0;
        if ((c & 0xE0) == 0xC0) { len = 2; cp = c & 0x1Fu; }
        else if ((c & 0xF0) == 0xE0) { len = 3; cp = c & 0x0Fu; }
        else if ((c & 0xF8) == 0xF0) { len = 4; cp = c & 0x07u; }
        bool ok = (len != 0) && (i + len <= n);
        if (ok) {
            for (std::size_t k = 1; k < len; ++k) {
                if (!is_cont(s[i + k])) { ok = false; break; }
                cp = (cp << 6) | (s[i + k] & 0x3Fu);
            }
        }
        if (ok) {
            if (len == 2 && cp < 0x80u) ok = false;
            else if (len == 3 && (cp < 0x800u || (cp >= 0xD800u && cp <= 0xDFFFu))) ok = false;
            else if (len == 4 && (cp < 0x10000u || cp > 0x10FFFFu)) ok = false;
        }
        if (!ok) {
            out.push_back('?');
            ++i;
            ++emitted;
            continue;
        }
        out.append(reinterpret_cast<const char*>(s + i), len);
        i += len;
        ++emitted;
    }
    consumed = i;
    return out;
}

std::string wide_to_utf8_local(const wchar_t* w, int count) {
    if (!w || count <= 0) return {};
    int n = ::WideCharToMultiByte(CP_UTF8, 0, w, count, nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<std::size_t>(n), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, w, count, out.data(), n, nullptr, nullptr);
    return out;
}

// UTF-16 (BOM already stripped) -> UTF-8.  Decodes code units manually: MultiByteToWideChar
// with codepage 1200/1201 is not reliable everywhere (returns ERROR_INVALID_PARAMETER on
// some Windows/Wine configurations), and we only need to widen to UTF-16 wchar_t anyway.
std::string utf16_to_utf8(const char* p, std::size_t bytes, bool big_endian) {
    const std::size_t units = bytes / 2;
    if (units == 0) return {};
    auto unit_at = [&](std::size_t i) -> unsigned int {
        const unsigned char a = static_cast<unsigned char>(p[i * 2]);
        const unsigned char b = static_cast<unsigned char>(p[i * 2 + 1]);
        return big_endian ? ((a << 8) | b) : ((b << 8) | a);
    };
    std::wstring w;
    w.reserve(units);
    for (std::size_t i = 0; i < units; ++i) {
        const unsigned int u = unit_at(i);
        if (u >= 0xD800u && u <= 0xDBFFu && i + 1 < units) {
            const unsigned int u2 = unit_at(i + 1);
            if (u2 >= 0xDC00u && u2 <= 0xDFFFu) {
                w.push_back(static_cast<wchar_t>(u));
                w.push_back(static_cast<wchar_t>(u2));
                ++i;
                continue;
            }
        }
        w.push_back(static_cast<wchar_t>(u));
    }
    return wide_to_utf8_local(w.data(), static_cast<int>(w.size()));
}

// CP949/ANSI bytes -> UTF-8 (invalid sequences become U+FFFD via MultiByteToWideChar).
std::string cp949_to_utf8(const char* p, std::size_t n) {
    if (n == 0) return {};
    if (n > 0x7FFFFFFFu) n = 0x7FFFFFFFu;
    int wn = ::MultiByteToWideChar(949, 0, p, static_cast<int>(n), nullptr, 0);
    if (wn <= 0) return {};
    std::wstring w(static_cast<std::size_t>(wn), L'\0');
    ::MultiByteToWideChar(949, 0, p, static_cast<int>(n), w.data(), wn);
    return wide_to_utf8_local(w.data(), wn);
}

// UTF-8 -> CP949 bytes (used to search legacy CP949 documents with a UTF-8 query).
std::string utf8_to_cp949(std::string_view s) {
    if (s.empty()) return {};
    int wn = ::MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (wn <= 0) return {};
    std::wstring w(static_cast<std::size_t>(wn), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), wn);
    int cn = ::WideCharToMultiByte(949, 0, w.data(), wn, nullptr, 0, nullptr, nullptr);
    if (cn <= 0) return {};
    std::string out(static_cast<std::size_t>(cn), '\0');
    ::WideCharToMultiByte(949, 0, w.data(), wn, out.data(), cn, nullptr, nullptr);
    return out;
}

std::wstring utf8_to_wide_local(const std::string& s) {
    if (s.empty()) return {};
    int n = ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.c_str(), -1, nullptr, 0);
    if (n <= 0) n = ::MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    if (n <= 1) return {};
    std::wstring out(static_cast<std::size_t>(n - 1), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, out.data(), n);
    return out;
}

// Substring search over a byte range; ci folds ASCII A-Z only.
std::size_t find_sub(const char* b, const char* e, const char* nd, std::size_t nn, bool ci) {
    const std::size_t hn = static_cast<std::size_t>(e - b);
    if (nn == 0 || hn < nn) return kNpos;
    for (std::size_t i = 0; i + nn <= hn; ++i) {
        std::size_t k = 0;
        for (; k < nn; ++k) {
            char c = b[i + k];
            char d = nd[k];
            if (ci) {
                if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
                if (d >= 'A' && d <= 'Z') d = static_cast<char>(d - 'A' + 'a');
            }
            if (c != d) break;
        }
        if (k == nn) return i;
    }
    return kNpos;
}

void draw_text_highlighted(ImDrawList* dl, ImVec2 pos, float row_top, float lh, const char* b, const char* e,
                           ImU32 color, const std::string& needle, bool ci) {
    const std::size_t nn = needle.size();
    if (nn == 0 || static_cast<std::size_t>(e - b) < nn) {
        dl->AddText(pos, color, b, e);
        return;
    }
    const char* cur = b;
    float x_off = 0.0f;
    while (cur < e) {
        std::size_t off = find_sub(cur, e, needle.data(), nn, ci);
        if (off == kNpos) {
            dl->AddText(ImVec2(pos.x + x_off, pos.y), color, cur, e);
            break;
        }
        const char* m0 = cur + off;
        const char* m1 = m0 + nn;
        float pre_w = 0.0f;
        if (m0 > cur) {
            pre_w = ImGui::CalcTextSize(cur, m0).x;
            dl->AddText(ImVec2(pos.x + x_off, pos.y), color, cur, m0);
        }
        const float match_w = ImGui::CalcTextSize(m0, m1).x;
        const float hx0 = pos.x + x_off + pre_w;
        dl->AddRectFilled(ImVec2(hx0 - 1.0f, row_top + 1.0f), ImVec2(hx0 + match_w + 1.0f, row_top + lh - 1.0f),
                          palette::search_highlight);
        dl->AddText(ImVec2(hx0, pos.y), palette::search_highlight_text, m0, m1);
        x_off += pre_w + match_w;
        cur = m1;
    }
}

struct FontPush {
    explicit FontPush(bool mono) {
        if (mono) push_mono_font();
        else push_ui_font();
    }
    ~FontPush() { pop_font(); }
    FontPush(const FontPush&) = delete;
    FontPush& operator=(const FontPush&) = delete;
};

} // namespace

// ===========================================================================
// TextDocument
// ===========================================================================
void TextDocument::reset_index() {
    m_indexed = false;
    m_spans.clear();
    m_longest = npos;
}

void TextDocument::clear() {
    m_text.clear();
    m_text.shrink_to_fit();
    m_encoding = TextEncoding::Utf8;
    reset_index();
}

void TextDocument::ensure_index() const {
    if (m_indexed) return;
    m_indexed = true;
    m_spans.clear();
    m_longest = npos;
    const char* d = m_text.data();
    const std::size_t n = m_text.size();
    if (n == 0) return;
    m_spans.reserve(n / 64 + 16);
    std::size_t line_start = 0;
    std::size_t longest_len = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const char c = d[i];
        if (c == '\n' || c == '\r') {
            m_spans.push_back(LineSpan{static_cast<std::uint32_t>(line_start), static_cast<std::uint32_t>(i)});
            if (i - line_start > longest_len) {
                longest_len = i - line_start;
                m_longest = m_spans.size() - 1;
            }
            if (c == '\r' && i + 1 < n && d[i + 1] == '\n') ++i;
            line_start = i + 1;
        }
    }
    if (line_start < n) {
        m_spans.push_back(LineSpan{static_cast<std::uint32_t>(line_start), static_cast<std::uint32_t>(n)});
        if (n - line_start > longest_len) {
            m_longest = m_spans.size() - 1;
        }
    }
}

std::size_t TextDocument::line_count() const {
    ensure_index();
    return m_spans.size();
}

std::string_view TextDocument::raw_line(std::size_t i) const {
    ensure_index();
    if (i >= m_spans.size()) return {};
    const LineSpan& s = m_spans[i];
    return std::string_view(m_text.data() + s.start, static_cast<std::size_t>(s.end - s.start));
}

std::string TextDocument::line_utf8(std::size_t i) const {
    std::string_view raw = raw_line(i);
    if (m_encoding == TextEncoding::Utf8) return std::string(raw);
    return cp949_to_utf8(raw.data(), raw.size());
}

std::string TextDocument::display_line(std::size_t i, std::size_t max_chars) const {
    std::string_view raw = raw_line(i);
    if (raw.empty()) return {};
    if (m_encoding == TextEncoding::Utf8) {
        std::size_t consumed = 0;
        bool truncated = false;
        std::string out = sanitize_utf8_prefix(raw.data(), raw.size(), max_chars, consumed, truncated);
        if (truncated && consumed < raw.size()) {
            out += "\xE2\x80\xA6 (+"; // U+2026 HORIZONTAL ELLIPSIS
            out += std::to_string(raw.size() - consumed);
            out += " bytes)";
        }
        return out;
    }
    // CP949: convert only a bounded prefix so a 30 MB single-line file stays cheap.
    const std::size_t cap_bytes = max_chars ? (max_chars + 2) * 2 : raw.size();
    const std::size_t take = std::min(raw.size(), cap_bytes);
    std::string utf8 = cp949_to_utf8(raw.data(), take);
    std::size_t consumed = 0;
    bool truncated = false;
    std::string out = sanitize_utf8_prefix(utf8.data(), utf8.size(), max_chars, consumed, truncated);
    if (truncated || take < raw.size()) out += "\xE2\x80\xA6";
    return out;
}

std::size_t TextDocument::longest_line() const {
    ensure_index();
    return m_longest;
}

void TextDocument::set_utf8(std::string utf8_text) {
    if (utf8_text.size() >= 3 && static_cast<unsigned char>(utf8_text[0]) == 0xEF &&
        static_cast<unsigned char>(utf8_text[1]) == 0xBB && static_cast<unsigned char>(utf8_text[2]) == 0xBF) {
        utf8_text.erase(0, 3);
    }
    m_text = std::move(utf8_text);
    m_encoding = TextEncoding::Utf8;
    reset_index();
}

void TextDocument::set_bytes(std::string raw, TextEncoding enc) {
    // UTF-16 BOMs (UTF-32LE BOM FF FE 00 00 is excluded) -> eager conversion to UTF-8.
    if (raw.size() >= 2) {
        const unsigned char b0 = static_cast<unsigned char>(raw[0]);
        const unsigned char b1 = static_cast<unsigned char>(raw[1]);
        const bool utf16le = (b0 == 0xFF && b1 == 0xFE) && !(raw.size() >= 4 && raw[2] == 0 && raw[3] == 0);
        const bool utf16be = (b0 == 0xFE && b1 == 0xFF);
        if (utf16le || utf16be) {
            const char* p = raw.data() + 2;
            const std::size_t bytes = ((raw.size() - 2) / 2) * 2;
            m_text = utf16_to_utf8(p, bytes, utf16be);
            m_encoding = TextEncoding::Utf8;
            reset_index();
            return;
        }
    }
    if (enc == TextEncoding::Utf8) {
        set_utf8(std::move(raw));
        return;
    }
    m_text = std::move(raw);
    m_encoding = TextEncoding::Cp949;
    reset_index();
}

void TextDocument::set_bytes_auto(std::string raw) {
    if (raw.size() >= 3 && static_cast<unsigned char>(raw[0]) == 0xEF && static_cast<unsigned char>(raw[1]) == 0xBB &&
        static_cast<unsigned char>(raw[2]) == 0xBF) {
        set_utf8(std::move(raw));
        return;
    }
    if (raw.size() >= 2) {
        const unsigned char b0 = static_cast<unsigned char>(raw[0]);
        const unsigned char b1 = static_cast<unsigned char>(raw[1]);
        if ((b0 == 0xFF && b1 == 0xFE) || (b0 == 0xFE && b1 == 0xFF)) {
            set_bytes(std::move(raw), TextEncoding::Utf8); // BOM branch converts
            return;
        }
    }
    if (raw.empty() || is_valid_utf8(raw.data(), raw.size())) {
        set_utf8(std::move(raw));
        return;
    }
    set_bytes(std::move(raw), TextEncoding::Cp949);
}

bool TextDocument::load_file(const std::string& utf8_path, std::string* error) {
    const std::wstring wide = utf8_to_wide_local(utf8_path);
    if (wide.empty()) {
        if (error) *error = "empty path";
        return false;
    }
    std::error_code ec;
    std::filesystem::path fs_path(wide);
    if (!std::filesystem::is_regular_file(fs_path, ec)) {
        if (error) *error = "file not found";
        return false;
    }
    const std::uintmax_t fsize = std::filesystem::file_size(fs_path, ec);
    if (ec) {
        if (error) *error = "cannot stat file";
        return false;
    }
    if (fsize > 0xF0000000ull) {
        if (error) *error = "file too large (over 3.75 GB)";
        return false;
    }
    std::ifstream in(fs_path, std::ios::binary);
    if (!in) {
        if (error) *error = "cannot open file";
        return false;
    }
    std::string raw;
    raw.resize(static_cast<std::size_t>(fsize));
    if (fsize > 0 && !in.read(raw.data(), static_cast<std::streamsize>(fsize))) {
        if (error) *error = "read error";
        return false;
    }
    set_bytes_auto(std::move(raw));
    return true;
}

std::size_t TextDocument::find_line(std::size_t from, std::string_view utf8_needle, bool case_insensitive,
                                    bool backwards, bool wrap) const {
    ensure_index();
    const std::size_t n = m_spans.size();
    if (n == 0 || utf8_needle.empty()) return npos;

    std::string needle;
    if (m_encoding == TextEncoding::Cp949) needle = utf8_to_cp949(utf8_needle);
    else needle.assign(utf8_needle.data(), utf8_needle.size());
    if (needle.empty()) return npos;

    auto match = [&](std::size_t idx) -> bool {
        const std::string_view hay = raw_line(idx);
        if (hay.size() < needle.size()) return false;
        return find_sub(hay.data(), hay.data() + hay.size(), needle.data(), needle.size(), case_insensitive) != kNpos;
    };

    if (!backwards) {
        const std::size_t begin = (from >= n) ? (wrap ? 0 : n) : from;
        for (std::size_t i = begin; i < n; ++i) if (match(i)) return i;
        if (wrap) for (std::size_t i = 0; i < begin; ++i) if (match(i)) return i;
    } else {
        const std::size_t start = (from == npos || from >= n) ? (n - 1) : from;
        for (std::size_t j = start + 1; j-- > 0;) if (match(j)) return j;
        if (wrap) for (std::size_t j = n; j-- > start + 1;) if (match(j)) return j;
    }
    return npos;
}

void TextDocument::append_lines(std::size_t first, std::size_t last_inclusive, std::string& out) const {
    ensure_index();
    const std::size_t n = m_spans.size();
    if (n == 0 || first >= n) return;
    if (last_inclusive >= n) last_inclusive = n - 1;
    if (first > last_inclusive) return;
    for (std::size_t i = first; i <= last_inclusive; ++i) {
        if (i != first) out.push_back('\n');
        const std::string_view raw = raw_line(i);
        if (m_encoding == TextEncoding::Utf8) out.append(raw.data(), raw.size());
        else out += cp949_to_utf8(raw.data(), raw.size());
    }
}

std::string TextDocument::extract_lines(std::size_t first, std::size_t last_inclusive) const {
    std::string out;
    append_lines(first, last_inclusive, out);
    return out;
}

// ===========================================================================
// TextView
// ===========================================================================
TextView::TextView() = default;

void TextView::invalidate_layout() {
    m_width_valid = false;
    m_wrap_valid = false;
    m_wrap_pending_since = -1.0;
    m_wrap_pending_width = 0.0f;
    m_wrap_rows.clear();
    m_wrap_prefix.clear();
}

void TextView::apply_document_changed() {
    sel_anchor = sel_cursor = -1;
    m_dragging = false;
    m_status.clear();
    invalidate_layout();
    request_scroll_line(0, false, false);
}

bool TextView::load_file(const std::string& utf8_path, std::string* error) {
    if (!doc.load_file(utf8_path, error)) return false;
    apply_document_changed();
    return true;
}

void TextView::set_text(std::string utf8_text) {
    doc.set_utf8(std::move(utf8_text));
    apply_document_changed();
}

void TextView::set_bytes_auto(std::string raw) {
    doc.set_bytes_auto(std::move(raw));
    apply_document_changed();
}

void TextView::set_bytes(std::string raw, TextEncoding enc) {
    doc.set_bytes(std::move(raw), enc);
    apply_document_changed();
}

void TextView::clear() {
    doc.clear();
    apply_document_changed();
}

void TextView::request_scroll_line(int line, bool center, bool bottom_align) {
    if (line < 0) line = 0;
    m_pending_scroll = true;
    m_scroll_target = line;
    m_scroll_center = center;
    m_scroll_bottom = bottom_align;
}

void TextView::scroll_to_line(int line, bool center) {
    request_scroll_line(line, center, false);
}

int TextView::selection_first() const {
    if (!has_selection()) return -1;
    return std::min(sel_anchor, sel_cursor);
}

int TextView::selection_last() const {
    if (!has_selection()) return -1;
    return std::max(sel_anchor, sel_cursor);
}

void TextView::clear_selection() {
    sel_anchor = sel_cursor = -1;
    m_dragging = false;
}

void TextView::select_all() {
    const std::size_t n = doc.line_count();
    if (n == 0) {
        clear_selection();
        return;
    }
    sel_anchor = 0;
    sel_cursor = static_cast<int>(n - 1);
}

void TextView::select_line(int line, bool keep_anchor) {
    const std::size_t n = doc.line_count();
    if (n == 0) {
        clear_selection();
        return;
    }
    int l = std::clamp(line, 0, static_cast<int>(n - 1));
    sel_cursor = l;
    if (!keep_anchor || sel_anchor < 0) sel_anchor = l;
    request_scroll_line(l, false, false);
}

std::string TextView::selected_text() const {
    if (!has_selection() || doc.empty()) return {};
    int a = selection_first(), b = selection_last();
    const int n = static_cast<int>(doc.line_count());
    if (a < 0) a = 0;
    if (b >= n) b = n - 1;
    if (a > b) return {};
    return doc.extract_lines(static_cast<std::size_t>(a), static_cast<std::size_t>(b));
}

bool TextView::copy_selection() {
    if (!has_selection() || doc.empty()) {
        m_status = "nothing selected";
        return false;
    }
    const int a = selection_first(), b = selection_last();
    std::string text = doc.extract_lines(static_cast<std::size_t>(a), static_cast<std::size_t>(b));
    ImGui::SetClipboardText(text.c_str());
    char buf[128];
    std::snprintf(buf, sizeof(buf), "copied %d line%s (%.1f KB)", b - a + 1, (b - a + 1) == 1 ? "" : "s",
                  static_cast<double>(text.size()) / 1024.0);
    m_status = buf;
    return true;
}

bool TextView::copy_all() {
    const std::size_t n = doc.line_count();
    if (n == 0) {
        m_status = "document is empty";
        return false;
    }
    std::string text = doc.extract_lines(0, n - 1);
    ImGui::SetClipboardText(text.c_str());
    char buf[128];
    std::snprintf(buf, sizeof(buf), "copied all %zu lines (%.1f KB)", n, static_cast<double>(text.size()) / 1024.0);
    m_status = buf;
    return true;
}

std::string TextView::all_text() const {
    const std::size_t n = doc.line_count();
    if (n == 0) return {};
    return doc.extract_lines(0, n - 1);
}

bool TextView::find_next(bool backwards) {
    if (search_buf[0] == '\0') {
        m_status = "type search text first";
        return false;
    }
    const std::size_t n = doc.line_count();
    if (n == 0) {
        m_status = "document is empty";
        return false;
    }
    std::size_t from;
    if (backwards) {
        from = (sel_cursor > 0) ? static_cast<std::size_t>(sel_cursor - 1) : (n - 1);
    } else {
        from = (sel_cursor >= 0) ? static_cast<std::size_t>(sel_cursor) + 1 : 0;
        if (from >= n) from = 0;
    }
    const std::size_t hit = doc.find_line(from, search_buf, search_case_insensitive, backwards, true);
    if (hit == TextDocument::npos) {
        m_status = "no match";
        return false;
    }
    sel_anchor = sel_cursor = static_cast<int>(hit);
    request_scroll_line(static_cast<int>(hit), true, false);
    char buf[96];
    std::snprintf(buf, sizeof(buf), "match at line %zu", hit + 1);
    m_status = buf;
    return true;
}

void TextView::ensure_unwrapped_width() {
    if (m_width_valid) return;
    const std::size_t n = doc.line_count();
    float max_w = 0.0f;
    const std::size_t kSamples = 512;
    if (n > 0) {
        auto measure = [&](std::size_t line) {
            std::string t = doc.display_line(line);
            if (!t.empty()) {
                const float w = ImGui::CalcTextSize(t.c_str(), t.c_str() + t.size()).x;
                if (w > max_w) max_w = w;
            }
        };
        if (n <= kSamples) {
            for (std::size_t i = 0; i < n; ++i) measure(i);
        } else {
            for (std::size_t k = 0; k < kSamples; ++k) {
                const std::size_t i = static_cast<std::size_t>(
                    static_cast<double>(k) * static_cast<double>(n - 1) / static_cast<double>(kSamples - 1) + 0.5);
                measure(std::min(i, n - 1));
            }
            const std::size_t li = doc.longest_line();
            if (li != TextDocument::npos) measure(li);
        }
    }
    m_content_w = std::min(max_w + 24.0f, 200000.0f);
    m_width_valid = true;
}

void TextView::build_wrap_layout(float avail_w) {
    const std::size_t n = doc.line_count();
    m_wrap_rows.clear();
    m_wrap_prefix.assign(n + 1, 0);
    const float max_w = std::max(avail_w, 40.0f);
    std::vector<std::uint32_t> cps; // code point boundary byte offsets inside one display line
    for (std::size_t line = 0; line < n; ++line) {
        m_wrap_prefix[line] = static_cast<std::uint32_t>(m_wrap_rows.size());
        std::string text = doc.display_line(line);
        const char* base = text.c_str();
        const std::size_t len = text.size();
        if (len == 0) {
            m_wrap_rows.push_back(WrapRow{static_cast<std::uint32_t>(line), 0, 0});
            continue;
        }
        if (ImGui::CalcTextSize(base, base + len).x <= max_w) {
            m_wrap_rows.push_back(WrapRow{static_cast<std::uint32_t>(line), 0, static_cast<std::uint32_t>(len)});
            continue;
        }
        cps.clear();
        cps.push_back(0);
        for (std::size_t i = 0; i < len;) {
            const unsigned char c = static_cast<unsigned char>(text[i]);
            std::size_t cl = (c < 0x80) ? 1 : ((c & 0xE0) == 0xC0) ? 2 : ((c & 0xF0) == 0xE0) ? 3 : ((c & 0xF8) == 0xF0) ? 4 : 1;
            i = std::min(len, i + cl);
            cps.push_back(static_cast<std::uint32_t>(i));
        }
        const std::size_t cp_count = cps.size() - 1;
        std::size_t start = 0;
        while (start < cp_count) {
            if (ImGui::CalcTextSize(base + cps[start], base + cps[cp_count]).x <= max_w) {
                m_wrap_rows.push_back(WrapRow{static_cast<std::uint32_t>(line), cps[start], cps[cp_count]});
                break;
            }
            // binary search the largest end (exclusive code point index) that fits
            std::size_t best = start + 1; // always consume at least one code point
            std::size_t lo = start + 1, hi = cp_count;
            while (lo <= hi) {
                const std::size_t mid = lo + (hi - lo) / 2;
                const float w = ImGui::CalcTextSize(base + cps[start], base + cps[mid]).x;
                if (w <= max_w) {
                    best = mid;
                    lo = mid + 1;
                } else {
                    if (mid == 0) break;
                    hi = mid - 1;
                }
            }
            std::size_t end = best;
            // prefer breaking right after a space in the second half of the segment
            if (end < cp_count) {
                const std::size_t min_break = start + std::max<std::size_t>(1, (end - start) / 2);
                for (std::size_t k = end; k > min_break; --k) {
                    if (cps[k] - cps[k - 1] == 1 && text[cps[k - 1]] == ' ') {
                        end = k;
                        break;
                    }
                }
            }
            m_wrap_rows.push_back(WrapRow{static_cast<std::uint32_t>(line), cps[start], cps[end]});
            start = end;
        }
    }
    m_wrap_prefix[n] = static_cast<std::uint32_t>(m_wrap_rows.size());
    m_wrap_width = avail_w;
    m_wrap_valid = true;
    m_wrap_pending_since = -1.0;
}

int TextView::visual_row_to_line(int row) const {
    if (!wrap) return row;
    if (m_wrap_prefix.empty() || doc.empty()) return 0;
    auto it = std::upper_bound(m_wrap_prefix.begin(), m_wrap_prefix.end(), static_cast<std::uint32_t>(row));
    int idx = static_cast<int>(it - m_wrap_prefix.begin()) - 1;
    const int n = static_cast<int>(doc.line_count());
    if (idx < 0) idx = 0;
    if (idx >= n) idx = n - 1;
    return idx;
}

int TextView::line_to_visual_row(int line) const {
    if (!wrap) return line;
    if (m_wrap_prefix.empty() || doc.empty()) return 0;
    const int n = static_cast<int>(doc.line_count());
    if (line < 0) line = 0;
    if (line >= n) line = n - 1;
    if (static_cast<std::size_t>(line) < m_wrap_prefix.size()) return static_cast<int>(m_wrap_prefix[line]);
    return line;
}

const std::string& TextView::line_for_row(int visual_row, int& cached_line, std::string& cached_text) const {
    const int line = wrap ? visual_row_to_line(visual_row) : visual_row;
    if (line != cached_line) {
        cached_line = line;
        cached_text = doc.display_line(static_cast<std::size_t>(line));
    }
    return cached_text;
}

// ---------------------------------------------------------------------------
// Toolbar
// ---------------------------------------------------------------------------
void TextView::draw_toolbar() {
    FontPush font(false);
    ImGui::PushID(this);

    if (ImGui::Checkbox("Wrap", &wrap)) {
        m_wrap_valid = false;
        m_wrap_pending_since = -1.0;
        request_scroll_line(current_line(), false, false);
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Wrap long lines (turns off horizontal scrolling)");
    ImGui::SameLine();
    if (ImGui::Button("Copy")) copy_selection();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Copy selected lines (Ctrl+C)");
    ImGui::SameLine();
    if (ImGui::Button("Copy all")) copy_all();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Copy the whole document to the clipboard");

    ImGui::SameLine();
    ImGui::TextUnformatted("Find");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(220.0f);
    if (ImGui::InputTextWithHint("##find", "search text (Enter = next)", search_buf, sizeof(search_buf),
                                 ImGuiInputTextFlags_EnterReturnsTrue)) {
        find_next(false);
    }
    ImGui::SameLine();
    ImGui::Checkbox("Aa", &search_case_insensitive);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Ignore case (ASCII)");
    ImGui::SameLine();
    if (ImGui::Button("Prev")) find_next(true);
    ImGui::SameLine();
    if (ImGui::Button("Next")) find_next(false);

    // status / counters on the right
    const std::size_t n = doc.line_count();
    std::string info;
    if (!m_status.empty()) {
        info = m_status;
        info += "  |  ";
    }
    char buf[160];
    std::snprintf(buf, sizeof(buf), "%zu lines, %.2f MB (%s)", n, static_cast<double>(doc.byte_size()) / (1024.0 * 1024.0),
                  doc.encoding() == TextEncoding::Cp949 ? "CP949" : "UTF-8");
    info += buf;
    if (has_selection()) {
        std::snprintf(buf, sizeof(buf), "  |  sel %d-%d (%d)", selection_first() + 1, selection_last() + 1,
                      selection_last() - selection_first() + 1);
        info += buf;
    }
    const float tw = ImGui::CalcTextSize(info.c_str()).x;
    const float avail_w = ImGui::GetContentRegionAvail().x;
    if (tw + 12.0f < avail_w) {
        ImGui::SameLine();
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (avail_w - tw));
        ImGui::TextDisabled("%s", info.c_str());
    }

    ImGui::PopID();
}

// ---------------------------------------------------------------------------
// Full widget: toolbar + text area
// ---------------------------------------------------------------------------
void TextView::draw(const char* id, ImVec2 size) {
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float w = size.x > 0.0f ? size.x : avail.x;
    const float h = size.y > 0.0f ? size.y : avail.y;
    float remaining = h;
    if (show_toolbar) {
        const float y0 = ImGui::GetCursorPosY();
        draw_toolbar();
        remaining = h - (ImGui::GetCursorPosY() - y0);
    }
    if (remaining < 4.0f) remaining = 4.0f;
    draw_text_area(id, ImVec2(w, remaining));
}

// ---------------------------------------------------------------------------
// Virtualized text area
// ---------------------------------------------------------------------------
void TextView::draw_text_area(const char* id, ImVec2 size) {
    FontPush font(true);

    ImVec2 avail = ImGui::GetContentRegionAvail();
    float w = size.x > 0.0f ? size.x : avail.x;
    float h = size.y > 0.0f ? size.y : avail.y;
    if (w < 8.0f) w = 8.0f;
    if (h < 8.0f) h = 8.0f;

    const float sb = ImGui::GetStyle().ScrollbarSize;
    const float text_h = ImGui::GetTextLineHeight();
    const float lh = line_height > 0.0f ? line_height : (text_h + 6.0f);
    const float pad_x = 6.0f;
    const std::size_t n_lines = doc.line_count();

    // ----- layout pre-pass: contents size drives the native scrollbars -----
    float content_w = 0.0f;
    float content_h = 0.0f;
    if (wrap) {
        const float wrap_w = std::max(60.0f, w - sb - pad_x * 2.0f - 2.0f);
        if (!m_wrap_valid) {
            build_wrap_layout(wrap_w);
        } else if (std::fabs(wrap_w - m_wrap_width) > 0.5f) {
            // debounce wrap re-layout while the window is being resized
            const double now = ImGui::GetTime();
            if (m_wrap_pending_since < 0.0 || std::fabs(wrap_w - m_wrap_pending_width) > 0.5f) {
                m_wrap_pending_width = wrap_w;
                m_wrap_pending_since = now;
            } else if (now - m_wrap_pending_since >= 0.12) {
                build_wrap_layout(wrap_w);
            }
        } else {
            m_wrap_pending_since = -1.0;
        }
        content_w = 0.0f; // auto
        content_h = static_cast<float>(m_wrap_rows.size()) * lh;
    } else {
        ensure_unwrapped_width();
        content_w = std::ceil(std::max(m_content_w, 1.0f));
        content_h = static_cast<float>(n_lines) * lh;
    }

    const bool need_v = content_h > h;
    const bool need_h = !wrap && content_w > (w - (need_v ? sb : 0.0f));
    const float vis_w = std::max(1.0f, w - (need_v ? sb : 0.0f));
    const float vis_h = std::max(1.0f, h - (need_h ? sb : 0.0f));

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, hex_vec4(0x202020)); // palette::text_area_bg
    ImGui::SetNextWindowContentSize(ImVec2(content_w, content_h));
    const ImGuiWindowFlags flags = wrap ? ImGuiWindowFlags_None : ImGuiWindowFlags_HorizontalScrollbar;
    const bool open = ImGui::BeginChild(id, ImVec2(w, h), ImGuiChildFlags_None, flags);
    if (!open) {
        ImGui::EndChild();
        ImGui::PopStyleColor();
        ImGui::PopStyleVar();
        return;
    }

    const ImVec2 origin = ImGui::GetWindowPos();
    const float body_left = origin.x;
    const float body_top = origin.y;

    // ----- apply a pending scroll request (takes effect next frame) -----
    if (m_pending_scroll) {
        m_pending_scroll = false;
        if (n_lines > 0) {
            const int line = std::clamp(m_scroll_target, 0, static_cast<int>(n_lines) - 1);
            const int row = wrap ? line_to_visual_row(line) : line;
            float y = static_cast<float>(row) * lh;
            if (m_scroll_center) y -= (vis_h - lh) * 0.5f;
            else if (m_scroll_bottom) y = static_cast<float>(row + 1) * lh - vis_h;
            y = std::clamp(y, 0.0f, std::max(0.0f, content_h - vis_h));
            ImGui::SetScrollY(y);
        } else {
            ImGui::SetScrollY(0.0f);
        }
    }
    if (wrap) {
        if (ImGui::GetScrollX() != 0.0f) ImGui::SetScrollX(0.0f);
    }

    const float scroll_x = wrap ? 0.0f : ImGui::GetScrollX();
    const float scroll_y = ImGui::GetScrollY();
    const int total_rows = wrap ? static_cast<int>(m_wrap_rows.size()) : static_cast<int>(n_lines);

    // ----- input: mouse selection / drag -----
    ImGuiIO& io = ImGui::GetIO();
    const ImVec2 mp = io.MousePos;
    const bool win_hovered = ImGui::IsWindowHovered();
    const bool in_view = win_hovered && mp.x >= body_left && mp.x < body_left + vis_w && mp.y >= body_top &&
                         mp.y < body_top + vis_h;
    const float my = mp.y - body_top;
    auto row_at_y = [&](float local_y) -> int {
        const int r = static_cast<int>(std::floor((local_y + scroll_y) / lh));
        return (r < 0 || r >= total_rows) ? -1 : r;
    };

    if (in_view && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        ImGui::SetWindowFocus();
        const int r = row_at_y(my);
        if (r >= 0) {
            const int line = wrap ? visual_row_to_line(r) : r;
            sel_cursor = line;
            if (!io.KeyShift || sel_anchor < 0) sel_anchor = line;
            m_dragging = true;
        } else {
            sel_anchor = sel_cursor = -1;
            m_dragging = false;
        }
        m_status.clear();
    } else if (m_dragging) {
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            m_dragging = false;
        } else if (total_rows > 0) {
            const float ly = std::clamp(my, 0.0f, vis_h - 1.0f);
            const int r = row_at_y(ly);
            if (r >= 0) {
                sel_cursor = wrap ? visual_row_to_line(r) : r;
                if (sel_anchor < 0) sel_anchor = sel_cursor;
            }
        }
    }

    // ----- input: keyboard navigation (child focused, no text input active) -----
    if (ImGui::IsWindowFocused() && !io.WantTextInput && total_rows > 0) {
        auto move_to = [&](int new_line, bool keep_anchor) {
            const int n = static_cast<int>(n_lines);
            new_line = std::clamp(new_line, 0, n - 1);
            sel_cursor = new_line;
            if (!keep_anchor || sel_anchor < 0) sel_anchor = new_line;
            const int row = wrap ? line_to_visual_row(new_line) : new_line;
            const float top = static_cast<float>(row) * lh;
            const float bottom = top + lh;
            const float sc = ImGui::GetScrollY();
            if (top < sc) request_scroll_line(new_line, false, false);
            else if (bottom > sc + vis_h) request_scroll_line(new_line, false, true);
        };
        const bool shift = io.KeyShift;
        const int cur = sel_cursor >= 0 ? sel_cursor : 0;
        const int page = std::max(1, static_cast<int>(std::floor(vis_h / lh)) - 1);
        if (ImGui::IsKeyPressed(ImGuiKey_UpArrow, true)) move_to(cur - 1, shift);
        else if (ImGui::IsKeyPressed(ImGuiKey_DownArrow, true)) move_to(cur + 1, shift);
        else if (ImGui::IsKeyPressed(ImGuiKey_PageUp, true)) move_to(cur - page, shift);
        else if (ImGui::IsKeyPressed(ImGuiKey_PageDown, true)) move_to(cur + page, shift);
        else if (ImGui::IsKeyPressed(ImGuiKey_Home)) move_to(0, shift);
        else if (ImGui::IsKeyPressed(ImGuiKey_End)) move_to(static_cast<int>(n_lines) - 1, shift);
        else if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_A)) select_all();
        else if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_C)) copy_selection();
    }

    // ----- draw only the visible rows -----
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const int sel_a = selection_first();
    const int sel_b = selection_last();
    const std::string needle(search_buf);
    const bool has_needle = !needle.empty();

    dl->PushClipRect(ImVec2(body_left, body_top), ImVec2(body_left + vis_w, body_top + vis_h), true);

    if (total_rows == 0) {
        const char* msg = "No text";
        const ImVec2 ts = ImGui::CalcTextSize(msg);
        dl->AddText(ImVec2(body_left + (vis_w - ts.x) * 0.5f, body_top + (vis_h - ts.y) * 0.5f), palette::placeholder, msg);
    } else {
        ImGuiListClipper clipper;
        clipper.Begin(total_rows, lh);
        int cached_line = -1;
        std::string cached_text;
        while (clipper.Step()) {
            for (int r = clipper.DisplayStart; r < clipper.DisplayEnd; ++r) {
                const float row_top = body_top + static_cast<float>(r) * lh - scroll_y;
                const int line = wrap ? visual_row_to_line(r) : r;
                const bool selected = (sel_a >= 0 && line >= sel_a && line <= sel_b);
                if (selected) {
                    dl->AddRectFilled(ImVec2(body_left, row_top), ImVec2(body_left + vis_w, row_top + lh), palette::selection);
                }
                const std::string& text = line_for_row(r, cached_line, cached_text);
                std::size_t b = 0, e = text.size();
                if (wrap) {
                    const WrapRow& wr = m_wrap_rows[static_cast<std::size_t>(r)];
                    b = std::min<std::size_t>(wr.byte_begin, text.size());
                    e = std::min<std::size_t>(wr.byte_end, text.size());
                }
                if (e > b) {
                    const ImVec2 tpos(body_left + pad_x - scroll_x, row_top + (lh - text_h) * 0.5f);
                    const ImU32 color = selected ? palette::text_selected : palette::text;
                    if (has_needle) {
                        draw_text_highlighted(dl, tpos, row_top, lh, text.data() + b, text.data() + e, color, needle,
                                              search_case_insensitive);
                    } else {
                        dl->AddText(tpos, color, text.data() + b, text.data() + e);
                    }
                }
                ImGui::Dummy(ImVec2(1.0f, lh));
            }
        }
        clipper.End();
    }
    dl->PopClipRect();

    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
}

} // namespace dntui
