// text_view.hpp - virtualized read-only text viewer for huge files (30 MB uistring.xml, 260k lines...).
//
//  TextDocument : owns the raw bytes + a lazily built, compact line index (uint32 start/end per
//                 line: 8 bytes/line -> 2 MB for 260k lines).  Encoding is auto-detected:
//                 UTF-8 BOM / UTF-16 BOM / valid UTF-8 -> UTF-8; otherwise CP949 (Korean ANSI)
//                 which is decoded lazily per line (only visible/copied lines are converted).
//  TextView     : ImGui widget.  Draws only the visible lines with ImGuiListClipper, into a
//                 child window with native ImGui scrollbars (wheel + drag work out of the box).
//                 Features: wrap toggle (exact wrap layout, debounced while resizing), search box
//                 with jump + match highlight, whole-line selection (mouse, Shift+click, Shift+arrows,
//                 Ctrl+A), Ctrl+C copy selection, Copy all, tooltip-free.
//
// Typical use inside an ImwWindow::OnGui():
//     dntui::TextView view;
//     view.load_file("C:/path/uistring.xml");   // or view.set_text(std::move(utf8))
//     ...
//     view.draw("##uistring_view");             // toolbar + text area filling remaining space
// or, inside your own child window / panel:
//     view.draw_text_area("##uistring_text");   // just the virtualized area
//
// Threading: UI thread only.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "ui_imgui.hpp"

namespace dntui {

enum class TextEncoding { Utf8, Cp949 };

// ---------------------------------------------------------------------------
// TextDocument
// ---------------------------------------------------------------------------
class TextDocument {
public:
    static constexpr std::size_t npos = static_cast<std::size_t>(-1);
    static constexpr std::size_t kDisplayCharCap = 4096; // per-line display cap (huge single-line guard)

    TextDocument() = default;

    // UTF-8 text; strips a leading UTF-8 BOM.
    void set_utf8(std::string utf8_text);
    // Raw bytes in a known encoding (strips matching BOM; UTF-16 BOMs are converted eagerly).
    void set_bytes(std::string raw, TextEncoding enc);
    // Raw bytes, encoding auto-detected (UTF-8 BOM / UTF-16 BOM / valid UTF-8 / CP949 fallback).
    void set_bytes_auto(std::string raw);
    // Reads a file from disk (unlimited size up to ~3.7 GB); returns false and fills *error on failure.
    bool load_file(const std::string& utf8_path, std::string* error = nullptr);
    void clear();

    bool empty() const { return m_text.empty(); }
    std::size_t byte_size() const { return m_text.size(); }
    TextEncoding encoding() const { return m_encoding; }
    // Number of lines; triggers the lazy line index build (single linear scan).
    std::size_t line_count() const;

    // Raw bytes of line i in the document encoding, terminator excluded.
    std::string_view raw_line(std::size_t i) const;
    // Full line decoded to UTF-8 (for clipboard / export). Never truncated.
    std::string line_utf8(std::size_t i) const;
    // UTF-8 display text for line i: decoded, invalid bytes -> '?', tabs -> 4 spaces, control
    // characters -> space, capped at max_chars code points (a "… (+N bytes)" suffix is appended
    // when truncated).  Decoding happens on every call - only call it for visible lines.
    std::string display_line(std::size_t i, std::size_t max_chars = kDisplayCharCap) const;

    // Index of the line with the most raw bytes (npos when empty).
    std::size_t longest_line() const;

    // Per-line search (UTF-8 needle, converted to the document encoding internally).
    //   backwards=false: scans lines from..line_count()-1 (then 0..from-1 when wrap=true).
    //   backwards=true : scans lines from..0 downwards (from==npos => n-1); with wrap=true
    //                    then n-1..from+1.
    // Returns the matching line index or npos.  Case folding is ASCII-only.
    std::size_t find_line(std::size_t from, std::string_view utf8_needle, bool case_insensitive,
                          bool backwards, bool wrap) const;

