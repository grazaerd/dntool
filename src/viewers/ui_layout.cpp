#include "viewers/ui_layout.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>

#include "dnt/uistring.hpp"

namespace dnt::viewers {

namespace {

constexpr const char* kUiMagic = "Eternity Engine UI File 0.3";

class Cursor {
public:
    Cursor(const std::uint8_t* data, std::size_t size) : data_(data), size_(size) {}

    bool ok() const noexcept { return ok_; }
    const std::string& error() const noexcept { return error_; }
    std::size_t pos() const noexcept { return pos_; }
    std::size_t remaining() const noexcept { return pos_ <= size_ ? size_ - pos_ : 0; }

    bool fail(const std::string& msg) {
        if (ok_) {
            ok_ = false;
            error_ = msg + " at offset " + std::to_string(pos_);
        }
        return false;
    }

    bool skip(std::size_t n) {
        if (n > remaining()) return fail("unexpected end of file");
        pos_ += n;
        return true;
    }

    bool bytes(void* dst, std::size_t n) {
        if (n > remaining()) return fail("unexpected end of file");
        if (n > 0) std::memcpy(dst, data_ + pos_, n);
        pos_ += n;
        return true;
    }

    std::uint8_t u8() {
        if (remaining() < 1) {
            fail("unexpected end of file");
            return 0;
        }
        return data_[pos_++];
    }

    bool b1() { return u8() != 0; }
    bool b32() { return u32() != 0; }

    std::uint32_t u32() {
        std::uint32_t v = 0;
        bytes(&v, 4);
        return v;
    }
    std::int32_t i32() { return static_cast<std::int32_t>(u32()); }
    float f32() {
        float v = 0.0f;
        bytes(&v, 4);
        return v;
    }
    UiCoord coord() {
        UiCoord c;
        c.x = f32();
        c.y = f32();
        c.width = f32();
        c.height = f32();
        return c;
    }

    // Fixed-size char array (NUL padded): returns the string up to the first NUL.
    std::string fixed(std::size_t n) {
        if (n > remaining()) {
            fail("unexpected end of file");
            return {};
        }
        std::string out(reinterpret_cast<const char*>(data_ + pos_), n);
        pos_ += n;
        const std::size_t z = out.find('\0');
        if (z != std::string::npos) out.resize(z);
        return out;
    }

    // CStream std::string: uint32 length (includes trailing NUL; 0 = empty) + raw bytes.
    std::string lp_string() {
        const std::uint32_t len = u32();
        if (!ok_) return {};
        if (len == 0) return {};
        if (len > remaining()) {
            fail("string length " + std::to_string(len) + " exceeds remaining data");
            return {};
        }
        std::string out(reinterpret_cast<const char*>(data_ + pos_), len);
        pos_ += len;
        const std::size_t z = out.find('\0');
        if (z != std::string::npos) out.resize(z);
        return out;
    }

private:
    const std::uint8_t* data_ = nullptr;
    std::size_t size_ = 0;
    std::size_t pos_ = 0;
    bool ok_ = true;
    std::string error_;
};

UiColor read_color_raw(Cursor& c) {
    UiColor col;
    for (int i = 0; i < UI_STATE_COUNT; ++i) col.states[static_cast<std::size_t>(i)] = c.u32();
    col.current = c.u32();
    return col;
}

void read_color_raw_into(Cursor& c, UiColorEx& out) {
    UiColor raw = read_color_raw(c);
    out.version = 0;
    out.states = raw.states;
    out.current = raw.current;
}

bool read_color_ex(Cursor& c, UiColorEx& out) {
    out.version = c.u32();
    if (!c.ok()) return false;
    if (out.version != 0x0101) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "unsupported SUIColorEx version 0x%04X", out.version);
        return c.fail(buf);
    }
    out.current = c.u32();
    for (int i = 0; i < UI_STATE_COUNT; ++i) out.states[static_cast<std::size_t>(i)] = c.u32();
    return c.ok();
}

bool parse_element(Cursor& c, UiElement& e) {
    e = UiElement{};
    e.version = c.u32();
    if (!c.ok()) return false;
    const std::uint32_t v = e.version;
    if (v < 0x0101 || v > 0x010b) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "unsupported SUIElement version 0x%04X", v);
        return c.fail(buf);
    }
    if (v <= 0x0105) {
        read_color_raw_into(c, e.texture_color);
        read_color_raw_into(c, e.font_color);
    } else {
        if (!read_color_ex(c, e.texture_color)) return false;
        if (!read_color_ex(c, e.font_color)) return false;
        if (v >= 0x0107 && !read_color_ex(c, e.shadow_font_color)) return false;
    }
    if (!c.ok()) return false;

    if (v <= 0x0105) {
        e.uv = c.coord();
        if (v >= 0x0104) {
            e.texture_width = c.f32();
            e.texture_height = c.f32();
        }
        if (v >= 0x0105) e.delay_time = c.f32();
        e.font_format = c.u32();
        e.font_index = c.i32();
        if (v == 0x0101) {
            e.font_height = c.i32();
            e.weight = c.i32(); // nFontWeight
            e.shadow_font = c.b1();
            c.b1(); // bItalic
        } else if (v == 0x0102) {
            e.shadow_font = c.b1();
        } else {
            e.font_height = c.i32();
            e.shadow_font = c.b1();
        }
    } else {
        e.uv = c.coord();
        e.texture_width = c.f32();
        e.texture_height = c.f32();
        e.delay_time = c.f32();
        e.font_format = c.u32();
        e.font_index = c.i32();
        e.font_height = c.i32();
        e.shadow_font = c.b1();
        if (v >= 0x0108) {
            e.font_hori_offset = c.f32();
            e.font_vert_offset = c.f32();
        }
        if (v >= 0x0109) {
            e.draw_type = c.i32();
            e.weight = c.i32();
            e.alpha_weight = c.f32();
        }
        if (v >= 0x010a) e.global_blur_alpha_weight = c.f32();
        if (v >= 0x010b) e.template_uv = c.coord();
    }
    if (!c.ok()) return false;
    if (v <= 0x0108 && e.shadow_font) e.draw_type = 1; // Load_08 mapped bShadowFont to SHADOW
    return c.ok();
}

bool parse_template(Cursor& c, UiTemplate& t) {
    t = UiTemplate{};
    t.version = c.u32();
    if (!c.ok()) return false;
    if (t.version != 0x0101 && t.version != 0x0102) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "unsupported CEtUITemplate version 0x%04X", t.version);
        return c.fail(buf);
    }
    t.name = c.lp_string();
    if (!c.ok()) return false;
    const std::int32_t count = c.i32();
    if (!c.ok()) return false;
    if (count < 0 || static_cast<std::size_t>(count) > c.remaining()) {
        return c.fail("invalid template element count " + std::to_string(count));
    }
    t.elements.reserve(static_cast<std::size_t>(count));
    for (std::int32_t i = 0; i < count; ++i) {
        UiElement e;
        if (!parse_element(c, e)) return false;
        t.elements.push_back(std::move(e));
    }
    if (t.version > 0x0101) t.exist_template_texture = c.b1();
    return c.ok();
}

