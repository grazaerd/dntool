#ifndef DNT_VIEWERS_UI_LAYOUT_HPP
#define DNT_VIEWERS_UI_LAYOUT_HPP

// Dragon Nest Eternity Engine UI dialog layout parser (.ui files).
//
// Binary layout (little-endian, Windows x86/x64 native struct serialization via CStream):
//   Header (1024 bytes):
//     char   magic[256]      "Eternity Engine UI File 0.3\0..."
//     int32  version         file version (observed 0x0102; 0x0101 was the old layout)
//     int32  template_count
//     int32  control_count
//     int32  font_count      (old 0x0101 layout only)
//     byte   reserved[1024 - 272]
//   DialogInfo:
//     uint32 version (0x0101..0x0106), versions evolve by adding fields; every element is
//     serialized raw (no padding), bool = 1 byte, BOOL = 4 bytes, enum/int = 4 bytes.
//     align_hori(i32), align_vert(i32), coord(4xf32), color(u32),
//     dlg_texture[260], ui_texture[260], frame_left/top/right/bottom(i32),
//     [old versions: frame_width/frame_height, open/close sound names],
//     modal(bool), sound(bool), lock_scaling(bool).
//   Template[template_count]:
//     uint32 version (0x0101/0x0102), LP string name (u32 length incl. NUL, bytes),
//     int32 element_count, Element[element_count],
//     [version >= 0x0102] bool exist_template_texture.
//   Element (versions 0x0101..0x010b):
//     texture_color, font_color, [shadow_font_color], uv(4xf32),
//     [texture_width, texture_height, delay_time], font_format(u32),
//     font_index(i32), [font_height(i32)], shadow_font(bool),
//     [font_hori_offset, font_vert_offset], [draw_type(i32), weight(i32), alpha_weight(f32)],
//     [global_blur_alpha_weight], [template_uv(4xf32)].
//     Colors: old SUIColor = 6 state DWORDs + current DWORD (rawness in early versions);
//     newer SUIColorEx = version 0x0101, current DWORD, 6 state DWORDs.
//   Control[control_count]:
//     uint32 version (0x0101..0x0113), type(i32 UI_CONTROL_TYPE), id, hot_key,
//     template_index, default_control(BOOL), coord(4xf32), name[32],
//     custom_control_id, [version >= 0x0103 tooltip_string_index],
//     [version >= 0x0110 init_state], then a type-specific property block:
//     uint32 property_version followed by fields (see ui_layout.cpp; versions 0x0101+).
//
// The shipped client files are newer than the reference headers for a few property blocks;
// the extra versions (Button 0x0108 = 128-byte sound buffer, RadioButton 0x0109 = 64-byte sound
// buffer, ListBox 0x0103 trailing bool, ListBoxEx 0x0103 trailing bool / 0x0104 trailing 5 bytes,
// ProgressBar 0x0102 trailing bool) are parsed and preserved verbatim.
//
// Control coordinates and the dialog coord are normalized fractions of the design resolution
// 1024x768 (DEFAULT_UI_SCREEN_WIDTH/HEIGHT): center = ((x + 0.5) * 1024, (y + 0.5) * 768).
// Text strings are uistring.xml message ids (category 1) resolved through dnt::UiStringLookup.
//
// Parsing is strict and allocation-safe: unsupported versions, negative/invalid counts/strings,
// truncated fields and trailing bytes are reported through UiParseResult::error.

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dnt {
class UiStringLookup;
}

