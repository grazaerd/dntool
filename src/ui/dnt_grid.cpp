// dnt_grid.cpp - virtualized ImDrawList grid widget (see dnt_grid.hpp).
#include "dnt_grid.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace dntui {

namespace {

inline void sanitize_cell(std::string& s) {
    for (char& ch : s) {
        if (ch == '\r' || ch == '\n' || ch == '\t') ch = ' ';
    }
}

// Column separator grab zone: header boundaries are hit within +/- 8 px (was 5), clamped to
// half of the adjacent column widths so narrow columns keep a clickable middle area.
constexpr float kSeparatorHitHalf = 8.0f;
// Header bottom-edge grab zone for dragging the row height.
constexpr float kRowHeightHit = 5.0f;

inline float badge_width(const GridColumn& c) {
    return std::max(16.0f, ImGui::CalcTextSize(c.badge.c_str()).x + 8.0f);
}

inline ImU32 lighten(ImU32 color, float mul) {
    ImVec4 v = ImGui::ColorConvertU32ToFloat4(color);
    v.x = std::min(1.0f, v.x * mul);
    v.y = std::min(1.0f, v.y * mul);
    v.z = std::min(1.0f, v.z * mul);
    return ImGui::ColorConvertFloat4ToU32(v);
}

const char* ellipsis_text() { return fonts().custom ? "\xE2\x80\xA6" : ".."; }

// Draws text clipped to max_w; when too wide, cuts at a code-point boundary and appends an ellipsis.
// `bounds` is reusable scratch storage.  *truncated reports whether the text did not fit.
void draw_text_ellipsis(ImDrawList* dl, ImVec2 pos, const char* text, std::size_t len, float max_w, ImU32 color,
                        bool& truncated, std::vector<std::uint32_t>& bounds) {
    truncated = false;
    if (len == 0 || max_w <= 0.0f) return;
    const float full_w = ImGui::CalcTextSize(text, text + len).x;
    if (full_w <= max_w) {
        dl->AddText(pos, color, text, text + len);
        return;
    }
    truncated = true;
    const char* ell = ellipsis_text();
    const std::size_t ell_len = (ell[0] == '\xE2') ? 3u : 2u;
    const float ell_w = ImGui::CalcTextSize(ell, ell + ell_len).x;
    const float avail = std::max(0.0f, max_w - ell_w);

    bounds.clear();
    bounds.push_back(0);
    for (std::size_t i = 0; i < len;) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        const std::size_t cl = (c < 0x80) ? 1 : ((c & 0xE0) == 0xC0) ? 2 : ((c & 0xF0) == 0xE0) ? 3 : ((c & 0xF8) == 0xF0) ? 4 : 1;
        i = std::min(len, i + cl);
        bounds.push_back(static_cast<std::uint32_t>(i));
    }
    std::size_t lo = 0, hi = bounds.size() - 1, best = 0;
    while (lo <= hi) {
        const std::size_t mid = (lo + hi) / 2;
        const float w = ImGui::CalcTextSize(text, text + bounds[mid]).x;
        if (w <= avail) {
            best = mid;
            lo = mid + 1;
        } else {
            if (mid == 0) break;
            hi = mid - 1;
        }
    }
    const std::size_t cut = bounds[best];
    float cut_w = 0.0f;
    if (cut > 0) {
        dl->AddText(pos, color, text, text + cut);
        cut_w = ImGui::CalcTextSize(text, text + cut).x;
    }
    dl->AddText(ImVec2(pos.x + cut_w, pos.y), color, ell, ell + ell_len);
}

struct FontPush {
    FontPush() { push_mono_font(); }
    ~FontPush() { pop_font(); }
    FontPush(const FontPush&) = delete;
    FontPush& operator=(const FontPush&) = delete;
};

} // namespace

DntGrid::DntGrid() = default;

// ---------------------------------------------------------------------------
// Model
// ---------------------------------------------------------------------------
float DntGrid::total_width() const {
    float w = 0.0f;
    for (const GridColumn& c : m_columns) w += col_width(c);
    return w;
}

int DntGrid::column_at_content_x(float cx) const {
    float x = 0.0f;
    for (int i = 0; i < static_cast<int>(m_columns.size()); ++i) {
        const float cw = col_width(m_columns[static_cast<std::size_t>(i)]);
        if (cx >= x && cx < x + cw) return i;
        x += cw;
    }
    return -1;
}

