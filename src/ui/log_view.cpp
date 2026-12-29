// log_view.cpp - ring-buffer log panel (see log_view.hpp).
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#  define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>

#include "log_view.hpp"

namespace dntui {

namespace {

// Wrapping limits: a single pathological line only wraps its first 256 KB (the remaining bytes
// stay in the ring buffer for Copy all / Export), and the whole visual-row cache is capped.
constexpr std::size_t kMaxWrapLineBytes = 256u * 1024u;
constexpr std::size_t kMaxWrapRows = 1000000u;
constexpr double kResizeSettleSeconds = 0.12; // re-wrap once the width has been stable this long
// Small/medium layouts are cheap enough to re-wrap immediately on a width change (so logs stay
// readable while dragging a splitter / resizing); very large layouts are debounced above.
constexpr std::size_t kImmediateRewrapRows = 10000u;

std::string now_timestamp() {
    SYSTEMTIME st;
    ::GetLocalTime(&st);
    char buf[24];
    std::snprintf(buf, sizeof(buf), "%02u:%02u:%02u.%03u", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    return buf;
}

const char* level_tag(LogLevel l) {
    switch (l) {
        case LogLevel::Debug: return "DEBUG";
        case LogLevel::Info:  return "INFO ";
        case LogLevel::Warn:  return "WARN ";
        case LogLevel::Error: return "ERROR";
    }
    return "INFO ";
}

// Windows UTF-8 path -> native path (keeps Unicode paths working with std::filesystem/ofstream
// without depending on file_dialog.cpp).
std::filesystem::path utf8_to_path(const std::string& utf8) {
    if (utf8.empty()) return {};
    const int wn = ::MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, nullptr, 0);
    if (wn <= 1) return {};
    std::wstring wide(static_cast<std::size_t>(wn), L'\0');
    if (::MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, wide.data(), wn) != wn) return {};
    wide.resize(static_cast<std::size_t>(wn - 1));
    return std::filesystem::path(std::move(wide));
}

// Decodes one UTF-8 code point; returns the number of bytes consumed (>= 1).
std::size_t utf8_decode(const char* s, const char* end, unsigned int& cp) {
    const unsigned char c = static_cast<unsigned char>(*s);
    if (c < 0x80) {
        cp = c;
        return 1;
    }
    unsigned int v;
    std::size_t n;
    if ((c & 0xE0) == 0xC0) {
        v = c & 0x1Fu;
        n = 2;
    } else if ((c & 0xF0) == 0xE0) {
        v = c & 0x0Fu;
        n = 3;
    } else if ((c & 0xF8) == 0xF0) {
        v = c & 0x07u;
        n = 4;
    } else {
        cp = 0xFFFDu;
        return 1;
    }
    if (static_cast<std::size_t>(end - s) < n) {
        cp = 0xFFFDu;
        return 1;
    }
    for (std::size_t k = 1; k < n; ++k) {
        const unsigned char cc = static_cast<unsigned char>(s[k]);
        if ((cc & 0xC0) != 0x80) {
            cp = 0xFFFDu;
            return 1;
        }
        v = (v << 6) | (cc & 0x3Fu);
    }
    cp = v;
    return n;
}

} // namespace

LogView::LogView(std::size_t capacity) : m_capacity(capacity ? capacity : 1) {}

ImU32 LogView::level_color(LogLevel l) const {
    switch (l) {
        case LogLevel::Debug: return palette::log_debug;
        case LogLevel::Info:  return palette::log_info;
        case LogLevel::Warn:  return palette::log_warn;
        case LogLevel::Error: return palette::log_error;
    }
    return palette::log_info;
}

void LogView::add(LogLevel level, std::string_view text) {
    const std::string ts = now_timestamp();
    std::lock_guard<std::mutex> lock(m_mutex);
    std::size_t start = 0;
    do {
        std::size_t nl = text.find('\n', start);
        std::string_view part = (nl == std::string_view::npos) ? text.substr(start) : text.substr(start, nl - start);
        if (!part.empty() && part.back() == '\r') part.remove_suffix(1);
        Entry e;
        e.level = level;
        e.ts = ts;
        e.text.assign(part.data(), part.size());
        e.seq = ++m_next_seq;
        m_max_line_bytes = std::max(m_max_line_bytes, e.text.size() + 26);
        if (m_sink) write_sink_locked(e); // same lock as the ring buffer; never calls add()
        m_entries.push_back(std::move(e));
        if (m_entries.size() > m_capacity) {
            m_entries.pop_front();
            ++m_dropped;
        }
        if (nl == std::string_view::npos) break;
        start = nl + 1;
        if (start >= text.size()) break; // trailing newline: no extra empty entry
    } while (true);
    ++m_version;
}

