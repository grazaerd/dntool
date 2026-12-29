// prop_table.hpp - Dragon Nest resource\ext\proptable.dnt lookup for EtWorld animated props.
//
// Port of CDnWorldSector::GetPropClassID (sub_140B0C050) and CDnWorldActProp::InitializeTable
// (sub_140AF09C0): maps a PropInfo skin name ("*.skn") to its _ClassID and animation/action
// fields. Parse is lazy and cached by the app; 7,556 rows / 1.5 MB for the shipped client.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "dnt/dnt_table.hpp"

namespace dnt::viewers {

enum class PropClass {
    Static = 0,
    Action = 1,
    Broken = 2,
    Light = 4,
    Camera = 14,
    HitStateEffect = 20,
};

inline bool is_act_prop_class(int classId) {
    // CDnWorldSector::AllocProp (sub_140B0A740): only class 0, 4, 8 and 14 are non-ActProp.
    return classId != 0 && classId != 4 && classId != 8 && classId != 14;
}

struct PropTableRow {
    std::string name;
    std::string aniName;
    std::string actName;
    std::string defaultAction;
    int classId = 0;
    int intersectionType = 0;
    int cullingRange = 0;
    int specLevel = 0;
    bool forceShow = false;
    bool isStaticCollision = false;
};

struct PropTableParseResult;

class PropTable {
public:
    PropTable() = default;

    static PropTableParseResult parse(std::span<const std::uint8_t> data);

    bool empty() const { return m_rows.empty(); }
    std::size_t size() const { return m_rows.size(); }
    const std::vector<PropTableRow>& rows() const { return m_rows; }
    /** First-match (case-insensitive) lookup by _Name / skin file name. */
    const PropTableRow* find(std::string_view skinName) const;
    /** Exact client rule: Light.skn -> 4, Camera.skn -> 14, else proptable _ClassID (else 0). */
    int classIdFor(std::string_view skinName) const;
    /** Deterministic default action pick from a ';'-separated list (client uses one _rand() per instance). */
    static std::string pickDefaultAction(std::string_view list, std::uint64_t seed);

private:
    std::vector<PropTableRow> m_rows;
    std::unordered_map<std::string, std::size_t> m_byLowerName;
};

struct PropTableParseResult {
    bool ok = false;
    std::string error;
    PropTable table;
};

std::string to_string(PropClass c);

} // namespace dnt::viewers