GridColumn* DntGrid::column(int grid_col) {
    if (grid_col < 0 || grid_col >= static_cast<int>(m_columns.size())) return nullptr;
    return &m_columns[static_cast<std::size_t>(grid_col)];
}

const GridColumn* DntGrid::column(int grid_col) const {
    if (grid_col < 0 || grid_col >= static_cast<int>(m_columns.size())) return nullptr;
    return &m_columns[static_cast<std::size_t>(grid_col)];
}

int DntGrid::find_column_by_data_col(int data_col) const {
    for (int i = 0; i < static_cast<int>(m_columns.size()); ++i) {
        if (m_columns[static_cast<std::size_t>(i)].data_col == data_col) return i;
    }
    return -1;
}

GridColumn* DntGrid::column_by_data_col(int data_col) {
    const int i = find_column_by_data_col(data_col);
    return i >= 0 ? &m_columns[static_cast<std::size_t>(i)] : nullptr;
}

void DntGrid::set_columns(std::vector<GridColumn> cols) {
    m_columns = std::move(cols);
    for (GridColumn& c : m_columns) {
        if (c.min_width < 20.0f) c.min_width = 20.0f;
        if (c.width <= 0.0f) c.width = std::max(c.min_width, c.pref_width > 0.0f ? c.pref_width : 96.0f);
        if (c.width < c.min_width) c.width = c.min_width;
    }
    if (m_sel_col < 0 || m_sel_col >= static_cast<int>(m_columns.size())) {
        m_sel_col = -1;
        m_sel_row = -1;
    }
    m_drag = Drag::None;
    m_drag_col = -1;
    m_hover_row = m_hover_col = -1;
    m_tip_row = m_tip_col = -1;
    m_pending_scroll_x_reset = true;
    if (auto_fit_all_enabled) auto_fit_all();
}

void DntGrid::set_badge(int data_col, std::string text, ImU32 color) {
    if (GridColumn* c = column_by_data_col(data_col)) {
        c->badge = std::move(text);
        c->badge_color = color;
    }
    refresh();
}

void DntGrid::set_rows(int total_data_rows, std::vector<int> row_map) {
    if (total_data_rows < 0) total_data_rows = 0;
    m_row_map = std::move(row_map);
    m_row_count = m_row_map.empty() ? total_data_rows : static_cast<int>(m_row_map.size());
    m_sel_row = m_sel_col = -1;
    m_hover_row = m_hover_col = -1;
    m_tip_row = m_tip_col = -1;
    m_drag = Drag::None;
    m_drag_col = -1;
    m_scroll_row = 0;
    m_scroll_center = false;
    m_pending_scroll = true;
    m_pending_scroll_x_reset = true;
    if (auto_fit_all_enabled) auto_fit_all();
}

void DntGrid::clear() {
    m_columns.clear();
    m_row_map.clear();
    m_row_count = 0;
    m_sel_row = m_sel_col = -1;
    m_hover_row = m_hover_col = -1;
    m_tip_row = m_tip_col = -1;
    m_drag = Drag::None;
    m_drag_col = -1;
    m_sort_col = -1;
    m_pending_scroll = false;
    m_pending_scroll_x_reset = true;
}

void DntGrid::refresh() {
    m_tip_row = m_tip_col = -1;
    if (auto_fit_all_enabled) auto_fit_all();
}

void DntGrid::set_sort_indicator(int grid_col, bool ascending) {
    if (grid_col < 0 || grid_col >= static_cast<int>(m_columns.size())) {
        m_sort_col = -1;
        return;
    }
    m_sort_col = grid_col;
    m_sort_asc = ascending;
}

// ---------------------------------------------------------------------------
// Selection
// ---------------------------------------------------------------------------
void DntGrid::set_selection(int view_row, int grid_col, bool notify) {
    if (view_row < 0 || view_row >= m_row_count || grid_col < 0 || grid_col >= static_cast<int>(m_columns.size())) {
        clear_selection();
        return;
    }
    if (view_row == m_sel_row && grid_col == m_sel_col) return;
    m_sel_row = view_row;
    m_sel_col = grid_col;
    if (notify && m_cb.on_selection_changed) m_cb.on_selection_changed(view_row, grid_col);
}

