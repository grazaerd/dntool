#include "viewers/act_library.hpp"

#include <exception>
#include <system_error>
#include <utility>

namespace dnt::viewers {

namespace {

inline char ascii_lower_char(char c) noexcept
{
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

std::string ascii_lower(std::string_view s)
{
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        out.push_back(ascii_lower_char(c));
    }
    return out;
}

// ActLibrary.isNoiseToken: numeric / boolean-ish tokens that are not meaningful names.
bool is_noise_token(std::string_view t)
{
    const std::string low = ascii_lower(t);
    if (low == "none" || low == "null" || low == "true" || low == "false") {
        return true;
    }
    for (char c : t) {
        if (!((c >= '0' && c <= '9') || c == '-' || c == '+' || c == '.' || c == 'e' || c == 'E')) {
            return false;
        }
    }
    return true;
}

} // namespace

void merge_asset_refs(ActAssetRefs& dst, const ActAssetRefs& src)
{
    dst.music.insert(src.music.begin(), src.music.end());
    dst.particles.insert(src.particles.begin(), src.particles.end());
    dst.effects.insert(src.effects.begin(), src.effects.end());
    dst.decals.insert(src.decals.begin(), src.decals.end());
    dst.actions.insert(src.actions.begin(), src.actions.end());
    dst.meshes.insert(src.meshes.begin(), src.meshes.end());
    dst.other_assets.insert(src.other_assets.begin(), src.other_assets.end());
    dst.assets.insert(src.assets.begin(), src.assets.end());
    dst.other_strings.insert(src.other_strings.begin(), src.other_strings.end());
    dst.damage_signals += src.damage_signals;
    dst.total_signals += src.total_signals;
}

std::string act_extension_of(std::string_view token)
{
    std::string_view s = act_trim(token);
    const auto is_trailing_punct = [](char c) { return c == '.' || c == ';' || c == '<' || c == '>'; };
    while (!s.empty() && is_trailing_punct(s.back())) {
        s.remove_suffix(1);
        s = act_trim(s);
    }
    const std::size_t dot = s.rfind('.');
    if (dot == std::string_view::npos || dot == s.size() - 1) {
        return {};
    }
    const std::size_t sep = s.find_last_of("\\/");
    if (sep != std::string_view::npos && dot < sep) {
        return {};
    }
    std::string ext;
    ext.reserve(s.size() - dot - 1);
    bool has_letter = false;
    for (std::size_t i = dot + 1; i < s.size(); ++i) {
        char c = ascii_lower_char(s[i]);
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) {
            return {};
        }
        if (c >= 'a' && c <= 'z') {
            has_letter = true;
        }
        ext.push_back(c);
    }
    return has_letter ? ext : std::string();
}

std::string act_norm_key(std::string_view text)
{
    // Strip NUL bytes, then trim ASCII whitespace, then lowercase ASCII.
    std::string tmp;
    tmp.reserve(text.size());
    for (char c : text) {
        if (c != '\0') {
            tmp.push_back(c);
        }
    }
    const std::string_view trimmed = act_trim(tmp);
    std::string out;
    out.reserve(trimmed.size());
    for (char c : trimmed) {
        out.push_back(ascii_lower_char(c));
    }
    return out;
}

ActLibrary ActLibrary::load(std::string_view base_name, std::string_view base_dir, const FileProvider& provider)
{
    (void)base_dir; // bound into the provider by the caller (preferred directory for ranking)
    ActLibrary lib;
    const std::string_view trimmed = act_trim(base_name);
    if (trimmed.empty()) {
        return lib;
    }
    const std::string file_name = std::string(trimmed) + ".act";
    std::optional<std::vector<std::uint8_t>> bytes;
    if (provider) {
        bytes = provider(file_name);
    }
    if (!bytes || bytes->empty()) {
        return lib;
    }
    std::set<std::string> seen;
    lib.load_act_bytes(file_name, std::move(*bytes), provider, seen, 0);
    return lib;
}

ActLibrary ActLibrary::load_from_bytes(std::string_view file_name, std::vector<std::uint8_t> bytes,
                                       std::string_view base_dir, const FileProvider& provider)
{
    (void)base_dir;
    ActLibrary lib;
    std::set<std::string> seen;
    lib.load_act_bytes(std::string(file_name), std::move(bytes), provider, seen, 0);
    return lib;
}