namespace dnt::viewers {

inline constexpr std::uint32_t UI_FILE_HEADER_SIZE = 1024;
inline constexpr std::uint32_t UI_FILE_VERSION_OLD = 0x0101;
inline constexpr std::uint32_t UI_FILE_VERSION = 0x0102;
inline constexpr int UI_STATE_COUNT = 6;
inline constexpr int UI_MAX_PATH = 260;
inline constexpr float UI_DESIGN_WIDTH = 1024.0f;
inline constexpr float UI_DESIGN_HEIGHT = 768.0f;

enum class UiAlignHori : std::int32_t {
    None = 0,
    Left = 1,
    Center = 2,
    Right = 3,
    LeftFixed = 4,
    RightFixed = 5,
};

enum class UiAlignVert : std::int32_t {
    None = 0,
    Top = 1,
    Center = 2,
    Bottom = 3,
};

enum class UiControlType : std::int32_t {
    Static = 0,
    Button = 1,
    CheckBox = 2,
    RadioButton = 3,
    ComboBox = 4,
    Slider = 5,
    EditBox = 6,
    ImeEditBox = 7,
    ListBox = 8,
    ScrollBar = 9,
    ProgressBar = 10,
    Custom = 11,
    TextBox = 12,
    TextureControl = 13,
    HtmlTextBox = 14,
    TreeControl = 15,
    QuestTreeControl = 16,
    Animation = 17,
    LineEditBox = 18,
    LineImeEditBox = 19,
    MovieControl = 20,
    ListBoxEx = 21,
    MenuList = 22,
    Count = 23,
};

enum class UiControlState : std::int32_t {
    Normal = 0,
    Disabled = 1,
    Hidden = 2,
    Focus = 3,
    MouseEnter = 4,
    Pressed = 5,
    Count = 6,
};

enum class UiButtonType : std::int32_t { Click = 0, Toggle = 1 };

enum class UiButtonSound : std::int32_t { None = 0, Ok = 1, Cancel = 2, Page = 3 };

enum class UiTextBoxVariable : std::int32_t { None = 0, Width = 1, Height = 2, Both = 3 };

enum class UiAnimationPlayTime : std::int32_t { PerFrame = 0, PerAction = 1 };

struct UiCoord {
    float x = 0.0f;
    float y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
};

// SUIColor (raw, no version): state[6] then current.
struct UiColor {
    std::array<std::uint32_t, UI_STATE_COUNT> states{};
    std::uint32_t current = 0xffffffffu;
};

// SUIColorEx: version (0x0101), current DWORD, state[6] DWORDs.
struct UiColorEx {
    std::uint32_t version = 0;
    std::array<std::uint32_t, UI_STATE_COUNT> states{};
    std::uint32_t current = 0xffffffffu;
};

struct UiElement {
    std::uint32_t version = 0;
    UiColorEx texture_color;
    UiColorEx font_color;
    UiColorEx shadow_font_color;
    UiCoord uv; // atlas/parent texture UV rect (x, y, width, height fraction)
    float texture_width = 0.0f;
    float texture_height = 0.0f;
    float delay_time = 0.0f;
    std::uint32_t font_format = 0x00000005; // DT_CENTER | DT_VCENTER default
    std::int32_t font_index = 0;
    std::int32_t font_height = 0;
    bool shadow_font = false;
    float font_hori_offset = 0.0f;
    float font_vert_offset = 0.0f;
    std::int32_t draw_type = 0; // SFontDrawEffectInfo: NORMAL/SHADOW/STROKE/GLOW...
    std::int32_t weight = 1;
    float alpha_weight = 1.5f;
    float global_blur_alpha_weight = 0.0f;
    UiCoord template_uv; // UV rect on the template texture (UIT_<name>.dds)
};

struct UiTemplate {
    std::uint32_t version = 0;
    std::string name;
    std::vector<UiElement> elements;
    bool exist_template_texture = false;
};

struct UiDialogInfo {
    std::uint32_t version = 0;
    UiAlignHori align_hori = UiAlignHori::None;
    UiAlignVert align_vert = UiAlignVert::None;
    UiCoord coord;
    std::uint32_t color = 0xffffffffu;
    std::string dlg_texture_name; // background texture (9-slice when a frame is set)
    std::string ui_texture_name;  // legacy shared control atlas (commented out in the client loader)
    std::int32_t frame_left = 0;
    std::int32_t frame_top = 0;
    std::int32_t frame_right = 0;
    std::int32_t frame_bottom = 0;
    bool modal_dialog = false;
    bool sound = false;
    bool lock_scaling_by_resolution = false;
};

// Flattened union of every type-specific property block (the client serializes a C union;
// which fields are valid is determined by UiControlProperty::type).
struct UiProperty {
    std::uint32_t version = 0;

    // Static / Button / CheckBox / RadioButton / TextureControl / MovieControl:
    std::int32_t string_index = 0;
    std::uint32_t font_format = 0;
    bool shadow_font = false;
    std::uint32_t font_color = 0xffffffffu;
    std::int32_t frame_left = 0;
    std::int32_t frame_top = 0;
    std::int32_t frame_right = 0;
    std::int32_t frame_bottom = 0;
    std::uint32_t shadow_font_color = 0xff000000u;
    bool process_input = false;
    std::uint32_t texture_color = 0xffffffffu;
    bool auto_tooltip = false;
    bool unknown_90cap = false;

    // Button / RadioButton:
    float move_offset_h = 0.0f;
    float move_offset_v = 0.0f;
    UiButtonType button_type = UiButtonType::Click;
    bool variable_width = false;
    float variable_width_length = 0.0f;
    std::int32_t button_id = 0;
    std::string sound_file;
    std::int32_t sound_enum = -1; // UIButtonSound enum for button v0x0103..0x0105
    std::int32_t button_group = 0;
    float space = 0.0f;
    std::int32_t align = 0;
    std::int32_t tab_id = 0;
    std::int32_t icon_index = 0;

    // Slider:
    std::int32_t min_value = 0;
    std::int32_t max_value = 0;

