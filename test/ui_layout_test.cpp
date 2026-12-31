// Tests for the Eternity Engine UI File 0.3 parser (src/viewers/ui_layout.{hpp,cpp}).
//
// Build (from J:\dntool):
//   clang++ -std=c++20 -O2 -I src -I lib/zlib-turbo -I build-release/lib/zlib-turbo test/ui_layout_test.cpp \
//     src/viewers/ui_layout.cpp src/dnt/uistring.cpp src/pak/pak_io.cpp \
//     src/pak/aes256.cpp src/pak/ewaf256.cpp src/pak/zlib_codec.cpp \
//     build-release/lib/zlib-turbo/libzs.a -o test/ui_layout_test.exe
//
// Usage: ui_layout_test.exe [--no-pak]
//   Scans every effective *.ui in the client PAKs (L:\DragonNest\Resource*.pak, override with
//   DN_PAK_DIR), parses all of them strictly (exact EOF) and checks aggregate counts,
//   selected sample fields, uistring resolution and malformed-input handling.
//
// Verified corpus (2026-12-28): 1,479 .ui files, 12,185 templates, 33,859 elements,
// 31,332 controls, 9,086 templates with template textures.

#include "viewers/ui_layout.hpp"

#include "dnt/uistring.hpp"
#include "pak/pak_core.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace fs = std::filesystem;
using namespace dnt::viewers;

namespace {

int gChecks = 0;
int gFailures = 0;

void checkImpl(bool ok, const char* expr, int line) {
    ++gChecks;
    if (!ok) {
        ++gFailures;
        std::printf("[FAIL] line %d: %s\n", line, expr);
    }
}
#define check(expr) checkImpl((expr), #expr, __LINE__)

std::string lowerAscii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

struct Ref {
    std::size_t pak = 0;
    std::size_t entry = 0;
};

std::string statKey(std::uint32_t v) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "0x%04X", v);
    return buf;
}

void testSynthetic(const std::vector<std::uint8_t>& sample) {
    {
        UiParseResult r = parse_ui({});
        check(!r.ok());
        check(!r.error.empty());
    }
    {
        std::vector<std::uint8_t> bad = sample;
        bad[0] = 'X';
        UiParseResult r = parse_ui(bad);
        check(!r.ok());
        check(r.error.find("magic") != std::string::npos);
    }
    {
        std::vector<std::uint8_t> bad = sample;
        bad[256] = 0x03; // header version 0x0103
        UiParseResult r = parse_ui(bad);
        check(!r.ok());
        check(r.error.find("header version") != std::string::npos);
    }
    {
        std::vector<std::uint8_t> bad = sample;
        bad[260] = 0xFF; // template count = 0x...FFFFFF
        bad[261] = 0xFF;
        bad[262] = 0xFF;
        bad[263] = 0x7F;
        UiParseResult r = parse_ui(bad);
        check(!r.ok());
        check(!r.error.empty());
    }
    {
        std::vector<std::uint8_t> bad = sample;
        bad.push_back(0x00);
        UiParseResult r = parse_ui(bad);
        check(!r.ok());
        check(r.error.find("trailing") != std::string::npos);
    }
    {
        // Every prefix shorter than the sample must fail cleanly (no crash / no partial accept).
        bool all_failed = true;
        for (std::size_t n = 0; n < sample.size(); ++n) {
            UiParseResult r = parse_ui(std::span<const std::uint8_t>(sample.data(), n));
            if (r.ok()) {
                all_failed = false;
                break;
            }
        }
        check(all_failed);
    }
}

} // namespace

