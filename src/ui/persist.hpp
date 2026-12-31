// persist.hpp - UI state persistence ("save where it left off") for DNTool.
//
// Self-contained JSON state file (no external JSON library):
//   %APPDATA%\dntool\state.json        (fallback: %LOCALAPPDATA%\dntool\state.json,
//                                       then <exe dir>\dntool\state.json)
//   override for tests/portable use:    environment variable DNTOOL_STATE_FILE
//
// What is stored (see PersistedState):
//   - ImWindow docking layout (layout_json, verbatim JSON produced by
//     ImwWindowManager::SaveLayoutToString)
//   - main window rectangle + maximized flag (clamped to a monitor work area on restore)
//   - recent directories for the Open dialogs (files.lastDirs)
//   - viewer + panel settings (Connect IDs, auto-fit all, row height, log wrap, mesh grid)
//
// "What was opened last session" (files.lastPaks / files.lastFile) is intentionally NOT
// persisted anymore. Old state.json files that still contain those keys load without error;
// the keys are ignored and the corresponding PersistedState fields stay empty.
//
// ImWindow-dependent helpers (capture_layout/apply_layout/capture_window_rect/
// apply_window_rect/capture_state/apply_state) are declared here with forward
// declarations only; persist.cpp includes the ImWindow headers. Define
// DNTUI_PERSIST_NO_IMWINDOW when compiling persist.cpp for a core-only test
// (JSON store + clamping) without linking ImWindow.
#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace ImWindow {
class ImwWindowManager;
class ImwPlatformWindow;
}

namespace dntui {

// Restored window sizes below these values are raised to them (clamped to the monitor work area).
inline constexpr int kMinWindowWidth = 480;
inline constexpr int kMinWindowHeight = 320;

// Row height is clamped into this range when loaded/saved (matches DntGrid::set_row_height [16, 64]).
inline constexpr float kMinRowHeight = 16.0f;
inline constexpr float kMaxRowHeight = 64.0f;

// Full persisted UI state. Default-constructed == first-run defaults (no layout, no window rect,
// no files, viewer defaults).
struct PersistedState {
    // ---- ImWindow docking layout ---------------------------------------------------------
    // Verbatim JSON from ImwWindowManager::SaveLayoutToString(false). Empty = no saved layout.
    std::string layout_json;

    // ---- main window rectangle (client rect in screen pixels; custom frame == window rect) --
    // win_x == win_y == win_w == win_h == 0 means "no saved rectangle".
    int win_x = 0;
    int win_y = 0;
    int win_w = 0;
    int win_h = 0;
    bool win_maximized = false;

    // ---- legacy "last session files" (NOT persisted anymore) -------------------------------
    // Kept for source compatibility (app.cpp may still assign them); serialize_state() does
    // not write them and parse_state() does not read them (old files.lastPaks / files.lastFile
    // keys are ignored), so loaded states always have these empty.
    std::vector<std::string> last_paks; // legacy: full PAK paths, in load order
    std::string last_file;              // legacy: last opened entry path inside the PAKs

    // ---- viewer / panel settings ----------------------------------------------------------
    bool connect_ids = true;  // DNT viewer: Connect IDs
    bool auto_fit_all = true; // DNT viewer: auto-fit all columns
    float row_height = 26.0f; // DNT grid row height in px
    bool log_wrap = true;     // Logs panel: word wrap
    bool mesh_grid = true;    // mesh viewer: grid overlay
    bool repack_multi_thread = false; // repack dialog: multi-threaded workers (default off)