void LogView::add_v(LogLevel level, const char* fmt, std::va_list ap) {
    if (!fmt) return;
    char stack_buf[1024];
    std::va_list copy;
    va_copy(copy, ap);
    const int n = std::vsnprintf(stack_buf, sizeof(stack_buf), fmt, copy);
    va_end(copy);
    if (n < 0) {
        add(level, fmt);
        return;
    }
    if (static_cast<std::size_t>(n) < sizeof(stack_buf)) {
        add(level, std::string_view(stack_buf, static_cast<std::size_t>(n)));
        return;
    }
    std::string big(static_cast<std::size_t>(n) + 1, '\0');
    std::vsnprintf(big.data(), big.size(), fmt, ap);
    big.resize(static_cast<std::size_t>(n));
    add(level, big);
}

void LogView::addf(LogLevel level, const char* fmt, ...) {
    std::va_list ap;
    va_start(ap, fmt);
    add_v(level, fmt, ap);
    va_end(ap);
}

void LogView::debug(const char* fmt, ...) {
    std::va_list ap;
    va_start(ap, fmt);
    add_v(LogLevel::Debug, fmt, ap);
    va_end(ap);
}

void LogView::info(const char* fmt, ...) {
    std::va_list ap;
    va_start(ap, fmt);
    add_v(LogLevel::Info, fmt, ap);
    va_end(ap);
}

void LogView::warn(const char* fmt, ...) {
    std::va_list ap;
    va_start(ap, fmt);
    add_v(LogLevel::Warn, fmt, ap);
    va_end(ap);
}

void LogView::error(const char* fmt, ...) {
    std::va_list ap;
    va_start(ap, fmt);
    add_v(LogLevel::Error, fmt, ap);
    va_end(ap);
}

void LogView::clear() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_entries.clear();
    m_dropped = 0;
    m_max_line_bytes = 0;
    ++m_version;
}

std::size_t LogView::line_count() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_entries.size();
}

std::size_t LogView::dropped() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_dropped;
}

std::string LogView::format_entry(const Entry& e, bool with_ts, bool with_level) {
    std::string out;
    out.reserve(e.ts.size() + e.text.size() + 12);
    if (with_ts) {
        out += '[';
        out += e.ts;
        out += "] ";
    }
    if (with_level) {
        out += '[';
        out += level_tag(e.level);
        out += "] ";
    }
    out += e.text;
    return out;
}

LogView::ViewLine LogView::make_view_line(const Entry& e, bool with_ts) {
    ViewLine v;
    v.seq = e.seq;
    v.level = e.level;
    v.line = format_entry(e, with_ts, true);
    return v;
}

std::string LogView::all_text() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::string out;
    out.reserve(m_entries.size() * 64);
    for (const Entry& e : m_entries) {
        out += format_entry(e, show_timestamps, true);
        out.push_back('\n');
    }
    return out;
}

std::vector<std::string> LogView::snapshot() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<std::string> out;
    out.reserve(m_entries.size());
    for (const Entry& e : m_entries) out.push_back(format_entry(e, show_timestamps, true));
    return out;
}

bool LogView::export_to_file(const std::string& utf8_path) const {
    const std::filesystem::path path = utf8_to_path(utf8_path);
    if (path.empty()) return false;
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    const std::string text = all_text();
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    return out.good();
}

void LogView::write_sink_locked(const Entry& e) {
    // m_mutex is held by add(); do not call add() here (no re-entrancy).
    if (!m_sink) return;
    const std::string line = format_entry(e, true, true);
    m_sink.write(line.data(), static_cast<std::streamsize>(line.size()));
    m_sink.put('\n');
    m_sink.flush();
    if (!m_sink) {
        // Disk full / device error: stop trying rather than spamming failures on every line.
        m_sink.close();
        m_sinkPath.clear();
    }
}

void LogView::set_export_callback(std::function<bool(std::string& out_path)> cb) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_exportCallback = std::move(cb);
}

