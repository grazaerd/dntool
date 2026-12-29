// log_wrap_test.cpp - headless correctness/perf harness for dntui::LogView wrapping.
//
// Builds the real ImGui + fonts + theme (same stub set as ui_smoke.cpp) and checks:
//   * wrapped row count against an independent CalcTextSize-based oracle (ASCII, paths,
//     Hangul, spaces, empty entries, >256 KB pathological line + note row)
//   * incremental appends and ring-buffer evictions match a fresh rebuild
//   * wrap off restores one row per entry + horizontal scrollbar; wrap on disables it
//   * auto-scroll pins to the bottom visual row; wheel-up unpins
//   * show_timestamps toggle re-wraps correctly
//   * thread-safety: background thread appending while frames render
//   * frame cost at 30,000 lines (typical + long lines)
#include "imgui.h"
#include "imgui_internal.h"

#include "ui/log_view.hpp"
#include "ui/theme.hpp"

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#  define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <thread>
#include <vector>

// Link stubs for the ImWindow symbols referenced by theme.cpp (not used here).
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
static int g_checks = 0;
#define CHECK(cond)                                                             \
    do {                                                                        \
        ++g_checks;                                                             \
        if (!(cond)) {                                                          \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);         \
            ++g_fail;                                                           \
        }                                                                       \
    } while (0)

static double now_ms() {
    using namespace std::chrono;
    return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

static std::string g_clip;
static void dummy_set_clip(ImGuiContext*, const char* text) { g_clip = text ? text : ""; }
static const char* dummy_get_clip(ImGuiContext*) { return g_clip.c_str(); }

static void init_imgui_and_fonts() {
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    dntui::apply_theme();
    ImGuiPlatformIO& pio = ImGui::GetPlatformIO();
    pio.Platform_SetClipboardTextFn = &dummy_set_clip;
    pio.Platform_GetClipboardTextFn = &dummy_get_clip;
    dntui::FontOptions opt;
    opt.ui_size = 15.0f;
    opt.mono_size = 15.0f;
    opt.korean = true;
    dntui::add_fonts(io, opt);
    const bool built = io.Fonts->Build();
    CHECK(built);
    io.Fonts->SetTexID((ImTextureID)1);
    io.FontDefault = dntui::ui_font();
    io.DisplaySize = ImVec2(1600.0f, 1000.0f);
    io.DeltaTime = 1.0f / 60.0f;
}

static constexpr float kRootW = 1400.0f;
static constexpr float kRootH = 900.0f;
static const char* kListId = "##wraplog";

// Runs one frame drawing `lv` at the given position/size. `use_draw` uses the toolbar path
// (show_toolbar=false), otherwise draw_list directly. Returns frame ms.
static double frame(dntui::LogView& lv, ImVec2 pos, ImVec2 size, bool use_draw = false, bool toolbar = false) {
    const double t0 = now_ms();
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(kRootW, kRootH));
    ImGui::Begin("##root", nullptr,
                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoBringToFrontOnFocus);
    ImGui::SetCursorPos(pos);
    if (use_draw) lv.draw(kListId, size, toolbar);
    else lv.draw_list(kListId, size);
    ImGui::End();
    ImGui::Render();
    return now_ms() - t0;
}

// Finds the persistent child window created by draw_list(kListId).
static ImGuiWindow* find_list_window() {
    ImGuiContext& g = *GImGui;
    for (ImGuiWindow* w : g.Windows) {
        if (w && w->Name && std::strstr(w->Name, kListId) != nullptr) return w;
    }
    return nullptr;
}

// ---------------------------------------------------------------------------
// Independent wrap oracle: greedy prefix fitting with ImGui::CalcTextSize.
// ---------------------------------------------------------------------------
static const char* tag_for(dntui::LogLevel l) {
    switch (l) {
        case dntui::LogLevel::Debug: return "DEBUG";
        case dntui::LogLevel::Info: return "INFO ";
        case dntui::LogLevel::Warn: return "WARN ";
        case dntui::LogLevel::Error: return "ERROR";
    }
    return "INFO ";
}

static std::size_t oracle_rows(const std::string& line, float max_w) {
    constexpr std::size_t kCap = 256u * 1024u;
    const std::size_t cap = std::min(line.size(), kCap);
    std::vector<std::size_t> cp;
    cp.push_back(0);
    std::size_t i = 0;
    while (i < cap) {
        const unsigned char c = static_cast<unsigned char>(line[i]);
        std::size_t cl = 1;
        if ((c & 0xE0) == 0xC0) cl = 2;
        else if ((c & 0xF0) == 0xE0) cl = 3;
        else if ((c & 0xF8) == 0xF0) cl = 4;
        if (i + cl > cap) break;
        bool ok = true;
        for (std::size_t k = 1; k < cl; ++k)
            if ((static_cast<unsigned char>(line[i + k]) & 0xC0) != 0x80) ok = false;
        if (!ok) cl = 1;
        i += cl;
        cp.push_back(i);
    }
    const std::size_t covered = i;
    ImFont* mf = dntui::mono_font();
    auto fits = [&](std::size_t a, std::size_t b) {
        // Explicit font/size so the oracle does not depend on ImGui frame state.
        return mf->CalcTextSizeA(15.0f, FLT_MAX, 0.0f, line.data() + cp[a], line.data() + cp[b]).x <= max_w;
    };
    const std::size_t n = cp.size() - 1;
    std::size_t rows = 0;
    if (n == 0) {
        rows = 1;
    } else if (fits(0, n)) {
        rows = 1;
    } else {
        std::size_t s = 0;
        while (s < n) {
            std::size_t e = s + 1;
            while (e < n && fits(s, e + 1)) ++e;
            if (e < n) {
                const std::size_t min_break = s + std::max<std::size_t>(1, (e - s) / 2);
                for (std::size_t k = e; k > min_break; --k) {
                    const std::size_t b = cp[k - 1];
                    if (b < line.size() && line[b] == ' ') {
                        e = k;
                        break;
                    }
                }
            }
            ++rows;
            s = e;
        }
    }
    if (covered < line.size()) ++rows; // truncation note row
    return rows;
}