bool parse_dialog_info(Cursor& c, UiDialogInfo& d) {
    d = UiDialogInfo{};
    d.version = c.u32();
    if (!c.ok()) return false;
    if (d.version < 0x0101 || d.version > 0x0106) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "unsupported SUIDialogInfo version 0x%04X", d.version);
        return c.fail(buf);
    }
    d.align_hori = static_cast<UiAlignHori>(c.i32());
    d.align_vert = static_cast<UiAlignVert>(c.i32());
    d.coord = c.coord();
    d.color = c.u32();
    d.dlg_texture_name = c.fixed(UI_MAX_PATH);
    d.ui_texture_name = c.fixed(UI_MAX_PATH);
    if (d.version <= 0x0104) {
        c.skip(8); // frame width/height (old layout)
    }
    d.frame_left = c.i32();
    d.frame_top = c.i32();
    d.frame_right = c.i32();
    d.frame_bottom = c.i32();
    if (d.version == 0x0102 || d.version == 0x0103) {
        c.skip(2 * UI_MAX_PATH); // open/close sound file names
    }
    if (d.version == 0x0103) {
        d.modal_dialog = c.b1();
    } else if (d.version >= 0x0104) {
        d.modal_dialog = c.b1();
        d.sound = c.b1();
        if (d.version == 0x0106) d.lock_scaling_by_resolution = c.b1();
    }
    return c.ok();
}

// ---------------------------------------------------------------------------
// Type-specific property blocks (SUIControlProperty union members).
// Each block starts with its own uint32 version.
// ---------------------------------------------------------------------------

bool parse_static_prop(Cursor& c, UiProperty& p) {
    p.version = c.u32();
    if (!c.ok()) return false;
    const std::uint32_t v = p.version;
    auto base = [&]() {
        p.string_index = c.i32();
        p.font_format = c.u32();
        p.shadow_font = c.b32();
        p.font_color = c.u32();
    };
    auto frames = [&]() {
        p.frame_left = c.i32();
        p.frame_top = c.i32();
        p.frame_right = c.i32();
        p.frame_bottom = c.i32();
    };
    switch (v) {
        case 0x0101:
            base();
            break;
        case 0x0102:
            base();
            c.b1(); // bVariableWidth (skipped)
            break;
        case 0x0103:
            base();
            c.b1(); // bVariableWidth
            c.f32(); // fVariableWidthLength
            break;
        case 0x0104:
            base();
            frames();
            break;
        case 0x0105:
            base();
            frames();
            p.shadow_font_color = c.u32();
            break;
        case 0x0106:
            base();
            frames();
            p.shadow_font_color = c.u32();
            p.process_input = c.b1();
            break;
        case 0x0107:
            base();
            frames();
            p.shadow_font_color = c.u32();
            p.process_input = c.b1();
            p.texture_color = c.u32();
            break;
        case 0x0108:
            base();
            frames();
            p.shadow_font_color = c.u32();
            p.process_input = c.b1();
            p.texture_color = c.u32();
            p.auto_tooltip = c.b1();
            break;
        case 0x0109:
            base();
            frames();
            p.shadow_font_color = c.u32();
            p.process_input = c.b1();
            p.texture_color = c.u32();
            p.auto_tooltip = c.b1();
            p.unknown_90cap = c.b1();
            break;
        default: {
            char buf[96];
            std::snprintf(buf, sizeof(buf), "unsupported SUIStaticProperty version 0x%04X", v);
            return c.fail(buf);
        }
    }
    return c.ok();
}

bool parse_button_prop(Cursor& c, UiProperty& p) {
    p.version = c.u32();
    if (!c.ok()) return false;
    const std::uint32_t v = p.version;
    auto head = [&]() {
        p.string_index = c.i32();
        p.move_offset_h = c.f32();
        p.move_offset_v = c.f32();
        p.button_type = static_cast<UiButtonType>(c.i32());
    };
    switch (v) {
        case 0x0101:
            head();
            break;
        case 0x0102:
            head();
            p.sound_file = c.fixed(32);
            break;
        case 0x0103:
            head();
            p.sound_enum = c.i32();
            break;
        case 0x0104:
            head();
            p.sound_enum = c.i32();
            p.variable_width = c.b1();
            p.variable_width_length = c.f32();
            break;
        case 0x0105:
            head();
            p.sound_enum = c.i32();
            p.variable_width = c.b1();
            p.variable_width_length = c.f32();
            p.button_id = c.i32();
            break;
        case 0x0106:
            head();
            p.variable_width = c.b1();
            p.variable_width_length = c.f32();
            p.button_id = c.i32();
            p.sound_file = c.fixed(32);
            break;
        case 0x0107:
            head();
            p.variable_width = c.b1();
            p.variable_width_length = c.f32();
            p.button_id = c.i32();
            p.sound_file = c.fixed(32);
            p.auto_tooltip = c.b1();
            break;
        case 0x0108:
            head();
            p.variable_width = c.b1();
            p.variable_width_length = c.f32();
            p.button_id = c.i32();
            p.sound_file = c.fixed(128);
            p.auto_tooltip = c.b1();
            break;
        default: {
            char buf[96];
            std::snprintf(buf, sizeof(buf), "unsupported SUIButtonProperty version 0x%04X", v);
            return c.fail(buf);
        }
    }
    return c.ok();
}

bool parse_checkbox_prop(Cursor& c, UiProperty& p) {
    p.version = c.u32();
    if (!c.ok()) return false;
    if (p.version != 0x0101) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "unsupported SUICheckBoxProperty version 0x%04X", p.version);
        return c.fail(buf);
    }
    p.string_index = c.i32();
    p.space = c.f32();
    p.align = c.i32();
    return c.ok();
}

bool parse_radio_prop(Cursor& c, UiProperty& p) {
    p.version = c.u32();
    if (!c.ok()) return false;
    const std::uint32_t v = p.version;
    auto head = [&]() {
        p.string_index = c.i32();
        p.button_group = c.i32();
        p.space = c.f32();
        p.align = c.i32();
        p.tab_id = c.i32();
    };
    switch (v) {
        case 0x0101:
            head();
            break;
        case 0x0102:
            head();
            p.icon_index = c.i32();
            break;
        case 0x0103:
            head();
            p.icon_index = c.i32();
            c.f32(); // fFontHoriOffset (legacy skip)
            c.f32(); // fFontVertOffset (legacy skip)
            break;
        case 0x0104:
            head();
            p.icon_index = c.i32();
            break;
        case 0x0105:
            head();
            p.icon_index = c.i32();
            p.sound_file = c.fixed(32);
            break;
        case 0x0106:
            head();
            p.icon_index = c.i32();
            p.sound_file = c.fixed(32);
            p.move_offset_h = c.f32();
            p.move_offset_v = c.f32();
            break;
        case 0x0107:
            head();
            p.icon_index = c.i32();
            p.sound_file = c.fixed(32);
            p.move_offset_h = c.f32();
            p.move_offset_v = c.f32();
            p.variable_width_length = c.f32();
            break;
        case 0x0108:
            head();
            p.icon_index = c.i32();
            p.sound_file = c.fixed(32);
            p.move_offset_h = c.f32();
            p.move_offset_v = c.f32();
            p.variable_width_length = c.f32();
            p.auto_tooltip = c.b1();
            break;
        case 0x0109:
            head();
            p.icon_index = c.i32();
            p.sound_file = c.fixed(64);
            p.move_offset_h = c.f32();
            p.move_offset_v = c.f32();
            p.variable_width_length = c.f32();
            p.auto_tooltip = c.b1();
            break;
        default: {
            char buf[96];
            std::snprintf(buf, sizeof(buf), "unsupported SUIRadioButtonProperty version 0x%04X", v);
            return c.fail(buf);
        }
    }
    return c.ok();
}

bool parse_slider_prop(Cursor& c, UiProperty& p) {
    p.version = c.u32();
    if (!c.ok()) return false;
    if (p.version != 0x0101) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "unsupported SUISliderProperty version 0x%04X", p.version);
        return c.fail(buf);
    }
    p.min_value = c.i32();
    p.max_value = c.i32();
    return c.ok();
}