void DntGrid::select_cell(int view_row, int grid_col) {
    if (view_row < 0 || view_row >= m_row_count || grid_col < 0 || grid_col >= static_cast<int>(m_columns.size())) {
        clear_selection();
        return;
    }
    set_selection(view_row, grid_col, true);
}

void DntGrid::clear_selection() {
    if (m_sel_row < 0 && m_sel_col < 0) return;
    m_sel_row = m_sel_col = -1;
    if (m_cb.on_selection_changed) m_cb.on_selection_changed(-1, -1);
}

std::string DntGrid::cell_text_for(int view_row, const GridColumn& col) const {
    if (col.data_col < 0) {
        if (!m_cb.row_id) return {};
        return std::to_string(m_cb.row_id(view_row));
    }
    if (!m_cb.cell_text) return {};
    return m_cb.cell_text(view_row, col.data_col);
}

std::string DntGrid::selected_cell_text() const {
    if (m_sel_row < 0 || m_sel_row >= m_row_count || m_sel_col < 0 || m_sel_col >= static_cast<int>(m_columns.size())) {
        return {};
    }
    return cell_text_for(m_sel_row, m_columns[static_cast<std::size_t>(m_sel_col)]);
}

bool DntGrid::copy_selected_cell() {
    if (m_sel_row < 0 || m_sel_row >= m_row_count || m_sel_col < 0 || m_sel_col >= static_cast<int>(m_columns.size())) {
        return false;
    }
    const std::string text = selected_cell_text();
    ImGui::SetClipboardText(text.c_str());
    return true;
}

void DntGrid::scroll_to_row(int view_row, bool center) {
    m_scroll_row = std::clamp(view_row, 0, std::max(0, m_row_count - 1));
    m_scroll_center = center;
    m_pending_scroll = true;
}

// ---------------------------------------------------------------------------
// Sizing / auto-fit
// ---------------------------------------------------------------------------
void DntGrid::set_row_height(float h) {
    m_row_height = std::clamp(h, kMinRowHeight, kMaxRowHeight);
}

int DntGrid::sample_row(int k, int samples) const {
    if (samples >= m_row_count) return k;
    if (samples <= 1) return 0;
    return static_cast<int>(static_cast<double>(k) * static_cast<double>(m_row_count - 1) /
                                static_cast<double>(samples - 1) +
                            0.5);
}

// NOTE: uses ImGui::CalcTextSize -> must be called while a frame is active (inside OnGui/draw).
void DntGrid::fit_column(int grid_col, int samples) {
    if (grid_col < 0 || grid_col >= static_cast<int>(m_columns.size())) return;
    GridColumn& c = m_columns[static_cast<std::size_t>(grid_col)];
    float header_w = 6.0f + ImGui::CalcTextSize(c.title.c_str()).x + 8.0f;
    if (!c.badge.empty()) header_w += badge_width(c) + 5.0f;
    if (m_sort_col == grid_col) header_w += 12.0f;
    float w = std::max(header_w, std::max(c.min_width, 24.0f));
    if (c.data_col < 0) w = std::max(w, c.pref_width); // id column never shrinks below its preferred width
    if (samples > 0) {
        for (int k = 0; k < samples; ++k) {
            const int vr = sample_row(k, samples);
            std::string s = cell_text_for(vr, c);
            if (s.empty()) continue;
            sanitize_cell(s);
            const float tw = ImGui::CalcTextSize(s.c_str(), s.c_str() + s.size()).x + 12.0f;
            if (tw > w) {
                w = tw;
                if (w >= max_auto_width) {
                    w = max_auto_width;
                    break;
                }
            }
        }
    }
    c.width = std::max(c.min_width, std::min(std::ceil(w), max_auto_width));
    c.auto_fitted = true;
}

void DntGrid::auto_fit_all() {
    const int samples = m_row_count <= 0 ? 0 : std::min(96, m_row_count);
    for (int ci = 0; ci < static_cast<int>(m_columns.size()); ++ci) fit_column(ci, samples);
}

void DntGrid::auto_fit_column(int grid_col, int max_samples) {
    if (grid_col < 0 || grid_col >= static_cast<int>(m_columns.size())) return;
    const int samples = m_row_count <= 0 ? 0 : std::min(std::max(1, max_samples), m_row_count);
    fit_column(grid_col, samples);
}