bool LogView::set_file_sink(const std::string& utf8_path) {
    const std::filesystem::path path = utf8_to_path(utf8_path);
    if (path.empty()) return false;
    std::error_code ec;
    const std::filesystem::path parent = path.parent_path();
    if (!parent.empty()) {
        std::filesystem::create_directories(parent, ec);
        if (ec) return false;
    }
    std::ofstream file(path, std::ios::binary | std::ios::app);
    if (!file) return false;
    std::lock_guard<std::mutex> lock(m_mutex);
    m_sink = std::move(file);
    m_sinkPath = utf8_path;
    return true;
}

void LogView::clear_file_sink() {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_sink) m_sink.close();
    m_sinkPath.clear();
}

const std::string& LogView::file_sink_path() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_sinkPath;
}

// ---------------------------------------------------------------------------
// UI-thread snapshot + incremental wrap layout
// ---------------------------------------------------------------------------

void LogView::sync_view() {
    m_view_evicted = 0;
    m_view_appended = 0;
    m_view_rebuilt = false;

    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_view_valid && m_view_version == m_version && m_view_ts == show_timestamps) return;

    const bool ts_changed = m_view_ts != show_timestamps;
    const bool must_rebuild =
        !m_view_valid || ts_changed || (m_entries.empty() && !m_view.empty()) || m_view.empty();
    if (must_rebuild) {
        m_view.clear();
        for (const Entry& e : m_entries) m_view.push_back(make_view_line(e, show_timestamps));
        m_view_rebuilt = true;
    } else {
        // Evictions at the front (ring buffer full) and appends at the back.  seq is monotonic,
        // so the new entries are exactly those with seq > the last seq in our snapshot.
        const std::uint64_t first_seq = m_entries.front().seq;
        const std::uint64_t last_seq = m_view.back().seq;
        std::size_t evicted = 0;
        while (!m_view.empty() && m_view.front().seq < first_seq) {
            m_view.pop_front();
            ++evicted;
        }
        std::size_t first_new = m_entries.size();
        while (first_new > 0 && m_entries[first_new - 1].seq > last_seq) --first_new;
        const std::size_t before = m_view.size();
        for (std::size_t i = first_new; i < m_entries.size(); ++i) m_view.push_back(make_view_line(m_entries[i], show_timestamps));
        m_view_evicted = evicted;
        m_view_appended = m_view.size() - before;
    }
    m_view_max_line_bytes = m_max_line_bytes;
    m_view_version = m_version;
    m_view_ts = show_timestamps;
    m_view_valid = true;
}

void LogView::invalidate_wrap() {
    m_wrap_valid = false;
    m_wrap_limit_hit = false;
    m_wrap_width = 0.0f;
    m_wrap_pending_width = 0.0f;
    m_wrap_pending_since = -1.0;
    m_wrap_rows.clear(); // keeps capacity for the next build
    m_wrap_head = 0;
    m_wrap_base = 0;
    m_wrap_entries = 0;
    m_wrap_notes.clear();
}

void LogView::build_wrap_layout(float wrap_w, ImFont* font, float font_size) {
    m_wrap_rows.clear();
    m_wrap_head = 0;
    m_wrap_notes.clear();
    m_wrap_base = 0;
    m_wrap_entries = 0;
    m_wrap_limit_hit = false;
    m_wrap_valid = true;
    m_wrap_width = wrap_w;
    m_wrap_pending_width = wrap_w;
    m_wrap_pending_since = -1.0;
    m_wrap_font = font;
    m_wrap_font_size = font_size;
    m_wrap_ts = m_view_ts;
    // The rebuild covers the whole current snapshot; pending incremental deltas are consumed.
    m_view_evicted = 0;
    m_view_appended = 0;
    m_view_rebuilt = false;
    if (!m_view.empty()) {
        if (m_wrap_rows.capacity() < m_view.size()) m_wrap_rows.reserve(m_view.size());
        append_wrap_entries(0, m_view.size(), wrap_w, font, font_size);
    }
}