    // EditBox / ImeEditBox / LineEditBox / LineImeEditBox:
    float border = 0.0f;
    std::uint32_t text_color = 0;
    std::uint32_t sel_text_color = 0;
    std::uint32_t sel_back_color = 0;
    std::uint32_t caret_color = 0;
    bool password = false;
    std::uint32_t max_chars = 0;
    bool only_digit = false;
    float indicator_size = 0.0f;
    std::uint32_t comp_text_color = 0;
    std::uint32_t comp_back_color = 0;
    std::uint32_t comp_caret_color = 0;
    std::uint32_t candi_text_color = 0;
    std::uint32_t candi_back_color = 0;
    std::uint32_t candi_sel_text_color = 0;
    std::uint32_t candi_sel_back_color = 0;
    std::uint32_t indi_text_color = 0;
    std::uint32_t reading_text_color = 0;
    std::uint32_t reading_back_color = 0;
    std::uint32_t reading_sel_text_color = 0;
    std::uint32_t reading_sel_back_color = 0;

    // ComboBox / ListBox / ListBoxEx / TextBox / HtmlTextBox / TreeControl:
    float dropdown_size = 0.0f;
    float scroll_bar_size = 0.0f;
    std::int32_t scroll_bar_template = 0;
    bool multi_select = false;
    float margin = 0.0f;
    float line_space = 0.0f;
    std::string listbox_item_ui_file;
    std::int32_t select_frame_left = 0;
    std::int32_t select_frame_top = 0;
    std::int32_t select_frame_right = 0;
    std::int32_t select_frame_bottom = 0;
    bool extra_flag = false; // ListBox/ListBoxEx 0x0103+ / ProgressBar 0x0102 trailing bool
    std::array<std::uint8_t, 5> lbex_extra{}; // ListBoxEx 0x0104 trailing raw bytes (flags)

    // ProgressBar:
    float hori_border = 0.0f;
    float vert_border = 0.0f;

    // Custom:
    std::uint32_t custom_color = 0;

    // TextBox / HtmlTextBox / TreeControl / QuestTreeControl:
    bool vertical_scroll_bar = false;
    bool left_scroll_bar = false;
    UiAlignHori align_hori = UiAlignHori::None;
    UiAlignVert align_vert = UiAlignVert::None;
    UiTextBoxVariable variable_type = UiTextBoxVariable::None;
    bool roll_over = false;
    float indent_size = 0.0f;

    // TextureControl:
    std::string texture_file;

    // ScrollBar:
    float thumb_length = 0.0f;

    // Animation:
    bool loop = false;
    UiAnimationPlayTime play_time_type = UiAnimationPlayTime::PerFrame;
    std::int32_t time_per_action = 0;

    // MovieControl:
    float alpha_border_h = 0.0f;
    float alpha_border_v = 0.0f;
};

struct UiControlProperty {
    std::uint32_t version = 0;
    UiControlType type = UiControlType::Static;
    std::int32_t id = 0;
    std::int32_t hot_key = 0;
    std::int32_t template_index = 0;
    bool default_control = false;
    UiCoord coord;
    std::string name; // szUIName[32]
    std::int32_t custom_control_id = 0;
    std::int32_t tooltip_string_index = 0;
    std::int32_t init_state = 0; // 0 = normal, 1 = hidden, 2 = disabled
    UiProperty prop;
};

struct UiDocument {
    std::string magic; // trimmed header magic string
    std::uint32_t header_version = 0;
    std::int32_t template_count = 0;
    std::int32_t control_count = 0;
    std::int32_t font_count = 0; // old layout only
    UiDialogInfo dialog;
    std::vector<UiTemplate> templates;
    std::vector<UiControlProperty> controls;
    std::size_t bytes_consumed = 0;
    std::size_t file_size = 0;
    bool exact_size() const noexcept { return bytes_consumed == file_size; }
};

struct UiParseResult {
    std::optional<UiDocument> document;
    std::string error;
    bool ok() const noexcept { return document.has_value(); }
};

// Parses a .ui file. On failure `error` explains the problem and `document` is empty.
UiParseResult parse_ui(std::span<const std::uint8_t> data);

// Display names for enums / value formatters.
const char* to_string(UiControlType type);
const char* to_string(UiAlignHori align);
const char* to_string(UiAlignVert align);
const char* to_string(UiButtonType type);
const char* to_string(UiButtonSound sound);
const char* to_string(UiTextBoxVariable type);
const char* to_string(UiAnimationPlayTime time);
const char* to_string(UiControlState state);
// "AARRGGBB" hex of a D3DCOLOR/DWORD.
std::string format_ui_color(std::uint32_t argb);
// Human readable "x,y  WxH" in design pixels plus normalized floats.
std::string format_ui_coord(const UiCoord& c);

// Resolves the control's uistring message id (0 when the type has no string index).
std::int32_t ui_string_index(const UiControlProperty& control);
// Resolves the display text via `uistring` (empty when missing or id == 0).
std::string ui_resolve_text(const UiControlProperty& control, const dnt::UiStringLookup* uistring);
// Template index clamped like CEtUIDialog::GetTemplate (last template when out of range).
const UiTemplate* ui_template_for(const UiDocument& doc, const UiControlProperty& control);

// Builds a complete human-readable structure dump (header, dialog, templates, controls).
std::string build_ui_text(const UiDocument& doc, const std::string& fileName,
                          const dnt::UiStringLookup* uistring = nullptr);

} // namespace dnt::viewers

#endif