static float wrap_width_for(float w, float sb) { return std::max(40.0f, w - sb - 8.0f - 1.0f); }

static std::string formatted(dntui::LogLevel lvl, bool with_ts, const std::string& text, const char* ts = "12:34:56.789") {
    std::string out;
    if (with_ts) {
        out += '[';
        out += ts;
        out += "] ";
    }
    out += '[';
    out += tag_for(lvl);
    out += "] ";
    out += text;
    return out;
}

static void test_oracle_and_toggles() {
    std::printf("== oracle / toggles ==\n");
    const float sb = ImGui::GetStyle().ScrollbarSize;
    const ImVec2 pos(20.0f, 20.0f);
    const ImVec2 size(420.0f, 500.0f); // small width -> lots of wrapping
    const float ww = wrap_width_for(size.x, sb);

    struct Case { dntui::LogLevel lvl; std::string text; };
    std::vector<Case> cases;
    cases.push_back({dntui::LogLevel::Info, "short line"});
    cases.push_back({dntui::LogLevel::Info, ""});
    cases.push_back({dntui::LogLevel::Info, "a line with several words that should wrap at a space because it is quite long indeed and keeps going"});
    cases.push_back({dntui::LogLevel::Warn, "C:\\DragonNest\\resource\\ext\\very\\long\\path\\without\\any\\spaces\\whatsoever\\npctable.dnt"});
    cases.push_back({dntui::LogLevel::Debug, std::string(120, 'W')});
    cases.push_back({dntui::LogLevel::Error, "error: \xEA\xB0\x80\xEB\x82\x98\xEC\x9D\x80 \xED\x95\x9C\xEA\xB8\x80 \xEB\xAC\xB8\xEC\x9E\xA5 " + std::string("mixed ascii \xEC\x95\x84\xEC\x9D\xB4\xED\x85\x9C item description ") + "x y z"});
    cases.push_back({dntui::LogLevel::Info, "trailing spaces then end      "});
    cases.push_back({dntui::LogLevel::Info, "  leading spaces and a few more words to make this line wrap around nicely in the panel"});
    {
        std::string s;
        for (int i = 0; i < 600; ++i) s += (i % 50 == 49) ? ' ' : static_cast<char>('a' + (i % 26));
        cases.push_back({dntui::LogLevel::Info, s}); // 600 chars with spaces every 50
    }
    {
        std::string s;
        for (int i = 0; i < 1200; ++i) s += "word" + std::to_string(i) + (i % 7 == 0 ? "/" : " ");
        cases.push_back({dntui::LogLevel::Warn, s}); // multi-KB
    }
    const std::string big300k(300u * 1024u + 123u, 'L'); // > 256 KB cap -> wrap + note row
    cases.push_back({dntui::LogLevel::Error, big300k});
    cases.push_back({dntui::LogLevel::Info, "last line after the huge one"});

    for (bool with_ts : {false, true}) {
        dntui::LogView lv;
        lv.wrap = true;
        lv.show_timestamps = with_ts;
        lv.auto_scroll = false;
        for (const Case& c : cases) lv.add(c.lvl, c.text);
        frame(lv, pos, size);
        frame(lv, pos, size); // second frame settles scroll/clipper
        std::size_t expect = 0;
        for (const Case& c : cases) expect += oracle_rows(formatted(c.lvl, with_ts, c.text), ww);
        const std::size_t got = lv.visual_row_count();
        std::printf("  with_ts=%d: entries=%zu wrapped_rows=%zu oracle_rows=%zu\n", (int)with_ts, lv.line_count(), got, expect);
        CHECK(lv.line_count() == cases.size());
        CHECK(got == expect);
        CHECK(got > cases.size() + 100); // long lines really produced many rows

        ImGuiWindow* win = find_list_window();
        CHECK(win != nullptr);
        if (win) {
            // 300 KB line: 256 KB wrapped + note row, no horizontal scrollbar
            CHECK(!win->ScrollbarX);
            std::printf("  child: scrollbarX=%d scrollbarY=%d content=(%.0f,%.0f) scroll=(%.0f,%.0f) scrollMax=(%.0f,%.0f) scrollTarget? \n",
                        (int)win->ScrollbarX, (int)win->ScrollbarY, win->ContentSize.x, win->ContentSize.y, win->Scroll.x,
                        win->Scroll.y, win->ScrollMax.x, win->ScrollMax.y);
        }

        // Copy all keeps the full (uncapped) text.
        const std::string all = lv.all_text();
        CHECK(all.find(big300k) != std::string::npos);
        CHECK(all.find("last line after the huge one") != std::string::npos);
    }

    // toggle wrap off -> one row per entry, horizontal scrollbar, then back on -> same rows
    {
        dntui::LogView lv;
        lv.auto_scroll = false;
        lv.show_timestamps = false;
        for (const Case& c : cases) lv.add(c.lvl, c.text);
        const ImVec2 size2(420.0f, 260.0f);
        frame(lv, pos, size2);
        frame(lv, pos, size2);
        const std::size_t wrapped_rows = lv.visual_row_count();
        lv.wrap = false;
        frame(lv, pos, size2);
        frame(lv, pos, size2);
        CHECK(lv.visual_row_count() == lv.line_count());
        ImGuiWindow* win = find_list_window();
        CHECK(win != nullptr);
        if (win) {
            CHECK(win->ScrollbarX);
            CHECK(win->ScrollMax.x > 0.0f);
        }
        lv.wrap = true;
        frame(lv, pos, size2);
        frame(lv, pos, size2);
        CHECK(lv.visual_row_count() == wrapped_rows);
        win = find_list_window();
        if (win) CHECK(!win->ScrollbarX);

        // timestamps toggle re-wraps (purely numeric ts has same width as any other, but the
        // header presence changes row counts; oracle check)
        lv.show_timestamps = true;
        frame(lv, pos, size2);
        frame(lv, pos, size2);
        std::size_t expect = 0;
        for (const Case& c : cases) expect += oracle_rows(formatted(c.lvl, true, c.text), ww);
        CHECK(lv.visual_row_count() == expect);
        CHECK(expect != wrapped_rows);

        // Clear -> empty list, no stale rows
        lv.clear();
        frame(lv, pos, size2);
        frame(lv, pos, size2);
        CHECK(lv.line_count() == 0);
        CHECK(lv.visual_row_count() == 0);
        // reuse after clear
        lv.add(dntui::LogLevel::Info, "after clear, a fresh line that is long enough to wrap over multiple rows in this narrow panel for sure");
        frame(lv, pos, size2);
        frame(lv, pos, size2);
        const std::size_t expect1 = oracle_rows(formatted(dntui::LogLevel::Info, true,
                                                         "after clear, a fresh line that is long enough to wrap over multiple rows in this narrow panel for sure"),
                                                ww);
        CHECK(lv.visual_row_count() == expect1);
    }
}