    // ---- extensions -----------------------------------------------------------------------
    std::vector<std::string> last_dirs; // MRU directories for Open dialogs (UTF-8, newest first; written as files.lastDirs)
    int version = 1;                    // schema version (written as 1; newer versions are read best-effort)
};

struct WindowRect {
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;
};

struct WorkArea {
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;
};

// True when the state carries a main-window rectangle (win_w > 0 && win_h > 0).
inline bool has_window_rect(const PersistedState& st) { return st.win_w > 0 && st.win_h > 0; }

// ---- state file location & JSON store ------------------------------------------------------

// %APPDATA%\dntool\state.json (UTF-8), else %LOCALAPPDATA%\dntool\state.json, else
// <exe dir>\dntool\state.json. If DNTOOL_STATE_FILE is set (non-empty) it is used verbatim.
// Creates the parent directory when possible (best effort; save_state_file reports failures).
std::string state_file_path();

// Load from state_file_path().
//   - Returns true when a state file existed and parsed; `out` holds the loaded state.
//   - Returns false when the file does not exist: `out` is reset to defaults, `*error` is
//     cleared (not an error).
//   - Returns false on read/parse/type errors: `out` is reset to defaults, `*error` holds a
//     clear message (path + JSON line/column/byte offset or Win32 error).
// Missing fields keep their defaults; unknown fields are ignored; newer `version` values are
// read best-effort. Duplicate object keys: last one wins.
bool load_state(PersistedState& out, std::string* error = nullptr);

// Serialize `st` and atomically replace state_file_path() (temp file in the same directory,
// flushed, then MoveFileExW(MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)).
// Returns false and sets `*error` on failure (existing file is left untouched).
bool save_state(const PersistedState& st, std::string* error = nullptr);

// Explicit-path variants (UTF-8 path; parent directories are created on save).
bool load_state_file(const std::string& utf8_path, PersistedState& out, std::string* error = nullptr);
bool save_state_file(const std::string& utf8_path, const PersistedState& st, std::string* error = nullptr);

// Pure JSON helpers (no file I/O). serialize_state emits pretty-printed UTF-8 JSON ending in '\n';
// string bytes >= 0x20 (including UTF-8) are written raw, '"' '\\' and control chars are escaped.
// serialize_state never writes lastPaks/lastFile (only files.lastDirs is kept under "files").
// parse_state returns false + message on malformed JSON or wrong field types; missing fields
// keep defaults; legacy files.lastPaks / files.lastFile keys are ignored (fields stay empty);
// out is reset to defaults on entry. row_height is clamped to [kMinRowHeight, kMaxRowHeight].
std::string serialize_state(const PersistedState& st);
bool parse_state(const std::string& json, PersistedState& out, std::string* error = nullptr);

// ---- window rectangle clamping (pure + Win32) ------------------------------------------------

// Enumerates the current monitor work areas (rcWork) via EnumDisplayMonitors; falls back to
// SPI_GETWORKAREA. `*primary_index` receives the index of the primary monitor's work area.
std::vector<WorkArea> desktop_work_areas(std::size_t* primary_index = nullptr);

// Clamps `desired` so that the whole rectangle lies inside one monitor's work area:
//   - monitor chosen = the work area with the largest overlap with `desired`;
//     if none overlaps: the work area containing desired's top-left, else its centre,
//     else monitors[primary_index] (first monitor if primary_index is invalid/not a monitor);
//   - size is clamped to [min(kMinWindow*, area), area];
//   - position is clamped so the rectangle is fully inside that work area
//     (the title bar, drawn at the top of the custom frame, is therefore always visible).
// Empty/invalid monitor list: only the minimum size is enforced, position is kept.
WindowRect clamp_window_rect(const WindowRect& desired, const std::vector<WorkArea>& monitors,
                             std::size_t primary_index = 0);

// clamp_window_rect() against the current desktop work areas.
WindowRect clamp_window_rect_to_desktop(const WindowRect& desired);

// ---- ImWindow helpers (persist.cpp #ifndef DNTUI_PERSIST_NO_IMWINDOW) ------------------------

// Captures the main window rectangle. When the window is minimized returns false (state keeps
// the last known normal rectangle). When maximized only win_maximized is updated; win_x/y/w/h
// keep the last recorded non-maximized rectangle (ImWindow/EasyWindow expose no "restore bounds";
// autosave periodically while running so a normal rectangle is recorded before maximizing).
// Returns true when state was updated.
bool capture_window_rect(ImWindow::ImwPlatformWindow& window, PersistedState& st);

// Clamps st.win_x/y/w/h to the current monitor work areas, applies size/position, then applies
// st.win_maximized. Returns false when st has neither a rectangle nor win_maximized.
bool apply_window_rect(ImWindow::ImwPlatformWindow& window, const PersistedState& st);

// Saves the docking layout into st.layout_json via ImwWindowManager::SaveLayoutToString.
// Returns false (leaving st.layout_json untouched) when:
//   - there is no main platform window or its container is empty (ImwContainer::Save would
//     dereference NULL splits on an empty leaf container -> call only after the first
//     mgr.Run(false) has processed dock actions),
//   - a secondary platform window has an empty container,
//   - ClassNameFunctions are not installed (ImWindow cannot map windows to class names),
//   - SaveLayoutToString itself fails.
bool capture_layout(ImWindow::ImwWindowManager& mgr, PersistedState& st);

// Calls ImwWindowManager::LoadLayoutFromString(st.layout_json). Requires:
//   - mgr.GetMainPlatformWindow() != nullptr (after mgr.Init()),
//   - mgr.SetClassNameFunctions(...) installed, with m_pCanCreateWindowByClassName returning
//     true for every panel class stored in the layout and m_pCreateWindowByClassName creating
//     the panel (the old windows inside containers are deleted by ImWindow and replaced).
//   - apply BEFORE manually creating/docking the default panels and before the first Run
//     (no pending Dock actions). On failure nothing is modified -> caller builds default layout.
// Note: the layout JSON also carries the main/secondary platform window rectangles; apply
// apply_window_rect() AFTER apply_layout() to clamp the main rectangle.
bool apply_layout(ImWindow::ImwWindowManager& mgr, const PersistedState& st);

// Captures main window rect + layout in one call. Returns true when at least one part was
// captured. Each part is independent: if the window is minimized or the layout cannot be
// captured (e.g. before the first Run(false), after Destroy), the previous value in `st` is kept.
bool capture_state(ImWindow::ImwWindowManager& mgr, PersistedState& st);

// apply_layout() followed by apply_window_rect() (and clamping of layout bounds when `st` has no
// rectangle of its own). Returns true when at least one part was applied; `*layout_applied`
// (optional) is set to true only when the docking layout was restored - use it to decide whether
// the default panels still need to be created/docked:
//     bool layoutRestored = false;
//     dntui::apply_state(mgr, st, &layoutRestored);
//     if (!layoutRestored) { /* new FilesPanel/ViewerPanel/LogPanel + mgr.Dock... */ }
bool apply_state(ImWindow::ImwWindowManager& mgr, const PersistedState& st, bool* layout_applied = nullptr);

} // namespace dntui
