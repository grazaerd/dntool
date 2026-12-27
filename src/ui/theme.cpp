// theme.cpp - dark theme + font setup (see theme.hpp for the overview).
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#  define NOMINMAX
#endif
#include <windows.h>

#include <string>
#include <vector>

#include "theme.hpp"

// ImWindow headers are only needed here (window manager config + font texture regen).
#include "ImWindow/ImwWindowManager.h"

namespace dntui {

namespace {

// Glyph ranges handed to ImGui MUST outlive the atlas -> static storage duration.
ImVector<ImWchar> g_ranges_primary;   // UI primary (Segoe UI, or Malgun fallback): Latin + punctuation/symbols + Hangul
ImVector<ImWchar> g_ranges_mono;      // mono primary (Consolas): Latin + General Punctuation ("…", dashes)
ImVector<ImWchar> g_ranges_merge_ko;  // merged into Consolas: Hangul + CJK punctuation only
ImVector<ImWchar> g_ranges_merge_ui;  // merged into Segoe UI: everything except Basic Latin (Hangul donor)
bool g_ranges_ready = false;

// Extra code points on top of ImFontAtlas::GetGlyphRangesKorean()
// (0x20-0xFF, 0x3131-0x318E, 0xAC00-0xD7A3).  Needed for "…", arrows, ▲▼, fullwidth.
const ImWchar k_extra_primary[] = {
    0x1100, 0x11FF, // Hangul Jamo
    0x2000, 0x206F, // General Punctuation: … — – ‘ ’ “ ” • 
    0x2190, 0x21FF, // Arrows
    0x25A0, 0x25FF, // Geometric Shapes: ▲ ▼ ■ ●
    0x3000, 0x303F, // CJK Symbols and Punctuation
    0xFF00, 0xFFEF, // Halfwidth and Fullwidth Forms
    0xFFFD, 0xFFFD, // replacement character (ImGui fallback glyph)
    0,
};

// Merge-only ranges for a Latin UI primary (Segoe UI): NO Basic Latin (0x20-0x7E), so
// Segoe UI keeps its own ASCII glyphs.  This matters for U+005C "\": Malgun Gothic maps
// that code point to a Won sign (₩), so it must never be allowed to donate ASCII glyphs.
// Everything else (Hangul, CJK punctuation, symbols Segoe UI may lack) can come from Malgun;
// the atlas builder skips code points the primary already provided.
const ImWchar k_extra_merge_ui[] = {
    0x00A0, 0x00FF, // Latin-1 Supplement (donor only fills gaps)
    0x1100, 0x11FF, // Hangul Jamo
    0x2000, 0x206F, // General Punctuation
    0x2190, 0x21FF, // Arrows
    0x25A0, 0x25FF, // Geometric Shapes
    0x3000, 0x303F, // CJK Symbols and Punctuation
    0x3131, 0x318E, // Hangul Compatibility Jamo
    0xAC00, 0xD7A3, // Hangul Syllables
    0xFF00, 0xFFEF, // Halfwidth and Fullwidth Forms
    0xFFFD, 0xFFFD, // replacement character
    0,
};

// Merge-only ranges: NO Basic Latin, so Consolas keeps its own ASCII glyphs and
// only missing Hangul/CJK glyphs come from Malgun Gothic.
const ImWchar k_extra_merge[] = {
    0x1100, 0x11FF,
    0x3000, 0x303F,
    0x3131, 0x318E,
    0xAC00, 0xD7A3,
    0xFF00, 0xFFEF,
    0,
};

void ensure_ranges(bool korean) {
    if (g_ranges_ready) return;
    ImFontGlyphRangesBuilder builder;
    if (korean) {
        builder.AddRanges(ImGui::GetIO().Fonts->GetGlyphRangesDefault());
        builder.AddRanges(ImGui::GetIO().Fonts->GetGlyphRangesKorean());
        builder.AddRanges(k_extra_primary);
    } else {
        builder.AddRanges(ImGui::GetIO().Fonts->GetGlyphRangesDefault());
    }
    builder.BuildRanges(&g_ranges_primary);

    // Consolas keeps its own Latin; bake General Punctuation ("…", en/em dashes, quotes) so the
    // grid/text-view ellipsis is the real mono glyph instead of a missing-glyph box.
    ImFontGlyphRangesBuilder mono;
    mono.AddRanges(ImGui::GetIO().Fonts->GetGlyphRangesDefault());
    static const ImWchar k_mono_extra[] = {0x2010, 0x2027, 0, 0};
    mono.AddRanges(k_mono_extra);
    mono.BuildRanges(&g_ranges_mono);

    ImFontGlyphRangesBuilder merge;
    merge.AddRanges(k_extra_merge);
    merge.BuildRanges(&g_ranges_merge_ko);

    ImFontGlyphRangesBuilder merge_ui;
    merge_ui.AddRanges(k_extra_merge_ui);
    merge_ui.BuildRanges(&g_ranges_merge_ui);
    g_ranges_ready = true;
}

std::string wide_to_utf8(const wchar_t* w) {
    if (!w || !*w) return {};
    int n = ::WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return {};
    std::string out(static_cast<size_t>(n - 1), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, w, -1, out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring fonts_dir(const wchar_t* override_dir) {
    if (override_dir && *override_dir) return override_dir;
    wchar_t buf[MAX_PATH] = {};
    UINT n = ::GetWindowsDirectoryW(buf, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return L"C:\\Windows\\Fonts";
    std::wstring d(buf, n);
    if (d.empty() || d.back() != L'\\') d.push_back(L'\\');
    d += L"Fonts";
    return d;
}

std::wstring join_path(const std::wstring& dir, const wchar_t* name) {
    if (!name || !*name) return {};
    std::wstring s = dir;
    if (!s.empty() && s.back() != L'\\' && s.back() != L'/') s.push_back(L'\\');
    s += name;
    return s;
}

// Resolves override-or-default font file; returns empty when the file is missing.
std::wstring pick_font(const std::wstring& dir, const wchar_t* override_name, const wchar_t* default_name) {
    const wchar_t* name = (override_name && *override_name) ? override_name : default_name;
    if (!name || !*name) return {};
    std::wstring p(name);
    // Absolute or relative path given directly?
    if (p.find(L'\\') != std::wstring::npos || p.find(L'/') != std::wstring::npos || p.find(L':') != std::wstring::npos) {
        if (file_exists_w(p.c_str())) return p;
        return join_path(dir, name); // maybe a bare file name under font_dir
    }
    return join_path(dir, name);
}

Fonts g_fonts;

} // namespace

bool file_exists_w(const wchar_t* path) {
    if (!path || !*path) return false;
    DWORD a = ::GetFileAttributesW(path);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

const Fonts& fonts() { return g_fonts; }
ImFont* ui_font() { return g_fonts.ui; }
ImFont* mono_font() { return g_fonts.mono ? g_fonts.mono : g_fonts.ui; }

void push_ui_font() { ImGui::PushFont(g_fonts.ui); }
void push_mono_font() { ImGui::PushFont(mono_font()); }
void pop_font() { ImGui::PopFont(); }

Fonts add_fonts(ImGuiIO& io, const FontOptions& opt) {
    Fonts out;
    ImFontAtlas* atlas = io.Fonts;
    if (!atlas) return out;

    ensure_ranges(opt.korean);

    const std::wstring dir = fonts_dir(opt.font_dir);
    const bool ui_override = (opt.ui_ttf != nullptr && opt.ui_ttf[0] != 0);
    std::wstring ui_path = pick_font(dir, opt.ui_ttf, L"malgun.ttf");
    std::wstring mono_path = pick_font(dir, opt.mono_ttf, L"consola.ttf");
    std::wstring ko_path = pick_font(dir, opt.korean_ttf, L"malgun.ttf");
    // Default Latin UI face: Segoe UI owns ASCII/punctuation (real backslash for U+005C);
    // Malgun Gothic (ui_path/korean_ttf) is only merged in for the non-Latin ranges.
    std::wstring latin_path = ui_override ? std::wstring{} : pick_font(dir, nullptr, L"segoeui.ttf");
    if (!file_exists_w(latin_path.c_str())) latin_path.clear();
    if (!file_exists_w(ui_path.c_str())) ui_path.clear();
    if (!file_exists_w(mono_path.c_str())) mono_path.clear();
    if (!file_exists_w(ko_path.c_str())) ko_path.clear();

    const ImWchar* primary_ranges = opt.korean ? g_ranges_primary.Data : atlas->GetGlyphRangesDefault();

    // ---- UI font: Segoe UI + Hangul merged from Malgun Gothic ------------------
    // Malgun Gothic Primary draws U+005C as a Won sign (₩); Segoe UI primary renders a
    // proper backslash while the merged Malgun donor keeps Hangul working.  Falls back to
    // the primary face (Malgun Gothic, or an explicit FontOptions::ui_ttf override) with the
    // full ranges when Segoe UI is unavailable (or when no Hangul donor exists).
    const std::wstring ui_donor = !ko_path.empty() ? ko_path : (!ui_override ? ui_path : std::wstring{});
    const bool prefer_latin = !ui_override && !latin_path.empty() && (!opt.korean || !ui_donor.empty());
    ImFont* ui = nullptr;
    bool ui_hangul = false;
    if (prefer_latin) {
        ImFontConfig cfg;
        cfg.PixelSnapH = true;
        ui = atlas->AddFontFromFileTTF(wide_to_utf8(latin_path.c_str()).c_str(), opt.ui_size, &cfg, primary_ranges);
        if (ui && opt.korean && !ui_donor.empty()) {
            ImFontConfig merge;
            merge.MergeMode = true;
            merge.PixelSnapH = true;
            atlas->AddFontFromFileTTF(wide_to_utf8(ui_donor.c_str()).c_str(), opt.ui_size, &merge,
                                      g_ranges_merge_ui.Data);
            ui_hangul = true;
        }
    }
    if (!ui && !ui_path.empty()) {
        // Fallback: Malgun Gothic (or user override) as primary with full Korean ranges.
        ImFontConfig cfg;
        cfg.PixelSnapH = true;
        ui = atlas->AddFontFromFileTTF(wide_to_utf8(ui_path.c_str()).c_str(), opt.ui_size, &cfg, primary_ranges);
        ui_hangul = (ui != nullptr) && opt.korean;
    }
    const bool custom = (ui != nullptr);
    bool korean_loaded = custom && opt.korean && ui_hangul;
    if (!ui) {
        // No usable TTF: keep whatever the atlas already has, else add the bitmap default.
        if (atlas->Fonts.Size == 0) atlas->AddFontDefault();
        ui = atlas->Fonts[atlas->Fonts.Size - 1];
    }

    // ---- Mono font: Consolas + Hangul merged from Malgun Gothic ------------
    ImFont* mono = nullptr;
    if (custom && opt.mono_size > 0.0f) {
        if (!mono_path.empty()) {
            ImFontConfig mc;
            mc.PixelSnapH = true;
            mono = atlas->AddFontFromFileTTF(wide_to_utf8(mono_path.c_str()).c_str(), opt.mono_size, &mc,
                                             g_ranges_mono.Data);
        }
        if (mono && korean_loaded && !ko_path.empty()) {
            ImFontConfig merge;
            merge.MergeMode = true;
            merge.PixelSnapH = true;
            atlas->AddFontFromFileTTF(wide_to_utf8(ko_path.c_str()).c_str(), opt.mono_size, &merge,
                                      g_ranges_merge_ko.Data);
        }
    }
    if (!mono) mono = ui; // mono_size <= 0, missing Consolas, or default-font fallback: reuse UI font

    out.ui = ui;
    out.mono = mono;
    out.korean = korean_loaded;
    out.custom = custom;
    g_fonts = out;
    return out;
}

void install_fonts_before_init_ex(ImGuiIO& io, float ui_size, float mono_size) {
    FontOptions opt;
    opt.ui_size = ui_size;
    opt.mono_size = mono_size;
    opt.korean = true;
    Fonts f = add_fonts(io, opt);
    if (f.ui) io.FontDefault = f.ui;
}

void install_fonts_before_init(ImGuiIO& io) {
    install_fonts_before_init_ex(io, 15.0f, 15.0f);
}

bool install_fonts(ImWindow::ImwWindowManager& mgr, const FontOptions& opt) {
    ImGuiIO& io = ImGui::GetIO();
    Fonts f = add_fonts(io, opt);
    if (f.ui) io.FontDefault = f.ui;

    // NOTE: RegenFontTexture() dereferences the drag-preview platform window, which
    // only exists for managers that support multiple windows (ImwWindowManagerDX11).
    if (mgr.GetMainPlatformWindow() == nullptr) return false;
    mgr.RegenFontTexture();

    // Every floating platform window owns an ImGuiContext with its own IO; they
    // share the font atlas but not io.FontDefault, so point them at our UI font too.
    const ImWindow::ImwPlatformWindowVector& secondaries = mgr.GetSecondariesPlatformWindows();
    for (int i = 0; i < secondaries.Size; ++i) {
        ImWindow::ImwPlatformWindow* pw = secondaries[i];
        if (!pw) continue;
        if (ImGuiContext* ctx = pw->GetContext()) {
            if (f.ui) ctx->IO.FontDefault = f.ui;
        }
    }
    return f.custom;
}

void apply_window_manager_theme(ImWindow::ImwWindowManager& mgr) {
    using ImWindow::ImwWindowManager;
    ImwWindowManager::Config& cfg = mgr.GetConfig();
    // CUSTOM tab mode uses our dark palette directly (tabs are 25 px tall, see ImwContainer::c_fTabHeight).
    cfg.m_eTabColorMode = ImwWindowManager::E_TABCOLORMODE_CUSTOM;
    cfg.m_oTabColorNormal = ImColor(hex_rgb(0x1f1f1f));
    cfg.m_oTabColorActive = ImColor(hex_rgb(0x2e2e2e));
    cfg.m_oTabColorBorder = ImColor(hex_rgb(0x171717));
    cfg.m_bShowTabBorder = true;
    cfg.m_bShowTabShadows = false;
    cfg.m_bVisibleDragger = false;
    // Dock drop preview: selection blue at ~55% alpha.
    cfg.m_oHightlightAreaColor = ImColor(hex_rgb(0x2b5c8f, 0x8c));
}

void apply_theme(ImGuiStyle* style) {
    ImGuiStyle& s = style ? *style : ImGui::GetStyle();
    ImVec4* c = s.Colors;

    c[ImGuiCol_Text]                  = hex_vec4(0xe3e3e3);
    c[ImGuiCol_TextDisabled]          = hex_vec4(0x8a8a8a);
    c[ImGuiCol_WindowBg]              = hex_vec4(0x1c1c1c);
    c[ImGuiCol_ChildBg]               = hex_vec4(0x1c1c1c);
    c[ImGuiCol_PopupBg]               = hex_vec4(0x222222, 0.98f);
    c[ImGuiCol_Border]                = hex_vec4(0x3a3a3a);
    c[ImGuiCol_BorderShadow]          = hex_vec4(0x000000, 0.0f);
    c[ImGuiCol_FrameBg]               = hex_vec4(0x141414);
    c[ImGuiCol_FrameBgHovered]        = hex_vec4(0x1b1b1b);
    c[ImGuiCol_FrameBgActive]         = hex_vec4(0x101010);
    c[ImGuiCol_TitleBg]               = hex_vec4(0x1c1c1c);
    c[ImGuiCol_TitleBgActive]         = hex_vec4(0x2e2e2e);
    c[ImGuiCol_TitleBgCollapsed]      = hex_vec4(0x1c1c1c);
    c[ImGuiCol_MenuBarBg]             = hex_vec4(0x1c1c1c);
    c[ImGuiCol_ScrollbarBg]           = hex_vec4(0x232323);
    c[ImGuiCol_ScrollbarGrab]         = hex_vec4(0x555555);
    c[ImGuiCol_ScrollbarGrabHovered]  = hex_vec4(0x7a7a7a);
    c[ImGuiCol_ScrollbarGrabActive]   = hex_vec4(0x8c8c8c);
    c[ImGuiCol_CheckMark]             = hex_vec4(0x9fd0ff);
    c[ImGuiCol_SliderGrab]            = hex_vec4(0x2b5c8f);
    c[ImGuiCol_SliderGrabActive]      = hex_vec4(0x3a72ab);
    c[ImGuiCol_Button]                = hex_vec4(0x3a3a3a);
    c[ImGuiCol_ButtonHovered]         = hex_vec4(0x4a4a4a);
    c[ImGuiCol_ButtonActive]          = hex_vec4(0x2f2f2f);
    c[ImGuiCol_Header]                = hex_vec4(0x2b5c8f);
    c[ImGuiCol_HeaderHovered]         = hex_vec4(0x3a6fa5);
    c[ImGuiCol_HeaderActive]          = hex_vec4(0x244d78);
    c[ImGuiCol_Separator]             = hex_vec4(0x3a3a3a);
    c[ImGuiCol_SeparatorHovered]      = hex_vec4(0x2b5c8f);
    c[ImGuiCol_SeparatorActive]       = hex_vec4(0x3a72ab);
    c[ImGuiCol_ResizeGrip]            = hex_vec4(0x555555);
    c[ImGuiCol_ResizeGripHovered]     = hex_vec4(0x7a7a7a);
    c[ImGuiCol_ResizeGripActive]      = hex_vec4(0x2b5c8f);
    c[ImGuiCol_Tab]                   = hex_vec4(0x1c1c1c);
    c[ImGuiCol_TabHovered]            = hex_vec4(0x3a3a3a);
    c[ImGuiCol_TabSelected]           = hex_vec4(0x2e2e2e);
    c[ImGuiCol_TabSelectedOverline]   = hex_vec4(0x2b5c8f);
    c[ImGuiCol_TabDimmed]             = hex_vec4(0x181818);
    c[ImGuiCol_TabDimmedSelected]     = hex_vec4(0x242424);
    c[ImGuiCol_TabDimmedSelectedOverline] = hex_vec4(0x3a3a3a, 0.0f);
    c[ImGuiCol_TableHeaderBg]         = hex_vec4(0x2e2e2e);
    c[ImGuiCol_TableBorderStrong]     = hex_vec4(0x171717);
    c[ImGuiCol_TableBorderLight]      = hex_vec4(0x2a2a2a);
    c[ImGuiCol_TableRowBg]            = hex_vec4(0x1e1e1e);
    c[ImGuiCol_TableRowBgAlt]         = hex_vec4(0x242424);
    c[ImGuiCol_TextSelectedBg]        = hex_vec4(0x2b5c8f);
    c[ImGuiCol_DragDropTarget]        = hex_vec4(0x9fd0ff);
    c[ImGuiCol_NavCursor]             = hex_vec4(0x2b5c8f);
    c[ImGuiCol_NavWindowingHighlight] = hex_vec4(0xffffff, 0.7f);
    c[ImGuiCol_NavWindowingDimBg]     = hex_vec4(0x000000, 0.4f);
    c[ImGuiCol_ModalWindowDimBg]      = hex_vec4(0x000000, 0.5f);
    c[ImGuiCol_TextLink]              = hex_vec4(0x9fd0ff);

    // Metrics (compact dark tool look; type badges/cells use the mono font).
    s.WindowRounding    = 0.0f;
    s.ChildRounding     = 0.0f;
    s.FrameRounding     = 3.0f;
    s.PopupRounding     = 3.0f;
    s.ScrollbarRounding = 5.0f;
    s.GrabRounding      = 4.0f;
    s.TabRounding       = 4.0f;
    s.WindowBorderSize  = 1.0f;
    s.ChildBorderSize   = 1.0f;
    s.PopupBorderSize   = 1.0f;
    s.FrameBorderSize   = 1.0f;
    s.WindowPadding     = ImVec2(8.0f, 6.0f);
    s.FramePadding      = ImVec2(8.0f, 4.0f);
    s.ItemSpacing       = ImVec2(8.0f, 6.0f);
    s.ItemInnerSpacing  = ImVec2(6.0f, 4.0f);
    s.CellPadding       = ImVec2(6.0f, 3.0f);
    s.ScrollbarSize     = 14.0f;
    s.GrabMinSize       = 12.0f;
    s.IndentSpacing     = 18.0f;
    s.DisabledAlpha     = 0.45f;
}

} // namespace dntui
