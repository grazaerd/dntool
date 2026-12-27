// dnt_grid.hpp - high-performance virtualized 2D grid drawn with ImDrawList (no ImGui tables,
// no per-cell ImGui items/state).  Designed for DNT tables (e.g. 207k rows x 492 columns): each
// frame only visible rows x visible columns are drawn, hit-tested and measured.
//
// Look: AG-Grid-like dark theme matching the DNT viewer (dnt-viewer.css / DntGrid):
//   header #2e2e2e with type badge pills (t/#/f/b/l), zebra rows #1e1e1e/#242424, hover #2c3540,
//   selection #2b5c8f, cell separators #2a2a2a, text #e3e3e3, dark scrollbars.
//
// Features:
//   * real scrollbars: an ImGui child window with native vertical + horizontal scrollbars (wheel,
//     thumb drag, Shift not needed); header stays fixed, columns scroll horizontally with the rows.
//   * column resize by dragging the header separator; double-click separator = sampled auto-fit.
//   * row height drag on the header bottom edge (double-click resets to 26) + set_row_height().
//   * auto_fit_all() over sampled rows (<= 96 samples) and auto_fit_all_enabled ("Auto-fit all"
//     checkbox support flag: set_columns/set_rows/refresh re-run auto_fit_all()).
//   * badge pill in the header; clickable when toggleable -> on_badge_click(data_col) (text mode).
//   * id column (data_col < 0) header click -> on_id_header_click (sort); other headers ->
//     on_header_click(grid_col, data_col).  Optional sort indicator triangle via set_sort_indicator().
//   * keyboard: arrows / PageUp / PageDown / Home / End (Ctrl+Home/End = first/last column),
//     Ctrl+C copies the selected cell.
//   * mouse: click selects a cell (whole row highlight + cell outline), drag extends? (no - single
//     cell selection), double-click cell -> on_cell_double_click.
//   * tooltip after ~0.55 s hover for cells whose text is truncated.
//
// Wiring to DntTable (sketch):
//     m_grid.set_callbacks({
//         [this](int vr) { return m_table->row_id(m_grid.data_row(vr)); },
//         [this](int vr, int col) { return std::string(m_table->display_text(m_grid.data_row(vr), col)); },
//         [this](int vr, int gc) { update_details(vr, gc); },
//         [this](int col) { toggle_text_mode(col); },          // flip badge + m_grid.set_badge(...)
//         [this]() { toggle_sort_by_id(); },                    // then set sort indicator
//         [this](int gc, int dc) { sort_by_column(dc); },
//         nullptr });
//     m_grid.set_columns(cols);      // id column: data_col = -1, title "id"
//     m_grid.set_rows(rows, row_map);// row_map empty = identity (filtered view: view_row -> data row)
//
// All callbacks are invoked from draw() on the UI thread.  cell_text is only called for visible
// cells (plus samples during auto-fit), never for the whole table.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "theme.hpp"
#include "ui_imgui.hpp"

namespace dntui {

struct GridColumn {
    std::string title;
    int         data_col    = -1;                  // -1 = synthetic id column (cells show row_id)
    std::string badge;                             // "", "#", "t", "f", "b", "l", ... drawn as a pill
    ImU32       badge_color = palette::badge_gray; // pill background
    bool        toggleable  = false;               // badge click -> on_badge_click(data_col)
    bool        numeric     = false;               // right-align cell text
    float       pref_width  = 96.0f;               // initial width
    float       min_width   = 44.0f;               // lower bound for resize / auto-fit
    float       width       = 0.0f;                // current width (0 => pref_width is used)
    bool        manual      = false;               // set when the user dragged the separator
    bool        auto_fitted = false;               // width produced by auto-fit
    std::string tooltip;                           // optional header hover tooltip
};

struct GridCallbacks {
    std::function<std::uint32_t(int view_row)> row_id;                     // data_col < 0 (decimal cell text)
    std::function<std::string(int view_row, int data_col)> cell_text;      // data_col >= 0, UTF-8
    std::function<void(int view_row, int grid_col)> on_selection_changed;  // (-1,-1) when cleared
    std::function<void(int data_col)> on_badge_click;                      // toggleable badge clicked
    std::function<void()> on_id_header_click;                              // id column header clicked (sort)
    std::function<void(int grid_col, int data_col)> on_header_click;       // other headers clicked
    std::function<void(int view_row, int grid_col)> on_cell_double_click;  // optional
};

class DntGrid {
public:
    static constexpr float kDefaultRowHeight = 26.0f;
    static constexpr float kMinRowHeight     = 16.0f;
    static constexpr float kMaxRowHeight     = 64.0f;
    static constexpr float kHeaderHeight     = 30.0f;