static void test_incremental_and_eviction() {
    std::printf("== incremental appends / evictions ==\n");
    const float sb = ImGui::GetStyle().ScrollbarSize;
    const ImVec2 pos(30.0f, 30.0f);
    const ImVec2 size(500.0f, 400.0f);
    const float ww = wrap_width_for(size.x, sb);
    const std::size_t cap = 150;

    dntui::LogView lv(cap);
    lv.wrap = true;
    lv.show_timestamps = false;
    lv.auto_scroll = true;

    struct Item { dntui::LogLevel lvl; std::string text; };
    std::deque<Item> mirror;
    auto add_item = [&](dntui::LogLevel lvl, const std::string& text) {
        lv.add(lvl, text);
        mirror.push_back({lvl, text});
        while (mirror.size() > cap) mirror.pop_front();
    };
    auto expected_rows = [&]() {
        std::size_t n = 0;
        for (const Item& it : mirror) n += oracle_rows(formatted(it.lvl, false, it.text), ww);
        return n;
    };
    for (int i = 0; i < 80; ++i) {
        std::string t = "initial line " + std::to_string(i) + ": " + std::string(20 + (i * 37) % 200, 'x');
        if (i % 9 == 0) t += " with several words so the wrapper prefers breaking at spaces here and there";
        add_item(static_cast<dntui::LogLevel>(i % 4), t);
    }
    frame(lv, pos, size);
    frame(lv, pos, size);
    CHECK(lv.visual_row_count() == expected_rows());

    // append one-by-one while drawing (no evictions yet)
    bool rows_ok = true;
    for (int i = 0; i < 120; ++i) {
        std::string t = "streamed " + std::to_string(i) + " " + std::string((i * 13) % 60, 'y') + " end of streamed line " + std::to_string(i * 3);
        add_item(static_cast<dntui::LogLevel>((i + 1) % 4), t);
        frame(lv, pos, size);
        if (i % 10 == 0 && lv.visual_row_count() != expected_rows()) rows_ok = false;
    }
    CHECK(rows_ok);
    CHECK(lv.visual_row_count() == expected_rows());
    CHECK(lv.line_count() == cap);
    CHECK(lv.dropped() == 80 + 120 - cap);

    // bulk append larger than capacity: everything evicted, view fully replaced
    for (int i = 0; i < 400; ++i) {
        std::string t = "bulk " + std::to_string(i) + " C:/some/very/long/path/segment_" + std::string((i % 40) + 1, 'p') + "/file.dnt";
        add_item(static_cast<dntui::LogLevel>(i % 4), t);
    }
    frame(lv, pos, size);
    frame(lv, pos, size);
    CHECK(lv.visual_row_count() == expected_rows());
    CHECK(lv.line_count() == cap);

    // a few more single appends after the bulk reset
    for (int i = 0; i < 25; ++i) {
        add_item(dntui::LogLevel::Warn, "post bulk " + std::to_string(i) + " " + std::string(30 + i * 4, 'z'));
        frame(lv, pos, size);
    }
    CHECK(lv.visual_row_count() == expected_rows());

    // Compare with a fresh LogView fed the same surviving entries.
    {
        dntui::LogView fresh(cap);
        fresh.show_timestamps = false;
        for (const Item& it : mirror) fresh.add(it.lvl, it.text);
        frame(fresh, pos, size);
        frame(fresh, pos, size);
        std::printf("  incremental rows=%zu, fresh rows=%zu (entries=%zu, dropped=%zu)\n", lv.visual_row_count(),
                    fresh.visual_row_count(), lv.line_count(), lv.dropped());
        CHECK(lv.visual_row_count() == fresh.visual_row_count());
    }
}