bool parse_editbox_prop(Cursor& c, UiProperty& p) {
    p.version = c.u32();
    if (!c.ok()) return false;
    const std::uint32_t v = p.version;
    if (v < 0x0101 || v > 0x0103) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "unsupported SUIEditBoxProperty version 0x%04X", v);
        return c.fail(buf);
    }
    p.space = c.f32();
    p.border = c.f32();
    p.text_color = c.u32();
    p.sel_text_color = c.u32();
    p.sel_back_color = c.u32();
    p.caret_color = c.u32();
    p.password = c.b32();
    if (v >= 0x0102) p.max_chars = c.u32();
    if (v >= 0x0103) p.only_digit = c.b32();
    return c.ok();
}

bool parse_imeeditbox_prop(Cursor& c, UiProperty& p) {
    p.version = c.u32();
    if (!c.ok()) return false;
    const std::uint32_t v = p.version;
    if (v != 0x0101 && v != 0x0102) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "unsupported SUIIMEEditBoxProperty version 0x%04X", v);
        return c.fail(buf);
    }
    p.space = c.f32();
    p.border = c.f32();
    p.text_color = c.u32();
    p.sel_text_color = c.u32();
    p.sel_back_color = c.u32();
    p.caret_color = c.u32();
    p.password = c.b32();
    p.indicator_size = c.f32();
    p.comp_text_color = c.u32();
    p.comp_back_color = c.u32();
    p.comp_caret_color = c.u32();
    p.candi_text_color = c.u32();
    p.candi_back_color = c.u32();
    p.candi_sel_text_color = c.u32();
    p.candi_sel_back_color = c.u32();
    p.indi_text_color = c.u32();
    p.reading_text_color = c.u32();
    p.reading_back_color = c.u32();
    p.reading_sel_text_color = c.u32();
    p.reading_sel_back_color = c.u32();
    if (v >= 0x0102) p.max_chars = c.u32();
    return c.ok();
}

bool parse_combobox_prop(Cursor& c, UiProperty& p) {
    p.version = c.u32();
    if (!c.ok()) return false;
    const std::uint32_t v = p.version;
    if (v < 0x0101 || v > 0x0103) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "unsupported SUIComboBoxProperty version 0x%04X", v);
        return c.fail(buf);
    }
    p.move_offset_h = c.f32();
    p.move_offset_v = c.f32();
    p.dropdown_size = c.f32();
    p.scroll_bar_size = c.f32();
    p.scroll_bar_template = c.i32();
    if (v >= 0x0102) p.variable_width_length = c.f32();
    if (v >= 0x0103) p.line_space = c.f32();
    return c.ok();
}

bool parse_listbox_prop(Cursor& c, UiProperty& p) {
    p.version = c.u32();
    if (!c.ok()) return false;
    const std::uint32_t v = p.version;
    if (v < 0x0101 || v > 0x0103) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "unsupported SUIListBoxProperty version 0x%04X", v);
        return c.fail(buf);
    }
    p.scroll_bar_size = c.f32();
    p.scroll_bar_template = c.i32();
    p.multi_select = c.b32();
    p.border = c.f32();
    p.margin = c.f32();
    if (v >= 0x0102) p.line_space = c.f32();
    if (v >= 0x0103) p.extra_flag = c.b1();
    return c.ok();
}

bool parse_progress_prop(Cursor& c, UiProperty& p) {
    p.version = c.u32();
    if (!c.ok()) return false;
    if (p.version != 0x0101 && p.version != 0x0102) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "unsupported SUIProgressBarProperty version 0x%04X", p.version);
        return c.fail(buf);
    }
    p.hori_border = c.f32();
    p.vert_border = c.f32();
    if (p.version >= 0x0102) p.extra_flag = c.b1();
    return c.ok();
}

bool parse_custom_prop(Cursor& c, UiProperty& p) {
    p.version = c.u32();
    if (!c.ok()) return false;
    if (p.version != 0x0101) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "unsupported SUICustomProperty version 0x%04X", p.version);
        return c.fail(buf);
    }
    p.custom_color = c.u32();
    return c.ok();
}

bool parse_textbox_prop(Cursor& c, UiProperty& p) {
    p.version = c.u32();
    if (!c.ok()) return false;
    const std::uint32_t v = p.version;
    if (v < 0x0101 || v > 0x0107) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "unsupported SUITextBoxProperty version 0x%04X", v);
        return c.fail(buf);
    }
    if (v <= 0x0105) {
        p.vertical_scroll_bar = c.b1();
        p.scroll_bar_size = c.f32();
        p.scroll_bar_template = c.i32();
        c.b1(); // bUseMinThumbSize
        if (v == 0x0102) c.b1();
        if (v == 0x0105) c.f32(); // fThumbSize
        if (v >= 0x0102) {
            p.line_space = c.f32();
            p.align_hori = static_cast<UiAlignHori>(c.i32());
            p.align_vert = static_cast<UiAlignVert>(c.i32());
            if (v >= 0x0103) p.variable_type = static_cast<UiTextBoxVariable>(c.i32());
            if (v >= 0x0104) p.roll_over = c.b1();
        }
    } else if (v == 0x0106) {
        p.vertical_scroll_bar = c.b1();
        p.scroll_bar_size = c.f32();
        p.scroll_bar_template = c.i32();
        p.line_space = c.f32();
        p.align_hori = static_cast<UiAlignHori>(c.i32());
        p.align_vert = static_cast<UiAlignVert>(c.i32());
        p.variable_type = static_cast<UiTextBoxVariable>(c.i32());
        p.roll_over = c.b1();
    } else { // 0x0107
        p.vertical_scroll_bar = c.b1();
        p.left_scroll_bar = c.b1();
        p.scroll_bar_size = c.f32();
        p.scroll_bar_template = c.i32();
        p.line_space = c.f32();
        p.align_hori = static_cast<UiAlignHori>(c.i32());
        p.align_vert = static_cast<UiAlignVert>(c.i32());
        p.variable_type = static_cast<UiTextBoxVariable>(c.i32());
        p.roll_over = c.b1();
    }
    return c.ok();
}

bool parse_htmltextbox_prop(Cursor& c, UiProperty& p) {
    p.version = c.u32();
    if (!c.ok()) return false;
    const std::uint32_t v = p.version;
    if (v < 0x0101 || v > 0x0105) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "unsupported SUIHtmlTextBoxProperty version 0x%04X", v);
        return c.fail(buf);
    }
    if (v <= 0x0104) {
        p.vertical_scroll_bar = c.b1();
        p.scroll_bar_size = c.f32();
        p.scroll_bar_template = c.i32();
        if (v == 0x0101) {
            c.b1(); // bUseMinThumbSize
            c.b1(); // bVariableTextBox
            c.f32(); // fLineSpace (unused in 0x101 struct)
            c.i32(); // AllignHori (skipped)
            c.i32(); // AllignVert (skipped)
        } else if (v == 0x0102) {
            c.b1(); // bFixThumb
            c.f32(); // fThumbSize
            c.b1(); // bVariableTextBox
            c.f32(); // fLineSpace
            c.i32(); // AllignHori
            c.i32(); // AllignVert
        } else if (v == 0x0103) {
            c.b1(); // bVariableTextBox
            p.line_space = c.f32();
            c.i32(); // AllignHori
            c.i32(); // AllignVert
        }
    } else { // 0x0105
        p.vertical_scroll_bar = c.b1();
        p.scroll_bar_size = c.f32();
        p.scroll_bar_template = c.i32();
        p.left_scroll_bar = c.b1();
        p.line_space = c.f32();
        p.roll_over = c.b1();
    }
    return c.ok();
}

bool parse_texturecontrol_prop(Cursor& c, UiProperty& p) {
    p.version = c.u32();
    if (!c.ok()) return false;
    if (p.version != 0x0101 && p.version != 0x0102) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "unsupported SUITextureControlProperty version 0x%04X", p.version);
        return c.fail(buf);
    }
    p.string_index = c.i32();
    p.font_format = c.u32();
    p.shadow_font = c.b32();
    p.font_color = c.u32();
    if (p.version >= 0x0102) p.texture_file = c.fixed(32);
    return c.ok();
}

