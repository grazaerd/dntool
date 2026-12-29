// prop_table.cpp - proptable.dnt parser + CDnWorldSector::GetPropClassID port.
#include "prop_table.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>

#include "dnt/dnt_util.hpp"

namespace dnt::viewers {

namespace {

std::string lowerCopy(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

std::string baseNameOf(std::string_view s) {
    const std::size_t slash = s.find_last_of("\\/");
    return std::string(slash == std::string_view::npos ? s : s.substr(slash + 1));
}

int intCell(const DntTable& t, std::size_t row, int col) {
    if (col < 0) return 0;
    return static_cast<int>(t.getLong(row, static_cast<std::size_t>(col)));
}

std::string strCell(const DntTable& t, std::size_t row, int col) {
    if (col < 0) return {};
    return t.getString(row, static_cast<std::size_t>(col));
}

bool boolCell(const DntTable& t, std::size_t row, int col) {
    if (col < 0) return false;
    return intCell(t, row, col) != 0;
}

} // namespace

std::string to_string(PropClass c) {
    switch (c) {
    case PropClass::Static: return "Static";
    case PropClass::Action: return "Action";
    case PropClass::Broken: return "Broken";
    case PropClass::Light: return "Light";
    case PropClass::Camera: return "Camera";
    case PropClass::HitStateEffect: return "HitStateEffect";
    }
    return "Class" + std::to_string(static_cast<int>(c));
}

PropTableParseResult PropTable::parse(std::span<const std::uint8_t> data) {
    PropTableParseResult out;
    if (data.empty()) {
        out.error = "proptable.dnt is empty";
        return out;
    }
    DntTable table;
    try {
        table = DntTable::parse(data.data(), data.size());
    } catch (const std::exception& ex) {
        out.error = ex.what();
        return out;
    }
    const int cName = table.columnIndex("_Name");
    const int cClass = table.columnIndex("_ClassID");
    const int cAni = table.columnIndex("_AniName");
    const int cAct = table.columnIndex("_ActName");
    const int cDefault = table.columnIndex("_DefaultAction");
    const int cInter = table.columnIndex("_IntersectionType");
    const int cCull = table.columnIndex("_CullingRange");
    const int cSpec = table.columnIndex("_SpecLevel");
    const int cForce = table.columnIndex("_ForceShow");
    const int cStaticCol = table.columnIndex("_IsStaticCollision");
    if (cName < 0) {
        out.error = "proptable.dnt has no _Name column";
        return out;
    }
    out.table.m_rows.clear();
    out.table.m_rows.reserve(table.rowCount());
    for (std::size_t r = 0; r < table.rowCount(); ++r) {
        PropTableRow row;
        row.name = baseNameOf(util::trim(strCell(table, r, cName)));
        if (row.name.empty()) continue;
        const std::string key = lowerCopy(row.name);
        if (out.table.m_byLowerName.find(key) != out.table.m_byLowerName.end()) continue; // first wins
        row.classId = intCell(table, r, cClass);
        row.aniName = util::trim(strCell(table, r, cAni));
        row.actName = util::trim(strCell(table, r, cAct));
        row.defaultAction = util::trim(strCell(table, r, cDefault));
        row.intersectionType = intCell(table, r, cInter);
        row.cullingRange = intCell(table, r, cCull);
        row.specLevel = intCell(table, r, cSpec);
        row.forceShow = boolCell(table, r, cForce);
        row.isStaticCollision = boolCell(table, r, cStaticCol);
        out.table.m_byLowerName.emplace(key, out.table.m_rows.size());
        out.table.m_rows.push_back(std::move(row));
    }
    out.ok = true;
    return out;
}

const PropTableRow* PropTable::find(std::string_view skinName) const {
    const std::string key = lowerCopy(baseNameOf(util::trim(skinName)));
    auto it = m_byLowerName.find(key);
    return it == m_byLowerName.end() ? nullptr : &m_rows[it->second];
}

int PropTable::classIdFor(std::string_view skinName) const {
    const std::string key = lowerCopy(baseNameOf(util::trim(skinName)));
    if (key == "light.skn") return static_cast<int>(PropClass::Light);
    if (key == "camera.skn") return static_cast<int>(PropClass::Camera);
    if (const PropTableRow* row = find(key)) return row->classId;
    return static_cast<int>(PropClass::Static);
}

std::string PropTable::pickDefaultAction(std::string_view list, std::uint64_t seed) {
    std::vector<std::string> parts;
    std::size_t pos = 0;
    while (pos < list.size()) {
        const std::size_t semi = list.find(';', pos);
        const std::string tok = util::trim(semi == std::string_view::npos ? list.substr(pos) : list.substr(pos, semi - pos));
        if (!tok.empty()) parts.push_back(tok);
        if (semi == std::string_view::npos) break;
        pos = semi + 1;
    }
    if (parts.empty()) return {};
    // FNV-1a seed -> deterministic instance phase/action choice (client rolls _rand() once per instance).
    std::uint64_t h = 14695981039346656037ULL ^ seed;
    for (char c : list) {
        h ^= static_cast<unsigned char>(c);
        h *= 1099511628211ULL;
    }
    return parts[static_cast<std::size_t>(h % parts.size())];
}

} // namespace dnt::viewers
