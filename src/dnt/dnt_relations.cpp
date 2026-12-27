#include "dnt_relations.hpp"

#include "dnt_relations_data.hpp"
#include "dnt_table.hpp"
#include "dnt_util.hpp"
#include "uistring.hpp"

#include <algorithm>
#include <climits>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <regex>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace dnt {

namespace {

// ---------------------------------------------------------------------------- static rule engine

struct MinedRule {
    std::string tier;
    bool sourceIsString = false;
    std::string targetFamily;
    std::string labelCol;
};

struct Rule {
    std::regex src;
    std::regex col;
    Relation rel;
};

struct RulesEngine {
    std::unordered_map<std::string, MinedRule> mined; // (family + '\0' + normalized column) -> rule
    std::regex never;
    std::vector<Rule> rules;
    mutable std::mutex cacheMutex;
    mutable std::unordered_map<std::string, std::optional<Relation>> cache; // (source base + '\0' + col) -> relation | none

    RulesEngine() : never(std::string(kNeverPattern), std::regex::ECMAScript | std::regex::optimize) {
        loadMined();
        buildRules();
    }

    // Columns that never link to DNT rows (uistring ids, enums, flags, grouping ids ...).
    // `title(?!\w*id)` is simplified to `title`: under whole-string matching the
    // lookahead is redundant (both reject "titleid" and accept "title").
    static constexpr const char* kNeverPattern =
        "type|typeparam\\d|effect|class|classid|job|jobcode\\w*|needjobclass|allowmaptype(s)?|maptype|mapsubtype"
        "|itemcategorytype|maincategory|subcategoryid|shopid|tabid|listid|group|globalskillgroup|gachanum|charmnum"
        "|sn|mailtype|droptype|stateeffecttableid|stateeffectotherid|explain\\w*|explanation\\w*|description\\w*|desc\\w*"
        "|nameid\\w*|title|info|priority|maxlevel|minlevel|level\\w*|prob\\w*|ratio\\w*|count\\w*|value\\w*"
        "|order\\w*|index|idx|sort\\w*|revision\\w*";

    void loadMined() {
        const char* p = detail::DNT_RELATIONS_TSV;
        const char* end = p + sizeof(detail::DNT_RELATIONS_TSV) - 1;
        while (p < end) {
            const char* nl = static_cast<const char*>(std::memchr(p, '\n', size_t(end - p)));
            const char* lineEnd = nl ? nl : end;
            std::string_view line(p, size_t(lineEnd - p));
            p = nl ? nl + 1 : end;
            if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
            if (line.empty() || line[0] == '#') continue;
            std::vector<std::string_view> f;
            size_t pos = 0;
            for (;;) {
                size_t tab = line.find('\t', pos);
                if (tab == std::string_view::npos) {
                    f.push_back(line.substr(pos));
                    break;
                }
                f.push_back(line.substr(pos, tab - pos));
                pos = tab + 1;
            }
            if (f.size() < 6) continue;
            MinedRule m;
            m.tier = std::string(f[0]);
            m.sourceIsString = (f[2] == "1");
            m.targetFamily = std::string(f[4]);
            m.labelCol = util::trim(f[5]);
            std::string family(f[1]);
            std::string col = DntRelations::normalizeColumn(f[3]);
            mined[family + '\0' + col] = std::move(m);
        }
    }

    void rule(const char* srcRegex, const char* colRegex, const char* targetFamily, const char* keyColumn,
              std::initializer_list<const char*> labels = {}) {
        Rule r{std::regex(srcRegex, std::regex::ECMAScript | std::regex::optimize),
               std::regex(colRegex, std::regex::ECMAScript | std::regex::optimize), Relation{}};
        r.rel.targetFamily = targetFamily;
        if (keyColumn) r.rel.keyColumn = DntRelations::normalizeColumn(keyColumn);
        for (const char* l : labels) r.rel.labelColumns.emplace_back(l);
        rules.push_back(std::move(r));
    }