    // Appends decoded UTF-8 lines [first..last] (inclusive), separated by '\n' (no trailing '\n').
    void append_lines(std::size_t first, std::size_t last_inclusive, std::string& out) const;
    std::string extract_lines(std::size_t first, std::size_t last_inclusive) const;

private:
    struct LineSpan {
        std::uint32_t start;
        std::uint32_t end;
    };
    void reset_index();
    void ensure_index() const;

    std::string m_text;
    TextEncoding m_encoding = TextEncoding::Utf8;
    mutable bool m_indexed = false;
    mutable std::vector<LineSpan> m_spans;
    mutable std::size_t m_longest = npos;
};

// ---------------------------------------------------------------------------
// TextView
// ---------------------------------------------------------------------------
class TextView {
public:
    TextView();

    // ---- data ----
    bool load_file(const std::string& utf8_path, std::string* error = nullptr);
    void set_text(std::string utf8_text);                        // UTF-8 text
    void set_bytes_auto(std::string raw);                        // raw bytes (e.g. from a PAK entry); encoding auto-detected
    void set_bytes(std::string raw, TextEncoding enc);           // raw bytes with explicit encoding
    void clear();

    // ---- options (public fields, change any time) ----
    TextDocument doc;
    bool  wrap = false;                    // wrap long lines (disables horizontal scrolling)
    bool  show_toolbar = true;             // draw() draws Wrap/Copy/search row
    float line_height = 0.0f;              // 0 => ImGui::GetTextLineHeight() + 6
    char  search_buf[256] = {};            // search query (UTF-8)
    bool  search_case_insensitive = true;

    // ---- selection (whole logical lines; -1 = none) ----
    int  sel_anchor = -1;
    int  sel_cursor = -1;
    bool has_selection() const { return sel_anchor >= 0 && sel_cursor >= 0; }
    void clear_selection();
    void select_all();
    void select_line(int line, bool keep_anchor = false);
    int  selection_first() const;
    int  selection_last() const;
    std::string selected_text() const;
    bool copy_selection();
    bool copy_all();
    std::string all_text() const;

    // ---- navigation / search ----
    void scroll_to_line(int line, bool center = false); // applied on the next draw()
    bool find_next(bool backwards = false);             // uses search_buf; wraps; selects + scrolls to match
    int  current_line() const { return sel_cursor >= 0 ? sel_cursor : 0; }

    // ---- drawing ----
    // Toolbar (when show_toolbar) + text area.  `size` <= 0 on an axis means "fill available".
    void draw(const char* id, ImVec2 size = ImVec2(0.0f, 0.0f));
    // Only the virtualized text area; may be called inside any window/child.
    void draw_text_area(const char* id, ImVec2 size = ImVec2(0.0f, 0.0f));
    // Only the toolbar row (Wrap / Copy / Copy all / Find / Prev / Next / Aa / status).
    void draw_toolbar();

    // Last action result / counters (shown at the right of the toolbar).
    const std::string& status() const { return m_status; }

private:
    struct WrapRow {
        std::uint32_t line;
        std::uint32_t byte_begin;
        std::uint32_t byte_end;
    };

    void invalidate_layout();
    void apply_document_changed();
    void ensure_unwrapped_width();
    void build_wrap_layout(float avail_w);
    int  visual_row_to_line(int row) const;
    int  line_to_visual_row(int line) const;
    void request_scroll_line(int line, bool center, bool bottom_align);
    const std::string& line_for_row(int visual_row, int& cached_line, std::string& cached_text) const;

    // scroll request (logical line target, mapped to a visual row when applied)
    bool  m_pending_scroll = false;
    int   m_scroll_target = 0;
    bool  m_scroll_center = false;
    bool  m_scroll_bottom = false;

    // unwrapped layout cache
    bool  m_width_valid = false;
    float m_content_w = 0.0f;

    // wrapped layout cache
    bool  m_wrap_valid = false;
    float m_wrap_width = 0.0f;
    float m_wrap_pending_width = 0.0f;
    double m_wrap_pending_since = -1.0;
    std::vector<WrapRow>  m_wrap_rows;
    std::vector<std::uint32_t> m_wrap_prefix; // size line_count+1: first visual row of each line

    // interaction state
    bool  m_dragging = false;
    std::string m_status;
};

} // namespace dntui
