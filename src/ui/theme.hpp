// theme.hpp - dark theme + font setup for the Dragon Nest tool UI.
//
// Palette mirrors the DNT viewer stylesheet (dnt-viewer.css / DntGrid):
//   bg #1c1c1c, header #2e2e2e, rows #1e1e1e/#242424, selection #2b5c8f,
//   text #e3e3e3, buttons #3a3a3a ... type badges #3d5a80/#44603f/#6a4c33/#5d4372/#2e7d5b.
//
// Fonts: ImWindow's Init() normally registers ProggyClean (no Hangul) before the
// main platform window - and therefore the DX11 font atlas texture - is created.
// Two ways to get Korean (DNT uistring text) support:
//
//   A) RECOMMENDED - pre-init hook (one small documented edit in ImWindow, see
//      research/IMWINDOW_GUIDE.md section "Fonts"):
//        define IMW_CUSTOM_FONTS(io) dntui::install_fonts_before_init(io)
//      then ImWindow::Init() calls our hook instead of AddFontDefault().  Our
//      first font becomes Fonts[0], i.e. the default font of every ImWindow
//      context, and the atlas is built once with the right glyphs.
//
//   B) NO-LIB-EDIT fallback - call dntui::install_fonts(mgr) right after
//      mgr.Init() (before the first Run()): it appends the UI/mono fonts,
//      calls mgr.RegenFontTexture() (rebuilds the DX11 font texture in place)
//      and points io.FontDefault + every secondary window context at the UI font.
//      Limitation: the transient drag-preview window keeps Fonts[0] (ProggyClean).
//
//   C) Do nothing: the default ImGui font is used (Latin only, Hangul shows as
//      missing glyphs).
#pragma once

#include <cstdint>

#include "ui_imgui.hpp"

namespace ImWindow { class ImwWindowManager; }