    void buildRules() {
        const char* const L[] = {"_NameID", "_StaticName", "_Name"}; // LBL_ITEM
        const char* const LS[] = {"_NameID", "_StaticName"};          // skill labels
        const char* const LM[] = {"_MapNameID"};                      // map labels
        const char* const LA[] = {"_StaticName", "_Name"};            // actor labels
        const char* const LSN[] = {"_NameID", "_Name"};               // setitem / parts labels
        auto item = [&](const char* s, const char* c) { rule(s, c, "itemtable", nullptr, {L[0], L[1], L[2]}); };

        // ---------------- itemtable family ----------------
        rule("^stageentertable$", "needitemid", "itemtable", nullptr, {L[0], L[1], L[2]});
        item("^stageentertable$", "needignoreitemid|partyneedignoreitemid");
        item("^itemcompoundtable(_|$)", "successitemid\\d+|slotid\\d*id|failitemid\\d+");
        item("^itemcompoundgrouptable$", "tooltipitemid");
        item("^combinedshoptable(_|$)", "itemindex");
        item("^itemdroptable(_|$)", "item\\d+index");
        item("^enchanttable(_|$)", "needitemid\\d*");
        item("^enchanttransfertable$", "needitemid[12]");
        item("^skillleveltable(_|$)", "needitem");
        item("^skilltable(_|$)", "unlockskillbookitemid");
        item("^itemtable(_|$)", "needbuyitem");
        item("^charmitemtable(_|$)", "itemid");
        item("^charmitemkeytable$", "key\\d+|charmitemid");
        rule("^instantlyusetable$", "itemid", "itemtable_point", nullptr, {L[0], L[1], L[2]});
        item("^talismanslottable$", "item");
        item("^vehicletable$", "defaultparts[ab]");
        item("^reputetable$", "plusitemid");
        item("^(streetstalltable|mailtable|questrewardtable|questremotetable|dailymissiontable|missiontable|globalevent|pgame\\w*|pvpgamemodetable|cashgoodsinfotable|keepboxprovideitemtable|nexon\\w*)$",
             "itemid\\d*|collectitemid|modedefaultrewarditem|mailpresentitem[12]|rewarditemid\\d*|needitemid\\d*");
        item("^.*table(_|$)",
             "needitemid\\d*|itemid\\d*|item\\d+index|itemindex|slot\\d+id|successitemid\\d+|failitemid\\d+"
             "|tooltipitemid|plusitemid|needbuyitem|needitem|key\\d+|defaultparts[ab]|subitemid|rewarditemid\\d*"
             "|modedefaultrewarditem|nextgradeitemindex|unlockskillbookitemid");

        // ---------------- item drop tables / drop groups ----------------
        rule("^stagecleardroptable$", "dropid", "itemdroptable_stageclear", nullptr);
        rule("^itemdropgrouptable(_|$)", "dropid", "itemdroptable", nullptr);
        rule("^enchanttable(_|$)", "disjointdrop", "itemdroptable_disjoint", nullptr);
        rule("^itemtable(_|$)", "disjointdrop\\d*", "itemdroptable_disjoint", nullptr);
        rule("^enchanttable(_|$)", "failresultdropitemtableid", "itemdroptable", nullptr);
        rule("^prop(table)?$", "itemdroptableindex", "itemdroptable", nullptr);
        rule("^.*table(_|$)", "disjointdrop\\d*|failresultdropitemtableid|itemdroptableindex", "itemdroptable", nullptr);
        rule("^.*table(_|$)", "itemdropgroupid|dropgroupid", "itemdropgrouptable", "_DropGroupID");

        // ---------------- skill tables ----------------
        rule("^skillleveltable(_|$)", "skillindex", "skilltable", nullptr, {LS[0], LS[1]});
        rule("^skilltreetable$", "skilltableid|parentskillid\\d+", "skilltable", nullptr, {LS[0], LS[1]});
        rule("^skillvideotable$", "skillid", "skilltable", nullptr, {LS[0], LS[1]});
        rule("^glyphskilltable$", "skillid", "skilltable", nullptr, {LS[0], LS[1]});
        rule("^itemtable(_|$)", "skillid", "skilltable", nullptr, {LS[0], LS[1]});
        rule("^potentialtable(_|$)", "skillid", "skilltable", nullptr, {LS[0], LS[1]});
        rule("^setitemtable$", "skillid", "skilltable", nullptr, {LS[0], LS[1]});
        rule("^skilltable(_|$)", "baseskillid", "skilltable", nullptr, {LS[0], LS[1]});
        rule("^monstertable(_|$)", "skilltable", "monsterskilltable", nullptr, {LS[0], LS[1]});
        rule("^totallevelskill$", "skilltableid", "skilltable", nullptr, {LS[0], LS[1]});
        rule("^.*table(_|$)", "skillid|skilltableid|parentskillid\\d+|baseskillid", "skilltable", nullptr, {LS[0], LS[1]});

        // ---------------- maps / stage ----------------
        rule("^stageentertable$", "sharecountmap|hellmapid|slayermapid", "maptable", nullptr, {LM[0]});
        rule("^stageentertable$", "abyssquestid", "questtable", nullptr, {"_NameID"});
        rule("^stageentertable$", "needmission|clearmissionid", "missiontable", nullptr, {"_TitleNameID"});
        rule("^maptable$", "enterconditiontableid", "stageentertable", nullptr);
        rule("^maptable$", "cleardungeontableid_(easy|normal|hard|veryhard|nightmare|chaos|hell)", "stagecleartable", nullptr);
        rule("^maptable$", "cptableid_(easy|normal|hard|veryhard|nightmare|chaos|hell)", "cptable", nullptr);
        rule("^maptable$", "gate\\d+mapindex", "maptable", nullptr, {LM[0]});
        rule("^maptable$", "weatherid", "weathertable", nullptr);
        rule("^mapgatetable$", "mapindex", "maptable", nullptr, {LM[0]});
        rule("^stagerewardtable$", "dungeonid", "maptable", nullptr, {LM[0]});
        rule("^stagecleartable$", "returnworldid", "maptable", nullptr, {LM[0]});
        rule("^.*table(_|$)",
             "mapindex|mapid|gate\\d+mapindex|sharecountmap|dungeonid|returnworldid|hellmapid|slayermapid"
             "|worldmapid|maptableid",
             "maptable", nullptr, {LM[0]});

        // ---------------- npc / monster / actor ----------------
        rule("^monstertable(_|$)", "actortableid", "actortable", nullptr, {LA[0], LA[1]});
        rule("^npcreactiontable$|^storebenefit$|^stamptable$|^triggervariabletable$|^reputetable$", "npcid", "npctable", nullptr, {"_NameID"});
        rule("^npctable$", "actorindex", "actortable", nullptr, {LA[0], LA[1]});
        rule("^reputetable$", "mapid", "maptable", nullptr, {LM[0]});
        rule("^reputetable$", "unionid", "uniontable", nullptr);
        rule("^reputetable$", "npcpresentid[12]", "presenttable", nullptr);
        rule("^monsterweighttable$", "monstertableindex", "monstertable", nullptr, {"_NameID"});
        rule("^vehicletable$", "petleveltypeid", "petleveltable", "_PetLevelTypeID");
        rule("^vehicletable$", "foodid", "petfoodtable", nullptr, {"_NameID"});
        rule("^vehicletable$", "vehicleactorid", "actortable", nullptr, {LA[0], LA[1]});
        rule("^farmcultivatetable$", "skinid", "farmskintable", nullptr);
        rule("^fishingareatable$", "fishingpointid", "fishingpointtable", nullptr);
        rule("^.*table(_|$)", "npcid", "npctable", nullptr, {"_NameID"});
        rule("^.*table(_|$)", "monstertableindex|monsterid", "monstertable", nullptr, {"_NameID"});

        // ---------------- quest / mission / mail / appellation ----------------
        rule("^missiontable$|^dailymissiontable$", "rewardappellation", "appellationtable", nullptr, {"_NameID"});
        rule("^missiontable$|^dailymissiontable$", "mailid", "mailtable", nullptr, {"_MailTitle"});
        rule("^timeeventtable$", "missionid", "missiontable", nullptr, {"_TitleNameID"});
        rule("^.*table(_|$)", "questid\\d*|abyssquestid|randomquestid", "questtable", nullptr, {"_NameID"});
        rule("^.*table(_|$)", "needmission|clearmissionid", "missiontable", nullptr, {"_TitleNameID"});
        rule("^.*table(_|$)", "mailid\\d*|cashmailid|masterfailuremailid|mastersuccessmailid|pupilfailuremailid|pupilsuccessmailid",
             "mailtable", nullptr, {"_MailTitle"});
        rule("^.*table(_|$)", "rewardappellation", "appellationtable", nullptr, {"_NameID"});

        // ---------------- enchant / potential / compound / set / parts ----------------
        rule("^itemtable(_|$)", "enchantid", "enchanttable", "_EnchantID");
        rule("^enchanttable(_|$)", "needitemtableid", "enchantneeditemtable", nullptr);
        rule("^itemcompoundtable(_|$)", "compoundgroupid", "itemcompoundgrouptable", "_CompoundGroupID");
        rule("^itemcompoundtable(_|$)", "compoundpotentialid", "potentialtable", "_PotentialID");
        rule("^enchanttable(_|$)", "potentialid", "potentialtable", "_PotentialID");
        rule("^partstable(_|$)|^weapontable(_|$)", "setitemid", "setitemtable", nullptr, {LSN[0], LSN[1]});
        rule("^itemcompoundgrouptable$", "setid", "setitemtable", nullptr, {LSN[0], LSN[1]});
        rule("^partstable(_|$)", "subparts\\d+", "partstable", nullptr, {LSN[0], LSN[1]});
        rule("^partstable(_|$)", "actorfaceid", "faceanimationtable", nullptr);
        rule("^potentialtable(_|$)", "skillid", "skilltable", nullptr, {LS[0], LS[1]});
        rule("^itemtable(_|$)", "sealid", "sealcounttable", nullptr);
        rule("^itemtable(_|$)", "typeparam3", "charmcounttable", nullptr);
        rule("^jobtable$", "parentjob|baseclass", "jobtable", nullptr, {"_JobName"});
        rule("^skilltable(_|$)", "needjob", "jobtable", nullptr, {"_JobName"});
        rule("^.*table(_|$)", "weatherid", "weathertable", nullptr);
        rule("^.*table(_|$)", "petleveltypeid", "petleveltable", "_PetLevelTypeID");
        rule("^.*table(_|$)", "foodid", "petfoodtable", nullptr, {"_NameID"});
        rule("^.*table(_|$)", "unionid", "uniontable", nullptr);
        rule("^.*table(_|$)", "skinid", "farmskintable", nullptr);
        rule("^.*table(_|$)", "fishingpointid", "fishingpointtable", nullptr);
        rule("^.*table(_|$)", "sealid", "sealcounttable", nullptr);
    }
};

const RulesEngine& engine() {
    static const RulesEngine e;
    return e;
}

std::optional<Relation> computeRelation(const RulesEngine& e, const std::string& src, const std::string& col) {
    auto it = e.mined.find(DntRelations::familyOf(src) + '\0' + col);
    if (it != e.mined.end()) {
        const MinedRule& m = it->second;
        if (m.targetFamily == "uistring") return std::nullopt; // handled by the uistring text-mode path
        Relation r;
        r.targetFamily = m.targetFamily;
        if (!m.labelCol.empty() && m.labelCol.find(' ') == std::string::npos && m.labelCol[0] != '(') r.labelColumns.push_back(m.labelCol);
        return r;
    }
    if (std::regex_match(col, e.never)) return std::nullopt; // never-link patterns win (uistring/enums/flags)
    for (const Rule& r : e.rules) {
        // `src` patterns are written as prefixes (`^itemtable(_|$)`) plus a few exact `$`-anchored
        // names; regex_search gives prefix semantics so suffixed family files (itemtable_cash, ...)
        // inherit the rules of their base table. Columns must match the whole normalised name.
        if (std::regex_search(src, r.src) && std::regex_match(col, r.col)) return r.rel;
    }
    return std::nullopt;
}

// ---------------------------------------------------------------------------- index structures

struct IndexEntry {
    int32_t key = 0;
    int32_t rowId = 0;
    uint32_t labelOff = 0;
    int32_t labelMid = 0;
    uint32_t matchCount = 1;
    uint16_t tableIdx = 0;
    uint16_t labelLen = 0;
};
static_assert(sizeof(IndexEntry) == 24, "IndexEntry should stay compact");

struct Index {
    std::vector<IndexEntry> entries; // sorted by key
    std::string pool;                // precomputed label text
};

struct IndexSpec {
    std::optional<std::string> keyColumn; // normalised; nullopt = ItemID ROW key
    std::vector<std::string> labelColumns;
    std::string cacheKey;
};

IndexSpec makeSpec(const Relation& rel) {
    IndexSpec s;
    if (rel.keyColumn) s.keyColumn = DntRelations::normalizeColumn(*rel.keyColumn);
    for (const auto& l : rel.labelColumns) s.labelColumns.push_back(DntRelations::normalizeColumn(l));
    s.cacheKey = s.keyColumn ? *s.keyColumn : std::string();
    s.cacheKey.push_back('\x1f');
    for (size_t i = 0; i < s.labelColumns.size(); ++i) {
        if (i) s.cacheKey.push_back(',');
        s.cacheKey += s.labelColumns[i];
    }
    return s;
}

struct LabelPlan {
    struct Col {
        int ci;
        uint8_t type;
    };
    std::vector<Col> cols;
};

LabelPlan makeLabelPlan(const DntTable& t, const std::vector<std::string>& labelCols) {
    static const char* const kFallback[] = {"_NameID", "_MapNameID", "_JobName", "_TitleNameID", "_StaticName", "_Name"};
    LabelPlan plan;
    auto add = [&](std::string_view name) {
        int ci = t.columnIndex(name);
        if (ci < 0) return;
        for (const auto& c : plan.cols)
            if (c.ci == ci) return;
        plan.cols.push_back({ci, t.columnType(size_t(ci))});
    };
    for (const auto& n : labelCols) add(n);
    for (const char* n : kFallback) add(n);
    return plan;
}

struct LabelResult {
    std::string text; // precomputed literal / resolved uistring text
    int32_t mid = 0;  // unresolved uistring id (resolved lazily at lookup time when a lookup is attached)
};

LabelResult computeLabel(const DntTable& t, size_t row, const LabelPlan& plan, const UiStringLookup* ui) {
    for (const auto& c : plan.cols) {
        if (c.type == TYPE_STRING) {
            size_t l = 0;
            const uint8_t* p = t.rawStringData(row, size_t(c.ci), &l);
            if (!l) continue;
            std::string s = util::trim(util::decodeDntString(p, l));
            if (s.empty()) continue;
            if (s.find('{') != std::string::npos && ui) s = util::replacePlaceholdersAll(ui, s);
            return {std::move(s), 0};
        }
        long long v = t.getLong(row, size_t(c.ci));
        if (v <= 0) continue;
        if (v <= INT32_MAX) {
            int32_t mid = int32_t(v);
            if (ui) {
                auto s = ui->lookup(mid);
                if (s) {
                    std::string line = util::oneLineLabel(*s);
                    if (!line.empty()) return {std::move(line), 0};
                }
                continue; // missing/empty uistring -> try the next label column (labelFromColumn returns null)
            }
            return {std::string(), mid};
        }
        // v > INT32_MAX: not a uistring id -> try the next label column
    }
    return {};
}

struct IndexBuilder {
    IndexSpec spec;
    bool rowKey = true;
    std::vector<IndexEntry> entries;
    std::string pool;
};

void finalizeBuilder(IndexBuilder& b) {
    auto& e = b.entries;
    std::stable_sort(e.begin(), e.end(), [](const IndexEntry& a, const IndexEntry& c) { return a.key < c.key; });
    if (!b.rowKey) {
        // Non-unique COL keys: keep the first occurrence (earliest table, then row) and count matches.
        size_t w = 0;
        for (size_t i = 0; i < e.size();) {
            size_t j = i + 1;
            while (j < e.size() && e[j].key == e[i].key) ++j;
            e[i].matchCount = uint32_t(j - i);
            e[w++] = e[i];
            i = j;
        }
        e.resize(w);
    }
    e.shrink_to_fit();
    b.pool.shrink_to_fit();
}

std::vector<std::pair<std::string, std::vector<IndexSpec>>> collectRequests(std::string_view src, const std::vector<std::string>& cols) {
    std::map<std::string, std::vector<IndexSpec>> grouped;
    for (const auto& c : cols) {
        const Relation* r = DntRelations::relationFor(src, c);
        if (!r) continue;
        IndexSpec spec = makeSpec(*r);
        auto& v = grouped[r->targetFamily];
        bool exists = false;
        for (const auto& existing : v)
            if (existing.cacheKey == spec.cacheKey) {
                exists = true;
                break;
            }
        if (!exists) v.push_back(std::move(spec));
    }
    return std::vector<std::pair<std::string, std::vector<IndexSpec>>>(grouped.begin(), grouped.end());
}

} // namespace