static void test_autoscroll_and_wheel() {
    std::printf("== auto-scroll / wheel unpin ==\n");
    const ImVec2 pos(40.0f, 50.0f);
    const ImVec2 size(520.0f, 300.0f);
    dntui::LogView lv;
    lv.wrap = true;
    lv.show_timestamps = true;
    for (int i = 0; i < 300; ++i) {
        lv.add(dntui::LogLevel::Info, "line " + std::to_string(i) + " " + std::string(40 + (i % 150), 'a') + " " + std::string("words keep wrapping around the log panel width "));
    }
    frame(lv, pos, size);
    frame(lv, pos, size);
    frame(lv, pos, size);
    ImGuiWindow* win = find_list_window();
    CHECK(win != nullptr);
    if (!win) return;
    const float lh = ImGui::GetTextLineHeight() + 3.0f;
    const float expect_h = static_cast<float>(lv.visual_row_count()) * lh + 2.0f;
    std::printf("  rows=%zu content_h=%.1f expect_h=%.1f scroll.y=%.1f scrollMax.y=%.1f scrollbarY=%d scrollbarX=%d\n",
                lv.visual_row_count(), win->ContentSize.y, expect_h, win->Scroll.y, win->ScrollMax.y,
                (int)win->ScrollbarY, (int)win->ScrollbarX);
    CHECK(std::fabs(win->ContentSize.y - expect_h) < 1.5f);
    CHECK(win->ScrollbarY);
    CHECK(!win->ScrollbarX);
    // pinned to the bottom visual row (allow the padding slack analysed in draw_list)
    CHECK(win->Scroll.y > win->ScrollMax.y - 12.0f);
    CHECK(lv.auto_scroll);

    // new lines keep it pinned to the bottom
    lv.add(dntui::LogLevel::Warn, "a brand new warning line that wraps because it is fairly long and we want to check the pin stays at the bottom row");
    frame(lv, pos, size);
    frame(lv, pos, size);
    frame(lv, pos, size);
    win = find_list_window();
    CHECK(win && win->Scroll.y > win->ScrollMax.y - 12.0f);
    CHECK(lv.auto_scroll);

    // wheel up inside the child -> unpins and scrolls up
    const float before = win ? win->Scroll.y : 0.0f;
    ImGui::GetIO().AddMousePosEvent(pos.x + 100.0f, pos.y + 100.0f);
    frame(lv, pos, size); // hover
    ImGui::GetIO().AddMouseWheelEvent(0.0f, 1.0f);
    frame(lv, pos, size);
    ImGui::GetIO().AddMouseWheelEvent(0.0f, 1.0f);
    frame(lv, pos, size);
    win = find_list_window();
    std::printf("  after wheel up: auto_scroll=%d scroll.y=%.1f (was %.1f)\n", (int)lv.auto_scroll, win ? win->Scroll.y : -1.0f, before);
    CHECK(!lv.auto_scroll);
    CHECK(win && win->Scroll.y < before - 1.0f);
    const float up = win ? win->Scroll.y : 0.0f;
    // stays unpinned while new lines arrive
    lv.add(dntui::LogLevel::Info, "another line while the user reads older output; auto-scroll must stay off");
    frame(lv, pos, size);
    frame(lv, pos, size);
    win = find_list_window();
    CHECK(!lv.auto_scroll);
    CHECK(win && std::fabs(win->Scroll.y - up) < 1.0f);
    ImGui::GetIO().AddMousePosEvent(-FLT_MAX, -FLT_MAX);
}

// ---------------------------------------------------------------------------
// Resize / re-wrap / clipped-child regression tests
// ---------------------------------------------------------------------------

// Mirrors how the Logs panel is hosted: an ImwContainer child created with
// ImGuiWindowFlags_HorizontalScrollbar | ImGuiWindowFlags_AlwaysUseWindowPadding, with
// LogView::draw() called using GetContentRegionAvail().
struct HostFrameInfo {
    float view_w = 0.0f;
    float view_h = 0.0f;
    float toolbar_x = 0.0f;
    float toolbar_y = 0.0f;
};

static void frame_in_host(dntui::LogView& lv, ImVec2 host_pos, ImVec2 host_size, HostFrameInfo* info = nullptr) {
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(kRootW, kRootH));
    ImGui::Begin("##root", nullptr,
                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoBringToFrontOnFocus);
    ImGui::SetCursorPos(host_pos);
    ImGui::BeginChild("##loghost", host_size, false,
                      ImGuiWindowFlags_HorizontalScrollbar | ImGuiWindowFlags_AlwaysUseWindowPadding);
    const ImVec2 av = ImGui::GetContentRegionAvail();
    if (info) {
        info->view_w = av.x;
        info->view_h = av.y;
        const ImVec2 cur = ImGui::GetCursorScreenPos();
        info->toolbar_x = cur.x;
        info->toolbar_y = cur.y;
    }
    lv.draw(kListId, av, true);
    ImGui::EndChild();
    ImGui::End();
    ImGui::Render();
}

static ImGuiWindow* find_window_containing(const char* needle) {
    ImGuiContext& g = *GImGui;
    for (ImGuiWindow* w : g.Windows) {
        if (w && w->Name && std::strstr(w->Name, needle) != nullptr) return w;
    }
    return nullptr;
}