namespace dntui {

// ImU32 in ImGui's native 0xAABBGGRR byte order from a 0xRRGGBB literal.
constexpr ImU32 hex_rgb(std::uint32_t rrggbb, std::uint32_t alpha = 0xFFu) {
    return (alpha << 24) | ((rrggbb & 0xFFu) << 16) | (rrggbb & 0xFF00u) | ((rrggbb >> 16) & 0xFFu);
}

// ImVec4 from a 0xRRGGBB literal.
inline ImVec4 hex_vec4(std::uint32_t rrggbb, float alpha = 1.0f) {
    return ImVec4(static_cast<float>((rrggbb >> 16) & 0xFFu) / 255.0f,
                  static_cast<float>((rrggbb >> 8) & 0xFFu) / 255.0f,
                  static_cast<float>(rrggbb & 0xFFu) / 255.0f, alpha);
}

// ---------------------------------------------------------------------------
// Palette (ImU32 / 0xAABBGGRR).  All values come from dnt-viewer.css and
// DntGrid so the C++ UI matches the originals' look.
// ---------------------------------------------------------------------------
namespace palette {

// surfaces
inline constexpr ImU32 bg                    = hex_rgb(0x1c1c1c); // app / grid background
inline constexpr ImU32 panel                 = hex_rgb(0x1e1e1e);
inline constexpr ImU32 text_area_bg          = hex_rgb(0x202020); // virtual text view
inline constexpr ImU32 details_bg            = hex_rgb(0x222222);
inline constexpr ImU32 toolbar_bg            = hex_rgb(0x262626);
inline constexpr ImU32 border                = hex_rgb(0x3a3a3a);
inline constexpr ImU32 border_strong         = hex_rgb(0x505050);

// grid header
inline constexpr ImU32 header_bg             = hex_rgb(0x2e2e2e);
inline constexpr ImU32 header_hover          = hex_rgb(0x3a3a3a);
inline constexpr ImU32 header_border         = hex_rgb(0x171717);
inline constexpr ImU32 header_sep            = hex_rgb(0x4a4a4a); // column separator line (visible on #2e2e2e)
inline constexpr ImU32 header_sep_hover      = hex_rgb(0x5b9bd5); // separator / header bottom edge hovered (2 px)
inline constexpr ImU32 header_sep_active     = hex_rgb(0x9fd0ff); // separator being dragged (2 px)
inline constexpr ImU32 header_text           = hex_rgb(0xf0f0f0);

// grid rows / cells
inline constexpr ImU32 row_even              = hex_rgb(0x1e1e1e);
inline constexpr ImU32 row_odd               = hex_rgb(0x242424);
inline constexpr ImU32 row_hover             = hex_rgb(0x2c3540);
inline constexpr ImU32 selection             = hex_rgb(0x2b5c8f); // focused selection
inline constexpr ImU32 selection_unfocused   = hex_rgb(0x33475c);
inline constexpr ImU32 selection_cell_border = hex_rgb(0x5b9bd5);
inline constexpr ImU32 cell_sep              = hex_rgb(0x2a2a2a);
inline constexpr ImU32 text                  = hex_rgb(0xe3e3e3);
inline constexpr ImU32 text_selected         = hex_rgb(0xffffff);
inline constexpr ImU32 label                 = hex_rgb(0xdcdcdc);
inline constexpr ImU32 info                  = hex_rgb(0xe8e8e8);
inline constexpr ImU32 detail                = hex_rgb(0xd0d0d0);
inline constexpr ImU32 text_disabled         = hex_rgb(0x8a8a8a);
inline constexpr ImU32 placeholder           = hex_rgb(0xa0a0a0);
inline constexpr ImU32 link                  = hex_rgb(0x9fd0ff);
inline constexpr ImU32 accent                = hex_rgb(0x2b5c8f);

// search match highlight inside the text view / grid tooltip
inline constexpr ImU32 search_highlight       = hex_rgb(0x6b5a1f);
inline constexpr ImU32 search_highlight_text  = hex_rgb(0xffffff);
inline constexpr ImU32 subtle_bg              = hex_rgb(0x2a2a2a);

// type badges (header pills): color = background, text = #f2f2f2
inline constexpr ImU32 badge_text_fg         = hex_rgb(0xf2f2f2);
inline constexpr ImU32 badge_gray            = hex_rgb(0x4a4a4a); // "#" / "l" / no type
inline constexpr ImU32 badge_string          = hex_rgb(0x3d5a80); // 't' string
inline constexpr ImU32 badge_int             = hex_rgb(0x44603f); // '#' int
inline constexpr ImU32 badge_float           = hex_rgb(0x6a4c33); // 'f' float
inline constexpr ImU32 badge_bool            = hex_rgb(0x5d4372); // 'b' bool
inline constexpr ImU32 badge_uitext          = hex_rgb(0x2e7d5b); // 't' uistring text mode

// buttons
inline constexpr ImU32 button                = hex_rgb(0x3a3a3a);
inline constexpr ImU32 button_hover          = hex_rgb(0x4a4a4a);
inline constexpr ImU32 button_pressed        = hex_rgb(0x2f2f2f);
inline constexpr ImU32 button_border         = hex_rgb(0x505050);
inline constexpr ImU32 button_text           = hex_rgb(0xeeeeee);
inline constexpr ImU32 button_disabled       = hex_rgb(0x2a2a2a);
inline constexpr ImU32 button_disabled_text  = hex_rgb(0x7a7a7a);

// inputs
inline constexpr ImU32 input_bg              = hex_rgb(0x141414);
inline constexpr ImU32 input_border          = hex_rgb(0x4a4a4a);
inline constexpr ImU32 input_border_focus    = hex_rgb(0x2b5c8f);
inline constexpr ImU32 input_text            = hex_rgb(0xeeeeee);

// scrollbars
inline constexpr ImU32 scrollbar_track       = hex_rgb(0x232323);
inline constexpr ImU32 scrollbar_thumb       = hex_rgb(0x555555);
inline constexpr ImU32 scrollbar_thumb_hover = hex_rgb(0x7a7a7a);
inline constexpr ImU32 scrollbar_thumb_active= hex_rgb(0x8c8c8c);
inline constexpr ImU32 scrollbar_corner      = hex_rgb(0x2e2e2e);

// log severities
inline constexpr ImU32 log_info              = hex_rgb(0xdcdcdc);
inline constexpr ImU32 log_warn              = hex_rgb(0xe0b050);
inline constexpr ImU32 log_error             = hex_rgb(0xf06a6a);
inline constexpr ImU32 log_debug             = hex_rgb(0x9a9a9a);

} // namespace palette

// Applies the dark theme to an ImGuiStyle (defaults to the current context's style).
void apply_theme(ImGuiStyle* style = nullptr);

// Applies ImWindow-specific chrome colors (tab colors, docking highlight) to the
// window manager's Config.  Call once after ImwWindowManager::Init().
void apply_window_manager_theme(ImWindow::ImwWindowManager& mgr);

// ---------------------------------------------------------------------------
// Fonts
// ---------------------------------------------------------------------------
struct Fonts {
    ImFont* ui   = nullptr; // UI text: Segoe UI + merged Malgun Gothic Hangul (Malgun primary fallback) or atlas default
    ImFont* mono = nullptr; // cells/text view: Consolas + merged Malgun Hangul
    bool    korean = false; // true when Hangul syllables are part of the atlas
    bool    custom = false; // true when at least one TTF file was loaded
};

struct FontOptions {
    float ui_size   = 15.0f; // pixels; scale by dpi/96 when DPI aware
    float mono_size = 15.0f; // 0 => reuse ui font for mono
    bool  korean    = true;  // load Hangul glyph ranges (adds ~11k glyphs per set)
    // Optional overrides; when null the helper looks in %WINDIR%\Fonts.
    // ui_ttf: explicit UI face used as PRIMARY with full ranges (no Segoe UI / no merge).
    //         When null the UI font is Segoe UI (Latin/punctuation, real "\" glyph) +
    //         Malgun Gothic merged for Hangul only; if segoeui.ttf is missing it falls back
    //         to Malgun Gothic primary.
    const wchar_t* ui_ttf     = nullptr; // default: Segoe UI + Malgun Gothic (Hangul)
    const wchar_t* mono_ttf   = nullptr; // default: consola.ttf
    const wchar_t* korean_ttf = nullptr; // Hangul donor merged into UI/mono; default: malgun.ttf
    const wchar_t* font_dir   = nullptr; // default: %WINDIR%\Fonts
};

// Fonts configured by the last add_fonts()/install_fonts()/install_fonts_before_init() call.
const Fonts& fonts();
ImFont* ui_font();   // nullptr when no custom font is loaded
ImFont* mono_font(); // nullptr when no custom font is loaded

// Balanced push/pop helpers; push_ui_font()/push_mono_font() fall back to the
// current default font when no custom font is available.
void push_ui_font();
void push_mono_font();
void pop_font();

// Adds fonts to io.Fonts (does NOT Build or upload).  Safe to call again: each
// call appends a new set and updates the fonts() registry.
Fonts add_fonts(ImGuiIO& io, const FontOptions& opt = {});

// Route B (no lib edit): call right after ImwWindowManager::Init() and before
// the first Run().  Rebuilds the DX11 font texture via ImwWindowManager::RegenFontTexture().
bool install_fonts(ImWindow::ImwWindowManager& mgr, const FontOptions& opt = {});

// Route A hook (IMW_CUSTOM_FONTS): called from ImwWindowManager::Init() before
// the main platform window is created, so the first frame already uses Malgun.
// `io` must be the main context's IO; ImWindow then calls io.Fonts->Build().
void install_fonts_before_init(ImGuiIO& io); // 15 px UI + 15 px mono
void install_fonts_before_init_ex(ImGuiIO& io, float ui_size, float mono_size);

// True when a file exists (wchar path).
bool file_exists_w(const wchar_t* path);

} // namespace dntui