// ---------------------------------------------------------------------------- Impl

struct DntRelations::Impl {
    struct Family {
        bool loaded = false;
        bool building = false;
        int fieldCount = -1;
        std::vector<std::string> tableNames;
        std::unordered_map<std::string, std::shared_ptr<const Index>> indexes;
    };
    struct Worker {
        std::thread thread;
        std::shared_ptr<std::atomic<bool>> done;
    };

    mutable std::mutex mutex;
    std::condition_variable cv;
    std::unordered_map<std::string, std::shared_ptr<Family>> families;
    std::atomic<const UiStringLookup*> ui{nullptr};
    FamilyProvider provider; // guarded by mutex
    std::atomic<uint64_t> filesParsed{0};
    std::atomic<uint64_t> filesDiscarded{0};
    uint64_t generation = 0; // guarded by mutex
    std::atomic<uint64_t> generationAtomic{0};
    std::mutex workerMutex;
    std::vector<Worker> workers;

    bool buildFamily(const std::shared_ptr<Family>& fam, const std::string& familyName, const std::vector<IndexSpec>& specs,
                     const std::atomic<uint64_t>* genCheck, uint64_t gen) {
        FamilyProvider prov;
        std::vector<IndexBuilder> builders;
        bool preloaded = false;
        int fieldCount = -1;
        std::vector<std::string> names;
        {
            std::lock_guard<std::mutex> lk(mutex);
            prov = provider;
            preloaded = fam->loaded;
            fieldCount = fam->fieldCount;
            names = fam->tableNames;
            for (const auto& s : specs) {
                if (fam->indexes.count(s.cacheKey)) continue;
                IndexBuilder b;
                b.spec = s;
                b.rowKey = !s.keyColumn.has_value();
                builders.push_back(std::move(b));
            }
            if (preloaded && fieldCount < 0) {
                // family already known to be empty: nothing to build, release the building flag
                fam->building = false;
                cv.notify_all();
                return false;
            }
        }

        const UiStringLookup* uiPtr = ui.load();
        bool failed = false;
        bool aborted = false;
        try {
            if (prov) {
                std::vector<DntSourceFile> files = prov(familyName);
                std::sort(files.begin(), files.end(), [](const DntSourceFile& a, const DntSourceFile& b) { return a.baseName < b.baseName; });
                for (auto& f : files) {
                    if (genCheck && genCheck->load() != gen) {
                        aborted = true;
                        break;
                    }
                    if (f.bytes.empty()) continue;
                    std::string base = util::asciiLower(f.baseName);
                    if (!isFamilyBasename(base, familyName)) continue;
                    int ti = -1;
                    if (preloaded) {
                        for (size_t i = 0; i < names.size(); ++i)
                            if (names[i] == base) { ti = int(i); break; }
                        if (ti < 0) continue; // not part of the already established family
                    } else {
                        bool dup = false;
                        for (const auto& n : names)
                            if (n == base) { dup = true; break; }
                        if (dup) continue;
                    }
                    DntTable t;
                    try {
                        t = DntTable::parse(std::move(f.bytes), false); // .dnt layout (reference: extHint FALSE)
                    } catch (const DntFormatException&) {
                        continue;
                    }
                    filesParsed.fetch_add(1);
                    if (fieldCount < 0) fieldCount = int(t.fieldCount());
                    else if (int(t.fieldCount()) != fieldCount) {
                        filesDiscarded.fetch_add(1); // different schema -> not part of the family
                        continue;
                    }
                    if (!preloaded) {
                        ti = int(names.size());
                        names.push_back(base);
                    }
                    for (auto& b : builders) {
                        int keyCi = -1;
                        if (!b.rowKey) {
                            keyCi = t.columnIndex(*b.spec.keyColumn);
                            if (keyCi < 0) continue; // table lacks the key column for this COL index
                        }
                        LabelPlan plan = makeLabelPlan(t, b.spec.labelColumns);
                        const size_t n = t.rowCount();
                        for (size_t r = 0; r < n; ++r) {
                            int32_t key;
                            if (b.rowKey) {
                                key = t.rowId(r);
                            } else {
                                long long v = t.getLong(r, size_t(keyCi));
                                if (v <= 0 || v > INT32_MAX) continue;
                                key = int32_t(v);
                            }
                            LabelResult lr = plan.cols.empty() ? LabelResult{} : computeLabel(t, r, plan, uiPtr);
                            IndexEntry e;
                            e.key = key;
                            e.rowId = t.rowId(r);
                            e.tableIdx = uint16_t(ti);
                            e.matchCount = 1;
                            e.labelMid = lr.mid;
                            if (!lr.text.empty()) {
                                if (lr.text.size() > 65535) lr.text.resize(65535);
                                e.labelOff = uint32_t(b.pool.size());
                                e.labelLen = uint16_t(lr.text.size());
                                b.pool += lr.text;
                            }
                            b.entries.push_back(e);
                        }
                    }
                    filesDiscarded.fetch_add(1); // raw DntTable bytes are released here (t leaves scope)
                }
            }
        } catch (...) {
            failed = true;
        }

        if (failed || aborted) {
            {
                std::lock_guard<std::mutex> lk(mutex);
                fam->building = false;
            }
            cv.notify_all();
            return false;
        }

        for (auto& b : builders) finalizeBuilder(b);
        bool published = false;
        {
            std::lock_guard<std::mutex> lk(mutex);
            auto it = families.find(familyName);
            if (it != families.end() && it->second == fam && !(genCheck && genCheck->load() != gen)) {
                if (!fam->loaded) {
                    fam->loaded = true;
                    fam->fieldCount = fieldCount;
                    fam->tableNames = std::move(names);
                }
                for (auto& b : builders) {
                    auto idx = std::make_shared<Index>();
                    idx->entries = std::move(b.entries);
                    idx->pool = std::move(b.pool);
                    fam->indexes.emplace(b.spec.cacheKey, std::move(idx));
                }
                published = true;
            }
            fam->building = false;
        }
        cv.notify_all();
        return published;
    }

