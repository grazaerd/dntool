// log_view.hpp - thread-safe ring-buffer log panel (dark, virtualized, toolbar).
//
// Mirrors the LogCapture/LogWindow: 30,000-line ring buffer, Refresh (implicit auto-scroll),
// Copy/Export, Clear.  add()/addf() may be called from any thread; draw() only from the UI thread.
//
// Long lines are wrapped across visual rows by default (wrap = true) instead of forcing a
// horizontal scrollbar.  The wrap layout is an incremental UI-thread cache built from a
// snapshot of the ring buffer, so only the visible visual rows are drawn each frame.
//
//     dntui::app_log().info("loaded %s (%zu files)", path, count);
//     ...
//     m_log_view.draw("##logs");   // inside an ImwWindow::OnGui()
#pragma once

#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "theme.hpp"
#include "ui_imgui.hpp"

namespace dntui {

enum class LogLevel { Debug, Info, Warn, Error };

class LogView {
public:
    explicit LogView(std::size_t capacity = 30000);

    // Thread-safe appenders.  Multi-line strings are split into one entry per line.
    void add(LogLevel level, std::string_view text);
    void addf(LogLevel level, const char* fmt, ...);
    void debug(const char* fmt, ...);
    void info(const char* fmt, ...);
    void warn(const char* fmt, ...);
    void error(const char* fmt, ...);

    void clear();
    std::size_t line_count() const;
    std::size_t dropped() const;              // entries evicted because the buffer was full
    std::vector<std::string> snapshot() const; // formatted lines (timestamp + level + text)
    std::string all_text() const;
    bool export_to_file(const std::string& utf8_path) const; // UTF-8 text, '\n' line endings

    // Optional Export button callback (UI thread only).  The callback shows a save dialog and
    // fills `out_path` (UTF-8); returning true confirms the export.  With no callback installed
    // the Export button is hidden (no dialog is shown by LogView itself, so this header has no
    // dependency on file_dialog.cpp).  On success/failure a status line is appended to the log.
    void set_export_callback(std::function<bool(std::string& out_path)> cb);

    // Optional automatic file sink (any thread may configure/clear it; UI thread recommended).
    // set_file_sink() creates missing parent directories and opens the UTF-8 path in append
    // binary mode; returns false (leaving the current sink unchanged) if the file cannot be
    // opened.  Each add()/add_v() writes "[HH:MM:SS.mmm] [LEVEL] text\n" (always with timestamp
    // and level, regardless of show_timestamps) and flushes it under the ring-buffer mutex.
    // The sink never calls add() (no re-entrancy).  file_sink_path() is a UI-thread query.
    bool set_file_sink(const std::string& utf8_path);
    void clear_file_sink();
    const std::string& file_sink_path() const;

    // UI thread only.  Toolbar (Auto-scroll / Timestamps / Wrap / Copy all / Export / Clear / counts) +
    // virtualized list.  draw_list() draws only the list (inside your own child).
    void draw(const char* id, ImVec2 size = ImVec2(0.0f, 0.0f), bool show_toolbar = true);
    void draw_list(const char* id, ImVec2 size = ImVec2(0.0f, 0.0f));

    // Number of visual rows in the current wrap layout (entries when wrap is off) after draw().
    std::size_t visual_row_count() const;

    // Options (public fields; change any time).  The toolbar "Wrap" checkbox toggles `wrap`
    // in place, so it persists for the lifetime of the LogView (app_log() is process-wide).
    // To persist it across runs, the settings layer can simply save/load app_log().wrap.
    bool auto_scroll = true;
    bool show_timestamps = true;
    bool wrap = true;                         // wrap long lines (turns off horizontal scrolling)

private:
    struct Entry {
        LogLevel level = LogLevel::Info;
        std::string ts;   // "HH:MM:SS.mmm"
        std::string text;
        std::uint64_t seq = 0; // monotonic id, lets the UI snapshot pick up appends/evictions
    };

    // UI-thread render snapshot of one ring-buffer entry (formatted with the current header).
    struct ViewLine {
        std::uint64_t seq = 0;
        LogLevel level = LogLevel::Info;
        std::string line; // "[HH:MM:SS.mmm] [LEVEL] text"
    };

    // One visual row of the wrapped layout.  `entry` is an epoch index (current view index
    // + m_wrap_base); normal rows reference a byte range in ViewLine::line, note rows
    // (note != 0) reference m_wrap_notes[begin].
    struct WrapRow {
        std::uint32_t entry = 0;
        std::uint32_t begin = 0;
        std::uint32_t end = 0;
        std::uint32_t note = 0;
    };

    void add_v(LogLevel level, const char* fmt, std::va_list ap);
    void write_sink_locked(const Entry& e); // caller holds m_mutex; never calls add()
    static std::string format_entry(const Entry& e, bool with_ts, bool with_level);
    static ViewLine make_view_line(const Entry& e, bool with_ts);
    ImU32 level_color(LogLevel l) const;

    // UI-thread cache management (draw_list only).
    void sync_view();                                  // short lock: refresh m_view from m_entries
    void invalidate_wrap();
    void build_wrap_layout(float wrap_w, ImFont* font, float font_size);
    void append_wrap_entries(std::size_t first, std::size_t last, float wrap_w, ImFont* font, float font_size);
    void extend_wrap_layout();                         // incremental: evictions + appended entries
    void ensure_wrap_layout(float wrap_w, ImFont* font, float font_size);

    mutable std::mutex m_mutex;
    std::deque<Entry> m_entries;
    std::size_t m_capacity = 30000;
    std::size_t m_dropped = 0;
    std::size_t m_max_line_bytes = 0; // drives the horizontal scrollbar estimate (wrap off)
    std::uint64_t m_version = 0;
    std::uint64_t m_next_seq = 0;
    std::function<bool(std::string&)> m_exportCallback; // UI thread
    std::ofstream m_sink;          // guarded by m_mutex
    std::string m_sinkPath;        // guarded by m_mutex (query from UI thread)

    // ---- UI-thread state (never touched by appenders; not guarded by m_mutex) ----
    std::deque<ViewLine> m_view;
    std::uint64_t m_view_version = 0;
    bool m_view_valid = false;
    bool m_view_ts = true;
    std::size_t m_view_max_line_bytes = 0;
    std::size_t m_view_evicted = 0;   // pending changes not yet folded into the wrap layout
    std::size_t m_view_appended = 0;
    bool m_view_rebuilt = false;

    bool m_wrap_valid = false;
    bool m_wrap_limit_hit = false;
    bool m_wrap_ts = true;
    float m_wrap_width = 0.0f;
    float m_wrap_pending_width = 0.0f;
    double m_wrap_pending_since = -1.0;
    ImFont* m_wrap_font = nullptr;
    float m_wrap_font_size = 0.0f;
    std::vector<WrapRow> m_wrap_rows;
    std::size_t m_wrap_head = 0;          // first live row in m_wrap_rows (front evictions)
    std::uint32_t m_wrap_base = 0;        // epoch index of m_view[0]
    std::uint32_t m_wrap_entries = 0;     // covered view entries, starting at view index 0
    std::vector<std::string> m_wrap_notes;
};

// Process-wide default log panel (function-local static: safe to use from any thread).
LogView& app_log();

} // namespace dntui