void LogView::append_wrap_entries(std::size_t first, std::size_t last, float wrap_w, ImFont* font, float font_size) {
    if (m_wrap_limit_hit || first >= last) return;

    const float max_w = std::max(wrap_w, 24.0f);
    const float scale = (font && font->FontSize > 0.0f) ? font_size / font->FontSize : 1.0f;
    const int adv_size = font ? font->IndexAdvanceX.Size : 0;
    const float fallback_adv = font ? font->FallbackAdvanceX : 0.0f;
    // Same advance lookup ImFont::CalcTextSizeA uses, so layout widths match rendered text.
    auto advance = [&](unsigned int c) -> float {
        if (c == '\r') return 0.0f;
        const float a = (static_cast<int>(c) < adv_size) ? font->IndexAdvanceX[static_cast<int>(c)] : fallback_adv;
        return a * scale;
    };

    // Grow the row buffer geometrically (bounded by the hard cap + 1 note row).
    const std::size_t want = std::min<std::size_t>(kMaxWrapRows + 1, m_wrap_rows.size() + std::max<std::size_t>(last - first, 256));
    if (want > m_wrap_rows.capacity()) m_wrap_rows.reserve(std::min<std::size_t>(kMaxWrapRows + 1, std::max(want, m_wrap_rows.capacity() * 2)));

    auto push_note = [&](std::uint32_t epoch, std::string note) -> bool {
        if (m_wrap_rows.size() - m_wrap_head >= kMaxWrapRows) {
            m_wrap_notes.push_back("... [wrap view truncated at 1000000 visual rows; turn Wrap off or use Copy all / Export for the rest]");
            m_wrap_rows.push_back(WrapRow{epoch, static_cast<std::uint32_t>(m_wrap_notes.size() - 1), 0, 1});
            m_wrap_limit_hit = true;
            return false;
        }
        m_wrap_notes.push_back(std::move(note));
        m_wrap_rows.push_back(WrapRow{epoch, static_cast<std::uint32_t>(m_wrap_notes.size() - 1), 0, 1});
        return true;
    };
    auto push_row = [&](std::uint32_t epoch, std::uint32_t begin, std::uint32_t end) -> bool {
        if (m_wrap_rows.size() - m_wrap_head >= kMaxWrapRows) {
            m_wrap_notes.push_back("... [wrap view truncated at 1000000 visual rows; turn Wrap off or use Copy all / Export for the rest]");
            m_wrap_rows.push_back(WrapRow{epoch, static_cast<std::uint32_t>(m_wrap_notes.size() - 1), 0, 1});
            m_wrap_limit_hit = true;
            return false;
        }
        m_wrap_rows.push_back(WrapRow{epoch, begin, end, 0});
        return true;
    };

    std::vector<std::uint32_t> cp_bytes; // code point -> byte offset in line (size ncp + 1)
    std::vector<float> cp_w;             // advance width per code point
    std::vector<std::uint8_t> cp_space;  // 1 for ASCII space (preferred break point)

    for (std::size_t vi = first; vi < last; ++vi) {
        if (m_wrap_limit_hit) return;
        const std::uint32_t epoch = m_wrap_base + static_cast<std::uint32_t>(vi);
        const std::string& line = m_view[vi].line;
        const char* base = line.data();
        const std::size_t len = line.size();
        const std::size_t cap = std::min(len, kMaxWrapLineBytes);

        cp_bytes.clear();
        cp_w.clear();
        cp_space.clear();
        cp_bytes.push_back(0);
        std::size_t i = 0;
        double total = 0.0;
        while (i < cap) {
            unsigned int cp = 0;
            const std::size_t cl = utf8_decode(base + i, base + len, cp);
            if (i + cl > cap) break; // keep code points whole
            const float w = advance(cp);
            i += cl;
            cp_bytes.push_back(static_cast<std::uint32_t>(i));
            cp_w.push_back(w);
            cp_space.push_back(cp == ' ' ? 1u : 0u);
            total += static_cast<double>(w);
        }
        const std::size_t ncp = cp_w.size();
        bool ok = true;
        if (ncp == 0) {
            ok = push_row(epoch, 0, 0);
        } else if (total <= static_cast<double>(max_w)) {
            ok = push_row(epoch, 0, static_cast<std::uint32_t>(i));
        } else {
            // Greedy row fill from prefix widths; prefer breaking right after a space in the
            // second half of the row, otherwise break between code points (long paths etc.).
            std::size_t s = 0;
            while (s < ncp && ok) {
                std::size_t e = s + 1; // always at least one code point per row
                double wsum = static_cast<double>(cp_w[s]);
                while (e < ncp && wsum + static_cast<double>(cp_w[e]) <= static_cast<double>(max_w)) {
                    wsum += static_cast<double>(cp_w[e]);
                    ++e;
                }
                if (e < ncp) {
                    const std::size_t min_break = s + std::max<std::size_t>(1, (e - s) / 2);
                    for (std::size_t k = e; k > min_break; --k) {
                        if (cp_space[k - 1]) {
                            e = k;
                            break;
                        }
                    }
                }
                ok = push_row(epoch, cp_bytes[s], cp_bytes[e]);
                s = e;
            }
        }
        if (!ok) return; // row cap hit: this entry stays partially covered
        if (i < len) {
            char note[192];
            std::snprintf(note, sizeof(note),
                          "... [%zu more bytes of this line are not wrapped here; Copy all / Export keeps the full line]",
                          len - i);
            if (!push_note(epoch, note)) return;
        }
        m_wrap_entries = static_cast<std::uint32_t>(vi + 1);
    }
}