    void ensureIndexes(const std::string& family, const std::vector<IndexSpec>& specs, const std::atomic<uint64_t>* genCheck, uint64_t gen) {
        for (;;) {
            std::shared_ptr<Family> fam;
            {
                std::unique_lock<std::mutex> lk(mutex);
                auto it = families.find(family);
                if (it == families.end()) it = families.emplace(family, std::make_shared<Family>()).first;
                fam = it->second;
                if (fam->building) {
                    cv.wait(lk);
                    continue;
                }
                bool all = true;
                for (const auto& s : specs)
                    if (!fam->indexes.count(s.cacheKey)) {
                        all = false;
                        break;
                    }
                if (all) return;
                if (fam->loaded && fam->fieldCount < 0) return; // provider has no usable files for this family
                fam->building = true;
            }
            buildFamily(fam, family, specs, genCheck, gen);
            return;
        }
    }

    std::optional<RelationHit> resolve(std::string_view sourceTable, std::string_view columnName, long long value, bool blocking) {
        if (value <= 0 || value > INT32_MAX) return std::nullopt;
        const Relation* rel = DntRelations::relationFor(sourceTable, columnName);
        if (!rel) return std::nullopt;
        IndexSpec spec = makeSpec(*rel);
        if (blocking) ensureIndexes(rel->targetFamily, {spec}, nullptr, 0);

        std::lock_guard<std::mutex> lk(mutex);
        auto it = families.find(rel->targetFamily);
        if (it == families.end()) return std::nullopt;
        auto iit = it->second->indexes.find(spec.cacheKey);
        if (iit == it->second->indexes.end()) return std::nullopt;
        const Index& idx = *iit->second;
        auto e = std::lower_bound(idx.entries.begin(), idx.entries.end(), int32_t(value),
                                  [](const IndexEntry& en, int32_t k) { return en.key < k; });
        if (e == idx.entries.end() || e->key != int32_t(value)) return std::nullopt;

        RelationHit hit;
        hit.family = rel->targetFamily;
        hit.tableName = it->second->tableNames[e->tableIdx];
        hit.rowId = e->rowId;
        hit.matchCount = int32_t(e->matchCount);
        const UiStringLookup* uiPtr = ui.load();
        if (e->labelLen > 0) {
            std::string s(idx.pool.data() + e->labelOff, e->labelLen);
            if (uiPtr && s.find('{') != std::string::npos) s = util::translatePlaceholdersAny(uiPtr, s);
            hit.label = std::move(s);
        } else if (e->labelMid > 0 && uiPtr) {
            auto v = uiPtr->lookup(e->labelMid);
            if (v) {
                std::string line = util::oneLineLabel(*v);
                if (!line.empty()) hit.label = std::move(line);
            }
        }
        return hit;
    }