// ---------------------------------------------------------------------------
// Draw
// ---------------------------------------------------------------------------
void DntGrid::draw(const char* id, ImVec2 size) {
    FontPush font; // cells/headers use the mono font (Consolas + merged Malgun Hangul)

    const ImVec2 avail = ImGui::GetContentRegionAvail();
    float w = size.x > 0.0f ? size.x : avail.x;
    float h = size.y > 0.0f ? size.y : avail.y;
    if (w < 24.0f) w = 24.0f;
    if (h < 24.0f) h = 24.0f;

    const float sb = ImGui::GetStyle().ScrollbarSize;
    const int n_rows = m_row_count;
    const int n_cols = static_cast<int>(m_columns.size());
    const float total_w = total_width();
    const float content_w = std::max(1.0f, std::ceil(total_w));

    // ----- scrollbar fixpoint: content height reserves room for the horizontal scrollbar -----
    bool need_v = false, need_h = false;
    float content_h = 0.0f;
    const float rows_h = kHeaderHeight + static_cast<float>(n_rows) * m_row_height;
    for (int it = 0; it < 4; ++it) {
        const bool nh = content_w > (w - (need_v ? sb : 0.0f));
        const float ch = rows_h + (nh ? sb : 0.0f);
        const bool nv = ch > h;
        content_h = ch;
        if (nh == need_h && nv == need_v) break;
        need_h = nh;
        need_v = nv;
    }
    const float vis_w = std::max(1.0f, w - (need_v ? sb : 0.0f));
    const float vis_h = std::max(1.0f, h - (need_h ? sb : 0.0f));
    const float body_h = std::max(0.0f, vis_h - kHeaderHeight);

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, hex_vec4(0x1c1c1c)); // palette::bg
    ImGui::SetNextWindowContentSize(ImVec2(content_w, std::ceil(content_h)));
    const bool open = ImGui::BeginChild(id, ImVec2(w, h), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
    if (!open) {
        ImGui::EndChild();
        ImGui::PopStyleColor();
        ImGui::PopStyleVar();
        return;
    }

    const ImVec2 origin = ImGui::GetWindowPos();
    const float hdr_top = origin.y;
    const float hdr_bot = origin.y + kHeaderHeight;
    const float body_top = hdr_bot;
    const float body_bot = origin.y + vis_h;
    const float max_scroll_y = std::max(0.0f, static_cast<float>(n_rows) * m_row_height - body_h);

    // ----- apply pending scroll requests (visible next frame) -----
    if (m_pending_scroll) {
        m_pending_scroll = false;
        if (n_rows > 0) {
            const int row = std::clamp(m_scroll_row, 0, n_rows - 1);
            float y = static_cast<float>(row) * m_row_height;
            if (m_scroll_center) y -= (body_h - m_row_height) * 0.5f;
            ImGui::SetScrollY(std::clamp(y, 0.0f, max_scroll_y));
        } else {
            ImGui::SetScrollY(0.0f);
        }
    }
    if (m_pending_scroll_x_reset) {
        m_pending_scroll_x_reset = false;
        ImGui::SetScrollX(0.0f);
    }

    const float scroll_x = ImGui::GetScrollX();
    const float scroll_y = ImGui::GetScrollY();

    // ----- hit testing helpers -----
    // Returns the column whose RIGHT boundary is nearest to content_x within the grab zone.
    auto separator_at = [&](float content_x) -> int {
        float x = 0.0f;
        int best = -1;
        float best_dist = kSeparatorHitHalf;
        for (int ci = 0; ci < n_cols; ++ci) {
            const float cw = col_width(m_columns[static_cast<std::size_t>(ci)]);
            const float right = x + cw;
            x = right;
            if (right <= 0.0f) continue;
            const float sx = right - scroll_x; // screen x relative to the child origin
            if (sx < -2.0f || sx > vis_w + 2.0f) continue;
            float tol = std::min(kSeparatorHitHalf, cw * 0.5f);
            if (ci + 1 < n_cols) tol = std::min(tol, col_width(m_columns[static_cast<std::size_t>(ci + 1)]) * 0.5f);
            const float dist = std::fabs(content_x - right);
            if (dist <= tol && dist <= best_dist) {
                best_dist = dist;
                best = ci;
            }
        }
        return best;
    };
    auto row_at = [&](float local_y) -> int {
        if (local_y < kHeaderHeight || local_y >= vis_h) return -1;
        const int r = static_cast<int>(std::floor((local_y - kHeaderHeight + scroll_y) / m_row_height));
        return (r < 0 || r >= n_rows) ? -1 : r;
    };
    auto badge_hit = [&](int ci, float content_x) -> bool {
        if (ci < 0 || ci >= n_cols) return false;
        const GridColumn& c = m_columns[static_cast<std::size_t>(ci)];
        if (c.badge.empty()) return false;
        float x0 = 0.0f;
        for (int k = 0; k < ci; ++k) x0 += col_width(m_columns[static_cast<std::size_t>(k)]);
        const float rel = content_x - x0;
        return rel >= 4.0f && rel <= 6.0f + badge_width(c) + 2.0f;
    };

    // ----- hover / cursor -----
    ImGuiIO& io = ImGui::GetIO();
    const ImVec2 mp = io.MousePos;
    const float lx = mp.x - origin.x;
    const float ly = mp.y - origin.y;
    const float cx = lx + scroll_x; // mouse x in content space
    const bool hovered = ImGui::IsWindowHovered();
    const bool in_canvas = hovered && lx >= 0.0f && lx < vis_w && ly >= 0.0f && ly < vis_h;

    int hover_sep = -1, hover_hdr = -1, hover_badge = -1;
    bool hover_edge = false;
    m_hover_row = -1;
    m_hover_col = -1;
    if (in_canvas && m_drag == Drag::None) {
        if (ly < kHeaderHeight) {
            if (ly >= kHeaderHeight - kRowHeightHit) {
                hover_edge = true;
                ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
            } else {
                hover_sep = separator_at(cx);
                if (hover_sep >= 0) {
                    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
                } else {
                    const int ci = column_at_content_x(cx);
                    if (ci >= 0) {
                        hover_hdr = ci;
                        const GridColumn& c = m_columns[static_cast<std::size_t>(ci)];
                        if (badge_hit(ci, cx) && c.toggleable) {
                            hover_badge = ci;
                            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                        } else if ((c.data_col < 0 && m_cb.on_id_header_click) || (c.data_col >= 0 && m_cb.on_header_click)) {
                            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                        }
                    }
                }
            }
        } else {
            const int r = row_at(ly);
            const int ci = column_at_content_x(cx);
            if (r >= 0 && ci >= 0) {
                m_hover_row = r;
                m_hover_col = ci;
            }
        }
    }

    // ----- clicks -----
    if (in_canvas && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        ImGui::SetWindowFocus();
        const bool dbl = ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
        if (ly < kHeaderHeight) {
            if (hover_edge) {
                if (dbl) {
                    set_row_height(kDefaultRowHeight);
                } else {
                    m_drag = Drag::RowHeight;
                    m_drag_start_mouse = mp.y;
                    m_drag_start_value = m_row_height;
                }
            } else if (hover_sep >= 0) {
                if (dbl) {
                    auto_fit_column(hover_sep); // sampled (<= 256 rows) fast auto-fit of one column
                } else {
                    m_drag = Drag::ColWidth;
                    m_drag_col = hover_sep;
                    m_drag_start_mouse = mp.x;
                    m_drag_start_value = col_width(m_columns[static_cast<std::size_t>(hover_sep)]);
                }
            } else if (hover_hdr >= 0) {
                const GridColumn& c = m_columns[static_cast<std::size_t>(hover_hdr)];
                if (hover_badge >= 0) {
                    if (m_cb.on_badge_click) m_cb.on_badge_click(c.data_col); // e.g. toggle uistring text mode
                } else if (c.data_col < 0) {
                    if (m_cb.on_id_header_click) m_cb.on_id_header_click();
                    else if (m_cb.on_header_click) m_cb.on_header_click(hover_hdr, c.data_col);
                } else if (m_cb.on_header_click) {
                    m_cb.on_header_click(hover_hdr, c.data_col);
                }
            }
        } else {
            const int r = row_at(ly);
            const int ci = column_at_content_x(cx);
            if (r >= 0 && ci >= 0) {
                set_selection(r, ci, true);
                if (dbl && m_cb.on_cell_double_click) m_cb.on_cell_double_click(r, ci);
            }
        }
    }

    // ----- drag: column width / row height -----
    if (m_drag != Drag::None) {
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            m_drag = Drag::None;
            m_drag_col = -1;
        } else if (m_drag == Drag::ColWidth && m_drag_col >= 0 && m_drag_col < n_cols) {
            GridColumn& c = m_columns[static_cast<std::size_t>(m_drag_col)];
            c.width = std::max(std::max(20.0f, c.min_width), m_drag_start_value + (mp.x - m_drag_start_mouse));
            if (c.data_col >= 0) c.manual = true;
            c.auto_fitted = false;
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        } else if (m_drag == Drag::RowHeight) {
            set_row_height(m_drag_start_value + (mp.y - m_drag_start_mouse));
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
        }
    }

    // ----- keyboard: arrows / page / home / end / Ctrl+C -----
    if (ImGui::IsWindowFocused() && !io.WantTextInput && n_rows > 0 && n_cols > 0) {
        int r = m_sel_row < 0 ? 0 : m_sel_row;
        int c = (m_sel_col < 0 || m_sel_col >= n_cols) ? 0 : m_sel_col;
        bool moved = false;
        const bool ctrl = io.KeyCtrl;
        const int page = std::max(1, static_cast<int>(std::floor(body_h / m_row_height)) - 1);
        if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow, true)) { c = std::max(0, c - 1); moved = true; }
        else if (ImGui::IsKeyPressed(ImGuiKey_RightArrow, true)) { c = std::min(n_cols - 1, c + 1); moved = true; }
        else if (ImGui::IsKeyPressed(ImGuiKey_UpArrow, true)) { r = std::max(0, r - 1); moved = true; }
        else if (ImGui::IsKeyPressed(ImGuiKey_DownArrow, true)) { r = std::min(n_rows - 1, r + 1); moved = true; }
        else if (ImGui::IsKeyPressed(ImGuiKey_PageUp, true)) { r = std::max(0, r - page); moved = true; }
        else if (ImGui::IsKeyPressed(ImGuiKey_PageDown, true)) { r = std::min(n_rows - 1, r + page); moved = true; }
        else if (ImGui::IsKeyPressed(ImGuiKey_Home)) { if (ctrl) { c = 0; } else { r = 0; } moved = true; }
        else if (ImGui::IsKeyPressed(ImGuiKey_End)) { if (ctrl) { c = n_cols - 1; } else { r = n_rows - 1; } moved = true; }
        else if (ctrl && ImGui::IsKeyPressed(ImGuiKey_C)) { copy_selected_cell(); }
        if (moved) {
            set_selection(r, c, true);
            // keep the selected cell visible (rows: vertical scroll, columns: horizontal scroll)
            const float row_top = static_cast<float>(r) * m_row_height;
            const float row_bot = row_top + m_row_height;
            if (row_top < scroll_y) ImGui::SetScrollY(row_top);
            else if (row_bot > scroll_y + body_h) ImGui::SetScrollY(std::min(max_scroll_y, row_bot - body_h));
            float x0 = 0.0f;
            for (int k = 0; k < c; ++k) x0 += col_width(m_columns[static_cast<std::size_t>(k)]);
            const float x1 = x0 + col_width(m_columns[static_cast<std::size_t>(c)]);
            if (x0 < scroll_x) ImGui::SetScrollX(std::max(0.0f, x0));
            else if (x1 > scroll_x + vis_w) ImGui::SetScrollX(x1 - vis_w);
        }
    }

    // ----- tooltip text cache (full text of the hovered cell) -----
    if (m_hover_row != m_tip_row || m_hover_col != m_tip_col) {
        m_tip_row = m_hover_row;
        m_tip_col = m_hover_col;
        m_tip_since = ImGui::GetTime();
        m_tip_text.clear();
        if (m_tip_row >= 0 && m_tip_col >= 0 && m_tip_col < n_cols) {
            m_tip_text = cell_text_for(m_tip_row, m_columns[static_cast<std::size_t>(m_tip_col)]);
            sanitize_cell(m_tip_text);
            if (m_tip_text.size() > 2000) {
                std::size_t cut = 2000;
                while (cut > 0 && (static_cast<unsigned char>(m_tip_text[cut]) & 0xC0) == 0x80) --cut;
                m_tip_text.resize(cut);
                m_tip_text += ellipsis_text();
            }
        }
    }
    m_tip_truncated = false;

    // ======================= draw =======================
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float pad = 6.0f;
    const float text_h = ImGui::GetTextLineHeight();
    const ImU32 sep_color = palette::cell_sep;

    dl->AddRectFilled(ImVec2(origin.x, origin.y), ImVec2(origin.x + vis_w, origin.y + vis_h), palette::bg);

    // ----- header (fixed vertically, scrolls horizontally with the columns) -----
    dl->PushClipRect(ImVec2(origin.x, hdr_top), ImVec2(origin.x + vis_w, hdr_bot), true);
    dl->AddRectFilled(ImVec2(origin.x, hdr_top), ImVec2(origin.x + vis_w, hdr_bot), palette::header_bg);
    {
        float x = origin.x - scroll_x;
        for (int ci = 0; ci < n_cols; ++ci) {
            const GridColumn& c = m_columns[static_cast<std::size_t>(ci)];
            const float cw = col_width(c);
            const float x0 = x;
            const float x1 = x + cw;
            x = x1;
            if (x1 <= origin.x || x0 >= origin.x + vis_w) continue;
            const bool is_hover = (hover_hdr == ci && hover_sep < 0) || hover_sep == ci ||
                                  (m_drag == Drag::ColWidth && m_drag_col == ci);
            if (is_hover) dl->AddRectFilled(ImVec2(x0, hdr_top), ImVec2(x1, hdr_bot), palette::header_hover);

            float tx = x0 + 6.0f;
            if (!c.badge.empty()) {
                const float bw = badge_width(c);
                const float bh = 16.0f;
                const float bx = x0 + 6.0f;
                const float by = hdr_top + (kHeaderHeight - bh) * 0.5f;
                ImU32 bg = c.badge_color;
                if (hover_badge == ci) bg = lighten(bg, 1.30f);
                dl->AddRectFilled(ImVec2(bx, by), ImVec2(bx + bw, by + bh), bg, 3.0f);
                const ImVec2 bs = ImGui::CalcTextSize(c.badge.c_str());
                dl->AddText(ImVec2(bx + (bw - bs.x) * 0.5f, hdr_top + (kHeaderHeight - bs.y) * 0.5f), palette::badge_text_fg,
                            c.badge.c_str());
                tx = bx + bw + 5.0f;
            }
            const bool sorted = (m_sort_col == ci);
            float avail_t = x1 - 6.0f - tx - (sorted ? 12.0f : 0.0f);
            if (avail_t > 4.0f) {
                bool trunc = false;
                draw_text_ellipsis(dl, ImVec2(tx, hdr_top + (kHeaderHeight - text_h) * 0.5f), c.title.data(),
                                   c.title.size(), avail_t, palette::header_text, trunc, m_bounds);
            }
            if (sorted) {
                const float ax = x1 - 13.0f;
                const float ay = hdr_top + kHeaderHeight * 0.5f;
                const ImU32 ac = hex_rgb(0xd0d0d0);
                if (m_sort_asc) dl->AddTriangleFilled(ImVec2(ax, ay + 3.5f), ImVec2(ax + 8.0f, ay + 3.5f), ImVec2(ax + 4.0f, ay - 3.5f), ac);
                else dl->AddTriangleFilled(ImVec2(ax, ay - 3.5f), ImVec2(ax + 8.0f, ay - 3.5f), ImVec2(ax + 4.0f, ay + 3.5f), ac);
            }
        }
        // Column separators, drawn in a second pass on top of all header fills/text so a
        // highlighted separator can never be covered by the neighbouring column.  Normal: crisp
        // 1 px line (palette::header_sep #4a4a4a).  Hovered / dragged: 2 px accent line.
        float sep_x = origin.x - scroll_x;
        for (int ci = 0; ci < n_cols; ++ci) {
            const float x1 = sep_x + col_width(m_columns[static_cast<std::size_t>(ci)]);
            sep_x = x1;
            if (x1 < origin.x || x1 - 1.0f > origin.x + vis_w) continue;
            const bool dragging = (m_drag == Drag::ColWidth && m_drag_col == ci);
            if (dragging || hover_sep == ci) {
                const ImU32 col = dragging ? palette::header_sep_active : palette::header_sep_hover;
                dl->AddRectFilled(ImVec2(x1 - 1.0f, hdr_top), ImVec2(x1 + 1.0f, hdr_bot), col);
            } else {
                dl->AddRectFilled(ImVec2(x1 - 1.0f, hdr_top), ImVec2(x1, hdr_bot), palette::header_sep);
            }
        }
    }
    dl->AddRectFilled(ImVec2(origin.x, hdr_bot - 1.0f), ImVec2(origin.x + vis_w, hdr_bot), palette::header_border);
    if (hover_edge || m_drag == Drag::RowHeight) {
        // Row-height drag affordance: highlight the header bottom edge while hovered/dragged.
        dl->AddRectFilled(ImVec2(origin.x, hdr_bot - 2.0f), ImVec2(origin.x + vis_w, hdr_bot), palette::header_sep_hover);
    }
    dl->PopClipRect();

    // ----- rows (only visible rows x visible columns) -----
    if (body_h > 0.0f) {
        dl->PushClipRect(ImVec2(origin.x, body_top), ImVec2(origin.x + vis_w, body_bot), true);
        if (n_rows > 0 && n_cols > 0) {
            const int first = std::max(0, static_cast<int>(std::floor(scroll_y / m_row_height)));
            const int last = std::min(n_rows - 1, static_cast<int>(std::floor((scroll_y + body_h - 0.001f) / m_row_height)));
            for (int r = first; r <= last; ++r) {
                const float rt = body_top + static_cast<float>(r) * m_row_height - scroll_y;
                const float rb = rt + m_row_height;
                const bool selected = (r == m_sel_row);
                const bool hover = (r == m_hover_row);
                const ImU32 row_bg = selected ? palette::selection
                                              : hover ? palette::row_hover
                                                      : (((r & 1) == 0) ? palette::row_even : palette::row_odd);
                dl->AddRectFilled(ImVec2(origin.x, rt), ImVec2(origin.x + vis_w, rb), row_bg);
                const ImU32 text_color = selected ? palette::text_selected : palette::text;
                float x = origin.x - scroll_x;
                for (int ci = 0; ci < n_cols; ++ci) {
                    const GridColumn& c = m_columns[static_cast<std::size_t>(ci)];
                    const float cw = col_width(c);
                    const float x0 = x;
                    const float x1 = x + cw;
                    x = x1;
                    if (x1 <= origin.x || x0 >= origin.x + vis_w) continue;
                    dl->AddLine(ImVec2(x1 - 0.5f, rt), ImVec2(x1 - 0.5f, rb), sep_color, 1.0f);

                    std::string text = cell_text_for(r, c);
                    if (!text.empty()) {
                        sanitize_cell(text);
                        const float avail_w = std::max(0.0f, cw - pad * 2.0f);
                        float tx = x0 + pad;
                        if (c.numeric) {
                            const float full = ImGui::CalcTextSize(text.c_str(), text.c_str() + text.size()).x;
                            tx = x1 - pad - std::min(full, avail_w);
                        }
                        bool trunc = false;
                        draw_text_ellipsis(dl, ImVec2(tx, rt + (m_row_height - text_h) * 0.5f), text.data(), text.size(),
                                           avail_w, text_color, trunc, m_bounds);
                        if (trunc && r == m_hover_row && ci == m_hover_col) m_tip_truncated = true;
                    }
                    if (selected && ci == m_sel_col) {
                        dl->AddRect(ImVec2(x0 + 0.5f, rt + 0.5f), ImVec2(x1 - 0.5f, rb - 0.5f),
                                    palette::selection_cell_border, 0.0f, 0, 1.0f);
                    }
                }
            }
        } else if (n_cols > 0) {
            const char* msg = "No rows";
            const ImVec2 ms = ImGui::CalcTextSize(msg);
            dl->AddText(ImVec2(origin.x + (vis_w - ms.x) * 0.5f, body_top + (body_h - ms.y) * 0.5f), palette::placeholder, msg);
        }
        dl->PopClipRect();
    }

    // ----- tooltips (truncated cell after ~0.55 s; header tooltip immediately) -----
    const double now = ImGui::GetTime();
    if (hover_hdr >= 0 && hover_sep < 0 && m_drag == Drag::None && !hover_edge) {
        const std::string& ht = m_columns[static_cast<std::size_t>(hover_hdr)].tooltip;
        if (!ht.empty()) {
            ImGui::BeginTooltip();
            ImGui::TextUnformatted(ht.c_str());
            ImGui::EndTooltip();
        }
    } else if (m_tip_truncated && m_tip_row == m_hover_row && m_tip_col == m_hover_col && m_drag == Drag::None &&
               !ImGui::IsMouseDown(ImGuiMouseButton_Left) && now - m_tip_since >= 0.55 && !m_tip_text.empty()) {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 44.0f);
        ImGui::TextUnformatted(m_tip_text.c_str());
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }

    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
}

} // namespace dntui