void LogView::extend_wrap_layout() {
    if (m_view_evicted > 0) {
        const std::uint32_t ev = static_cast<std::uint32_t>(std::min<std::size_t>(m_view_evicted, 0xFFFFFFFFu));
        m_wrap_base += ev;
        m_wrap_entries = (ev >= m_wrap_entries) ? 0u : (m_wrap_entries - ev);
        // Rows are ordered by epoch entry; drop the rows of evicted entries from the front.
        while (m_wrap_head < m_wrap_rows.size() && m_wrap_rows[m_wrap_head].entry < m_wrap_base) ++m_wrap_head;
        if (m_wrap_head >= 4096 && m_wrap_head * 2 >= m_wrap_rows.size()) {
            m_wrap_rows.erase(m_wrap_rows.begin(), m_wrap_rows.begin() + static_cast<std::ptrdiff_t>(m_wrap_head));
            m_wrap_head = 0;
        }
    }
    if (m_wrap_limit_hit) return;
    const std::size_t n = m_view.size();
    if (m_wrap_entries > n) m_wrap_entries = 0; // defensive; only a full rebuild can recover
    if (m_wrap_entries < n) {
        append_wrap_entries(m_wrap_entries, n, m_wrap_width, m_wrap_font, m_wrap_font_size);
    }
}

void LogView::ensure_wrap_layout(float wrap_w, ImFont* font, float font_size) {
    if (!m_wrap_valid) {
        build_wrap_layout(wrap_w, font, font_size);
        return;
    }
    if (m_view_rebuilt || m_wrap_ts != m_view_ts || m_wrap_font != font || m_wrap_font_size != font_size) {
        build_wrap_layout(wrap_w, font, font_size);
        return;
    }
    if (std::fabs(wrap_w - m_wrap_width) > 0.5f) {
        // Re-wrap immediately when the layout is small enough that a rebuild is cheap; logs stay
        // readable on every resize frame.  Very large layouts are debounced while the user drags
        // a splitter / resizes the window (rebuilding them every frame would be the only expensive
        // path for large logs), then re-wrapped once the width has been stable for a moment.
        const std::size_t live_rows = m_wrap_rows.size() - m_wrap_head;
        const double now = ImGui::GetTime();
        if (live_rows <= kImmediateRewrapRows) {
            build_wrap_layout(wrap_w, font, font_size);
            return;
        }
        if (m_wrap_pending_since < 0.0 || std::fabs(wrap_w - m_wrap_pending_width) > 0.5f) {
            m_wrap_pending_width = wrap_w;
            m_wrap_pending_since = now;
        } else if (now - m_wrap_pending_since >= kResizeSettleSeconds) {
            build_wrap_layout(wrap_w, font, font_size);
            return;
        }
    } else {
        m_wrap_pending_since = -1.0;
    }
    extend_wrap_layout();
}

std::size_t LogView::visual_row_count() const {
    if (wrap && m_wrap_valid) return m_wrap_rows.size() - m_wrap_head;
    return m_view.size();
}

// ---------------------------------------------------------------------------
// Drawing
// ---------------------------------------------------------------------------