    void pruneExceptGen(const std::vector<std::string>& keep, uint64_t gen, bool checkGen) {
        std::unordered_set<std::string> keepSet(keep.begin(), keep.end());
        std::lock_guard<std::mutex> lk(mutex);
        if (checkGen && generation != gen) return;
        for (auto it = families.begin(); it != families.end();) {
            if (!keepSet.count(it->first) && !it->second->building) it = families.erase(it);
            else ++it;
        }
    }

    void waitWorkers() {
        std::vector<Worker> toJoin;
        {
            std::lock_guard<std::mutex> lk(workerMutex);
            toJoin.swap(workers);
        }
        for (auto& w : toJoin)
            if (w.thread.joinable()) w.thread.join();
    }
};

// ---------------------------------------------------------------------------- static rules API

std::string DntRelations::sourceBase(std::string_view sourceTable) {
    std::string s(sourceTable);
    for (char& c : s)
        if (c == '/') c = '\\';
    size_t i = s.rfind('\\');
    if (i != std::string::npos) s.erase(0, i + 1);
    util::asciiLowerInPlace(s);
    if (util::endsWith(s, ".dnt")) s.resize(s.size() - 4);
    return s;
}

std::string DntRelations::familyOf(std::string_view sourceTable) {
    std::string b = sourceBase(sourceTable);
    size_t us = b.find('_');
    return (us != std::string::npos && us > 0) ? b.substr(0, us) : b;
}

