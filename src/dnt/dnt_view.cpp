#include "dnt_view.hpp"

#include "dnt_util.hpp"

#include <algorithm>
#include <unordered_set>

namespace dnt {

namespace {

constexpr const char* kSep = "   \xE2\x80\xA2   "; // "   •   "
constexpr const char* kBullet = "\xE2\x80\xA2";    // "•"
constexpr const char* kArrow = " \xE2\x86\x92 \""; // " → \""

bool isTextLikeName(const std::string& low) {
    static const char* const kParts[] = {"name", "desc", "explain", "text", "title", "msg", "message", "tooltip",
                                         "caption", "comment", "label", "hint", "uistring", "stringid"};
    for (const char* p : kParts)
        if (low.find(p) != std::string::npos) return true;
    return false;
}

bool hasWhitelistedName(const std::string& low) {
    static const std::unordered_set<std::string> kSet = {
        "nameid", "descriptionid", "jobname", "subtitlenameid", "nameidparam", "descriptionidparam",
        "titlenameid", "titlenameidparam", "mapnameid", "explanation", "modedescription",
        "skillexplanationid", "corestatusnameid"};
    return kSet.count(low) != 0;
}

} // namespace

DntView::DntView(const DntTable& table, std::string sourceName, const UiStringLookup* uistring, const DntRelations* relations,
                 bool connectIds)
    : table_(&table), sourceName_(std::move(sourceName)), ui_(uistring), rel_(relations), connectIds_(connectIds) {
    initTextModes();
}

std::string DntView::cleanHeader(std::string_view name) {
    if (!name.empty() && name[0] == '_') name.remove_prefix(1);
    return std::string(name);
}

bool DntView::isTextColumnName(std::string_view columnName) {
    std::string low = util::asciiLower(cleanHeader(columnName));
    if (hasWhitelistedName(low)) return true;
    return isTextLikeName(low);
}

bool DntView::isTextColumn(const Column& c) {
    if (c.isString()) return false;
    return isTextColumnName(c.name);
}

void DntView::initTextModes() {
    const size_t n = table_->fieldCount();
    translateCol_.assign(n, false);
    for (size_t ci = 0; ci < n; ++ci) {
        const Column& c = table_->column(ci);
        translateCol_[ci] = isTextColumn(c) || (!c.isString() && DntRelations::isUiStringColumn(sourceName_, c.name));
    }
}

void DntView::setTextMode(size_t col, bool on) {
    if (col < translateCol_.size()) translateCol_[col] = on;
}

std::string DntView::translatePlaceholders(std::string_view s) const { return util::translatePlaceholdersAny(ui_, s); }

std::optional<std::string> DntView::resolveUiMid(size_t row, size_t col, bool respectTextMode) const {
    uint8_t type = table_->columnType(col);
    if (type == TYPE_STRING || type == TYPE_PER || type == TYPE_FLOAT || !ui_) return std::nullopt;
    if (respectTextMode && !textMode(col)) return std::nullopt;
    long long v = table_->getLong(row, col);
    if (v <= 0 || v > UiStringLookup::MAX_MID) return std::nullopt;
    return ui_->lookup(int(v));
}

std::optional<std::string> DntView::resolveConnectedString(std::string_view colName, std::string_view raw) const {
    if (raw.empty() || !rel_ || !rel_->hasRelation(sourceName_, colName)) return std::nullopt;
    std::string_view s = util::trimView(raw);
    if (s.empty()) return std::nullopt;
    if (s.find(',') == std::string_view::npos) {
        long long v = util::parseLongStrict(s);
        if (v <= 0) return std::nullopt;
        auto h = rel_->resolve(sourceName_, colName, v);
        if (h && h->label && !h->label->empty()) return *h->label;
        return std::nullopt;
    }
    std::string out;
    bool any = false;
    for (std::string_view p : util::splitCommaViews(s)) {
        std::string_view tok = util::trimView(p);
        std::optional<std::string> rep;
        long long v = util::parseLongStrict(tok);
        if (v > 0) {
            auto h = rel_->resolve(sourceName_, colName, v);
            if (h && h->label && !h->label->empty()) rep = *h->label;
        }
        if (!out.empty()) out += ", ";
        if (rep) {
            out += *rep;
            any = true;
        } else {
            out.append(tok);
        }
    }
    return any ? std::optional<std::string>(std::move(out)) : std::nullopt;
}

std::string DntView::displayText(size_t row, size_t col) const {
    uint8_t type = table_->columnType(col);
    if (type == TYPE_STRING) {
        std::string s = table_->getString(row, col);
        if (s.empty() || util::startsWith(s, "#N/A")) return {};
        if (s.find('{') != std::string::npos) s = translatePlaceholders(s);
        // Some STRING columns still hold numeric row ids (e.g. npctable._MapIndex "1" or "8,11").
        if (connectIds_ && rel_) {
            auto linked = resolveConnectedString(table_->column(col).name, s);
            if (linked) return *linked;
        }
        return s;
    }
    if (auto ui = resolveUiMid(row, col, true)) return *ui;
    if (connectIds_ && rel_ && (type == TYPE_INT || type == TYPE_INT64 || type == TYPE_NA)) {
        const std::string& colName = table_->column(col).name;
        if (rel_->hasRelation(sourceName_, colName)) {
            auto h = rel_->resolve(sourceName_, colName, table_->getLong(row, col));
            if (h && h->label && !h->label->empty()) return *h->label;
        }
    }
    return table_->format(row, col);
}

std::string DntView::describeConnections(std::string_view colName, std::string_view raw) const {
    if (!rel_ || raw.empty() || !rel_->hasRelation(sourceName_, colName)) return {};
    std::string sb;
    for (std::string_view p : util::splitCommaViews(raw)) {
        long long v = util::parseLongStrict(util::trimView(p));
        if (v <= 0) continue;
        auto h = rel_->resolve(sourceName_, colName, v);
        if (!h) continue;
        if (!sb.empty()) sb += "; ";
        sb += "linked ";
        sb += h->tableName;
        if (h->matchCount > 1) {
            sb += "[ItemID " + std::to_string(h->rowId) + ", " + std::to_string(h->matchCount) + " rows]";
        } else {
            sb += "[ItemID " + std::to_string(h->rowId) + "]";
        }
        if (h->label) {
            sb += kArrow;
            sb += util::oneLine(*h->label, 160);
            sb += "\"";
        }
    }
    return sb;
}

std::string DntView::describeCell(size_t row, size_t col) const {
    if (row >= table_->rowCount() || col >= table_->fieldCount()) return {};
    const std::string& colName = table_->column(col).name;
    std::string value = table_->format(row, col);
    std::string shown = value;
    if (value.size() > 600) {
        size_t n = 600;
        while (n > 0 && ((unsigned char)value[n] & 0xC0) == 0x80) --n;
        shown = value.substr(0, n) + "\xE2\x80\xA6 (" + std::to_string(value.size()) + " chars)";
    }
    std::string sb = "Row " + std::to_string(row) + "  " + kBullet + "  ItemID " + std::to_string(table_->rowId(row)) + "  " +
                     kBullet + "  " + colName + " = " + shown;
    std::string links;
    std::string v = util::trim(value);

    // 1) numeric UI-string message id (text-like columns, regardless of the current text-mode toggle)
    if (isTextColumn(table_->column(col))) {
        auto s = resolveUiMid(row, col, false);
        if (s) {
            links += "uistring mid=";
            links += v;
            links += kArrow;
            links += util::oneLine(*s, 180);
            links += "\"";
        }
    }
    // 1b) formatted STRING columns with {mid} placeholders
    uint8_t type = table_->columnType(col);
    if (type == TYPE_STRING && v.find('{') != std::string::npos && v.find('}') > v.find('{')) {
        std::string ph;
        size_t pos = 0;
        while (pos < v.size()) {
            size_t ob = v.find('{', pos);
            if (ob == std::string::npos) break;
            size_t cb = v.find('}', ob + 1);
            if (cb == std::string::npos) break;
            std::string_view tok = util::trimView(std::string_view(v).substr(ob + 1, cb - ob - 1));
            pos = cb + 1;
            if (!util::isIntegerToken(tok) || tok.size() > 10) continue;
            int id = std::atoi(std::string(tok).c_str());
            auto s = (id > 0 && ui_) ? ui_->lookup(id) : std::nullopt;
            if (!s) continue;
            if (!ph.empty()) ph += "; ";
            ph += "{" + std::to_string(id) + "}";
            ph += kArrow;
            ph += util::oneLine(*s, 120);
            ph += "\"";
        }
        if (!ph.empty()) {
            if (!links.empty()) links += kSep;
            links += "uistring placeholders: " + ph;
        }
    }
    // 1c) cross-table id ("Connect IDs")
    if (type == TYPE_INT || type == TYPE_INT64 || type == TYPE_NA || type == TYPE_STRING) {
        std::string conn = describeConnections(colName, v);
        if (!conn.empty()) {
            if (!links.empty()) links += kSep;
            links += conn;
        }
    }
    if (!links.empty()) {
        sb += "\n";
        sb += links;
    }
    return sb;
}

bool DntView::isRawNumericCell(size_t row, size_t col) const {
    uint8_t type = table_->columnType(col);
    if (type == TYPE_STRING) return false;
    if (type == TYPE_BOOL || isFloatType(type)) return true;
    return !resolveUiMid(row, col, true).has_value();
}

bool DntView::matchesRow(size_t row, std::string_view q) const {
    const size_t cols = table_->fieldCount();
    for (size_t c = 0; c < cols; ++c) {
        uint8_t type = table_->columnType(c);
        if (type != TYPE_STRING && type != TYPE_PER && type != TYPE_FLOAT) {
            if (auto ui = resolveUiMid(row, c, true)) {
                std::string low = util::asciiLower(*ui);
                if (low.find(q) != std::string::npos) return true;
            }
            if (connectIds_ && rel_ && (type == TYPE_INT || type == TYPE_INT64 || type == TYPE_NA)) {
                const std::string& cn = table_->column(c).name;
                if (rel_->hasRelation(sourceName_, cn)) {
                    auto h = rel_->resolve(sourceName_, cn, table_->getLong(row, c));
                    if (h && h->label) {
                        std::string low = util::asciiLower(*h->label);
                        if (low.find(q) != std::string::npos) return true;
                    }
                }
            }
        } else if (type == TYPE_STRING) {
            std::string raw = table_->getString(row, c);
            if (raw.find('{') != std::string::npos) {
                std::string tr = util::asciiLower(translatePlaceholders(raw));
                if (tr.find(q) != std::string::npos) return true;
            }
            if (connectIds_ && rel_) {
                const std::string& cn = table_->column(c).name;
                if (rel_->hasRelation(sourceName_, cn)) {
                    auto linked = resolveConnectedString(cn, raw);
                    if (linked) {
                        std::string low = util::asciiLower(*linked);
                        if (low.find(q) != std::string::npos) return true;
                    }
                }
            }
        }
        if (table_->cellContains(row, c, q)) return true;
    }
    return std::to_string(table_->rowId(row)).find(q) != std::string::npos;
}

std::vector<uint32_t> DntView::search(std::string_view query) const {
    std::string q = util::asciiLower(util::trim(query));
    std::vector<uint32_t> out;
    if (q.empty()) return out;
    const size_t rows = table_->rowCount();
    for (size_t r = 0; r < rows; ++r)
        if (matchesRow(r, q)) out.push_back(uint32_t(r));
    return out;
}

} // namespace dnt