void LogView::draw(const char* id, ImVec2 size, bool show_toolbar) {
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float w = size.x > 0.0f ? size.x : avail.x;
    const float h = size.y > 0.0f ? size.y : avail.y;
    float remaining = h;
    const float y0 = ImGui::GetCursorPosY();
    if (show_toolbar) {
        const std::size_t count = line_count();
        const std::size_t drop = dropped();
        char count_buf[96];
        if (drop > 0) std::snprintf(count_buf, sizeof(count_buf), "%zu lines (%zu dropped)", count, drop);
        else std::snprintf(count_buf, sizeof(count_buf), "%zu lines", count);

        // Flow the toolbar controls across as many rows as needed.  A fixed one-row/two-row split
        // still overflowed the first row in a narrow panel, which made the host child (created with
        // ImGuiWindowFlags_HorizontalScrollbar by ImwContainer) show a horizontal scrollbar and
        // push the list down / clip it.  Place each item greedily and wrap the count label.
        const ImGuiStyle& style = ImGui::GetStyle();
        const float avail_w = std::max(w, 1.0f);
        auto checkbox_w = [&](const char* label) {
            return ImGui::GetFrameHeight() + style.ItemInnerSpacing.x + ImGui::CalcTextSize(label).x;
        };
        auto button_w = [&](const char* label) { return ImGui::CalcTextSize(label).x + style.FramePadding.x * 2.0f; };
        const float count_w = ImGui::CalcTextSize(count_buf).x;
        float row_used = 0.0f;
        bool row_has_item = false;
        auto place = [&](float item_w) {
            if (row_has_item) {
                if (row_used + style.ItemSpacing.x + item_w > avail_w + 0.5f) {
                    row_used = 0.0f;
                    row_has_item = false;
                } else {
                    ImGui::SameLine();
                    row_used += style.ItemSpacing.x;
                }
            }
            row_used += item_w;
            row_has_item = true;
        };

        std::function<bool(std::string&)> export_cb;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            export_cb = m_exportCallback;
        }

        push_ui_font();
        ImGui::PushID(this);
        place(checkbox_w("Auto-scroll"));
        ImGui::Checkbox("Auto-scroll", &auto_scroll);
        place(checkbox_w("Timestamps"));
        ImGui::Checkbox("Timestamps", &show_timestamps);
        place(checkbox_w("Wrap"));
        ImGui::Checkbox("Wrap", &wrap);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Wrap long log lines (turns off horizontal scrolling)");
        place(button_w("Copy all"));
        if (ImGui::Button("Copy all")) {
            const std::string text = all_text();
            ImGui::SetClipboardText(text.c_str());
        }
        place(button_w("Clear"));
        if (ImGui::Button("Clear")) clear();
        if (export_cb) {
            place(button_w("Export"));
            if (ImGui::Button("Export")) {
                std::string path;
                if (export_cb(path)) {
                    if (export_to_file(path)) info("Log exported: %s (%zu lines)", path.c_str(), line_count());
                    else error("Log export failed: %s", path.c_str());
                }
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Export all log lines to a UTF-8 text file");
        }
        place(std::min(count_w, avail_w));
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextDisabled("%s", count_buf);
        ImGui::PopTextWrapPos();
        ImGui::PopID();
        pop_font();
    }
    remaining = h - (ImGui::GetCursorPosY() - y0);
    if (remaining < 1.0f) return; // panel too short for the list; don't overflow the host child
    draw_list(id, ImVec2(w, remaining));
}