std::string DntRelations::normalizeColumn(std::string_view columnName) {
    std::string_view v = util::trimView(columnName);
    std::string s = util::asciiLower(v);
    if (!s.empty() && s[0] == '_') s.erase(0, 1);
    return s;
}

const Relation* DntRelations::relationFor(std::string_view sourceTable, std::string_view columnName) {
    std::string col = normalizeColumn(columnName);
    if (col.empty()) return nullptr;
    std::string src = sourceBase(sourceTable);
    std::string key = src;
    key.push_back('\0');
    key += col;
    const RulesEngine& e = engine();
    {
        std::lock_guard<std::mutex> lk(e.cacheMutex);
        auto it = e.cache.find(key);
        if (it != e.cache.end()) return it->second.has_value() ? &it->second.value() : nullptr;
    }
    std::optional<Relation> rel = computeRelation(e, src, col);
    std::lock_guard<std::mutex> lk(e.cacheMutex);
    auto [it, inserted] = e.cache.emplace(std::move(key), std::move(rel));
    return it->second.has_value() ? &it->second.value() : nullptr;
}

bool DntRelations::isUiStringColumn(std::string_view sourceTable, std::string_view columnName) {
    const RulesEngine& e = engine();
    std::string key = familyOf(sourceTable);
    key.push_back('\0');
    key += normalizeColumn(columnName);
    auto it = e.mined.find(key);
    return it != e.mined.end() && it->second.targetFamily == "uistring";
}