bool parse_treecontrol_prop(Cursor& c, UiProperty& p) {
    p.version = c.u32();
    if (!c.ok()) return false;
    const std::uint32_t v = p.version;
    if (v < 0x0101 || v > 0x0107) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "unsupported SUITreeControlProperty version 0x%04X", v);
        return c.fail(buf);
    }
    if (v <= 0x0105) {
        p.vertical_scroll_bar = c.b1();
        p.scroll_bar_size = c.f32();
        p.scroll_bar_template = c.i32();
        if (v <= 0x0105) c.b1(); // bUseMinThumbSize / bFixThumb
        if (v == 0x0104 || v == 0x0105) c.f32(); // fThumbSize
        p.line_space = c.f32();
        if (v >= 0x0102) {
            c.f32(); // fMainButtonSize
            c.f32(); // fSubButtonSize
            p.indent_size = c.f32();
            if (v >= 0x0103) c.f32(); // fBorderSize
            if (v >= 0x0105) c.f32(); // fStateSize
        }
    } else if (v == 0x0106) {
        p.vertical_scroll_bar = c.b1();
        p.scroll_bar_size = c.f32();
        p.scroll_bar_template = c.i32();
        p.line_space = c.f32();
        c.f32(); // fMainButtonSize
        c.f32(); // fSubButtonSize
        p.indent_size = c.f32();
        c.f32(); // fBorderSize
        c.f32(); // fStateSize
    } else { // 0x0107
        p.vertical_scroll_bar = c.b1();
        p.scroll_bar_size = c.f32();
        p.scroll_bar_template = c.i32();
        p.line_space = c.f32();
        p.indent_size = c.f32();
    }
    return c.ok();
}

bool parse_scrollbar_prop(Cursor& c, UiProperty& p) {
    p.version = c.u32();
    if (!c.ok()) return false;
    if (p.version == 0x0101) {
        c.f32(); // old fThumbSize
        c.b1();  // bfixableThumb
    } else if (p.version == 0x0102) {
        c.b1(); // bfixableThumb
    } else if (p.version == 0x0103) {
        p.thumb_length = c.f32();
    } else {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "unsupported SUIScrollBarProperty version 0x%04X", p.version);
        return c.fail(buf);
    }
    return c.ok();
}

bool parse_questtree_prop(Cursor& c, UiProperty& p) {
    p.version = c.u32();
    if (!c.ok()) return false;
    if (p.version != 0x0101) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "unsupported SUIQuestTreeControlProperty version 0x%04X", p.version);
        return c.fail(buf);
    }
    p.vertical_scroll_bar = c.b1();
    p.scroll_bar_size = c.f32();
    p.scroll_bar_template = c.i32();
    p.line_space = c.f32();
    p.indent_size = c.f32();
    return c.ok();
}

bool parse_animation_prop(Cursor& c, UiProperty& p) {
    p.version = c.u32();
    if (!c.ok()) return false;
    if (p.version == 0x0101) {
        p.loop = c.b1();
    } else if (p.version == 0x0102) {
        p.loop = c.b1();
        p.play_time_type = static_cast<UiAnimationPlayTime>(c.i32());
        p.time_per_action = c.i32();
    } else {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "unsupported SUIAnimationProperty version 0x%04X", p.version);
        return c.fail(buf);
    }
    return c.ok();
}

bool parse_lineedit_prop(Cursor& c, UiProperty& p) {
    p.version = c.u32();
    if (!c.ok()) return false;
    if (p.version != 0x0101 && p.version != 0x0102) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "unsupported SUILineEditBoxProperty version 0x%04X", p.version);
        return c.fail(buf);
    }
    p.text_color = c.u32();
    p.sel_text_color = c.u32();
    p.sel_back_color = c.u32();
    p.caret_color = c.u32();
    if (p.version >= 0x0102) p.line_space = c.f32();
    return c.ok();
}

bool parse_lineime_prop(Cursor& c, UiProperty& p) {
    p.version = c.u32();
    if (!c.ok()) return false;
    if (p.version != 0x0101 && p.version != 0x0102) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "unsupported SUILineIMEEditBoxProperty version 0x%04X", p.version);
        return c.fail(buf);
    }
    p.text_color = c.u32();
    p.sel_text_color = c.u32();
    p.sel_back_color = c.u32();
    p.caret_color = c.u32();
    p.comp_text_color = c.u32();
    p.comp_back_color = c.u32();
    p.comp_caret_color = c.u32();
    p.candi_text_color = c.u32();
    p.candi_back_color = c.u32();
    p.candi_sel_text_color = c.u32();
    p.candi_sel_back_color = c.u32();
    p.reading_text_color = c.u32();
    p.reading_back_color = c.u32();
    p.reading_sel_text_color = c.u32();
    p.reading_sel_back_color = c.u32();
    if (p.version >= 0x0102) p.line_space = c.f32();
    return c.ok();
}

bool parse_listboxex_prop(Cursor& c, UiProperty& p) {
    p.version = c.u32();
    if (!c.ok()) return false;
    const std::uint32_t v = p.version;
    if (v < 0x0101 || v > 0x0104) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "unsupported SUIListBoxExProperty version 0x%04X", v);
        return c.fail(buf);
    }
    p.scroll_bar_size = c.f32();
    p.scroll_bar_template = c.i32();
    p.multi_select = c.b32();
    p.border = c.f32();
    p.margin = c.f32();
    p.line_space = c.f32();
    p.listbox_item_ui_file = c.fixed(32);
    if (v >= 0x0102) {
        p.select_frame_left = c.i32();
        p.select_frame_top = c.i32();
        p.select_frame_right = c.i32();
        p.select_frame_bottom = c.i32();
    }
    if (v == 0x0103) {
        p.extra_flag = c.b1();
    } else if (v == 0x0104) {
        for (int i = 0; i < 5; ++i) p.lbex_extra[static_cast<std::size_t>(i)] = c.u8();
        p.extra_flag = p.lbex_extra[0] != 0;
    }
    return c.ok();
}

bool parse_movie_prop(Cursor& c, UiProperty& p) {
    p.version = c.u32();
    if (!c.ok()) return false;
    if (p.version != 0x0101) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "unsupported SUIMovieControlProperty version 0x%04X", p.version);
        return c.fail(buf);
    }
    p.alpha_border_h = c.f32();
    p.alpha_border_v = c.f32();
    return c.ok();
}