    DntGrid();

    // ---- model wiring ----
    void set_callbacks(GridCallbacks cb) { m_cb = std::move(cb); }
    void set_columns(std::vector<GridColumn> cols);
    std::vector<GridColumn>& columns() { return m_columns; }
    const std::vector<GridColumn>& columns() const { return m_columns; }
    GridColumn* column(int grid_col);                                   // nullptr when out of range
    const GridColumn* column(int grid_col) const;
    GridColumn* column_by_data_col(int data_col);                       // nullptr when not found
    int  find_column_by_data_col(int data_col) const;                   // -1 when not found
    void set_badge(int data_col, std::string text, ImU32 color);        // update a header pill + refresh()

    // Sets the view rows.  row_map maps view_row -> data row (empty = identity 0..total_data_rows-1).
    // Resets selection and scroll position; runs auto_fit_all() when auto_fit_all_enabled.
    void set_rows(int total_data_rows, std::vector<int> row_map = {});
    void clear();                                                       // rows + columns + selection
    int  row_count() const { return m_row_count; }                      // view rows
    int  data_row(int view_row) const { return m_row_map.empty() ? view_row : m_row_map[static_cast<std::size_t>(view_row)]; }
    void refresh();                                                     // re-run auto-fit when enabled, resets tooltip

    // ---- selection ----
    int  selected_row() const { return m_sel_row; }
    int  selected_col() const { return m_sel_col; }
    void select_cell(int view_row, int grid_col);                       // clamps, notifies on_selection_changed
    void clear_selection();                                             // notifies (-1,-1) when something was selected
    std::string selected_cell_text() const;                             // "" when nothing selected
    bool copy_selected_cell();                                          // to clipboard; Ctrl+C does this
    void scroll_to_row(int view_row, bool center = false);              // applied on the next draw()

    // ---- sizing ----
    void  set_row_height(float h);                                      // clamped to [16, 64]
    float row_height() const { return m_row_height; }
    void  auto_fit_all();                                               // sampled <= 96 rows, every column
    void  auto_fit_column(int grid_col, int max_samples = 256);         // double-click on separator

    // ---- sort indicator (drawn as a small triangle in the header; purely visual) ----
    void set_sort_indicator(int grid_col, bool ascending);
    void clear_sort_indicator() { m_sort_col = -1; }

    // ---- drawing: fills `size`, or the remaining content region when an axis is <= 0 ----
    void draw(const char* id, ImVec2 size = ImVec2(0.0f, 0.0f));

    // ---- tuning ----
    bool  auto_fit_all_enabled = false; // "Auto-fit all" checkbox flag (see set_rows / set_columns / refresh)
    float max_auto_width = 640.0f;

private:
    enum class Drag { None, ColWidth, RowHeight };

    void  fit_column(int grid_col, int samples);
    int   sample_row(int k, int samples) const;
    std::string cell_text_for(int view_row, const GridColumn& col) const;
    void  set_selection(int view_row, int grid_col, bool notify);
    float col_width(const GridColumn& c) const { return c.width > 0.0f ? c.width : (c.pref_width > 0.0f ? c.pref_width : 96.0f); }
    float total_width() const;
    int   column_at_content_x(float cx) const;

    GridCallbacks m_cb;
    std::vector<GridColumn> m_columns;
    int   m_row_count = 0;
    std::vector<int> m_row_map;
    float m_row_height = kDefaultRowHeight;
    int   m_sel_row = -1;
    int   m_sel_col = -1;

    // per-frame hover state (not persisted across frames except for tooltip timing)
    int   m_hover_row = -1;
    int   m_hover_col = -1;

    // drag state
    Drag  m_drag = Drag::None;
    int   m_drag_col = -1;
    float m_drag_start_mouse = 0.0f;
    float m_drag_start_value = 0.0f;

    // scroll requests
    bool  m_pending_scroll = false;
    int   m_scroll_row = 0;
    bool  m_scroll_center = false;
    bool  m_pending_scroll_x_reset = false;

    // tooltip
    int   m_tip_row = -1;
    int   m_tip_col = -1;
    double m_tip_since = 0.0;
    bool  m_tip_truncated = false;
    std::string m_tip_text;

    // sort indicator
    int   m_sort_col = -1;
    bool  m_sort_asc = true;

    // scratch buffers (avoid per-frame allocations)
    std::vector<std::uint32_t> m_bounds;
    std::string m_scratch_text;
};

} // namespace dntui
