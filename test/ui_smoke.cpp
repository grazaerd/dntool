// ui_smoke.cpp - headless smoke/benchmark test for J:\dntool\src\ui components.
// Builds a real ImGui font atlas (Malgun + Consolas, Korean ranges) and runs NewFrame/Render
// with a dummy backend (no window, no renderer, no ImWindow linkage).
#include "imgui.h"

#include "ui/dnt_grid.hpp"
#include "ui/log_view.hpp"
#include "ui/platform_win32.hpp"
#include "ui/text_view.hpp"
#include "ui/theme.hpp"

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#  define NOMINMAX
#endif
#include <windows.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

// Link stubs for the ImWindow symbols referenced by install_fonts()/apply_window_manager_theme()/
// install_win32_clipboard_all(); the smoke test does not call them (no ImWindow linkage here).
#include "ImWindow/ImwWindowManager.h"
namespace ImWindow {
ImwPlatformWindow* ImwWindowManager::GetMainPlatformWindow() const { return nullptr; }
void ImwWindowManager::RegenFontTexture() {}
const ImwPlatformWindowVector& ImwWindowManager::GetSecondariesPlatformWindows() const {
    static ImwPlatformWindowVector v;
    return v;
}
ImwWindowManager::Config& ImwWindowManager::GetConfig() {
    static Config* c = static_cast<Config*>(::operator new(sizeof(Config)));
    return *c;
}
void ImwWindowManager::SetMainTitle(const char*) {}
ImwWindowManager* ImwWindowManager::GetInstance() { return nullptr; }
ImGuiContext* ImwPlatformWindow::GetContext() { return ImGui::GetCurrentContext(); }
} // namespace ImWindow

static int g_fail = 0;
#define CHECK(cond)                                                             \
    do {                                                                        \
        if (!(cond)) {                                                          \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);         \
            ++g_fail;                                                           \
        }                                                                       \
    } while (0)

static std::string g_clip;

static void dummy_set_clip(ImGuiContext*, const char* text) { g_clip = text ? text : ""; }
static const char* dummy_get_clip(ImGuiContext*) { return g_clip.c_str(); }