void LogView::draw_list(const char* id, ImVec2 size) {
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    float w = size.x > 0.0f ? size.x : avail.x;
    float h = size.y > 0.0f ? size.y : avail.y;
    if (w < 1.0f) w = 1.0f;
    if (h < 1.0f) h = 1.0f;

    ImGui::PushFont(fonts().mono ? fonts().mono : fonts().ui);
    ImFont* font = ImGui::GetFont();
    const float font_size = ImGui::GetFontSize();
    const float lh = ImGui::GetTextLineHeight() + 3.0f;

    sync_view(); // short lock; only new/evicted entries are copied into the UI snapshot

    const bool use_wrap = wrap;
    const std::size_t entry_count = m_view.size();
    const float pad_x = 4.0f;
    const float pad_y = 2.0f;
    const float sb = ImGui::GetStyle().ScrollbarSize;

    float content_w = 0.0f;
    float content_h = 0.0f;
    std::size_t wrap_total = 0;
    if (use_wrap) {
        // Reserve the vertical scrollbar width up front so the wrap width does not depend on
        // whether a scrollbar ends up being shown.  No horizontal scrollbar while wrapping.
        const float wrap_w = std::max(40.0f, w - sb - pad_x * 2.0f - 1.0f);
        ensure_wrap_layout(wrap_w, font, font_size);
        wrap_total = m_wrap_rows.size() - m_wrap_head;
        content_w = 0.0f; // auto: window-width content, horizontal scrolling disabled
        content_h = static_cast<float>(wrap_total) * lh + 2.0f;
    } else {
        if (m_wrap_valid) invalidate_wrap(); // wrap toggled off: free layout bookkeeping
        const float est_char_w = ImGui::GetFontSize() * 0.70f;
        content_w = std::max(1.0f, std::ceil(static_cast<float>(m_view_max_line_bytes) * est_char_w + 24.0f));
        content_h = static_cast<float>(entry_count) * lh + 2.0f;
    }

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(pad_x, pad_y));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, hex_vec4(0x1a1a1a));
    ImGui::SetNextWindowContentSize(ImVec2(content_w, content_h));
    const ImGuiWindowFlags child_flags = use_wrap ? ImGuiWindowFlags_None : ImGuiWindowFlags_HorizontalScrollbar;
    // BeginChild() returns false when the child is clipped/hidden, but EndChild() must still be
    // called in that case: skipping it desynchronises ImGui's window stack and makes the enclosing
    // ImWindow/End() fail with "Must call EndChild() and not End()!".
    const bool open = ImGui::BeginChild(id, ImVec2(w, h), ImGuiChildFlags_None, child_flags);
    if (open) {
        if (use_wrap && ImGui::GetScrollX() != 0.0f) ImGui::SetScrollX(0.0f); // never keep stale x scroll after wrap on
        if (auto_scroll) {
            // Pin to the exact scroll maximum computed by ImGui for this frame's content height
            // (it already accounts for window padding and any horizontal scrollbar).  The target
            // is applied on the next Begin(), so it stays pinned across resizes/re-wraps.
            const float max_scroll_y = ImGui::GetScrollMaxY();
            // user scrolled up with the wheel while pinned to the bottom -> unpin
            if (ImGui::IsWindowHovered() && ImGui::GetIO().MouseWheel > 0.0f &&
                ImGui::GetScrollY() < max_scroll_y - lh * 1.5f) {
                auto_scroll = false;
            } else {
                ImGui::SetScrollY(max_scroll_y);
            }
        }
        if (entry_count == 0 || (use_wrap && wrap_total == 0)) {
            ImGui::TextDisabled("No log entries");
        } else if (use_wrap) {
            const int total = static_cast<int>(std::min<std::size_t>(wrap_total, 0x7fffffff));
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const ImVec2 origin = ImGui::GetCursorScreenPos();
            ImGuiListClipper clipper;
            clipper.Begin(total, lh);
            while (clipper.Step()) {
                for (int r = clipper.DisplayStart; r < clipper.DisplayEnd; ++r) {
                    const WrapRow& row = m_wrap_rows[m_wrap_head + static_cast<std::size_t>(r)];
                    const ImVec2 pos(origin.x, origin.y + static_cast<float>(r) * lh);
                    if (row.note != 0) {
                        if (row.begin < m_wrap_notes.size()) {
                            const std::string& note = m_wrap_notes[row.begin];
                            dl->AddText(pos, palette::log_debug, note.c_str(), note.c_str() + note.size());
                        }
                    } else {
                        const std::uint32_t vi = row.entry - m_wrap_base; // epoch -> current view index
                        if (vi < m_view.size()) {
                            const ViewLine& vl = m_view[vi];
                            const std::size_t len = vl.line.size();
                            const std::size_t b = std::min<std::size_t>(row.begin, len);
                            const std::size_t e = std::min<std::size_t>(row.end, len);
                            if (e > b) dl->AddText(pos, level_color(vl.level), vl.line.data() + b, vl.line.data() + e);
                        }
                    }
                    ImGui::Dummy(ImVec2(1.0f, lh)); // keeps cursor/content height in sync with rows
                }
            }
            clipper.End();
        } else {
            ImGuiListClipper clipper;
            clipper.Begin(static_cast<int>(entry_count), lh);
            while (clipper.Step()) {
                for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                    const ViewLine& vl = m_view[static_cast<std::size_t>(i)];
                    ImGui::PushStyleColor(ImGuiCol_Text, level_color(vl.level));
                    ImGui::TextUnformatted(vl.line.c_str());
                    ImGui::PopStyleColor();
                }
            }
            clipper.End();
        }
    }
    ImGui::EndChild(); // always paired with BeginChild(), even when it returned false
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    ImGui::PopFont();
}

LogView& app_log() {
    static LogView instance(30000);
    return instance;
}

} // namespace dntui