void ActLibrary::load_act_bytes(const std::string& file_name, std::vector<std::uint8_t> bytes,
                                const FileProvider& provider, std::set<std::string>& seen, int depth)
{
    const std::string key = ascii_lower(file_name);
    if (!seen.insert(key).second || depth > 8) {
        return;
    }

    ActParseResult parsed;
    try {
        parsed = parse_act(bytes);
    } catch (const std::exception& e) {
        errors_.push_back(file_name + ": " + e.what());
        return;
    } catch (...) {
        errors_.push_back(file_name + ": unknown exception while parsing");
        return;
    }
    if (!parsed) {
        errors_.push_back(file_name + ": " + parsed.error);
        return;
    }

    if (parsed.act->is_compound()) {
        for (const std::string_view child : parsed.act->compound_children()) {
            const std::string c(child);
            std::optional<std::vector<std::uint8_t>> cb;
            try {
                if (provider) {
                    cb = provider(c);
                }
            } catch (const std::exception& e) {
                errors_.push_back("child " + c + ": provider error: " + e.what());
                continue;
            }
            if (cb && !cb->empty()) {
                load_act_bytes(c, std::move(*cb), provider, seen, depth + 1);
            }
        }
        return;
    }

    loaded_files_.push_back(file_name);
    acts_.push_back(std::move(*parsed.act));
    const Act& stored = acts_.back();
    for (const ActAction& a : stored.actions) {
        actions_.push_back(&a);
        const std::string link = act_norm_key(a.link_ani_name);
        if (!link.empty()) {
            by_ani_[link].push_back(&a);
        }
        const std::string an = act_norm_key(a.name);
        if (!an.empty()) {
            by_action_name_[an].push_back(&a);
        }
    }
}

std::vector<const ActAction*> ActLibrary::find_actions(std::string_view ani_name) const
{
    const std::string k = act_norm_key(ani_name);
    if (k.empty()) {
        return {};
    }
    auto it = by_ani_.find(k);
    if (it != by_ani_.end() && !it->second.empty()) {
        return it->second;
    }
    it = by_action_name_.find(k);
    return it != by_action_name_.end() ? it->second : std::vector<const ActAction*>{};
}

ActAssetRefs ActLibrary::refs(const ActAction& action)
{
    ActAssetRefs r;
    r.total_signals = static_cast<int>(action.signals.size());
    for (const ActSignal& s : action.signals) {
        if (s.signal_index == 4) {
            ++r.damage_signals;
        }
        // String table is indirect: index[i] is a data slot, data[slot] is the index into
        // the strings array.
        for (const std::int32_t slot : s.string_index) {
            const int vi = s.resolve_slot(slot);
            if (vi < 0 || static_cast<std::size_t>(vi) >= s.strings.size()) {
                continue;
            }
            const std::string_view t = act_trim(s.strings[static_cast<std::size_t>(vi)]);
            if (t.empty()) {
                continue;
            }
            const std::string ext = act_extension_of(t);
            if (!ext.empty()) {
                r.assets.insert(std::string(t)); // every extension-bearing reference, never dropped
            }
            if (ext == "wav" || ext == "ogg" || ext == "mp3") {
                r.music.insert(std::string(t));
            } else if (ext == "ptc") {
                r.particles.insert(std::string(t));
            } else if (ext == "eff") {
                r.effects.insert(std::string(t));
            } else if (ext == "dds" || ext == "dxt" || ext == "tga") {
                r.decals.insert(std::string(t));
            } else if (ext == "act") {
                r.actions.insert(std::string(t));
            } else if (ext == "skn" || ext == "msh" || ext == "ani" || ext == "cam") {
                r.meshes.insert(std::string(t));
            } else if (!ext.empty()) {
                r.other_assets.insert(std::string(t));
            } else if (!is_noise_token(t)) {
                r.other_strings.insert(std::string(t));
            }
        }
    }
    return r;
}

ActAssetRefs ActLibrary::collect_refs(const Act& act)
{
    ActAssetRefs all;
    for (const ActAction& a : act.actions) {
        merge_asset_refs(all, refs(a));
    }
    return all;
}

} // namespace dnt::viewers
