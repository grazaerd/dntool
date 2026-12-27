// Cross-table id resolution for DNT tables ("Connect IDs").
//
// Some numeric columns hold keys of rows in OTHER DNT table families (e.g. itemtable._NeedItemID1
// -> an item row, maptable._EnterConditionTableID -> a stageentertable row, itemtable._EnchantID
// -> enchanttable rows). This class encodes the mined rule table (dnt_relations_data.hpp: 936
// verified / verified_data / self_ref / uistring rows) plus hand-written column-key rules and
// NEVER exclusions.
//
// Target families = all resource/ext/<prefix>*.dnt files with the same FieldCount (client
// semantics: tables of a family are concatenated). Lookups are by row ItemID ("ROW" key) or by a
// secondary column ("COL" key, e.g. _EnchantID); labels come from the target row (UI-string id
// via UiStringLookup, literal name column, or {mid} placeholder string).
//
// Memory: raw DntTable bytes are discarded after each file; only compact sorted indexes
// (keys + row ids + table index + pooled labels + match counts) are retained. Warm-up runs on
// std::thread; resolve() is non-blocking and only uses already-published indexes.
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dnt {

class UiStringLookup;

/** Description of one foreign-key target. */
struct Relation {
    std::string targetFamily;             // family prefix, e.g. "itemtable" -> resource/ext/itemtable*.dnt
    std::optional<std::string> keyColumn; // nullopt = target row ItemID; else target column name (e.g. "_EnchantID")
    std::vector<std::string> labelColumns;
};

/** Resolved target row of a cell value. */
struct RelationHit {
    std::string family;
    std::string tableName; // lower-case basename of the target .dnt file (incl. ".dnt")
    int32_t rowId = 0;     // ItemID of the target row (or of the first matching row for COL links)
    std::optional<std::string> label;
    int32_t matchCount = 1; // >1 for non-unique COL keys (e.g. _EnchantID levels)
};

/** One file handed to the family provider. */
struct DntSourceFile {
    std::string baseName; // lower-case file basename including ".dnt"
    std::vector<uint8_t> bytes;
};

/**
 * Returns all DNT files whose lower-case basename starts with the given family prefix (all
 * resource\ext trees, sorted by basename, zero-length tombstones skipped). The UI passes a
 * PAK-backed provider; tools/tests use makeFilesystemProvider().
 */
using FamilyProvider = std::function<std::vector<DntSourceFile>(const std::string& familyPrefixLower)>;

/** True when `baseNameLower` belongs to the family `familyPrefixLower` (base.startsWith(prefix)). */
bool isFamilyBasename(std::string_view baseNameLower, std::string_view familyPrefixLower);

/** Filesystem provider over one or more directories scanned recursively for *.dnt (keyed by basename). */
FamilyProvider makeFilesystemProvider(const std::vector<std::string>& directories);
FamilyProvider makeFilesystemProvider(const std::string& directory);

class DntRelations {
public:
    explicit DntRelations(const UiStringLookup* uistring = nullptr);
    ~DntRelations();
    DntRelations(const DntRelations&) = delete;
    DntRelations& operator=(const DntRelations&) = delete;

    /** Non-owning UiStringLookup used for labels; may be set later (already-built mid labels resolve live). */
    void setUiStringLookup(const UiStringLookup* uistring);
    void setProvider(FamilyProvider provider);

    // ---------------------------------------------------------------- static rule engine
    /** Source table base name without directory and ".dnt", lower-case. */
    static std::string sourceBase(std::string_view sourceTable);
    /** Family name = source base name up to the first underscore. */
    static std::string familyOf(std::string_view sourceTable);
    /** Column normalisation: trimmed, lower-case, without a leading underscore. */
    static std::string normalizeColumn(std::string_view columnName);

    /**
     * FK relation for (source table, column), or nullptr. Mined high-confidence relations come
     * first; hand-written column-key rules are the fallback; NEVER exclusions keep uistring ids,
     * enums and flags raw. Results (including "no relation") are cached per (sourceBase, column).
     */
    static const Relation* relationFor(std::string_view sourceTable, std::string_view columnName);
    static bool hasRelation(std::string_view sourceTable, std::string_view columnName) {
        return relationFor(sourceTable, columnName) != nullptr;
    }
    /** True when the mined data marks this column as a uistring message-id column (text mode default ON). */
    static bool isUiStringColumn(std::string_view sourceTable, std::string_view columnName);
    /** True when the column name is excluded from linking by the NEVER patterns. */
    static bool isNeverLinked(std::string_view columnName);

    // ---------------------------------------------------------------- resolution
    /** Resolves a numeric cell value against its target family. Never blocks: only published indexes. */
    std::optional<RelationHit> resolve(std::string_view sourceTable, std::string_view columnName, long long value) const;
    /** Same as resolve(), but builds the target family index synchronously when needed. */
    std::optional<RelationHit> resolveBlocking(std::string_view sourceTable, std::string_view columnName, long long value);

    /** Background std::thread warm-up of all relations of the opened table; onDone runs at the end. */
    void warmUpAsync(std::string_view sourceTable, const std::vector<std::string>& columnNames, std::function<void()> onDone = {});
    /** Synchronous warm-up for all relations of the table. */
    bool warmUpBlocking(std::string_view sourceTable, const std::vector<std::string>& columnNames);
    /** Joins all background warm-up threads (call before destroying / in tests). */
    void waitForWarmUp();

    /** Drops cached families that are not in `keepFamilies` (used when a new table is opened). */
    void pruneExcept(const std::vector<std::string>& keepFamilies);
    /** Drops all cached target indexes. */
    void clearCache();
    /** True when a target family is cached (loaded, loading, or known empty). */
    bool hasCachedFamily(std::string_view family) const;

    struct Stats {
        size_t families = 0;    // cached target families (loaded / loading)
        size_t indexes = 0;     // published lookup indexes
        size_t entries = 0;     // index entries (unique COL keys / all ROW rows)
        size_t indexBytes = 0;  // entries arrays
        size_t poolBytes = 0;   // label string pools
        size_t indexMemoryBytes() const { return indexBytes + poolBytes; }
        uint64_t filesParsed = 0;    // DNT files parsed by the provider path
        uint64_t filesDiscarded = 0; // parsed tables released after their index rows were extracted
    };
    Stats stats() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace dnt