int main(int argc, char** argv) {
    bool scan_paks = true;
    for (int i = 1; i < argc; ++i) {
        if (std::string_view(argv[i]) == "--no-pak") scan_paks = false;
    }

    std::string pak_dir = "L:\\DragonNest";
    if (const char* env = std::getenv("DN_PAK_DIR")) pak_dir = env;

    std::vector<pak::PakFile> paks;
    std::map<std::string, Ref> effective;
    if (scan_paks) {
        std::vector<fs::path> paths;
        std::error_code ec;
        for (const auto& de : fs::directory_iterator(fs::path(pak_dir), ec)) {
            if (de.is_regular_file(ec) && lowerAscii(de.path().extension().string()) == ".pak") {
                paths.push_back(de.path());
            }
        }
        std::sort(paths.begin(), paths.end());
        for (const fs::path& p : paths) {
            try {
                paks.push_back(pak::PakFile::open(p));
            } catch (const std::exception& ex) {
                std::printf("warning: failed to open %s: %s\n", p.string().c_str(), ex.what());
            }
        }
        for (std::size_t pi = 0; pi < paks.size(); ++pi) {
            const pak::PakFile& f = paks[pi];
            for (std::size_t idx : f.effectiveEntryIndices()) {
                const pak::Entry& e = f.entry(idx);
                if (e.isTombstone()) continue;
                std::string path = e.fullPath;
                while (!path.empty() && path.front() == '\\') path.erase(path.begin());
                effective[path] = Ref{pi, idx};
            }
        }
    }

    auto readRef = [&](const Ref& r, std::vector<std::uint8_t>& out) -> bool {
        try {
            paks[r.pak].readSubfile(r.entry, out);
            return true;
        } catch (const std::exception& ex) {
            std::printf("read error: %s\n", ex.what());
            return false;
        }
    };

    // Locate the sample and every .ui.
    std::optional<Ref> sample_ref;
    std::vector<std::pair<std::string, Ref>> ui_files;
    std::map<std::string, Ref> by_lower;
    for (const auto& kv : effective) {
        const std::string low = lowerAscii(kv.first);
        by_lower[low] = kv.second;
        if (low.size() >= 3 && low.compare(low.size() - 3, 3, ".ui") == 0) {
            ui_files.emplace_back(kv.first, kv.second);
        }
    }
    if (auto it = by_lower.find("resource\\ui\\common\\simplemenutooltipdlg.ui"); it != by_lower.end()) {
        sample_ref = it->second;
    }

    std::vector<std::uint8_t> sample_bytes;
    if (sample_ref) readRef(*sample_ref, sample_bytes);

    if (!sample_bytes.empty()) {
        UiParseResult sr = parse_ui(sample_bytes);
        check(sr.ok());
        if (sr.ok()) {
            const UiDocument& d = *sr.document;
            check(d.magic == "Eternity Engine UI File 0.3");
            check(d.header_version == 0x0102);
            check(d.template_count == 1 && d.control_count == 1 && d.font_count == 0);
            check(d.exact_size() && d.bytes_consumed == sample_bytes.size());
            check(d.dialog.version == 0x0106);
            check(d.dialog.align_hori == UiAlignHori::LeftFixed);
            check(d.dialog.align_vert == UiAlignVert::Top);
            check(d.dialog.coord.x == 0.0f && d.dialog.coord.y == 0.0f);
            check(d.dialog.coord.width == 0.09765625f);   // 100 / 1024
            check(d.dialog.coord.height > 0.08333f && d.dialog.coord.height < 0.08334f); // 64 / 768
            check(d.dialog.color == 0xFFFFFFFFu);
            check(d.dialog.dlg_texture_name == "ToolTipMenuBase.dds");
            check(d.dialog.ui_texture_name == "SimpleMenuTooltipDlg.dds");
            check(d.dialog.frame_left == 20 && d.dialog.frame_top == 14);
            check(d.dialog.frame_right == 14 && d.dialog.frame_bottom == 20);
            check(!d.dialog.modal_dialog && !d.dialog.sound && !d.dialog.lock_scaling_by_resolution);
            check(d.templates.size() == 1);
            const UiTemplate& t = d.templates[0];
            check(t.version == 0x0102 && t.name == "TextBox_01");
            check(t.elements.size() == 1 && !t.exist_template_texture);
            check(t.elements[0].version == 0x010B);
            check(t.elements[0].font_index == 1 && t.elements[0].font_height == 13);
            check(t.elements[0].font_format == 0x00000005u);
            check(d.controls.size() == 1);
            const UiControlProperty& c = d.controls[0];
            check(c.version == 0x0112);
            check(c.type == UiControlType::TextBox);
            check(c.name == "ID_TEXTBOX");
            check(c.id == 0 && c.template_index == 0 && !c.default_control);
            check(c.prop.version == 0x0107);
            check(c.coord.x == 0.009765625f && c.coord.y == 0.0078125f);
            check(c.coord.width == 0.078125f);
            check(!c.prop.vertical_scroll_bar && !c.prop.left_scroll_bar);
            check(c.prop.scroll_bar_template == -1);
            check(c.prop.variable_type == UiTextBoxVariable::Both);
            check(c.prop.align_hori == UiAlignHori::None && c.prop.align_vert == UiAlignVert::None);
            check(ui_string_index(c) == 0);
            check(ui_template_for(d, c) == &d.templates[0]);
            const std::string text = build_ui_text(d, "simplemenutooltipdlg.ui", nullptr);
            check(text.find("ToolTipMenuBase.dds") != std::string::npos);
            check(text.find("ID_TEXTBOX") != std::string::npos);
            check(text.find("0x010B") != std::string::npos);
        }
        testSynthetic(sample_bytes);
    } else if (scan_paks) {
        std::printf("sample resource\\ui\\common\\simplemenutooltipdlg.ui not found in PAKs - sample checks skipped\n");
    }

    if (scan_paks && !ui_files.empty()) {
        std::map<std::string, int> header_versions, dialog_versions, template_versions, element_versions,
            control_versions, type_names, prop_versions;
        std::size_t ok_files = 0, total_templates = 0, total_elements = 0, total_controls = 0, template_tex = 0;
        std::size_t failed_files = 0;
        for (const auto& item : ui_files) {
            std::vector<std::uint8_t> bytes;
            if (!readRef(item.second, bytes)) {
                ++failed_files;
                continue;
            }
            UiParseResult r = parse_ui(bytes);
            if (!r.ok()) {
                ++failed_files;
                if (failed_files <= 10) std::printf("[FAIL] parse %s: %s\n", item.first.c_str(), r.error.c_str());
                continue;
            }
            ++ok_files;
            const UiDocument& doc = *r.document;
            check(doc.exact_size());
            ++header_versions[statKey(doc.header_version)];
            ++dialog_versions[statKey(doc.dialog.version)];
            total_templates += doc.templates.size();
            total_controls += doc.controls.size();
            for (const UiTemplate& t : doc.templates) {
                ++template_versions[statKey(t.version)];
                total_elements += t.elements.size();
                if (t.exist_template_texture) ++template_tex;
                for (const UiElement& e : t.elements) ++element_versions[statKey(e.version)];
            }
            for (const UiControlProperty& c : doc.controls) {
                ++control_versions[statKey(c.version)];
                ++type_names[to_string(c.type)];
                ++prop_versions[statKey(c.prop.version)];
            }
        }
        std::printf("ui files: %zu (ok %zu, failed %zu) | templates %zu | elements %zu | controls %zu | template textures %zu\n",
                    ui_files.size(), ok_files, failed_files, total_templates, total_elements, total_controls,
                    template_tex);
        std::printf("header versions:"); for (const auto& kv : header_versions) std::printf(" %s:%d", kv.first.c_str(), kv.second); std::printf("\n");
        std::printf("dialog versions:"); for (const auto& kv : dialog_versions) std::printf(" %s:%d", kv.first.c_str(), kv.second); std::printf("\n");
        std::printf("control versions:"); for (const auto& kv : control_versions) std::printf(" %s:%d", kv.first.c_str(), kv.second); std::printf("\n");
        std::printf("property versions:"); for (const auto& kv : prop_versions) std::printf(" %s:%d", kv.first.c_str(), kv.second); std::printf("\n");

        check(ui_files.size() == 1479);
        check(ok_files == 1479 && failed_files == 0);
        check(total_templates == 12185);
        check(total_elements == 33859);
        check(total_controls == 31332);
        check(template_tex == 9086);
        check(header_versions.size() == 1 && header_versions["0x0102"] == 1479);
        check(dialog_versions.size() == 1 && dialog_versions["0x0106"] == 1479);
        check(template_versions.size() == 1 && template_versions["0x0102"] == 12185);
        check(element_versions.size() == 1 && element_versions["0x010B"] == 33859);
        check(control_versions["0x0111"] == 412 && control_versions["0x0112"] == 30920);
        check(type_names["Static"] == 20752);
        check(type_names["Button"] == 6570);
        check(type_names["CheckBox"] == 336);
        check(type_names["RadioButton"] == 903);
        check(type_names["ComboBox"] == 254);
        check(type_names["Slider"] == 20);
        check(type_names["EditBox"] == 70);
        check(type_names["ImeEditBox"] == 91);
        check(type_names["ListBox"] == 11);
        check(type_names["ProgressBar"] == 269);
        check(type_names["Custom"] == 66);
        check(type_names["TextBox"] == 579);
        check(type_names["TextureControl"] == 1128);
        check(type_names["HtmlTextBox"] == 11);
        check(type_names["TreeControl"] == 26);
        check(type_names["QuestTreeControl"] == 2);
        check(type_names["Animation"] == 60);
        check(type_names["LineImeEditBox"] == 11);
        check(type_names["MovieControl"] == 13);
        check(type_names["ListBoxEx"] == 160);
        // Property-block version histogram across all control types.
        check(prop_versions["0x0101"] == 553);
        check(prop_versions["0x0102"] == 1462);
        check(prop_versions["0x0103"] == 420);
        check(prop_versions["0x0104"] == 56);
        check(prop_versions["0x0105"] == 11);
        check(prop_versions["0x0107"] == 2452);
        check(prop_versions["0x0108"] == 7445); // static 0x108 2289 + button 0x108 4728 + radio 0x108 428
        check(prop_versions["0x0109"] == 18933); // static 0x109 18463 + radio 0x109 470

        auto findFile = [&](const char* lowerPath) -> std::optional<UiDocument> {
            auto it = by_lower.find(lowerPath);
            if (it == by_lower.end()) return std::nullopt;
            std::vector<std::uint8_t> bytes;
            if (!readRef(it->second, bytes)) return std::nullopt;
            UiParseResult r = parse_ui(bytes);
            if (!r.ok()) return std::nullopt;
            return std::move(*r.document);
        };
        // Newer shipped-client property versions (beyond the reference headers).
        if (auto d = findFile("resource\\ui\\battlefield\\battledlg.ui")) {
            bool found = false;
            for (const UiControlProperty& c : d->controls) {
                if (c.name == "ID_RBT0") {
                    found = true;
                    check(c.type == UiControlType::RadioButton && c.prop.version == 0x0109);
                    check(c.prop.string_index == 9529);
                    check(c.prop.button_group == 0 && c.prop.align == 1 && c.prop.icon_index == 0);
                    check(c.prop.sound_file == "UI_AI Mode_HeroWindow_01_Pop.ogg");
                    check(c.prop.move_offset_h > 0.00097f && c.prop.move_offset_h < 0.00098f);
                    check(c.prop.move_offset_v > 0.00130f && c.prop.move_offset_v < 0.00131f);
                    check(!c.prop.auto_tooltip);
                }
            }
            check(found);
        }
        if (auto d = findFile("resource\\ui\\event\\event_daymissiondlg.ui")) {
            bool found = false;
            for (const UiControlProperty& c : d->controls) {
                if (c.name == "ID_BT_DN") {
                    found = true;
                    check(c.type == UiControlType::Button && c.prop.version == 0x0108);
                    check(c.prop.string_index == 140748);
                    check(c.prop.variable_width && c.prop.button_id == 0);
                    check(c.prop.sound_file == "SE_UI_GoblinPass_Window_Open.ogg");
                    check(!c.prop.auto_tooltip);
                }
            }
            check(found);
        }
        if (auto d = findFile("resource\\ui\\activities\\activitytasklist.ui")) {
            bool found = false;
            for (const UiControlProperty& c : d->controls) {
                if (c.name == "ID_LIST") {
                    found = true;
                    check(c.type == UiControlType::ListBoxEx && c.prop.version == 0x0104);
                    check(c.prop.listbox_item_ui_file.empty());
                    check(c.prop.select_frame_left == 10 && c.prop.select_frame_top == 5);
                    check(c.prop.select_frame_right == 10 && c.prop.select_frame_bottom == 5);
                    check(c.prop.lbex_extra[0] == 1 && c.prop.lbex_extra[1] == 0 && c.prop.lbex_extra[2] == 0 &&
                          c.prop.lbex_extra[3] == 0 && c.prop.lbex_extra[4] == 0);
                }
            }
            check(found);
        }
        if (auto d = findFile("resource\\ui\\activities\\activitytaskitem.ui")) {
            bool found = false;
            for (const UiControlProperty& c : d->controls) {
                if (c.name == "ID_PROGRESSBAR") {
                    found = true;
                    check(c.type == UiControlType::ProgressBar && c.prop.version == 0x0102);
                    check(c.prop.hori_border == 0.0f && c.prop.vert_border == 0.0f && !c.prop.extra_flag);
                }
            }
            check(found);
        }
        if (auto d = findFile("resource\\ui\\cashshop\\jobreselectdlg.ui")) {
            bool found = false;
            for (const UiControlProperty& c : d->controls) {
                if (c.name == "ID_LISTBOX_CLASS") {
                    found = true;
                    check(c.type == UiControlType::ListBox && c.prop.version == 0x0103);
                    check(c.prop.scroll_bar_template == 3 && !c.prop.multi_select && c.prop.extra_flag);
                    check(c.prop.line_space > 0.018f && c.prop.line_space < 0.019f);
                }
            }
            check(found);
        }

        // uistring resolution: every positive string index in the corpus resolves against uistring.xml.
        if (auto uit = by_lower.find("resource\\uistring\\uistring.xml"); uit != by_lower.end()) {
            std::vector<std::uint8_t> ub;
            if (readRef(uit->second, ub)) {
                dnt::UiStringLookup lookup = dnt::UiStringLookup::loadFromBytes(ub.data(), ub.size());
                check(lookup.size() == 252360);
                std::size_t refs = 0, resolved = 0;
                bool all_ids_positive = true;
                for (const auto& item : ui_files) {
                    std::vector<std::uint8_t> bytes;
                    if (!readRef(item.second, bytes)) continue;
                    UiParseResult r = parse_ui(bytes);
                    if (!r.ok()) continue;
                    for (const UiControlProperty& c : r.document->controls) {
                        const std::int32_t idx = ui_string_index(c);
                        if (idx == 0) continue;
                        if (idx < 0) {
                            all_ids_positive = false;
                            continue;
                        }
                        ++refs;
                        if (lookup.lookup(idx)) ++resolved;
                        const std::string s = ui_resolve_text(c, &lookup);
                        if (!s.empty()) check(s == *lookup.lookup(idx));
                    }
                }
                std::printf("uistring refs: %zu (resolved %zu)\n", refs, resolved);
                check(all_ids_positive);
                check(refs == 6282 && resolved == 6282);
            }
        } else {
            std::printf("uistring.xml not found - string resolution checks skipped\n");
        }
    } else if (scan_paks) {
        std::printf("no .ui files found in %s\n", pak_dir.c_str());
        check(false);
    }

    std::printf("%d checks, %d failures\n", gChecks, gFailures);
    return gFailures == 0 ? 0 : 1;
}