bool parse_control(Cursor& c, UiControlProperty& ctl) {
    ctl = UiControlProperty{};
    ctl.version = c.u32();
    if (!c.ok()) return false;
    const std::uint32_t v = ctl.version;
    const bool supported_version = (v >= 0x0101 && v <= 0x0109) || (v >= 0x0110 && v <= 0x0113);
    if (!supported_version) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "unsupported SUIControlProperty version 0x%04X", v);
        return c.fail(buf);
    }
    const std::int32_t raw_type = c.i32();
    if (!c.ok()) return false;
    if (raw_type < 0 || raw_type > static_cast<std::int32_t>(UiControlType::MenuList)) {
        return c.fail("invalid control type " + std::to_string(raw_type));
    }
    ctl.type = static_cast<UiControlType>(raw_type);
    ctl.id = c.i32();
    ctl.hot_key = c.i32();
    ctl.template_index = c.i32();
    ctl.default_control = c.b32();
    ctl.coord = c.coord();
    ctl.name = c.fixed(32);
    ctl.custom_control_id = c.i32();
    if (v >= 0x0103) ctl.tooltip_string_index = c.i32();
    if (v >= 0x0110) ctl.init_state = c.i32();
    if (!c.ok()) return false;

    auto type_allowed = [v](UiControlType t) {
        const int ti = static_cast<int>(t);
        if (ti == 22) return false; // UI_CONTROL_MENULIST has no loader branch
        switch (ti) {
            case 16: return v >= 0x0104; // quest tree
            case 17: return v >= 0x0105; // animation
            case 18: return v >= 0x0107; // line edit
            case 19: return v >= 0x0108; // line IME edit
            case 21: return v >= 0x0109; // listbox ex
            default: return true;
        }
    };
    if (!type_allowed(ctl.type)) {
        return c.fail("control type " + std::to_string(raw_type) + " not supported by control version " +
                      std::to_string(v));
    }
    // A few property blocks were added later: older outer versions serialize no bytes for them.
    if (ctl.type == UiControlType::ScrollBar && v == 0x0101) return true;
    if (ctl.type == UiControlType::Custom && v < 0x0109) return true;
    if (ctl.type == UiControlType::MovieControl && v < 0x0111) return true;

    bool ok = false;
    switch (ctl.type) {
        case UiControlType::Static: ok = parse_static_prop(c, ctl.prop); break;
        case UiControlType::Button: ok = parse_button_prop(c, ctl.prop); break;
        case UiControlType::CheckBox: ok = parse_checkbox_prop(c, ctl.prop); break;
        case UiControlType::RadioButton: ok = parse_radio_prop(c, ctl.prop); break;
        case UiControlType::ComboBox: ok = parse_combobox_prop(c, ctl.prop); break;
        case UiControlType::Slider: ok = parse_slider_prop(c, ctl.prop); break;
        case UiControlType::EditBox: ok = parse_editbox_prop(c, ctl.prop); break;
        case UiControlType::ImeEditBox: ok = parse_imeeditbox_prop(c, ctl.prop); break;
        case UiControlType::ListBox: ok = parse_listbox_prop(c, ctl.prop); break;
        case UiControlType::ScrollBar: ok = parse_scrollbar_prop(c, ctl.prop); break;
        case UiControlType::ProgressBar: ok = parse_progress_prop(c, ctl.prop); break;
        case UiControlType::Custom: ok = parse_custom_prop(c, ctl.prop); break;
        case UiControlType::TextBox: ok = parse_textbox_prop(c, ctl.prop); break;
        case UiControlType::TextureControl: ok = parse_texturecontrol_prop(c, ctl.prop); break;
        case UiControlType::HtmlTextBox: ok = parse_htmltextbox_prop(c, ctl.prop); break;
        case UiControlType::TreeControl: ok = parse_treecontrol_prop(c, ctl.prop); break;
        case UiControlType::QuestTreeControl: ok = parse_questtree_prop(c, ctl.prop); break;
        case UiControlType::Animation: ok = parse_animation_prop(c, ctl.prop); break;
        case UiControlType::LineEditBox: ok = parse_lineedit_prop(c, ctl.prop); break;
        case UiControlType::LineImeEditBox: ok = parse_lineime_prop(c, ctl.prop); break;
        case UiControlType::MovieControl: ok = parse_movie_prop(c, ctl.prop); break;
        case UiControlType::ListBoxEx: ok = parse_listboxex_prop(c, ctl.prop); break;
        default: return c.fail("unsupported control type " + std::to_string(raw_type));
    }
    return ok && c.ok();
}

// ---------------------------------------------------------------------------
// Text formatting helpers
// ---------------------------------------------------------------------------

void append_coord_norm(std::string& out, const UiCoord& c) {
    char buf[160];
    std::snprintf(buf, sizeof(buf), "norm(%.4f, %.4f, %.4f, %.4f) design(%.1f, %.1f, %.1fx%.1f)",
                  static_cast<double>(c.x), static_cast<double>(c.y), static_cast<double>(c.width),
                  static_cast<double>(c.height), static_cast<double>(c.x * UI_DESIGN_WIDTH),
                  static_cast<double>(c.y * UI_DESIGN_HEIGHT), static_cast<double>(c.width * UI_DESIGN_WIDTH),
                  static_cast<double>(c.height * UI_DESIGN_HEIGHT));
    out += buf;
}

void append_color(std::string& out, std::uint32_t argb) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "#%08X", argb);
    out += buf;
}

std::string sound_name(const UiProperty& p) {
    if (!p.sound_file.empty()) return p.sound_file;
    if (p.sound_enum >= 0) {
        switch (static_cast<UiButtonSound>(p.sound_enum)) {
            case UiButtonSound::None: return "UI_BUTTON_NONE";
            case UiButtonSound::Ok: return "UI_BUTTON_OK (UI_button_ok.wav)";
            case UiButtonSound::Cancel: return "UI_BUTTON_CANCEL (UI_button_cancel.wav)";
            case UiButtonSound::Page: return "UI_BUTTON_PAGE (UI_page_a.wav)";
            default: return "enum " + std::to_string(p.sound_enum);
        }
    }
    return {};
}

void append_string_ref(std::string& out, std::int32_t idx, const dnt::UiStringLookup* uistring) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "string=%d", idx);
    out += buf;
    if (idx > 0 && uistring != nullptr) {
        if (const std::optional<std::string> text = uistring->lookup(idx)) {
            out += " \"";
            for (char ch : *text) {
                if (ch == '\n' || ch == '\r') out += ' ';
                else out += ch;
            }
            out += "\"";
        }
    }
}

void append_element(const UiElement& e, std::string& out) {
    char buf[512];
    std::snprintf(buf, sizeof(buf), "v=0x%04X uv(%.4f,%.4f,%.4fx%.4f)", e.version, static_cast<double>(e.uv.x),
                  static_cast<double>(e.uv.y), static_cast<double>(e.uv.width), static_cast<double>(e.uv.height));
    out += buf;
    if (e.texture_width != 0.0f || e.texture_height != 0.0f) {
        std::snprintf(buf, sizeof(buf), " texSize(%.1fx%.1f)", static_cast<double>(e.texture_width),
                      static_cast<double>(e.texture_height));
        out += buf;
    }
    if (e.template_uv.width != 0.0f || e.template_uv.height != 0.0f || e.version >= 0x010b) {
        std::snprintf(buf, sizeof(buf), " templateUv(%.4f,%.4f,%.4fx%.4f)", static_cast<double>(e.template_uv.x),
                      static_cast<double>(e.template_uv.y), static_cast<double>(e.template_uv.width),
                      static_cast<double>(e.template_uv.height));
        out += buf;
    }
    std::snprintf(buf, sizeof(buf), " delay=%.3f", static_cast<double>(e.delay_time));
    out += buf;
    out += " texColor=";
    append_color(out, e.texture_color.current);
    out += "/normal ";
    append_color(out, e.texture_color.states[0]);
    out += " fontColor=";
    append_color(out, e.font_color.current);
    out += "/normal ";
    append_color(out, e.font_color.states[0]);
    out += " shadowColor=";
    append_color(out, e.shadow_font_color.states[0]);
    std::snprintf(buf, sizeof(buf), " font=%d h=%d fmt=0x%08X shadow=%s", e.font_index, e.font_height, e.font_format,
                  e.shadow_font ? "yes" : "no");
    out += buf;
    if (e.font_hori_offset != 0.0f || e.font_vert_offset != 0.0f) {
        std::snprintf(buf, sizeof(buf), " fontOff(%.3f,%.3f)", static_cast<double>(e.font_hori_offset),
                      static_cast<double>(e.font_vert_offset));
        out += buf;
    }
    if (e.draw_type != 0 || e.weight != 1 || e.alpha_weight != 1.5f || e.global_blur_alpha_weight != 0.0f) {
        std::snprintf(buf, sizeof(buf), " draw=%d weight=%d alphaW=%.2f blurW=%.2f", e.draw_type, e.weight,
                      static_cast<double>(e.alpha_weight), static_cast<double>(e.global_blur_alpha_weight));
        out += buf;
    }
}