static double now_ms() {
    using namespace std::chrono;
    return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

static std::string cp949_encode(const std::wstring& w) {
    int n = ::WideCharToMultiByte(949, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string out((size_t)n, '\0');
    ::WideCharToMultiByte(949, 0, w.data(), (int)w.size(), out.data(), n, nullptr, nullptr);
    return out;
}

static std::string utf8_to_cp949_str(const std::string& utf8) {
    int wn = ::MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, nullptr, 0);
    std::wstring w((size_t)wn, L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, w.data(), wn);
    if (!w.empty() && w.back() == L'\0') w.pop_back();
    return cp949_encode(w);
}

static void test_text_document() {
    using namespace dntui;
    std::printf("== TextDocument ==\n");
    {
        TextDocument d;
        d.set_utf8("a\nb\r\nc\rd\n");
        CHECK(d.line_count() == 4);
        CHECK(d.line_utf8(0) == "a");
        CHECK(d.line_utf8(1) == "b");
        CHECK(d.line_utf8(2) == "c");
        CHECK(d.line_utf8(3) == "d");
        CHECK(d.encoding() == TextEncoding::Utf8);
    }
    {
        TextDocument d;
        d.set_utf8("\xEF\xBB\xBFhello");
        CHECK(d.line_count() == 1 && d.line_utf8(0) == "hello");
    }
    { // empty text
        TextDocument d;
        CHECK(d.empty() && d.line_count() == 0 && d.longest_line() == TextDocument::npos);
    }
    { // consecutive newlines -> empty lines
        TextDocument d;
        d.set_utf8("a\n\nb");
        CHECK(d.line_count() == 3);
        CHECK(d.line_utf8(1).empty());
        CHECK(d.line_utf8(2) == "b");
    }
    { // UTF-16LE BOM conversion
        std::wstring w = L"가\n나";
        std::string raw;
        raw.push_back((char)0xFF); raw.push_back((char)0xFE);
        raw.append((const char*)w.data(), w.size() * sizeof(wchar_t));
        TextDocument d;
        d.set_bytes_auto(raw);
        CHECK(d.encoding() == TextEncoding::Utf8);
        CHECK(d.line_count() == 2);
        CHECK(d.line_utf8(0) == "\xEA\xB0\x80"); // 가
        CHECK(d.line_utf8(1) == "\xEB\x82\x98"); // 나
    }
    { // CP949 auto fallback (invalid UTF-8)
        std::string cp = cp949_encode(L"한글\nABC");
        TextDocument d;
        d.set_bytes_auto(cp);
        CHECK(d.encoding() == TextEncoding::Cp949);
        CHECK(d.line_count() == 2);
        CHECK(d.display_line(0) == "한글");
        CHECK(d.line_utf8(0) == "한글");
        CHECK(d.find_line(0, "한글", false, false, true) == 0);
        CHECK(d.find_line(0, "abc", true, false, true) == 1);
        CHECK(d.find_line(0, "zzz", true, false, true) == TextDocument::npos);
        // backwards search from line 0 wraps to line 1
        CHECK(d.find_line(0, "ABC", false, true, true) == 1);
        CHECK(d.display_line(0).size() > 0);
    }
    { // raw CP949 bytes that are invalid UTF-8 (C7 D1 = '한')
        std::string raw("\xC7\xD1", 2);
        TextDocument d;
        d.set_bytes_auto(raw);
        CHECK(d.encoding() == TextEncoding::Cp949);
        CHECK(d.display_line(0) == "한");
    }
    { // display sanitization: tabs, controls, invalid bytes, long-line cap
        TextDocument d;
        std::string s = "a\tb";
        s.push_back('\x01');
        s += "c";
        s.push_back((char)0xFF);
        s += "d";
        s += "\n";
        s += std::string(5000, 'x');
        d.set_utf8(s);
        CHECK(d.line_count() == 2);
        CHECK(d.display_line(0) == "a    b c?d");
        std::string capped = d.display_line(1);
        CHECK(capped.find("bytes)") != std::string::npos);
        CHECK(capped.size() < 5000);
        CHECK(d.display_line(1, 10).rfind("xxxxxxxxxx", 0) == 0);
    }
    { // search directions and wrapping
        TextDocument d;
        d.set_utf8("zero\none\ntwo\none\nthree");
        CHECK(d.find_line(0, "one", false, false, false) == 1);
        CHECK(d.find_line(1, "one", false, false, false) == 1);
        CHECK(d.find_line(2, "one", false, false, true) == 3);
        CHECK(d.find_line(4, "one", false, false, true) == 1); // wrap
        CHECK(d.find_line(4, "one", false, true, true) == 3);
        CHECK(d.find_line(0, "one", false, true, true) == 3);  // wrap backwards
        CHECK(d.find_line(1, "one", false, true, false) == 1);
        CHECK(d.extract_lines(1, 3) == "one\ntwo\none");
    }
    { // file load + CP949 file
        const std::string path = "J:/Temp/opencode/dntool_ui_check/_tv_test_cp949.txt";
        std::string cp = cp949_encode(L"첫줄 item\n둘째줄 item\n셋째줄");
        FILE* f = std::fopen(path.c_str(), "wb");
        CHECK(f != nullptr);
        if (f) { std::fwrite(cp.data(), 1, cp.size(), f); std::fclose(f); }
        TextDocument d;
        std::string err;
        CHECK(d.load_file(path, &err));
        CHECK(d.encoding() == TextEncoding::Cp949);
        CHECK(d.line_count() == 3);
        CHECK(d.line_utf8(1) == "둘째줄 item");
        CHECK(d.find_line(0, "item", false, false, true) == 0);
        CHECK(d.find_line(1, "item", false, false, true) == 1);
        CHECK(!d.load_file("J:/Temp/opencode/dntool_ui_check/does_not_exist.txt", &err));
    }
}

struct GridStats {
    long long cell_calls = 0;
    long long badge_clicks = 0;
    long long id_header_clicks = 0;
    long long selection_events = 0;
    int last_sel_row = -1, last_sel_col = -1;
};

static void test_fonts() {
    using namespace dntui;
    std::printf("== Fonts ==\n");
    ImGuiIO& io = ImGui::GetIO();
    FontOptions opt;
    opt.ui_size = 15.0f;
    opt.mono_size = 15.0f;
    opt.korean = true;
    const double t0 = now_ms();
    Fonts f = add_fonts(io, opt);
    const double t1 = now_ms();
    const bool built = io.Fonts->Build();
    const double t2 = now_ms();
    CHECK(built);
    CHECK(f.custom && f.korean);
    CHECK(f.ui != nullptr && f.mono != nullptr);
    std::printf("  add_fonts %.1f ms, atlas Build %.1f ms, atlas %dx%d, fonts=%d, tex pixels=%p\n",
                t1 - t0, t2 - t1, io.Fonts->TexWidth, io.Fonts->TexHeight, io.Fonts->Fonts.Size,
                (void*)io.Fonts->TexPixelsAlpha8);
    CHECK(io.Fonts->TexWidth > 0 && io.Fonts->TexHeight > 0);
    if (f.ui) {
        CHECK(f.ui->FindGlyphNoFallback((ImWchar)0xAC00) != nullptr); // 가
        CHECK(f.ui->FindGlyphNoFallback((ImWchar)0xD55C) != nullptr); // 한
        CHECK(f.ui->FindGlyphNoFallback((ImWchar)'A') != nullptr);
        CHECK(f.ui->FindGlyphNoFallback((ImWchar)0x2026) != nullptr); // …
    }
    if (f.mono) {
        CHECK(f.mono->FindGlyphNoFallback((ImWchar)0xAC00) != nullptr); // merged Hangul
        CHECK(f.mono->FindGlyphNoFallback((ImWchar)'A') != nullptr);
        CHECK(f.mono->FindGlyphNoFallback((ImWchar)0x2026) != nullptr);
    }
    io.Fonts->SetTexID((ImTextureID)1);
    io.FontDefault = f.ui;
    CHECK(ui_font() == f.ui);
    CHECK(mono_font() == f.mono);
}

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    dntui::apply_theme();
    // dummy clipboard capture (so the real Windows clipboard is not touched)
    ImGuiPlatformIO& pio = ImGui::GetPlatformIO();
    pio.Platform_SetClipboardTextFn = &dummy_set_clip;
    pio.Platform_GetClipboardTextFn = &dummy_get_clip;

    test_text_document();
    test_fonts();

    io.DisplaySize = ImVec2(1600.0f, 900.0f);
    io.DeltaTime = 1.0f / 60.0f;

    // ---------------- grid setup: 207,000 rows x 492 data cols + id ----------------
    GridStats gs;
    dntui::DntGrid grid;
    {
        std::vector<dntui::GridColumn> cols;
        dntui::GridColumn id;
        id.title = "id"; id.data_col = -1; id.pref_width = 72.0f; id.numeric = true; id.min_width = 56.0f;
        cols.push_back(id);
        const char* badges[] = {"#", "f", "t", "b", "#"};
        const ImU32 bcols[] = {dntui::palette::badge_int, dntui::palette::badge_float, dntui::palette::badge_string,
                               dntui::palette::badge_bool, dntui::palette::badge_gray};
        for (int c = 0; c < 492; ++c) {
            dntui::GridColumn gc;
            char name[32];
            std::snprintf(name, sizeof(name), "col_%03d", c);
            gc.title = name;
            gc.data_col = c;
            gc.pref_width = 96.0f;
            gc.badge = badges[c % 5];
            gc.badge_color = bcols[c % 5];
            gc.toggleable = (c % 5 == 2);
            gc.numeric = (c % 3 == 0);
            cols.push_back(gc);
        }
        grid.set_columns(std::move(cols));
    }
    grid.set_callbacks(dntui::GridCallbacks{
        [&gs](int vr) -> std::uint32_t { return (std::uint32_t)(vr * 3 + 1000); },
        [&gs](int vr, int dc) -> std::string {
            ++gs.cell_calls;
            if (dc == 0) return "item_" + std::to_string(vr);
            if (dc == 2) return "아이템 설명 텍스트 " + std::to_string(vr) + " (uistring)";
            if (dc == 3) return "12345678901234567890123456789012345678901234567890_end";
            return std::to_string(vr * 17 + dc);
        },
        [&gs](int vr, int gc) { ++gs.selection_events; gs.last_sel_row = vr; gs.last_sel_col = gc; },
        [&gs](int dc) { ++gs.badge_clicks; (void)dc; },
        [&gs]() { ++gs.id_header_clicks; },
        [](int, int) {},
        nullptr,
    });
    grid.set_rows(207000);
    grid.set_sort_indicator(0, true);

    // ---------------- text view setup ----------------
    dntui::TextView view;
    {
        std::string big;
        big.reserve(10 * 1024 * 1024);
        for (int i = 0; i < 200000; ++i) {
            big += "line " + std::to_string(i) + ": 아이템 설명 ABC item " + std::to_string(i * 7) + " lorem ipsum dolor sit amet";
            if (i % 1000 == 999) big += std::string(180, 'W'); // long lines to exercise wrap
            big += '\n';
        }
        view.set_text(std::move(big));
        CHECK(view.doc.line_count() == 200000);
    }

    // ---------------- log view ----------------
    dntui::LogView log;
    log.info("UI smoke test started (ui_smoke.cpp)");
    for (int i = 0; i < 3000; ++i) {
        if (i % 100 == 0) log.warn("warning line %d: something \"odd\" happened", i);
        else log.debug("debug line %d", i);
    }
    log.error("error line: %s", "test error");

    std::printf("== setup done, starting frames ==\n");
    // ---------------- frame loop ----------------
    auto frame = [&](const char* tag, dntui::TextView* tv, dntui::DntGrid* g, dntui::LogView* lv, bool draw_tv, bool draw_grid,
                     bool draw_log, long long* cell_calls_out, double* ms_out) -> ImDrawData* {
        const double t0 = now_ms();
        gs.cell_calls = 0;
        ImGui::NewFrame();
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(1600.0f, 900.0f));
        ImGui::Begin("##root", nullptr,
                     ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                         ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
                         ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus);
        if (draw_grid && g) {
            ImGui::SetCursorPos(ImVec2(0.0f, 0.0f));
            g->draw("##grid", ImVec2(900.0f, 600.0f));
        }
        if (draw_tv && tv) {
            ImGui::SetCursorPos(ImVec2(0.0f, 610.0f));
            tv->draw("##tv", ImVec2(900.0f, 280.0f));
        }
        if (draw_log && lv) {
            ImGui::SetCursorPos(ImVec2(910.0f, 0.0f));
            lv->draw("##log", ImVec2(680.0f, 300.0f));
        }
        ImGui::PopStyleVar();
        ImGui::End();
        ImGui::Render();
        ImDrawData* dd = ImGui::GetDrawData();
        const double t1 = now_ms();
        if (cell_calls_out) *cell_calls_out = gs.cell_calls;
        if (ms_out) *ms_out = t1 - t0;
        (void)tag;
        return dd;
    };

    // ---- warm-up frame + bench steady frame ----
    ImDrawData* dd = nullptr;
    long long calls = 0;
    double ms = 0.0;
    for (int i = 0; i < 3; ++i) dd = frame("warm", &view, &grid, &log, true, true, true, &calls, &ms);
    CHECK(dd != nullptr && dd->Valid);
    CHECK(dd->TotalVtxCount > 0);
    std::printf("== First frames ==\n  steady cell_text calls=%lld, frame=%.3f ms, vtx=%d idx=%d\n", calls, ms,
                dd->TotalVtxCount, dd->TotalIdxCount);
    CHECK(calls > 0 && calls < 1500); // only visible rows x visible columns

    double sum_grid = 0.0, max_grid = 0.0, sum_tv = 0.0, sum_wrap = 0.0;
    const int kFrames = 40;
    for (int i = 0; i < kFrames; ++i) {
        dd = frame("grid", nullptr, &grid, nullptr, false, true, false, &calls, &ms);
        sum_grid += ms;
        if (ms > max_grid) max_grid = ms;
    }
    std::printf("== Grid 207k x 492 (900x600 viewport, %d frames) ==\n  avg %.3f ms, max %.3f ms, cell_text calls/frame=%lld\n",
                kFrames, sum_grid / kFrames, max_grid, calls);
    CHECK(calls < 1500);
    CHECK(sum_grid / kFrames < 8.0); // sanity: should be well under a millisecond on a normal machine

    for (int i = 0; i < 10; ++i) {
        dd = frame("tv", &view, nullptr, nullptr, true, false, false, nullptr, &ms);
        sum_tv += ms;
    }
    std::printf("== TextView 200k lines unwrapped ==\n  avg frame %.3f ms (incl. whole NewFrame/Render)\n", sum_tv / 10.0);

    // ---- grid interaction: click row 5, col 1 ----
    io.AddMousePosEvent(100.0f, 30.0f + 5.0f * 26.0f + 13.0f);
    frame("move", nullptr, &grid, nullptr, false, true, false, nullptr, nullptr);
    io.AddMouseButtonEvent(0, true);
    frame("down", nullptr, &grid, nullptr, false, true, false, nullptr, nullptr);
    io.AddMouseButtonEvent(0, false);
    frame("up", nullptr, &grid, nullptr, false, true, false, nullptr, nullptr);
    std::printf("  after click: sel=(%d,%d) events=%lld\n", grid.selected_row(), grid.selected_col(), gs.selection_events);
    CHECK(grid.selected_row() == 5);
    CHECK(grid.selected_col() == 1);
    CHECK(gs.selection_events == 1);
    CHECK(grid.selected_cell_text() == "item_5"); // grid col 1 == data col 0 (col 0 is the id column)
    CHECK(grid.copy_selected_cell());
    CHECK(g_clip == grid.selected_cell_text());

    // keyboard Down -> row 6 (child focused via SetWindowFocus on click)
    io.AddKeyEvent(ImGuiKey_DownArrow, true);
    frame("keydown", nullptr, &grid, nullptr, false, true, false, nullptr, nullptr);
    io.AddKeyEvent(ImGuiKey_DownArrow, false);
    frame("keyup", nullptr, &grid, nullptr, false, true, false, nullptr, nullptr);
    std::printf("  after DownArrow: sel=(%d,%d) events=%lld\n", grid.selected_row(), grid.selected_col(), gs.selection_events);
    CHECK(grid.selected_row() == 6);
    CHECK(grid.selected_col() == 1);

    // keyboard End -> last row, Ctrl+End -> last column (grid should auto-scroll)
    io.AddKeyEvent(ImGuiKey_End, true);
    frame("end", nullptr, &grid, nullptr, false, true, false, nullptr, nullptr);
    io.AddKeyEvent(ImGuiKey_End, false);
    frame("end2", nullptr, &grid, nullptr, false, true, false, nullptr, nullptr);
    CHECK(grid.selected_row() == 206999);
    CHECK(grid.selected_col() == 1);
    // ImWindow/EasyWindow sends both LeftCtrl and the ImGuiMod_Ctrl event (io.KeyCtrl needs the mod event).
    io.AddKeyEvent(ImGuiMod_Ctrl, true);
    io.AddKeyEvent(ImGuiKey_LeftCtrl, true);
    frame("ctrl", nullptr, &grid, nullptr, false, true, false, nullptr, nullptr);
    std::printf("  after LCtrl down: io.KeyCtrl=%d\n", (int)io.KeyCtrl);
    io.AddKeyEvent(ImGuiKey_End, true);
    frame("ctrlend", nullptr, &grid, nullptr, false, true, false, nullptr, nullptr);
    io.AddKeyEvent(ImGuiKey_End, false);
    frame("ctrlend2", nullptr, &grid, nullptr, false, true, false, nullptr, nullptr);
    std::printf("  after Ctrl+End: sel=(%d,%d)\n", grid.selected_row(), grid.selected_col());
    CHECK(grid.selected_col() == 492);
    CHECK(grid.selected_row() == 206999);
    // Ctrl+C copies the selected cell
    g_clip.clear();
    // (the selected column 492 is the id column: data_col = -1 -> row id = vr*3+1000)
    io.AddKeyEvent(ImGuiKey_C, true);
    frame("ctrlc", nullptr, &grid, nullptr, false, true, false, nullptr, nullptr);
    io.AddKeyEvent(ImGuiKey_C, false);
    io.AddKeyEvent(ImGuiKey_LeftCtrl, false);
    io.AddKeyEvent(ImGuiMod_Ctrl, false);
    frame("ctrlc2", nullptr, &grid, nullptr, false, true, false, nullptr, nullptr);
    std::printf("  after Ctrl+C: clip='%s' selected='%s'\n", g_clip.c_str(), grid.selected_cell_text().c_str());
    CHECK(g_clip == grid.selected_cell_text());

    // reset rows (clears selection + both scroll axes), then badge click on data_col 2
    // (toggleable, badge "t" at grid col 3)
    grid.set_rows(207000);
    frame("reset", nullptr, &grid, nullptr, false, true, false, nullptr, nullptr);
    frame("reset2", nullptr, &grid, nullptr, false, true, false, nullptr, nullptr);
    float x0 = 0.0f;
    for (int k = 0; k < 3; ++k) x0 += grid.columns()[(size_t)k].width;
    io.AddMousePosEvent(x0 + 6.0f + 8.0f, 15.0f);
    frame("bmove", nullptr, &grid, nullptr, false, true, false, nullptr, nullptr);
    io.AddMouseButtonEvent(0, true);
    frame("bdown", nullptr, &grid, nullptr, false, true, false, nullptr, nullptr);
    io.AddMouseButtonEvent(0, false);
    frame("bup", nullptr, &grid, nullptr, false, true, false, nullptr, nullptr);
    std::printf("  after badge click: badge_clicks=%lld\n", gs.badge_clicks);
    CHECK(gs.badge_clicks == 1);

    // API: badge update, auto-fit, row height, sorting, filtered rows
    grid.set_badge(2, "t", dntui::palette::badge_uitext);
    grid.set_sort_indicator(0, false);
    grid.set_row_height(200.0f);
    CHECK(grid.row_height() == dntui::DntGrid::kMaxRowHeight);
    grid.set_row_height(dntui::DntGrid::kDefaultRowHeight);
    frame("af", nullptr, &grid, nullptr, false, true, false, nullptr, nullptr);
    const double t_af0 = now_ms();
    grid.auto_fit_all();
    const double t_af1 = now_ms();
    std::printf("  auto_fit_all (493 cols x 96 samples): %.2f ms; widths[0..3]=%.0f %.0f %.0f %.0f\n", t_af1 - t_af0,
                grid.columns()[0].width, grid.columns()[1].width, grid.columns()[2].width, grid.columns()[3].width);
    CHECK(grid.columns()[3].width > 150.0f);   // grid col 3 == col_002 with long Korean text got wider
    CHECK(grid.column(0)->auto_fitted);
    grid.auto_fit_column(4); // long numeric column
    frame("af2", nullptr, &grid, nullptr, false, true, false, nullptr, nullptr);

    // row mapping (filtered view): view rows 3.. -> data rows 1000+view*2
    std::vector<int> map;
    for (int i = 0; i < 500; ++i) map.push_back(1000 + i * 2);
    grid.set_rows(0, std::move(map));
    CHECK(grid.row_count() == 500);
    CHECK(grid.data_row(7) == 1014);

    // auto_fit_all_enabled flag path
    grid.auto_fit_all_enabled = true;
    grid.set_rows(1000);
    CHECK(grid.row_count() == 1000);
    CHECK(grid.column(2) != nullptr && grid.column(2)->auto_fitted);
    grid.auto_fit_all_enabled = false;

    // ---- text view interactions ----
    view.sel_cursor = -1;
    std::strcpy(view.search_buf, "아이템");
    CHECK(view.find_next(false));
    CHECK(view.sel_cursor >= 0);
    std::printf("== TextView ==\n  first search hit at line %d (%s)\n", view.sel_cursor, view.status().c_str());
    CHECK(view.sel_cursor == 0);
    CHECK(view.find_next(false));
    CHECK(view.sel_cursor == 1);
    CHECK(view.selected_text().find("아이템 설명") != std::string::npos);
    CHECK(view.copy_selection());
    CHECK(g_clip.find("아이템 설명") != std::string::npos);
    std::strcpy(view.search_buf, "abc item 77");
    CHECK(view.find_next(false));
    CHECK(view.sel_cursor == 11);
    CHECK(view.copy_all());
    CHECK(g_clip.size() + 1 == view.doc.byte_size()); // trailing newline is not duplicated
    view.clear_selection();
    view.select_all();
    CHECK(view.selection_first() == 0 && view.selection_last() == 199999);
    view.clear_selection();

    // jump to line 150000 and run frames
    view.scroll_to_line(150000, true);
    for (int i = 0; i < 4; ++i) dd = frame("tvjump", &view, nullptr, nullptr, true, false, false, nullptr, &ms);
    CHECK(dd->TotalVtxCount > 0);

    // wrap mode: build layout + time it, then frames
    view.wrap = true;
    view.scroll_to_line(0, false);
    const double tw0 = now_ms();
    dd = frame("wrap0", &view, nullptr, nullptr, true, false, false, nullptr, &ms);
    const double tw1 = now_ms();
    std::printf("  wrap layout + first frame: %.2f ms\n", tw1 - tw0);
    for (int i = 0; i < 10; ++i) {
        dd = frame("wrap", &view, nullptr, nullptr, true, false, false, nullptr, &ms);
        sum_wrap += ms;
    }
    std::printf("  wrap mode avg frame: %.3f ms\n", sum_wrap / 10.0);
    CHECK(dd->TotalVtxCount > 0);
    view.scroll_to_line(150000, true);
    for (int i = 0; i < 4; ++i) dd = frame("wrapjump", &view, nullptr, nullptr, true, false, false, nullptr, nullptr);
    CHECK(dd->TotalVtxCount > 0);
    view.wrap = false;

    // ---- text view keyboard: click a line, Ctrl+A, Ctrl+C ----
    {
        auto frame_tva = [&]() {
            ImGui::NewFrame();
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
            ImGui::SetNextWindowSize(ImVec2(800.0f, 400.0f));
            ImGui::Begin("##tva_root", nullptr,
                         ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                             ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings);
            view.draw_text_area("##tva", ImVec2(600.0f, 240.0f));
            ImGui::PopStyleVar();
            ImGui::End();
            ImGui::Render();
        };
        view.wrap = false;
        view.clear_selection();
        view.scroll_to_line(0, false);
        frame_tva();
        frame_tva();
        const float lh = ImGui::GetTextLineHeight() + 6.0f; // matches TextView default
        io.AddMousePosEvent(100.0f, lh * 3.0f + 5.0f);      // 4th visible row
        frame_tva();
        io.AddMouseButtonEvent(0, true);
        frame_tva();
        io.AddMouseButtonEvent(0, false);
        frame_tva();
        std::printf("  text view click: sel=(%d,%d)\n", view.sel_anchor, view.sel_cursor);
        CHECK(view.sel_cursor == 3);
        // Ctrl+A selects everything, Ctrl+C copies it
        io.AddKeyEvent(ImGuiMod_Ctrl, true);
        io.AddKeyEvent(ImGuiKey_LeftCtrl, true);
        frame_tva();
        io.AddKeyEvent(ImGuiKey_A, true);
        frame_tva();
        io.AddKeyEvent(ImGuiKey_A, false);
        frame_tva();
        CHECK(view.selection_first() == 0 && view.selection_last() == 199999);
        g_clip.clear();
        io.AddKeyEvent(ImGuiKey_C, true);
        frame_tva();
        io.AddKeyEvent(ImGuiKey_C, false);
        io.AddKeyEvent(ImGuiKey_LeftCtrl, false);
        io.AddKeyEvent(ImGuiMod_Ctrl, false);
        frame_tva();
        CHECK(g_clip.size() + 1 == view.doc.byte_size());
    }

    // ---- log view ----
    std::thread producer([&log]() {
        for (int i = 0; i < 2000; ++i) log.addf(dntui::LogLevel::Info, "threaded log line %d", i);
    });
    producer.join();
    CHECK(log.line_count() == 5002); // 1 + 3000 + 1 + 2000
    std::thread producer2([&log]() {
        for (int i = 0; i < 500; ++i) log.add(dntui::LogLevel::Debug, "extra " + std::to_string(i));
    });
    for (int guard = 0; guard < 20000; ++guard) {
        dd = frame("log", nullptr, nullptr, &log, false, false, true, nullptr, nullptr);
        if (log.line_count() == 5502) break;
    }
    producer2.join();
    CHECK(log.line_count() == 5502);
    CHECK(dd->TotalVtxCount > 0);
    CHECK(log.export_to_file("J:/Temp/opencode/dntool_ui_check/_log_export.txt"));

    std::printf(g_fail == 0 ? "\nALL UI SMOKE TESTS PASSED\n" : "\n%d CHECK(S) FAILED\n", g_fail);
    ImGui::DestroyContext();
    return g_fail == 0 ? 0 : 1;
}