static void test_resize_and_clipped_child() {
    std::printf("== resize / re-wrap / clipped child ==\n");
    const float sb = ImGui::GetStyle().ScrollbarSize;
    const ImVec2 pos(20.0f, 20.0f);
    dntui::LogView lv;
    lv.wrap = true;
    lv.show_timestamps = true;
    lv.auto_scroll = true;

    struct Item { dntui::LogLevel lvl; std::string text; };
    std::vector<Item> items;
    for (int i = 0; i < 220; ++i) {
        std::string t = "resize line " + std::to_string(i) + ": " + std::string(20 + (i * 53) % 150, static_cast<char>('a' + (i % 26))) +
                        " trailing words that wrap around a narrow logs panel many times for sure";
        items.push_back({static_cast<dntui::LogLevel>(i % 4), t});
    }
    for (const Item& it : items) lv.add(it.lvl, it.text);

    HostFrameInfo info;
    auto check = [&](const char* tag, ImVec2 host_size) {
        // 12 frames at the harness's 60 Hz DeltaTime lets the resize debounce (0.12 s) settle,
        // then two more frames apply the scroll target and refresh ScrollMax.
        for (int i = 0; i < 14; ++i) frame_in_host(lv, pos, host_size, &info);
        const float ww = wrap_width_for(info.view_w, sb);
        std::size_t expect = 0;
        for (const Item& it : items) expect += oracle_rows(formatted(it.lvl, true, it.text), ww);
        const float lh = ImGui::GetTextLineHeight() + 3.0f;
        const float expect_h = static_cast<float>(expect) * lh + 2.0f;

        ImGuiWindow* list = find_list_window();
        ImGuiWindow* host = find_window_containing("##loghost");
        const std::size_t got = lv.visual_row_count();
        std::printf("  %-10s host=(%.0fx%.0f) view_w=%.1f rows=%zu (expect %zu) list scroll=(%.1f/%.1f, %.1f/%.1f) sbX=%d hostSbX=%d\n",
                    tag, host_size.x, host_size.y, info.view_w, got, expect, list ? list->Scroll.x : -1.0f,
                    list ? list->ScrollMax.x : -1.0f, list ? list->Scroll.y : -1.0f, list ? list->ScrollMax.y : -1.0f,
                    list ? (int)list->ScrollbarX : -1, host ? (int)host->ScrollbarX : -1);
        CHECK(list != nullptr);
        CHECK(host != nullptr);
        if (!list || !host) return;
        CHECK(got == expect);
        CHECK(!host->ScrollbarX);
        CHECK(!list->ScrollbarX);
        CHECK(std::fabs(list->ContentSize.y - expect_h) < 1.5f);
        CHECK(std::fabs(list->Scroll.x) < 0.5f);
        CHECK(lv.auto_scroll);
        CHECK(list->Scroll.y > list->ScrollMax.y - 12.0f);
    };

    // Wide -> very narrow (narrower than the checkbox row) -> medium -> wide: each width must
    // re-wrap, keep the host/list free of horizontal scrollbars and stay pinned at the bottom.
    check("wide", ImVec2(620.0f, 320.0f));
    check("narrow", ImVec2(150.0f, 320.0f));
    check("medium", ImVec2(260.0f, 320.0f));
    check("wide2", ImVec2(760.0f, 320.0f));

    // Small/medium logs re-wrap immediately on the first frame at the new width (no stale layout
    // window waiting for the debounce timer).
    {
        HostFrameInfo inf;
        frame_in_host(lv, pos, ImVec2(620.0f, 320.0f), &inf);
        frame_in_host(lv, pos, ImVec2(620.0f, 320.0f), &inf);
        const std::size_t wide_rows = lv.visual_row_count();
        frame_in_host(lv, pos, ImVec2(300.0f, 320.0f), &inf);
        const float ww = wrap_width_for(inf.view_w, sb);
        std::size_t expect = 0;
        for (const Item& it : items) expect += oracle_rows(formatted(it.lvl, true, it.text), ww);
        CHECK(expect > wide_rows);
        CHECK(lv.visual_row_count() == expect);
        frame_in_host(lv, pos, ImVec2(300.0f, 320.0f), &inf);
        ImGuiWindow* list = find_list_window();
        CHECK(list != nullptr);
        if (list) CHECK(!list->ScrollbarX);
        ImGuiWindow* host = find_window_containing("##loghost");
        CHECK(host != nullptr);
        if (host) CHECK(!host->ScrollbarX);
    }

    // Height-only resizes (splitter drag vertically) keep the layout and stay pinned.
    check("short", ImVec2(760.0f, 150.0f));
    check("tall", ImVec2(760.0f, 520.0f));

    // Clipped list child: the Logs panel is so short that the child created by draw_list() lies
    // completely outside the parent's clip rect, so BeginChild() returns false.  EndChild() must
    // still run or ImGui's window stack is desynchronised (assertion dialog / broken render).
    {
        const ImVec2 host_size(420.0f, 260.0f);
        for (int i = 0; i < 14; ++i) frame_in_host(lv, pos, host_size, &info);
        const std::size_t rows_before = lv.visual_row_count();
        ImGuiWindow* list_before = find_list_window();
        const float scroll_before = list_before ? list_before->ScrollMax.y : 0.0f;

        for (int f = 0; f < 3; ++f) {
            ImGui::NewFrame();
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
            ImGui::SetNextWindowSize(ImVec2(kRootW, kRootH));
            ImGui::Begin("##root", nullptr,
                         ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                             ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
                             ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus);
            ImGui::SetCursorPos(pos);
            ImGui::BeginChild("##tinyclip", ImVec2(300.0f, 8.0f), false,
                              ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
            // Explicit tall list size: its child is positioned below the 8 px clip child, so
            // BeginChild() returns false (hidden / clipped) while EndChild() still has to run.
            lv.draw(kListId, ImVec2(280.0f, 200.0f), true);
            ImGui::EndChild();
            ImGui::End();
            ImGui::Render();
            CHECK(GImGui->CurrentWindowStack.Size == 0);
        }
        // The hidden frames must not corrupt the ImGui window stack or the view state.
        frame_in_host(lv, pos, host_size, &info);
        frame_in_host(lv, pos, host_size, &info);
        CHECK(lv.visual_row_count() == rows_before);
        ImGuiWindow* list = find_list_window();
        CHECK(list != nullptr);
        if (list) {
            CHECK(!list->ScrollbarX);
            CHECK(std::fabs(list->ScrollMax.y - scroll_before) < 1.5f);
            CHECK(list->Scroll.y > list->ScrollMax.y - 12.0f);
        }
        ImGuiWindow* host = find_window_containing("##loghost");
        CHECK(host != nullptr);
        if (host) CHECK(!host->ScrollbarX);
    }
}

static void test_threading() {
    std::printf("== threading ==\n");
    const ImVec2 pos(20.0f, 20.0f);
    const ImVec2 size(640.0f, 320.0f);
    dntui::LogView lv;
    for (int i = 0; i < 100; ++i) lv.add(dntui::LogLevel::Info, "seed " + std::to_string(i));
    std::thread producer([&lv]() {
        for (int i = 0; i < 4000; ++i) {
            lv.addf(static_cast<dntui::LogLevel>(i % 4), "threaded line %d: %s", i,
                    std::string((i * 17) % 300, static_cast<char>('a' + (i % 26))).c_str());
            if (i % 500 == 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    });
    int frames = 0;
    while (lv.line_count() < 4100 && frames < 200000) {
        frame(lv, pos, size);
        ++frames;
    }
    producer.join();
    CHECK(lv.line_count() == 4100);
    frame(lv, pos, size);
    frame(lv, pos, size);
    CHECK(lv.visual_row_count() > lv.line_count());
    std::printf("  %d frames rendered while producer appended; lines=%zu rows=%zu\n", frames, lv.line_count(), lv.visual_row_count());
}

static void bench(const char* label, dntui::LogView& lv, int steady_frames) {
    const ImVec2 pos(0.0f, 0.0f);
    const ImVec2 size(900.0f, 600.0f);
    const double t0 = now_ms();
    frame(lv, pos, size);
    const double t1 = now_ms();
    frame(lv, pos, size);
    const double t2 = now_ms();
    std::printf("== %s ==\n  entries=%zu wrapped_rows=%zu\n  first frame (build layout): %.2f ms, second frame: %.2f ms\n", label,
                lv.line_count(), lv.visual_row_count(), t1 - t0, t2 - t1);
    double sum = 0.0, mx = 0.0;
    for (int i = 0; i < steady_frames; ++i) {
        const double ms = frame(lv, pos, size);
        sum += ms;
        if (ms > mx) mx = ms;
    }
    std::printf("  steady frame (whole NewFrame..Render): avg %.3f ms, max %.3f ms\n", sum / steady_frames, mx);
}

static void test_perf() {
    std::printf("== performance ==\n");
    const float sb = ImGui::GetStyle().ScrollbarSize;
    const float ww = wrap_width_for(900.0f, sb);

    // 1) 30,000 "typical" log lines (80-160 chars each)
    {
        dntui::LogView lv;
        for (int i = 0; i < 30000; ++i) {
            std::string m = "DNT row " + std::to_string(i) + " loaded from C:/DragonNest/resource/ext/table_" + std::to_string(i % 97) +
                            ".dnt with " + std::to_string(10 + i % 50) + " columns (warm cache, steady state)";
            lv.add(static_cast<dntui::LogLevel>(i % 4), m);
        }
        bench("30k typical lines (~120 chars)", lv, 60);

        // incremental: append 1 line every frame at full capacity (evicts 1) -> steady-state cost
        const double t0 = now_ms();
        double sum = 0.0, mx = 0.0;
        const int n = 120;
        for (int i = 0; i < n; ++i) {
            lv.add(static_cast<dntui::LogLevel>(i % 4),
                   "streamed line " + std::to_string(30000 + i) + " with some payload text to wrap around the panel once or twice per line ok");
            const double ms = frame(lv, ImVec2(0.0f, 0.0f), ImVec2(900.0f, 600.0f));
            sum += ms;
            if (ms > mx) mx = ms;
        }
        std::printf("  30k full + 1 append/frame: avg %.3f ms, max %.3f ms over %d frames (elapsed %.1f ms)\n", sum / n, mx, n, now_ms() - t0);
    }

    // 2) 30,000 lines with many long multi-KB lines (every 10th is ~4 KB -> ~45 visual rows)
    {
        dntui::LogView lv;
        for (int i = 0; i < 30000; ++i) {
            if (i % 10 == 0) {
                std::string big = "long line " + std::to_string(i) + ": ";
                while (big.size() < 4000) big += "C:\\DragonNest\\resource\\ext\\subdir\\asset_with_a_fairly_long_name_" + std::to_string(big.size()) + " ";
                lv.add(dntui::LogLevel::Debug, big);
            } else {
                lv.add(dntui::LogLevel::Info, "regular line " + std::to_string(i) + " with a short message");
            }
        }
        bench("30k lines, every 10th ~4 KB (3000 long lines)", lv, 60);
    }

    // 3) 30,000 lines of 1 KB no-space tokens
    {
        dntui::LogView lv;
        std::string tok(1000, 'T');
        for (int i = 0; i < 30000; ++i) {
            tok[0] = static_cast<char>('A' + (i % 26));
            lv.add(dntui::LogLevel::Info, tok);
        }
        bench("30k lines x 1 KB unbroken token", lv, 60);
    }
}

// ---------------------------------------------------------------------------
// all_text / export_to_file / Export callback / file sink tests
// ---------------------------------------------------------------------------

static std::filesystem::path test_output_dir() {
    char exe[MAX_PATH];
    const DWORD n = ::GetModuleFileNameA(nullptr, exe, MAX_PATH);
    std::filesystem::path dir = (n > 0 && n < MAX_PATH) ? std::filesystem::path(exe).parent_path() : std::filesystem::path();
    if (dir.empty()) dir = std::filesystem::path("J:\\Temp\\opencode\\dntool_ui_check");
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return dir;
}

static std::string read_all(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return {};
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

static std::vector<std::string> split_lines(const std::string& text) {
    std::vector<std::string> out;
    std::size_t pos = 0;
    while (pos < text.size()) {
        const std::size_t nl = text.find('\n', pos);
        if (nl == std::string::npos) { out.push_back(text.substr(pos)); break; }
        out.push_back(text.substr(pos, nl - pos));
        pos = nl + 1;
    }
    return out;
}

// Verifies "[HH:MM:SS.mmm] " and returns the remainder ("[LEVEL] text").
static std::string strip_timestamp(const std::string& line) {
    if (line.size() < 16 || line[0] != '[' || line[13] != ']' || line[14] != ' ' || line[15] != '[') return {};
    for (int i = 1; i <= 12; ++i) {
        const char c = line[i];
        if (i == 3 || i == 6) { if (c != ':') return {}; }
        else if (i == 9) { if (c != '.') return {}; }
        else if (c < '0' || c > '9') return {};
    }
    return line.substr(15);
}

static void test_text_and_export() {
    std::printf("== all_text / export_to_file ==\n");
    const std::filesystem::path dir = test_output_dir() / "log_export_test";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);
    const std::filesystem::path out = dir / "export.txt";

    struct Item { dntui::LogLevel lvl; std::string text; };
    std::vector<Item> items = {
        {dntui::LogLevel::Info, "plain ascii line"},
        {dntui::LogLevel::Warn, "C:\\DragonNest\\resource\\ext\\npctable.dnt"},
        {dntui::LogLevel::Error, "Korean \xEA\xB0\x80\xEB\x82\x98\xEC\x9D\x80 \xED\x95\x9C\xEA\xB8\x80"},
        {dntui::LogLevel::Debug, ""},
    };
    const std::string big(300u * 1024u + 77u, 'Q'); // > 256 KB wrap cap: all_text/export keep it whole
    items.push_back({dntui::LogLevel::Info, big});

    dntui::LogView lv;
    lv.show_timestamps = true;
    for (const Item& it : items) lv.add(it.lvl, it.text);
    lv.add(dntui::LogLevel::Warn, "multi one\nmulti two\nmulti three");
    items.push_back({dntui::LogLevel::Warn, "multi one"});
    items.push_back({dntui::LogLevel::Warn, "multi two"});
    items.push_back({dntui::LogLevel::Warn, "multi three"});
    lv.addf(dntui::LogLevel::Error, "formatted %d %s", 7, "ok");
    items.push_back({dntui::LogLevel::Error, "formatted 7 ok"});

    CHECK(lv.line_count() == items.size());
    const std::vector<std::string> snap = lv.snapshot();
    CHECK(snap.size() == items.size());
    const std::string all = lv.all_text();
    const std::vector<std::string> all_lines = split_lines(all);
    CHECK(all_lines.size() == items.size());
    CHECK(!all.empty() && all.back() == '\n');
    CHECK(all.find(big) != std::string::npos);
    bool content_ok = true;
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (i >= snap.size() || i >= all_lines.size()) { content_ok = false; break; }
        if (snap[i] != all_lines[i]) content_ok = false;
        if (strip_timestamp(all_lines[i]) != formatted(items[i].lvl, false, items[i].text)) content_ok = false;
    }
    CHECK(content_ok);

    lv.show_timestamps = false;
    const std::vector<std::string> no_ts = split_lines(lv.all_text());
    bool no_ts_ok = no_ts.size() == items.size();
    for (std::size_t i = 0; i < items.size() && no_ts_ok; ++i)
        if (no_ts[i] != formatted(items[i].lvl, false, items[i].text)) no_ts_ok = false;
    CHECK(no_ts_ok);
    lv.show_timestamps = true;

    CHECK(lv.export_to_file(out.string()));
    CHECK(read_all(out) == all);
    CHECK(!lv.export_to_file(""));
    CHECK(!lv.export_to_file(dir.string()));                // directory, not a file
    CHECK(!lv.export_to_file((out / "child.txt").string())); // parent is a regular file
    CHECK(read_all(out) == all);                             // failures must not truncate
    std::filesystem::remove_all(dir, ec);
}

static ImVec2 toolbar_export_center(const HostFrameInfo& info, float avail_w, const char* count_buf) {
    const ImGuiStyle& st = ImGui::GetStyle();
    auto checkbox_w = [&](const char* label) {
        return ImGui::GetFrameHeight() + st.ItemInnerSpacing.x + ImGui::CalcTextSize(label).x;
    };
    auto button_w = [&](const char* label) {
        return ImGui::CalcTextSize(label).x + st.FramePadding.x * 2.0f;
    };
    const float before[] = { checkbox_w("Auto-scroll"), checkbox_w("Timestamps"), checkbox_w("Wrap"),
                             button_w("Copy all"), button_w("Clear") };
    const float export_w = button_w("Export");
    float x = info.toolbar_x;
    for (float bw : before) x += bw + st.ItemSpacing.x;
    // Mirrors LogView::draw's greedy place() on a wide single-row toolbar.
    CHECK(x + export_w + st.ItemSpacing.x + std::min(ImGui::CalcTextSize(count_buf).x, avail_w) <= info.toolbar_x + avail_w + 0.5f);
    return ImVec2(x + export_w * 0.5f, info.toolbar_y + ImGui::GetFrameHeight() * 0.5f);
}

static void click_at(dntui::LogView& lv, ImVec2 pt, ImVec2 pos, ImVec2 size) {
    HostFrameInfo info;
    frame_in_host(lv, pos, size, &info); // settle with mouse up
    ImGui::GetIO().AddMousePosEvent(pt.x, pt.y);
    frame_in_host(lv, pos, size, &info); // hover
    ImGui::GetIO().AddMouseButtonEvent(0, true);
    frame_in_host(lv, pos, size, &info); // MouseClicked[0] -> Button()
    ImGui::GetIO().AddMouseButtonEvent(0, false);
    frame_in_host(lv, pos, size, &info);
    ImGui::GetIO().AddMousePosEvent(-FLT_MAX, -FLT_MAX);
}

static void test_export_callback() {
    std::printf("== toolbar Export callback ==\n");
    const std::filesystem::path dir = test_output_dir() / "log_callback_test";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);
    const std::string out = (dir / "callback_export.txt").string();

    dntui::LogView lv;
    lv.add(dntui::LogLevel::Info, "alpha");
    lv.add(dntui::LogLevel::Warn, "beta");
    lv.add(dntui::LogLevel::Error, "gamma");
    const std::string before = lv.all_text();
    char count_buf[96];
    std::snprintf(count_buf, sizeof(count_buf), "%zu lines", lv.line_count());

    const ImVec2 pos(20.0f, 20.0f);
    const ImVec2 size(1400.0f, 320.0f);
    HostFrameInfo info;
    frame_in_host(lv, pos, size, &info);
    const ImVec2 center = toolbar_export_center(info, info.view_w, count_buf);
    std::printf("  export button center=(%.1f,%.1f) toolbar=(%.1f,%.1f)\n", center.x, center.y, info.toolbar_x, info.toolbar_y);

    int calls = 0;
    bool confirm = true;
    std::string chosen = out;
    lv.set_export_callback([&](std::string& path) {
        ++calls;
        path = chosen;
        return confirm;
    });
    click_at(lv, center, pos, size);
    CHECK(calls == 1);
    CHECK(read_all(out) == before); // status line is appended after the export
    CHECK(lv.line_count() == 4);
    bool status_ok = false;
    for (const std::string& l : lv.snapshot())
        if (l.find("Log exported: " + out + " (3 lines)") != std::string::npos) status_ok = true;
    CHECK(status_ok);

    // Cancel: callback returns false -> no export, no status line.
    std::filesystem::remove(out, ec);
    confirm = false;
    const std::size_t lines_before = lv.line_count();
    click_at(lv, center, pos, size);
    CHECK(calls == 2);
    CHECK(!std::filesystem::exists(out, ec));
    CHECK(lv.line_count() == lines_before);

    // Confirmed but unwritable path -> failure status line, no crash.
    confirm = true;
    chosen.clear();
    click_at(lv, center, pos, size);
    CHECK(calls == 3);
    bool fail_ok = false;
    for (const std::string& l : lv.snapshot())
        if (l.find("Log export failed:") != std::string::npos) fail_ok = true;
    CHECK(fail_ok);
    CHECK(lv.line_count() == lines_before + 1);

    // No callback -> Export button hidden, clicking the same spot is harmless.
    lv.set_export_callback(nullptr);
    click_at(lv, center, pos, size);
    CHECK(calls == 3);
    CHECK(lv.line_count() == lines_before + 1);
    std::filesystem::remove_all(dir, ec);
}

static void test_file_sink() {
    std::printf("== file sink ==\n");
    const std::filesystem::path dir = test_output_dir() / "log_sink_test";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    const std::filesystem::path sink = dir / "nested" / "deep" / "dntools.log";

    dntui::LogView lv;
    CHECK(lv.file_sink_path().empty());
    CHECK(lv.set_file_sink(sink.string())); // creates missing parent directories
    CHECK(lv.file_sink_path() == sink.string());
    CHECK(std::filesystem::exists(sink, ec));

    lv.show_timestamps = false; // the sink must still include timestamp + level
    struct Item { dntui::LogLevel lvl; std::string text; };
    std::vector<Item> items = {
        {dntui::LogLevel::Info, "hello sink"},
        {dntui::LogLevel::Warn, "C:\\path\\with\\backslashes"},
        {dntui::LogLevel::Error, "Korean \xEA\xB0\x80\xEB\x82\x98\xEC\x9D\x80"},
        {dntui::LogLevel::Debug, ""},
    };
    for (const Item& it : items) lv.add(it.lvl, it.text);
    lv.addf(dntui::LogLevel::Info, "formatted value=%d", 42);
    items.push_back({dntui::LogLevel::Info, "formatted value=42"});
    lv.warn("vararg %s", "warn");
    items.push_back({dntui::LogLevel::Warn, "vararg warn"});
    lv.add(dntui::LogLevel::Error, "multi A\nmulti B\nmulti C");
    items.push_back({dntui::LogLevel::Error, "multi A"});
    items.push_back({dntui::LogLevel::Error, "multi B"});
    items.push_back({dntui::LogLevel::Error, "multi C"});

    const std::string sink_text = read_all(sink);
    const std::vector<std::string> sink_lines = split_lines(sink_text);
    CHECK(sink_lines.size() == items.size());
    CHECK(!sink_text.empty() && sink_text.back() == '\n');
    bool fmt_ok = true;
    for (std::size_t i = 0; i < items.size() && i < sink_lines.size(); ++i)
        if (strip_timestamp(sink_lines[i]) != formatted(items[i].lvl, false, items[i].text)) fmt_ok = false;
    CHECK(fmt_ok);
    lv.show_timestamps = true;
    CHECK(sink_text == lv.all_text()); // exact same format as all_text()

    // Failed sink installs keep the active sink intact; empty path rejected.
    CHECK(!lv.set_file_sink(""));
    CHECK(!lv.set_file_sink((sink / "child.log").string()));
    CHECK(lv.file_sink_path() == sink.string());
    lv.info("still active");
    CHECK(read_all(sink) == lv.all_text());

    // clear_file_sink stops writes; re-opening appends rather than truncates.
    lv.clear_file_sink();
    CHECK(lv.file_sink_path().empty());
    const std::string before_close = read_all(sink);
    lv.info("not written to sink");
    CHECK(read_all(sink) == before_close);
    CHECK(lv.set_file_sink(sink.string()));
    lv.info("appended after reopen");
    const std::string appended = lv.snapshot().back() + "\n";
    const std::string reopened = read_all(sink);
    CHECK(reopened == before_close + appended); // append mode; the skipped line isn't backfilled
    CHECK(reopened.find(before_close) == 0);
    lv.clear_file_sink();

    // Concurrent appenders: exact line count, no re-entrancy, no lost/corrupted lines.
    dntui::LogView mt;
    CHECK(mt.set_file_sink((dir / "concurrent.log").string()));
    constexpr int kThreads = 4, kPerThread = 250;
    std::vector<std::thread> workers;
    for (int t = 0; t < kThreads; ++t) {
        workers.emplace_back([&mt, t]() {
            for (int i = 0; i < kPerThread; ++i)
                mt.add(dntui::LogLevel::Info, "t" + std::to_string(t) + " line " + std::to_string(i));
        });
    }
    for (std::thread& w : workers) w.join();
    mt.clear_file_sink();
    CHECK(mt.line_count() == kThreads * kPerThread);
    const std::vector<std::string> lines = split_lines(read_all(dir / "concurrent.log"));
    CHECK(lines.size() == kThreads * kPerThread);
    std::set<std::string> got, expect;
    bool all_formatted = true;
    for (const std::string& l : lines) {
        const std::string body = strip_timestamp(l);
        if (body.empty()) all_formatted = false;
        got.insert(body);
    }
    for (int t = 0; t < kThreads; ++t)
        for (int i = 0; i < kPerThread; ++i)
            expect.insert(formatted(dntui::LogLevel::Info, false, "t" + std::to_string(t) + " line " + std::to_string(i)));
    CHECK(all_formatted);
    CHECK(got == expect);
    std::filesystem::remove_all(dir, ec);
}

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    init_imgui_and_fonts();
    std::printf("== fonts ==\n  ui=%p mono=%p fontsize=%.1f lineheight=%.1f scrollbar=%.1f\n", (void*)dntui::ui_font(),
                (void*)dntui::mono_font(), ImGui::GetFontSize(), ImGui::GetTextLineHeight(), ImGui::GetStyle().ScrollbarSize);

    // sanity: default option is wrap = true
    {
        dntui::LogView lv;
        CHECK(lv.wrap == true);
        CHECK(lv.auto_scroll == true);
        CHECK(lv.show_timestamps == true);
    }
    test_oracle_and_toggles();
    test_incremental_and_eviction();
    test_autoscroll_and_wheel();
    test_resize_and_clipped_child();
    test_threading();
    test_text_and_export();
    test_export_callback();
    test_file_sink();
    test_perf();

    if (g_fail == 0) std::printf("\nALL LOG WRAP TESTS PASSED (%d checks, 0 failures)\n", g_checks);
    else std::printf("\n%d LOG WRAP CHECK(S) FAILED (%d checks)\n", g_fail, g_checks);
    return g_fail == 0 ? 0 : 1;
}