void append_property(const UiControlProperty& ctl, std::string& out, const dnt::UiStringLookup* uistring) {
    const UiProperty& p = ctl.prop;
    char buf[256];
    auto add = [&](const char* text) { out += text; };
    switch (ctl.type) {
        case UiControlType::Static:
            append_string_ref(out, p.string_index, uistring);
            std::snprintf(buf, sizeof(buf), " | fontFmt=0x%08X", p.font_format);
            out += buf;
            out += " fontColor=";
            append_color(out, p.font_color);
            std::snprintf(buf, sizeof(buf), " shadow=%s frames=(%d,%d,%d,%d) unknown90=%s processInput=%s", p.shadow_font ? "yes" : "no",
                          p.frame_left, p.frame_top, p.frame_right, p.frame_bottom, p.unknown_90cap ? "yes" : "no",
                          p.process_input ? "yes" : "no");
            out += buf;
            out += " shadowColor=";
            append_color(out, p.shadow_font_color);
            out += " texColor=";
            append_color(out, p.texture_color);
            std::snprintf(buf, sizeof(buf), " autoTooltip=%s", p.auto_tooltip ? "yes" : "no");
            out += buf;
            break;
        case UiControlType::Button:
            append_string_ref(out, p.string_index, uistring);
            std::snprintf(buf, sizeof(buf), " | move=(%.4f,%.4f) btnType=%s", static_cast<double>(p.move_offset_h),
                          static_cast<double>(p.move_offset_v), to_string(p.button_type));
            out += buf;
            std::snprintf(buf, sizeof(buf), " varWidth=%s len=%.4f buttonID=%d", p.variable_width ? "yes" : "no",
                          static_cast<double>(p.variable_width_length), p.button_id);
            out += buf;
            if (!sound_name(p).empty()) {
                out += " sound=\"";
                out += sound_name(p);
                out += "\"";
            }
            std::snprintf(buf, sizeof(buf), " autoTooltip=%s", p.auto_tooltip ? "yes" : "no");
            out += buf;
            break;
        case UiControlType::CheckBox:
            append_string_ref(out, p.string_index, uistring);
            std::snprintf(buf, sizeof(buf), " | space=%.4f align=%d", static_cast<double>(p.space), p.align);
            out += buf;
            break;
        case UiControlType::RadioButton:
            append_string_ref(out, p.string_index, uistring);
            std::snprintf(buf, sizeof(buf), " | group=%d space=%.4f align=%d tabID=%d icon=%d", p.button_group,
                          static_cast<double>(p.space), p.align, p.tab_id, p.icon_index);
            out += buf;
            std::snprintf(buf, sizeof(buf), " move=(%.4f,%.4f) varLen=%.4f", static_cast<double>(p.move_offset_h),
                          static_cast<double>(p.move_offset_v), static_cast<double>(p.variable_width_length));
            out += buf;
            if (!sound_name(p).empty()) {
                out += " sound=\"";
                out += sound_name(p);
                out += "\"";
            }
            std::snprintf(buf, sizeof(buf), " autoTooltip=%s", p.auto_tooltip ? "yes" : "no");
            out += buf;
            break;
        case UiControlType::Slider:
            std::snprintf(buf, sizeof(buf), "min=%d max=%d", p.min_value, p.max_value);
            out += buf;
            break;
        case UiControlType::EditBox:
            std::snprintf(buf, sizeof(buf), "space=%.4f border=%.4f password=%s maxChars=%u onlyDigit=%s", static_cast<double>(p.space),
                          static_cast<double>(p.border), p.password ? "yes" : "no", p.max_chars, p.only_digit ? "yes" : "no");
            out += buf;
            out += " textColor=";
            append_color(out, p.text_color);
            out += " selText=";
            append_color(out, p.sel_text_color);
            out += " selBack=";
            append_color(out, p.sel_back_color);
            out += " caret=";
            append_color(out, p.caret_color);
            break;
        case UiControlType::ImeEditBox: {
            std::snprintf(buf, sizeof(buf), "space=%.4f border=%.4f password=%s indicator=%.3f maxChars=%u", static_cast<double>(p.space),
                          static_cast<double>(p.border), p.password ? "yes" : "no", static_cast<double>(p.indicator_size),
                          p.max_chars);
            out += buf;
            out += " text=";
            append_color(out, p.text_color);
            out += " caret=";
            append_color(out, p.caret_color);
            out += " compText=";
            append_color(out, p.comp_text_color);
            out += " candiText=";
            append_color(out, p.candi_text_color);
            out += " readingText=";
            append_color(out, p.reading_text_color);
            break;
        }
        case UiControlType::ComboBox:
            std::snprintf(buf, sizeof(buf), "move=(%.4f,%.4f) dropdown=%.4f scrollSize=%.4f scrollTpl=%d varLen=%.4f lineSpace=%.4f",
                          static_cast<double>(p.move_offset_h), static_cast<double>(p.move_offset_v),
                          static_cast<double>(p.dropdown_size), static_cast<double>(p.scroll_bar_size), p.scroll_bar_template,
                          static_cast<double>(p.variable_width_length), static_cast<double>(p.line_space));
            out += buf;
            break;
        case UiControlType::ListBox:
            std::snprintf(buf, sizeof(buf), "scrollSize=%.4f scrollTpl=%d multiSelect=%s border=%.4f margin=%.4f lineSpace=%.4f flag=%s",
                          static_cast<double>(p.scroll_bar_size), p.scroll_bar_template, p.multi_select ? "yes" : "no",
                          static_cast<double>(p.border), static_cast<double>(p.margin), static_cast<double>(p.line_space),
                          p.version >= 0x0103 ? (p.extra_flag ? "1" : "0") : "-");
            out += buf;
            break;
        case UiControlType::ListBoxEx:
            std::snprintf(buf, sizeof(buf),
                          "scrollSize=%.4f scrollTpl=%d multiSelect=%s border=%.4f margin=%.4f lineSpace=%.4f itemUI=\"%s\" "
                          "selectFrame=(%d,%d,%d,%d)",
                          static_cast<double>(p.scroll_bar_size), p.scroll_bar_template, p.multi_select ? "yes" : "no",
                          static_cast<double>(p.border), static_cast<double>(p.margin), static_cast<double>(p.line_space),
                          p.listbox_item_ui_file.c_str(), p.select_frame_left, p.select_frame_top, p.select_frame_right,
                          p.select_frame_bottom);
            out += buf;
            if (p.version == 0x0103) {
                std::snprintf(buf, sizeof(buf), " flag=%s", p.extra_flag ? "1" : "0");
                out += buf;
            } else if (p.version >= 0x0104) {
                out += " flags=";
                for (int i = 0; i < 5; ++i) {
                    std::snprintf(buf, sizeof(buf), "%s%u", i == 0 ? "[" : ",", static_cast<unsigned>(p.lbex_extra[static_cast<std::size_t>(i)]));
                    out += buf;
                }
                out += "]";
            }
            break;
        case UiControlType::ScrollBar:
            std::snprintf(buf, sizeof(buf), "thumbLength=%.4f", static_cast<double>(p.thumb_length));
            out += buf;
            break;
        case UiControlType::ProgressBar:
            std::snprintf(buf, sizeof(buf), "horiBorder=%.4f vertBorder=%.4f", static_cast<double>(p.hori_border),
                          static_cast<double>(p.vert_border));
            out += buf;
            if (p.version >= 0x0102) {
                std::snprintf(buf, sizeof(buf), " flag=%s", p.extra_flag ? "1" : "0");
                out += buf;
            }
            break;
        case UiControlType::Custom:
            out += "color=";
            append_color(out, p.custom_color);
            break;
        case UiControlType::TextBox:
        case UiControlType::HtmlTextBox:
            std::snprintf(buf, sizeof(buf),
                          "verticalScroll=%s leftScroll=%s scrollSize=%.4f scrollTpl=%d lineSpace=%.4f align=%s/%s varType=%s rollOver=%s",
                          p.vertical_scroll_bar ? "yes" : "no", p.left_scroll_bar ? "yes" : "no",
                          static_cast<double>(p.scroll_bar_size), p.scroll_bar_template, static_cast<double>(p.line_space),
                          to_string(p.align_hori), to_string(p.align_vert), to_string(p.variable_type),
                          p.roll_over ? "yes" : "no");
            out += buf;
            break;
        case UiControlType::TextureControl:
            append_string_ref(out, p.string_index, uistring);
            std::snprintf(buf, sizeof(buf), " | fontFmt=0x%08X shadow=%s", p.font_format, p.shadow_font ? "yes" : "no");
            out += buf;
            out += " fontColor=";
            append_color(out, p.font_color);
            out += " texture=\"";
            out += p.texture_file;
            out += "\"";
            break;
        case UiControlType::TreeControl:
        case UiControlType::QuestTreeControl:
            std::snprintf(buf, sizeof(buf), "verticalScroll=%s scrollSize=%.4f scrollTpl=%d lineSpace=%.4f indent=%.4f",
                          p.vertical_scroll_bar ? "yes" : "no", static_cast<double>(p.scroll_bar_size), p.scroll_bar_template,
                          static_cast<double>(p.line_space), static_cast<double>(p.indent_size));
            out += buf;
            break;
        case UiControlType::Animation:
            std::snprintf(buf, sizeof(buf), "loop=%s playTime=%s timePerAction=%d", p.loop ? "yes" : "no",
                          to_string(p.play_time_type), p.time_per_action);
            out += buf;
            break;
        case UiControlType::LineEditBox:
            out += "textColor=";
            append_color(out, p.text_color);
            out += " selText=";
            append_color(out, p.sel_text_color);
            out += " selBack=";
            append_color(out, p.sel_back_color);
            out += " caret=";
            append_color(out, p.caret_color);
            std::snprintf(buf, sizeof(buf), " lineSpace=%.4f", static_cast<double>(p.line_space));
            out += buf;
            break;
        case UiControlType::LineImeEditBox:
            out += "textColor=";
            append_color(out, p.text_color);
            out += " caret=";
            append_color(out, p.caret_color);
            out += " compText=";
            append_color(out, p.comp_text_color);
            out += " candiText=";
            append_color(out, p.candi_text_color);
            out += " readingText=";
            append_color(out, p.reading_text_color);
            std::snprintf(buf, sizeof(buf), " lineSpace=%.4f", static_cast<double>(p.line_space));
            out += buf;
            break;
        case UiControlType::MovieControl:
            std::snprintf(buf, sizeof(buf), "alphaBorder=(%.4f,%.4f)", static_cast<double>(p.alpha_border_h),
                          static_cast<double>(p.alpha_border_v));
            out += buf;
            break;
        default:
            add("(unsupported)");
            break;
    }
    (void)add;
}

} // namespace