bool DntRelations::isNeverLinked(std::string_view columnName) {
    std::string col = normalizeColumn(columnName);
    if (col.empty()) return false;
    return std::regex_match(col, engine().never);
}

// ---------------------------------------------------------------------------- provider helpers

bool isFamilyBasename(std::string_view baseNameLower, std::string_view familyPrefixLower) {
    return !familyPrefixLower.empty() && util::startsWith(baseNameLower, familyPrefixLower);
}

FamilyProvider makeFilesystemProvider(const std::vector<std::string>& directories) {
    auto index = std::make_shared<std::map<std::string, std::filesystem::path>>();
    for (const auto& dir : directories) {
        if (dir.empty()) continue;
        std::error_code ec;
        std::filesystem::path root(dir);
        if (!std::filesystem::exists(root, ec)) continue;
        std::filesystem::recursive_directory_iterator it(root, std::filesystem::directory_options::skip_permission_denied, ec), end;
        for (; !ec && it != end; it.increment(ec)) {
            std::error_code fec;
            if (!it->is_regular_file(fec)) continue;
            const std::filesystem::path& p = it->path();
            if (util::asciiLower(p.extension().string()) != ".dnt") continue;
            std::string base = util::asciiLower(p.filename().string());
            index->emplace(base, p); // first directory / first path wins
        }
    }
    return [index](const std::string& prefix) {
        std::vector<DntSourceFile> out;
        if (prefix.empty()) return out;
        for (auto it = index->lower_bound(prefix); it != index->end() && util::startsWith(it->first, prefix); ++it) {
            std::ifstream in(it->second, std::ios::binary);
            if (!in) continue;
            in.seekg(0, std::ios::end);
            std::streamoff sz = in.tellg();
            if (sz <= 0) continue;
            in.seekg(0, std::ios::beg);
            DntSourceFile f;
            f.baseName = it->first;
            f.bytes.resize(size_t(sz));
            in.read(reinterpret_cast<char*>(f.bytes.data()), sz);
            if (!in) f.bytes.resize(size_t(in.gcount()));
            if (!f.bytes.empty()) out.push_back(std::move(f));
        }
        return out;
    };
}

