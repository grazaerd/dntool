#ifndef DNT_VIEWERS_ACT_LIBRARY_HPP
#define DNT_VIEWERS_ACT_LIBRARY_HPP

// ACT library: links a mesh/skin base name to its sibling .act, loads binary ACTs and resolves
// compound text playlists recursively through a caller-supplied file provider, indexes actions
// by linkAniName (and action name), and collects asset references from signal string tables.
//
// C++20 implementation of ActLibrary and the asset-related ViewerUtils helpers
// (extensionOf / findAssetBytes ranking is left to the provider).

#include "viewers/act.hpp"

#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace dnt::viewers {

// Asset references collected from one ACT action (or merged over several actions).
struct ActAssetRefs {
    std::set<std::string> music;         // .wav / .ogg / .mp3
    std::set<std::string> particles;     // .ptc
    std::set<std::string> effects;       // .eff
    std::set<std::string> decals;        // .dds / .dxt / .tga
    std::set<std::string> actions;       // .act
    std::set<std::string> meshes;        // .skn / .msh / .ani / .cam
    std::set<std::string> other_assets;  // .ui, typo extensions (.ptcc/.efff/...), other exts
    std::set<std::string> assets;        // every string carrying an extension (superset of above)
    std::set<std::string> other_strings; // non-extension, non-noise strings
    int damage_signals = 0;              // number of signal index 4 (SI_DAMAGE)
    int total_signals = 0;
};

// Inserts all sets of `src` into `dst` and adds the signal counters.
void merge_asset_refs(ActAssetRefs& dst, const ActAssetRefs& src);

// Lowercase file extension of an asset token, or "" when the token carries no valid extension.
// Port of ViewerUtils.extensionOf: trims, strips trailing '.', ';', '<', '>', takes the part
// after the last '.' (must be after the last path separator), requires only [a-z0-9_] and at
// least one ASCII letter (so "123.456" -> "").
std::string act_extension_of(std::string_view token);

// ActLibrary.norm: remove NUL bytes, trim ASCII whitespace, lowercase ASCII.
std::string act_norm_key(std::string_view text);

class ActLibrary {
public:
    // Returns the bytes of `fileName`, or nullopt if it does not exist / cannot be read.
    // The provider owns lookup semantics: case-insensitive matching, stripping any path from
    // the name, and directory ranking (ViewerUtils.findAssetBytes(ui, name, preferDir)).
    using FileProvider = std::function<std::optional<std::vector<std::uint8_t>>(const std::string& fileName)>;
    using AssetRefs = ActAssetRefs;

    ActLibrary() = default;

    // Loads `<baseName trimmed>.act` via `provider`, then recursively resolves compound text
    // playlists: each trimmed child line is passed to `provider`. Missing, empty and
    // already-seen (case-insensitive) children are skipped; recursion stops at depth > 8
    // (root = depth 0). Parse errors are collected in errors() and do not abort loading.
    // `base_dir` is the caller's preferred directory (baseDir); it is the same
    // for all recursion levels, so callers bind it into their provider (preferDir = base_dir).
    static ActLibrary load(std::string_view base_name, std::string_view base_dir, const FileProvider& provider);

    // Same as load() when the root file bytes have already been obtained by the caller
    // (the root is registered under `file_name`, which is used for loaded_files()/seen/errors).
    static ActLibrary load_from_bytes(std::string_view file_name, std::vector<std::uint8_t> bytes,
                                      std::string_view base_dir, const FileProvider& provider);

    bool empty() const noexcept { return actions_.empty(); }
    std::size_t action_count() const noexcept { return actions_.size(); }
    const std::vector<std::string>& loaded_files() const noexcept { return loaded_files_; }
    const std::vector<const ActAction*>& actions() const noexcept { return actions_; }
    const std::vector<std::string>& errors() const noexcept { return errors_; }
    // Parsed binary leaves in load order (owns the actions; pointers above stay valid).
    const std::vector<Act>& acts() const noexcept { return acts_; }

    // Actions whose linkAniName matches `ani_name` (case-insensitive, trimmed; NULs ignored).
    // Falls back to matching the action name when no linkAniName matches. Order follows loading
    // and action order inside each file.
    std::vector<const ActAction*> find_actions(std::string_view ani_name) const;

    // Port of ActLibrary.refs(ActAction): resolves every string-table entry through the table
    // indirection (slot -> data[slot] -> strings[index]) and classifies by extension.
    static AssetRefs refs(const ActAction& action);
    // Union of refs() over all actions of an ACT (binary or compound text).
    static AssetRefs collect_refs(const Act& act);

private:
    void load_act_bytes(const std::string& file_name, std::vector<std::uint8_t> bytes,
                        const FileProvider& provider, std::set<std::string>& seen, int depth);

    std::vector<Act> acts_;
    std::vector<std::string> loaded_files_;
    std::vector<const ActAction*> actions_;
    std::map<std::string, std::vector<const ActAction*>, std::less<>> by_ani_;
    std::map<std::string, std::vector<const ActAction*>, std::less<>> by_action_name_;
    std::vector<std::string> errors_;
};

} // namespace dnt::viewers

#endif // DNT_VIEWERS_ACT_LIBRARY_HPP