UiParseResult parse_ui(std::span<const std::uint8_t> data) {
    UiParseResult result;
    Cursor c(data.data(), data.size());
    UiDocument doc;

    doc.magic = c.fixed(256);
    doc.header_version = c.u32();
    doc.template_count = c.i32();
    doc.control_count = c.i32();
    doc.font_count = c.i32();
    c.skip(UI_FILE_HEADER_SIZE - 272);
    if (!c.ok()) {
        result.error = c.error();
        return result;
    }
    if (doc.magic != kUiMagic) {
        result.error = "bad magic \"" + doc.magic + "\" (expected \"" + kUiMagic + "\")";
        return result;
    }
    if (doc.header_version != UI_FILE_VERSION) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "unsupported UI header version 0x%04X (expected 0x%04X)", doc.header_version,
                      UI_FILE_VERSION);
        result.error = buf;
        return result;
    }
    if (doc.template_count < 0 || doc.control_count < 0 ||
        static_cast<std::size_t>(doc.template_count) > c.remaining() / 8 ||
        static_cast<std::size_t>(doc.control_count) > c.remaining() / 4) {
        result.error = "invalid header counts (templates=" + std::to_string(doc.template_count) +
                       ", controls=" + std::to_string(doc.control_count) + ")";
        return result;
    }

    if (!parse_dialog_info(c, doc.dialog)) {
        result.error = c.error();
        return result;
    }
    doc.templates.reserve(static_cast<std::size_t>(doc.template_count));
    for (std::int32_t i = 0; i < doc.template_count; ++i) {
        UiTemplate t;
        if (!parse_template(c, t)) {
            result.error = "template " + std::to_string(i) + ": " + c.error();
            return result;
        }
        doc.templates.push_back(std::move(t));
    }
    doc.controls.reserve(static_cast<std::size_t>(doc.control_count));
    for (std::int32_t i = 0; i < doc.control_count; ++i) {
        UiControlProperty ctl;
        if (!parse_control(c, ctl)) {
            result.error = "control " + std::to_string(i) + ": " + c.error();
            return result;
        }
        doc.controls.push_back(std::move(ctl));
    }
    if (!c.ok()) {
        result.error = c.error();
        return result;
    }
    if (c.pos() != data.size()) {
        result.error = "trailing " + std::to_string(data.size() - c.pos()) + " bytes after the last control";
        return result;
    }
    doc.bytes_consumed = c.pos();
    doc.file_size = data.size();
    result.document = std::move(doc);
    return result;
}

const char* to_string(UiControlType type) {
    switch (type) {
        case UiControlType::Static: return "Static";
        case UiControlType::Button: return "Button";
        case UiControlType::CheckBox: return "CheckBox";
        case UiControlType::RadioButton: return "RadioButton";
        case UiControlType::ComboBox: return "ComboBox";
        case UiControlType::Slider: return "Slider";
        case UiControlType::EditBox: return "EditBox";
        case UiControlType::ImeEditBox: return "ImeEditBox";
        case UiControlType::ListBox: return "ListBox";
        case UiControlType::ScrollBar: return "ScrollBar";
        case UiControlType::ProgressBar: return "ProgressBar";
        case UiControlType::Custom: return "Custom";
        case UiControlType::TextBox: return "TextBox";
        case UiControlType::TextureControl: return "TextureControl";
        case UiControlType::HtmlTextBox: return "HtmlTextBox";
        case UiControlType::TreeControl: return "TreeControl";
        case UiControlType::QuestTreeControl: return "QuestTreeControl";
        case UiControlType::Animation: return "Animation";
        case UiControlType::LineEditBox: return "LineEditBox";
        case UiControlType::LineImeEditBox: return "LineImeEditBox";
        case UiControlType::MovieControl: return "MovieControl";
        case UiControlType::ListBoxEx: return "ListBoxEx";
        case UiControlType::MenuList: return "MenuList";
        default: return "Unknown";
    }
}

const char* to_string(UiAlignHori align) {
    switch (align) {
        case UiAlignHori::None: return "AT_HORI_NONE";
        case UiAlignHori::Left: return "AT_HORI_LEFT";
        case UiAlignHori::Center: return "AT_HORI_CENTER";
        case UiAlignHori::Right: return "AT_HORI_RIGHT";
        case UiAlignHori::LeftFixed: return "AT_HORI_LEFT_FIXED";
        case UiAlignHori::RightFixed: return "AT_HORI_RIGHT_FIXED";
        default: return "AT_HORI_UNKNOWN";
    }
}

