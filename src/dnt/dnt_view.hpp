// DntViewer helper logic in C++: default uistring text-mode detection, displayText semantics,
// Connect-IDs label substitution, search matching and cell details (port of DntViewer).
#pragma once

#include "dnt_relations.hpp"
#include "dnt_table.hpp"
#include "uistring.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dnt {

class DntView {
public:
    DntView(const DntTable& table, std::string sourceName, const UiStringLookup* uistring = nullptr,
            const DntRelations* relations = nullptr, bool connectIds = true);

    const DntTable& table() const { return *table_; }
    const std::string& sourceName() const { return sourceName_; }
    void setUiStringLookup(const UiStringLookup* ui) { ui_ = ui; }
    void setRelations(const DntRelations* relations) { rel_ = relations; }
    void setConnectIds(bool on) { connectIds_ = on; }
    bool connectIds() const { return connectIds_; }

    /** Resets per-column "text mode" flags to their defaults (dntviewer2 whitelist + text-like names + mined uistring columns). */
    void initTextModes();
    size_t textModeCount() const { return translateCol_.size(); }
    bool textMode(size_t col) const { return col < translateCol_.size() && translateCol_[col]; }
    void setTextMode(size_t col, bool on);
    void toggleTextMode(size_t col) { setTextMode(col, !textMode(col)); }

    /** dntviewer2 textColumns whitelist + text-like name detection (leading underscore stripped, lower-case). */
    static bool isTextColumnName(std::string_view columnName);
    /** Initial uistring text mode for a column (STRING columns never use numeric text mode). */
    static bool isTextColumn(const Column& c);
    /** True when the mined data marks the column as a uistring message-id column. */
    static bool isUiStringColumn(std::string_view sourceTable, std::string_view columnName) {
        return DntRelations::isUiStringColumn(sourceTable, columnName);
    }
    /** Column header without the leading underscore the client uses for every field. */
    static std::string cleanHeader(std::string_view name);
    static bool isFloatType(uint8_t type) { return type == TYPE_PER || type == TYPE_FLOAT; }

    /** Text shown in a cell (uistring text mode, {mid} placeholders, #N/A blank, Connect IDs labels, raw format fallback). */
    std::string displayText(size_t row, size_t col) const;
    /** Resolves a numeric cell through uistring.xml when its column is in text mode (or respectTextMode == false). */
    std::optional<std::string> resolveUiMid(size_t row, size_t col, bool respectTextMode = true) const;
    /** Replaces {mid} placeholders inside a formatted STRING value; returns the input when nothing was replaced. */
    std::string translatePlaceholders(std::string_view s) const;
    /** Resolves a STRING cell holding a numeric id or comma list of ids against a linked DNT family. */
    std::optional<std::string> resolveConnectedString(std::string_view colName, std::string_view raw) const;
    /** Details text for a cell's cross-table links, e.g. `linked maptable.dnt[ItemID 1] -> "Prairie Town"`. */
    std::string describeConnections(std::string_view colName, std::string_view rawText) const;
    /** Full details bar text: `Row R • ItemID I • _Col = raw` plus uistring / placeholder / Connect-IDs links. */
    std::string describeCell(size_t row, size_t col) const;

    /** Case-insensitive substring match over all cells of a row (displayed/resolved text and raw text, plus the row id). */
    bool matchesRow(size_t row, std::string_view queryLower) const;
    /** All row indices matching the query (trimmed, case-insensitive); empty query returns no rows. */
    std::vector<uint32_t> search(std::string_view query) const;

    /** True when the cell holds a plain numeric value (not a STRING / uistring-translated cell) - used by the XLSX writer. */
    bool isRawNumericCell(size_t row, size_t col) const;

private:
    const DntTable* table_;
    std::string sourceName_;
    const UiStringLookup* ui_;
    const DntRelations* rel_;
    bool connectIds_ = true;
    std::vector<bool> translateCol_;
};

} // namespace dnt