FamilyProvider makeFilesystemProvider(const std::string& directory) { return makeFilesystemProvider(std::vector<std::string>{directory}); }

// ---------------------------------------------------------------------------- DntRelations instance

DntRelations::DntRelations(const UiStringLookup* uistring) : impl_(std::make_unique<Impl>()) { impl_->ui.store(uistring); }

DntRelations::~DntRelations() {
    if (impl_) {
        {
            std::lock_guard<std::mutex> lk(impl_->mutex);
            impl_->generation++;
            impl_->generationAtomic.store(impl_->generation);
        }
        impl_->waitWorkers();
    }
}

void DntRelations::setUiStringLookup(const UiStringLookup* uistring) { impl_->ui.store(uistring); }

void DntRelations::setProvider(FamilyProvider provider) {
    std::lock_guard<std::mutex> lk(impl_->mutex);
    impl_->provider = std::move(provider);
}

std::optional<RelationHit> DntRelations::resolve(std::string_view sourceTable, std::string_view columnName, long long value) const {
    return impl_->resolve(sourceTable, columnName, value, false);
}

std::optional<RelationHit> DntRelations::resolveBlocking(std::string_view sourceTable, std::string_view columnName, long long value) {
    return impl_->resolve(sourceTable, columnName, value, true);
}

void DntRelations::warmUpAsync(std::string_view sourceTable, const std::vector<std::string>& columnNames, std::function<void()> onDone) {
    Impl& I = *impl_;
    std::string src(sourceTable);
    auto reqs = collectRequests(src, columnNames);
    uint64_t gen;
    {
        std::lock_guard<std::mutex> lk(I.mutex);
        gen = ++I.generation;
        I.generationAtomic.store(gen);
    }
    std::lock_guard<std::mutex> wlk(I.workerMutex);
    for (auto it = I.workers.begin(); it != I.workers.end();) {
        if (it->done->load()) {
            if (it->thread.joinable()) it->thread.join();
            it = I.workers.erase(it);
        } else {
            ++it;
        }
    }
    auto done = std::make_shared<std::atomic<bool>>(false);
    Impl* ip = impl_.get();
    I.workers.push_back(Impl::Worker{
        std::thread([ip, gen, reqs = std::move(reqs), onDone = std::move(onDone), done]() {
            std::vector<std::string> keep;
            keep.reserve(reqs.size());
            for (const auto& r : reqs) keep.push_back(r.first);
            ip->pruneExceptGen(keep, gen, true); // drop old table's indexes immediately
            for (const auto& r : reqs) {
                if (ip->generationAtomic.load() != gen) break; // superseded by a newer table
                ip->ensureIndexes(r.first, r.second, &ip->generationAtomic, gen);
            }
            if (ip->generationAtomic.load() == gen) ip->pruneExceptGen(keep, gen, true);
            if (onDone) {
                try {
                    onDone();
                } catch (...) {
                }
            }
            done->store(true);
        }),
        done});
}

bool DntRelations::warmUpBlocking(std::string_view sourceTable, const std::vector<std::string>& columnNames) {
    Impl& I = *impl_;
    std::string src(sourceTable);
    auto reqs = collectRequests(src, columnNames);
    for (const auto& r : reqs) I.ensureIndexes(r.first, r.second, nullptr, 0);
    std::vector<std::string> keep;
    keep.reserve(reqs.size());
    for (const auto& r : reqs) keep.push_back(r.first);
    I.pruneExceptGen(keep, 0, false);
    return !reqs.empty();
}

void DntRelations::waitForWarmUp() {
    if (impl_) impl_->waitWorkers();
}

void DntRelations::pruneExcept(const std::vector<std::string>& keepFamilies) { impl_->pruneExceptGen(keepFamilies, 0, false); }

void DntRelations::clearCache() { impl_->pruneExceptGen({}, 0, false); }

bool DntRelations::hasCachedFamily(std::string_view family) const {
    std::lock_guard<std::mutex> lk(impl_->mutex);
    return impl_->families.find(std::string(family)) != impl_->families.end();
}

DntRelations::Stats DntRelations::stats() const {
    Stats s;
    s.filesParsed = impl_->filesParsed.load();
    s.filesDiscarded = impl_->filesDiscarded.load();
    std::lock_guard<std::mutex> lk(impl_->mutex);
    s.families = impl_->families.size();
    for (const auto& f : impl_->families) {
        for (const auto& kv : f.second->indexes) {
            ++s.indexes;
            s.entries += kv.second->entries.size();
            s.indexBytes += kv.second->entries.capacity() * sizeof(IndexEntry);
            s.poolBytes += kv.second->pool.capacity();
        }
    }
    return s;
}

} // namespace dnt