const char* to_string(UiAlignVert align) {
    switch (align) {
        case UiAlignVert::None: return "AT_VERT_NONE";
        case UiAlignVert::Top: return "AT_VERT_TOP";
        case UiAlignVert::Center: return "AT_VERT_CENTER";
        case UiAlignVert::Bottom: return "AT_VERT_BOTTOM";
        default: return "AT_VERT_UNKNOWN";
    }
}

const char* to_string(UiButtonType type) {
    switch (type) {
        case UiButtonType::Click: return "CLICK";
        case UiButtonType::Toggle: return "TOGGLE";
        default: return "UNKNOWN";
    }
}

const char* to_string(UiButtonSound sound) {
    switch (sound) {
        case UiButtonSound::None: return "NONE";
        case UiButtonSound::Ok: return "OK";
        case UiButtonSound::Cancel: return "CANCEL";
        case UiButtonSound::Page: return "PAGE";
        default: return "UNKNOWN";
    }
}

const char* to_string(UiTextBoxVariable type) {
    switch (type) {
        case UiTextBoxVariable::None: return "NONE";
        case UiTextBoxVariable::Width: return "WIDTH";
        case UiTextBoxVariable::Height: return "HEIGHT";
        case UiTextBoxVariable::Both: return "BOTH";
        default: return "UNKNOWN";
    }
}

const char* to_string(UiAnimationPlayTime time) {
    switch (time) {
        case UiAnimationPlayTime::PerFrame: return "PER_FRAME";
        case UiAnimationPlayTime::PerAction: return "PER_ACTION";
        default: return "UNKNOWN";
    }
}

const char* to_string(UiControlState state) {
    switch (state) {
        case UiControlState::Normal: return "NORMAL";
        case UiControlState::Disabled: return "DISABLED";
        case UiControlState::Hidden: return "HIDDEN";
        case UiControlState::Focus: return "FOCUS";
        case UiControlState::MouseEnter: return "MOUSEENTER";
        case UiControlState::Pressed: return "PRESSED";
        default: return "UNKNOWN";
    }
}

std::string format_ui_color(std::uint32_t argb) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "#%08X", argb);
    return buf;
}

std::string format_ui_coord(const UiCoord& c) {
    char buf[192];
    std::snprintf(buf, sizeof(buf), "(%.4f, %.4f, %.4f, %.4f) = %.1f,%.1f %.1fx%.1f px",
                  static_cast<double>(c.x), static_cast<double>(c.y), static_cast<double>(c.width),
                  static_cast<double>(c.height), static_cast<double>(c.x * UI_DESIGN_WIDTH),
                  static_cast<double>(c.y * UI_DESIGN_HEIGHT), static_cast<double>(c.width * UI_DESIGN_WIDTH),
                  static_cast<double>(c.height * UI_DESIGN_HEIGHT));
    return buf;
}

std::int32_t ui_string_index(const UiControlProperty& control) {
    switch (control.type) {
        case UiControlType::Static:
        case UiControlType::Button:
        case UiControlType::CheckBox:
        case UiControlType::RadioButton:
        case UiControlType::TextureControl:
        case UiControlType::MovieControl:
            return control.prop.string_index;
        default:
            return 0;
    }
}

std::string ui_resolve_text(const UiControlProperty& control, const dnt::UiStringLookup* uistring) {
    const std::int32_t idx = ui_string_index(control);
    if (idx <= 0 || uistring == nullptr) return {};
    const std::optional<std::string> text = uistring->lookup(idx);
    return text ? *text : std::string();
}

const UiTemplate* ui_template_for(const UiDocument& doc, const UiControlProperty& control) {
    if (doc.templates.empty()) return nullptr;
    if (control.template_index < 0 || control.template_index >= static_cast<std::int32_t>(doc.templates.size())) {
        return &doc.templates.back();
    }
    return &doc.templates[static_cast<std::size_t>(control.template_index)];
}

std::string build_ui_text(const UiDocument& doc, const std::string& fileName,
                          const dnt::UiStringLookup* uistring) {
    std::string out;
    char buf[512];
    auto line = [&](const std::string& s) {
        out += s;
        out += '\n';
    };

    line("UI: " + fileName);
    line("Magic: " + doc.magic);
    std::snprintf(buf, sizeof(buf), "Header version: 0x%04X | templates: %d | controls: %d | fonts: %d | file: %zu bytes (consumed %zu)",
                  doc.header_version, doc.template_count, doc.control_count, doc.font_count, doc.file_size,
                  doc.bytes_consumed);
    line(buf);
    std::snprintf(buf, sizeof(buf), "Design canvas: %.0f x %.0f px (coordinates are normalized fractions)",
                  static_cast<double>(UI_DESIGN_WIDTH), static_cast<double>(UI_DESIGN_HEIGHT));
    line(buf);
    line("");
    line("DIALOG INFO");
    std::snprintf(buf, sizeof(buf), "  version: 0x%04X", doc.dialog.version);
    line(buf);
    line(std::string("  align: ") + to_string(doc.dialog.align_hori) + " / " + to_string(doc.dialog.align_vert));
    line("  coord: " + format_ui_coord(doc.dialog.coord));
    line("  color: " + format_ui_color(doc.dialog.color));
    line("  texture: dlg=\"" + doc.dialog.dlg_texture_name + "\" ui=\"" + doc.dialog.ui_texture_name + "\"");
    std::snprintf(buf, sizeof(buf), "  frame (9-slice): left=%d top=%d right=%d bottom=%d", doc.dialog.frame_left,
                  doc.dialog.frame_top, doc.dialog.frame_right, doc.dialog.frame_bottom);
    line(buf);
    std::snprintf(buf, sizeof(buf), "  modal=%s sound=%s lockScalingByResolution=%s",
                  doc.dialog.modal_dialog ? "yes" : "no", doc.dialog.sound ? "yes" : "no",
                  doc.dialog.lock_scaling_by_resolution ? "yes" : "no");
    line(buf);
    line("");

    std::snprintf(buf, sizeof(buf), "TEMPLATES (%zu)", doc.templates.size());
    line(buf);
    for (std::size_t i = 0; i < doc.templates.size(); ++i) {
        const UiTemplate& t = doc.templates[i];
        std::snprintf(buf, sizeof(buf), "  [%zu] \"%s\" v=0x%04X elements=%zu templateTexture=%s (UIT_%s.dds)", i,
                      t.name.c_str(), t.version, t.elements.size(), t.exist_template_texture ? "yes" : "no", t.name.c_str());
        line(buf);
        for (std::size_t ei = 0; ei < t.elements.size(); ++ei) {
            std::string el = "      [" + std::to_string(ei) + "] ";
            append_element(t.elements[ei], el);
            line(el);
        }
    }
    line("");

    std::snprintf(buf, sizeof(buf), "CONTROLS (%zu)", doc.controls.size());
    line(buf);
    for (std::size_t i = 0; i < doc.controls.size(); ++i) {
        const UiControlProperty& ctl = doc.controls[i];
        std::snprintf(buf, sizeof(buf), "  [%zu] %s \"%s\" v=0x%04X propV=0x%04X id=%d hotkey=%d template=%d tplName=\"%s\" default=%s",
                      i, to_string(ctl.type), ctl.name.c_str(), ctl.version, ctl.prop.version, ctl.id, ctl.hot_key,
                      ctl.template_index, ui_template_for(doc, ctl) ? ui_template_for(doc, ctl)->name.c_str() : "",
                      ctl.default_control ? "yes" : "no");
        line(buf);
        std::snprintf(buf, sizeof(buf), "      coord: %s | customID=%d tooltip=%d initState=%d",
                      format_ui_coord(ctl.coord).c_str(), ctl.custom_control_id, ctl.tooltip_string_index,
                      ctl.init_state);
        line(buf);
        std::string prop = "      ";
        append_property(ctl, prop, uistring);
        line(prop);
    }
    return out;
}

} // namespace dnt::viewers
