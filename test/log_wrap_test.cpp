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
#define CHECK(cond)                                                             \
    do {                                                                        \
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
    test_perf();

    std::printf(g_fail == 0 ? "\nALL LOG WRAP TESTS PASSED\n" : "\n%d LOG WRAP CHECK(S) FAILED\n", g_fail);
    return g_fail == 0 ? 0 : 1;
}
