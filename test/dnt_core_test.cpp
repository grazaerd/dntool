// Standalone test main for the C++ DNT core (dnt_table, uistring, dnt_relations, dnt_view, dnt_export).
//
// Build (from J:\dntool):
//   & "J:\clang\bin\clang++.exe" -std=c++20 -O2 -I J:\dntool\src "J:\dntool\test\dnt_core_test.cpp" ^
//       "J:\dntool\src\dnt\dnt_table.cpp" "J:\dntool\src\dnt\uistring.cpp" "J:\dntool\src\dnt\dnt_relations.cpp" ^
//       "J:\dntool\src\dnt\dnt_view.cpp" "J:\dntool\src\dnt\dnt_export.cpp" -o "J:\dntool\test\dnt_core_test.exe"
//
// Usage: dnt_core_test.exe [corpusDir] [uistringXml] [outDir]
#include "dnt/dnt_export.hpp"
#include "dnt/dnt_relations.hpp"
#include "dnt/dnt_table.hpp"
#include "dnt/dnt_util.hpp"
#include "dnt/dnt_view.hpp"
#include "dnt/uistring.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using namespace dnt;

static int g_pass = 0;
static int g_fail = 0;
static std::string g_outDir;

static void check(bool ok, const char* expr, int line) {
    if (ok) {
        ++g_pass;
    } else {
        ++g_fail;
        std::cout << "  [FAIL] line " << line << ": " << expr << "\n";
    }
}

template <typename T>
static std::ostream& operator<<(std::ostream& os, const std::optional<T>& v) {
    if (v) return os << *v;
    return os << "<null>";
}

template <typename A, typename B>
static void checkEq(const A& a, const B& b, const char* expr, int line) {
    if (a == b) {
        ++g_pass;
    } else {
        ++g_fail;
        std::cout << "  [FAIL] line " << line << ": " << expr << "  got [" << a << "] expected [" << b << "]\n";
    }
}

#define CHECK(c) check((c), #c, __LINE__)
#define EXPECT(c) check((c), #c, __LINE__)
#define CHECK_EQ(a, b) checkEq((a), (b), #a " == " #b, __LINE__)

static void checkHit(const std::optional<RelationHit>& h, const char* family, const char* table, int rowId,
                     const std::optional<std::string>& label, int matchCount, int line) {
    bool ok = h.has_value() && h->family == family && h->tableName == table && h->rowId == rowId && h->label == label &&
              h->matchCount == matchCount;
    if (ok) {
        ++g_pass;
        return;
    }
    ++g_fail;
    std::cout << "  [FAIL] line " << line << ": hit mismatch: got ";
    if (!h) {
        std::cout << "<nullopt>";
    } else {
        std::cout << "{family=" << h->family << ", table=" << h->tableName << ", rowId=" << h->rowId
                  << ", label=" << h->label << ", matchCount=" << h->matchCount << "}";
    }
    std::cout << " expected {family=" << family << ", table=" << table << ", rowId=" << rowId << ", label=" << label
              << ", matchCount=" << matchCount << "}\n";
}
#define CHECK_HIT(h, fam, table, rowId, label, mc) checkHit((h), (fam), (table), (rowId), (std::optional<std::string>(label)), (mc), __LINE__)

static double msSince(std::chrono::steady_clock::time_point t0) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

static std::vector<uint8_t> readFileBytes(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return {};
    in.seekg(0, std::ios::end);
    std::streamoff sz = in.tellg();
    if (sz <= 0) return {};
    in.seekg(0, std::ios::beg);
    std::vector<uint8_t> out;
    out.resize(size_t(sz));
    in.read(reinterpret_cast<char*>(out.data()), sz);
    if (!in) out.resize(size_t(in.gcount()));
    return out;
}

// ---------------------------------------------------------------------------- corpus map

static std::map<std::string, fs::path> g_files; // lower-case basename -> path

static void indexCorpus(const std::string& corpusDir) {
    std::error_code ec;
    fs::recursive_directory_iterator it(fs::path(corpusDir), fs::directory_options::skip_permission_denied, ec), end;
    for (; !ec && it != end; it.increment(ec)) {
        std::error_code fec;
        if (!it->is_regular_file(fec)) continue;
        if (util::asciiLower(it->path().extension().string()) != ".dnt") continue;
        g_files.emplace(util::asciiLower(it->path().filename().string()), it->path());
    }
}

static DntTable loadCorpus(const std::string& baseLower) {
    auto it = g_files.find(baseLower);
    if (it == g_files.end()) throw std::runtime_error("corpus file not found: " + baseLower);
    std::vector<uint8_t> bytes = readFileBytes(it->second);
    return DntTable::parse(std::move(bytes));
}

// ---------------------------------------------------------------------------- synthetic DNT / EXT builders

static void put16(std::string& s, int v) {
    s.push_back(char(v & 0xFF));
    s.push_back(char((v >> 8) & 0xFF));
}
static void put32(std::string& s, int32_t v) {
    s.push_back(char(uint32_t(v) & 0xFF));
    s.push_back(char((uint32_t(v) >> 8) & 0xFF));
    s.push_back(char((uint32_t(v) >> 16) & 0xFF));
    s.push_back(char((uint32_t(v) >> 24) & 0xFF));
}
static void put64(std::string& s, int64_t v) { put32(s, int32_t(uint64_t(v) & 0xFFFFFFFFu)); put32(s, int32_t(uint64_t(v) >> 32)); }
static void putStr16(std::string& s, std::string_view str) {
    put16(s, int(str.size()));
    s.append(str.data(), str.size());
}
static void putTrailer(std::string& s) {
    s.push_back(char(5));
    s += "THEND";
}
static std::vector<uint8_t> toBytes(const std::string& s) { return std::vector<uint8_t>(s.begin(), s.end()); }

struct SynthCol {
    std::string name;
    uint8_t type;
};

// Builds a .dnt v0 blob. Row cells are already serialized field payloads (without ItemID).
static std::string buildDntBlob(int version, int reversionLen, const std::vector<SynthCol>& cols, const std::string& reversionBytes,
                                const std::vector<std::pair<int32_t, std::string>>& rows, bool trailer) {
    std::string s;
    put16(s, version);
    put16(s, reversionLen);
    put16(s, int(cols.size()));
    put32(s, int32_t(rows.size()));
    s += reversionBytes;
    for (const auto& c : cols) {
        put16(s, int(c.name.size()));
        s += c.name;
        s.push_back(char(c.type));
    }
    for (const auto& r : rows) {
        put32(s, r.first);
        s += r.second;
    }
    if (trailer) putTrailer(s);
    return s;
}

// ---------------------------------------------------------------------------- 1. table parser

static void testSyntheticTables() {
    std::cout << "[1] synthetic table parser (types 0..6, reversion, THEND, .ext, CP949, malformed)\n";
    const std::string cp949("\xBD\xC7\xC1\xBE\xB5\xC8 \xBC\xD2\xB3\xE0\xA5\xB0", 13); // "실종된 소녀Ⅰ" in CP949 (13 bytes)
    const std::string cp949Utf8 = "\xEC\x8B\xA4\xEC\xA2\x85\xEB\x90\x9C \xEC\x86\x8C\xEB\x85\x80\xE2\x85\xA0";
    CHECK_EQ(util::decodeDntString(reinterpret_cast<const uint8_t*>(cp949.data()), cp949.size()), cp949Utf8);
    CHECK_EQ(util::decodeDntString(reinterpret_cast<const uint8_t*>(cp949Utf8.data()), cp949Utf8.size()), cp949Utf8);

    std::vector<SynthCol> cols = {{"_NA", TYPE_NA},       {"_Str", TYPE_STRING}, {"_Bool", TYPE_BOOL}, {"_Int", TYPE_INT},
                                  {"_Per", TYPE_PER},    {"_Float", TYPE_FLOAT}, {"_Big", TYPE_INT64}};
    auto row = [](int na, const std::string& str, int b, int i, float per, float flt, int64_t big) {
        std::string r;
        put32(r, na);
        putStr16(r, str);
        put32(r, b);
        put32(r, i);
        uint32_t bits;
        std::memcpy(&bits, &per, 4);
        put32(r, int32_t(bits));
        std::memcpy(&bits, &flt, 4);
        put32(r, int32_t(bits));
        put64(r, big);
        return r;
    };
    std::vector<std::pair<int32_t, std::string>> rows = {
        {10, row(7, "hello", 1, -42, 1.5f, 0.5f, 5000000000LL)},
        {20, row(0, cp949, 0, 123456, 100.0f, 1.2345678f, -9000000000000LL)},
    };
    std::string blob = buildDntBlob(0, 3, cols, "xyz", rows, true);
    DntTable t = DntTable::parse(toBytes(blob));
    CHECK(!t.isExt());
    CHECK_EQ(t.version(), 0);
    CHECK_EQ(t.reversionLen(), 3);
    CHECK(t.hasTrailer());
    CHECK_EQ(t.fieldCount(), size_t(7));
    CHECK_EQ(t.rowCount(), size_t(2));
    CHECK(t.isRowIdSorted());
    CHECK_EQ(t.byteSize(), blob.size());
    CHECK_EQ(t.rowsEnd() + DntTable::TRAILER_LEN, blob.size());
    CHECK_EQ(t.columnIndex("_Str"), 1);
    CHECK_EQ(t.columnIndex("str"), 1);
    CHECK_EQ(t.columnIndex("_str"), 1);
    CHECK_EQ(t.columnIndex("Str"), 1);
    CHECK_EQ(t.columnIndex("_Missing"), -1);
    CHECK_EQ(t.columnIndex(""), -1);
    CHECK_EQ(t.column(5).typeName(), std::string_view("FLOAT"));
    CHECK_EQ(t.column(6).typeName(), std::string_view("INT64"));
    CHECK_EQ(t.column(0).typeName(), std::string_view("NA"));

    CHECK_EQ(t.rowId(0), 10);
    CHECK_EQ(t.rowId(1), 20);
    CHECK_EQ(t.indexOfRowId(20), 1);
    CHECK_EQ(t.indexOfRowId(10), 0);
    CHECK_EQ(t.indexOfRowId(5), -1);
    CHECK_EQ(t.format(0, 0), std::string("7"));
    CHECK_EQ(t.format(0, 1), std::string("hello"));
    CHECK_EQ(t.format(0, 2), std::string("true"));
    CHECK_EQ(t.format(0, 3), std::string("-42"));
    CHECK_EQ(t.format(0, 4), std::string("1.50000"));
    CHECK_EQ(t.format(0, 5), std::string("0.500000"));
    CHECK_EQ(t.format(0, 6), std::string("5000000000"));
    CHECK_EQ(t.format(1, 1), cp949Utf8);
    CHECK_EQ(t.getString(1, 1), cp949Utf8);
    CHECK_EQ(t.format(1, 2), std::string("false"));
    CHECK_EQ(t.format(1, 3), std::string("123456"));
    CHECK_EQ(t.format(1, 4), std::string("100"));
    CHECK_EQ(t.format(1, 5), std::string("1.23457"));
    CHECK_EQ(t.format(1, 6), std::string("-9000000000000"));
    CHECK_EQ(t.getLong(0, 6), 5000000000LL);
    CHECK_EQ(t.getLong(1, 6), -9000000000000LL);
    CHECK_EQ(t.getLong(0, 3), -42LL);
    CHECK_EQ(t.getLong(0, 1), 0LL); // STRING -> 0 like the reference
    CHECK(t.getDouble(0, 4) == 1.5);
    CHECK(t.getLong(0, 4) == 0x3FC00000LL); // float raw bit pattern, mirroring getLong
    CHECK(t.cellContains(0, 1, "ell"));
    CHECK(!t.cellContains(0, 1, "xyz"));
    CHECK(t.cellContains(1, 3, "234"));
    CHECK(t.cellContains(0, 2, "tru"));
    CHECK(t.cellContains(0, 1, ""));

    // unsorted row ids -> sorted order index built at parse time
    std::vector<SynthCol> one = {{"_V", TYPE_INT}};
    std::string unsorted = buildDntBlob(0, 0, one, "", {{5, std::string("\x01\0\0\0", 4)}, {1, std::string("\x02\0\0\0", 4)}}, true);
    DntTable u = DntTable::parse(toBytes(unsorted));
    CHECK(!u.isRowIdSorted());
    CHECK_EQ(u.indexOfRowId(5), 0);
    CHECK_EQ(u.indexOfRowId(1), 1);
    CHECK_EQ(u.indexOfRowId(3), -1);
    CHECK_EQ(u.getLong(1, 0), 2LL);

    // no trailer is accepted (reference: remaining == 0 && !trailer is valid)
    std::string noTrailer = buildDntBlob(0, 0, one, "", {{1, std::string("\x07\0\0\0", 4)}}, false);
    DntTable nt = DntTable::parse(toBytes(noTrailer));
    CHECK(!nt.hasTrailer());
    CHECK_EQ(nt.getLong(0, 0), 7LL);

    // malformed inputs throw DntFormatException
    auto throwsFormat = [](std::vector<uint8_t> b) {
        try {
            DntTable::parse(std::move(b));
            return false;
        } catch (const DntFormatException&) {
            return true;
        }
    };
    CHECK(throwsFormat({}));
    CHECK(throwsFormat({1, 2, 3}));
    CHECK(throwsFormat(toBytes(blob.substr(0, blob.size() - 1)))); // truncated trailer
    CHECK(throwsFormat(toBytes(blob.substr(0, 20))));             // truncated header/columns
    std::string trailing = blob + "JUNK";
    CHECK(throwsFormat(toBytes(trailing)));
    std::vector<SynthCol> badType = {{"_X", 7}};
    CHECK(throwsFormat(toBytes(buildDntBlob(0, 0, badType, "", {}, true))));

    // legacy .ext layout: int32 version, int32 fieldCount, int32 dataCount, char[64] name + int32 type
    std::string ext;
    put32(ext, 2);
    put32(ext, 2);
    put32(ext, 1);
    auto putExtCol = [&](const char* name, int type) {
        char buf[64] = {0};
        std::strncpy(buf, name, 63);
        ext.append(buf, 64);
        put32(ext, type);
    };
    putExtCol("_NameID", TYPE_INT);
    putExtCol("_Val", TYPE_STRING);
    put32(ext, 7);
    put32(ext, 123);
    putStr16(ext, "abc");
    putTrailer(ext);
    DntTable et = DntTable::parse(toBytes(ext)); // auto-detect: DNT first, then EXT
    CHECK(et.isExt());
    CHECK_EQ(et.version(), 2);
    CHECK_EQ(et.reversionLen(), 0);
    CHECK_EQ(et.fieldCount(), size_t(2));
    CHECK_EQ(et.rowCount(), size_t(1));
    CHECK(et.hasTrailer());
    CHECK_EQ(et.getLong(0, 0), 123LL);
    CHECK_EQ(et.getString(0, 1), std::string("abc"));
    CHECK_EQ(et.columnIndex("_Val"), 1);
    DntTable et2 = DntTable::parse(toBytes(ext), true);
    CHECK(et2.isExt());
    CHECK_EQ(et2.getString(0, 1), std::string("abc"));
    bool dntHintFails = false;
    try {
        DntTable::parse(toBytes(ext), false);
    } catch (const DntFormatException&) {
        dntHintFails = true;
    }
    CHECK(dntHintFails);
}

// ---------------------------------------------------------------------------- 2. corpus parse

static void testCorpusParse(const std::string& corpusDir) {
    std::cout << "[2] fresh corpus parse (" << corpusDir << ")\n";
    CHECK_EQ(g_files.size(), size_t(848));
    auto t0 = std::chrono::steady_clock::now();
    size_t ok = 0, fail = 0, rows = 0, trailers = 0, type6 = 0, extCount = 0, colTotal = 0, unicodeCols = 0;
    uint64_t bytesTotal = 0;
    for (const auto& kv : g_files) {
        std::vector<uint8_t> bytes = readFileBytes(kv.second);
        bytesTotal += bytes.size();
        try {
            DntTable t = DntTable::parse(std::move(bytes));
            ++ok;
            rows += t.rowCount();
            trailers += t.hasTrailer() ? 1 : 0;
            extCount += t.isExt() ? 1 : 0;
            colTotal += t.fieldCount();
            for (const auto& c : t.columns()) {
                if (c.type == TYPE_INT64) ++type6;
                if (c.type > TYPE_INT64) ++unicodeCols;
            }
        } catch (const std::exception& e) {
            ++fail;
            std::cout << "  parse failed: " << kv.first << ": " << e.what() << "\n";
        }
    }
    double ms = msSince(t0);
    std::cout << "  parsed " << ok << "/" << g_files.size() << " files, " << rows << " rows, " << colTotal << " columns ("
              << type6 << " INT64), " << trailers << " THEND, " << (bytesTotal / 1048576.0) << " MB in " << ms << " ms ("
              << (bytesTotal / 1048576.0) / (ms / 1000.0) << " MB/s)\n";
    CHECK_EQ(ok, size_t(848));
    CHECK_EQ(fail, size_t(0));
    CHECK_EQ(rows, size_t(2303398));
    CHECK_EQ(trailers, size_t(848));
    CHECK_EQ(type6, size_t(100));
    CHECK_EQ(extCount, size_t(0));
    CHECK_EQ(bytesTotal, uint64_t(401887440));
    CHECK_EQ(unicodeCols, size_t(0));

    // huge / wide tables open lazily
    {
        auto t0b = std::chrono::steady_clock::now();
        DntTable enc = loadCorpus("enchanttable.dnt");
        double encMs = msSince(t0b);
        std::cout << "  enchanttable.dnt: " << enc.byteSize() / 1048576.0 << " MB, " << enc.rowCount() << " rows, " << enc.fieldCount()
                  << " cols, parsed in " << encMs << " ms\n";
        CHECK_EQ(enc.rowCount(), size_t(207478));
        CHECK_EQ(enc.fieldCount(), size_t(55));
        int coin64 = enc.columnIndex("_NeedCoin64");
        CHECK(coin64 >= 0);
        CHECK_EQ(enc.columnType(coin64), uint8_t(TYPE_INT64));
        CHECK_EQ(enc.getLong(0, coin64), 10LL);
        CHECK_EQ(enc.format(0, coin64), std::string("10"));
        CHECK_EQ(enc.rowId(0), 1);
    }
    {
        DntTable map = loadCorpus("maptable.dnt");
        std::cout << "  maptable.dnt: " << map.fieldCount() << " columns, " << map.rowCount() << " rows\n";
        CHECK_EQ(map.fieldCount(), size_t(491));
        CHECK_EQ(map.rowCount(), size_t(2065));
        int wf = map.columnIndex("_WaterFarProb");
        CHECK(wf >= 0);
        CHECK_EQ(map.format(0, wf), std::string("0.500000"));
        CHECK(map.getDouble(0, wf) == 0.5);
        int ib = map.columnIndex("_IncludeBuild");
        CHECK_EQ(map.format(0, ib), std::string("true"));
        int bf = map.columnIndex("_IsBattleField");
        CHECK_EQ(map.format(0, bf), std::string("false"));
        CHECK_EQ(map.getLong(0, ib), 1LL);
        int ec = map.columnIndex("_EnterConditionTableID");
        size_t rowEc = 0;
        while (rowEc < map.rowCount() && map.getLong(rowEc, size_t(ec)) != 1) ++rowEc;
        CHECK(rowEc < map.rowCount());
        std::cout << "  maptable first row with _EnterConditionTableID == 1: row index " << rowEc << " (id " << map.rowId(rowEc) << ")\n";
    }
    {
        DntTable q = loadCorpus("questtable.dnt");
        int ni = q.columnIndex("_Name");
        int ri = q.indexOfRowId(1);
        CHECK(ri >= 0);
        CHECK_EQ(q.getString(ri, ni), std::string("\xEC\x8B\xA4\xEC\xA2\x85\xEB\x90\x9C \xEC\x86\x8C\xEB\x85\x80\xE2\x85\xA0")); // 실종된 소녀Ⅰ
        std::cout << "  questtable.dnt row 1 _Name (CP949 -> UTF-8): " << q.getString(ri, ni) << "\n";
    }
}

// ---------------------------------------------------------------------------- 3. uistring

static void testUiString(const std::string& uistringPath) {
    std::cout << "[3] uistring.xml lookup\n";
    auto t0 = std::chrono::steady_clock::now();
    UiStringLookup ui = UiStringLookup::loadFromFile(uistringPath);
    double ms = msSince(t0);
    size_t xmlBytes = size_t(fs::file_size(uistringPath));
    std::cout << "  loaded " << ui.size() << " messages from " << xmlBytes << " B XML in " << ms << " ms; index=" << ui.indexBytes()
              << " B, pool=" << ui.poolBytes() << " B, total(compact+LRU)=" << ui.memoryBytes() << " B\n";
    CHECK_EQ(ui.size(), size_t(252360));
    CHECK(ui.loaded());
    CHECK(ui.lookup(1000000356) == std::optional<std::string>("Mayor Harold"));
    CHECK(ui.lookup(1000002820) == std::optional<std::string>("Small Red Potion"));
    CHECK(ui.lookup(1000102000) == std::optional<std::string>("Hero Level EXP is increased by 100%."));
    CHECK(ui.lookup(90) == std::optional<std::string>("Prairie Town"));
    CHECK(ui.lookup(1000047768) == std::optional<std::string>("(Enhancement)"));
    CHECK(!ui.lookup(2000000000).has_value());
    CHECK(!ui.lookup(0).has_value());
    CHECK(!ui.lookup(-7).has_value());
    CHECK(ui.contains(1));
    CHECK(!ui.contains(2147483647));
    auto v = ui.lookupView(1000102000);
    CHECK(v.has_value() && *v == "Hero Level EXP is increased by 100%.");
    CHECK_EQ(ui.mids().size(), ui.offsets().size() - 1);
    CHECK(std::is_sorted(ui.mids().begin(), ui.mids().end()));
    CHECK(ui.indexBytes() < 4u * 1024 * 1024);
    CHECK(ui.poolBytes() < xmlBytes * 3 / 5 + 64 * 1024); // pool ~17.5 MB (58%) vs 30 MB XML
    CHECK(ui.memoryBytes() < xmlBytes);                 // compact index + LRU smaller than the XML itself

    // LRU cache behaviour: repeated lookups and capacity eviction keep results identical
    ui.setCacheCapacity(4);
    for (int i = 0; i < 40; ++i) {
        int mid = 1000000356 + (i % 3 == 0 ? 0 : (i % 3 == 1 ? 1 : 2));
        auto a = ui.lookup(mid);
        auto b = ui.lookup(mid);
        CHECK(a.has_value() && a == b);
    }
    CHECK(ui.lookup(1000000356) == std::optional<std::string>("Mayor Harold"));
    // thread-safety smoke test: concurrent lookup() calls (LRU mutex) must agree with lookupView()
    std::atomic<int> bad{0};
    std::vector<std::thread> threads;
    for (int t = 1; t <= 4; ++t) {
        threads.emplace_back([&ui, &bad, t] {
            const int mids[] = {1, 90, 1000000356, 1000002820, 1000102000, 1000047768};
            for (int k = 0; k < 3000; ++k) {
                int mid = mids[(k + t) % 6];
                auto s = ui.lookup(mid);
                auto sv = ui.lookupView(mid);
                if (!s || !sv || *s != *sv) ++bad;
            }
        });
    }
    for (auto& th : threads) th.join();
    CHECK_EQ(bad.load(), 0);

    // synthetic XML: entities, numeric char refs, CDATA, quotes, duplicate mids (last wins), whitespace, self-closing, missing mid
    std::string xml = "\xEF\xBB\xBF<?xml version=\"1.0\" encoding=\"UTF-8\"?>\r\n<messages name=\"t\">\r\n<!-- comment <message mid=\"99\">x</message> -->\r\n"
                      "<message mid=\"5\">&lt;A&gt; &amp; &#66; &#x43; \"x\"</message>\r\n"
                      "<message mid='7' ><![CDATA[Hello <b>World</b> & more]]></message>\r\n"
                      "<message mid=\"9\"><![CDATA[old]]></message>\r\n<message mid=\"9\">new</message>\r\n"
                      "<message><![CDATA[no id]]></message>\r\n<message mid=\"3\"/>\r\n<message mid=\"1\">space</message>\r\n</messages>\r\n";
    UiStringLookup su = UiStringLookup::loadFromBytes(reinterpret_cast<const uint8_t*>(xml.data()), xml.size());
    CHECK_EQ(su.size(), size_t(5)); // mids 1,3,5,7,9 (one duplicate collapsed, missing-mid skipped, comment ignored)
    CHECK(su.lookup(5) == std::optional<std::string>("<A> & B C \"x\""));
    CHECK(su.lookup(7) == std::optional<std::string>("Hello <b>World</b> & more"));
    CHECK(su.lookup(9) == std::optional<std::string>("new"));
    CHECK(su.lookup(3) == std::optional<std::string>(""));
    CHECK(su.lookup(1) == std::optional<std::string>("space"));
    CHECK(!su.lookup(99).has_value());
    CHECK(!su.lookup(11).has_value());
    UiStringLookup empty = UiStringLookup::loadFromBytes(nullptr, 0);
    CHECK(empty.empty());
    CHECK(!empty.lookup(1).has_value());
    UiStringLookup missing = UiStringLookup::loadFromFile(std::string("Z:\\no\\such\\file.xml"));
    CHECK(missing.empty());
}

// ---------------------------------------------------------------------------- 4. relations

static void testRelations(const std::string& corpusDir, const UiStringLookup& ui, DntRelations& rels) {
    std::cout << "[4] DntRelations (static rules + filesystem provider resolution)\n";

    // ---- static rule engine ----
    auto rel = DntRelations::relationFor("npctable.dnt", "_MapIndex");
    CHECK(rel != nullptr);
    if (rel) {
        CHECK_EQ(rel->targetFamily, std::string("maptable"));
        CHECK(!rel->keyColumn.has_value());
        CHECK_EQ(rel->labelColumns.size(), size_t(1));
        CHECK_EQ(rel->labelColumns[0], std::string("_MapNameID"));
    }
    CHECK(DntRelations::relationFor("npctable", "MapIndex") == rel); // cached, case/underscore-insensitive
    CHECK(DntRelations::relationFor("npctable", "mapindex") == rel);
    CHECK(DntRelations::sourceBase("resource\\ext\\NPCTable.DNT") == "npctable");
    CHECK(DntRelations::sourceBase("resource/ext/npctable.dnt") == "npctable");
    CHECK_EQ(DntRelations::familyOf("itemtable_cash.dnt"), std::string("itemtable"));
    CHECK_EQ(DntRelations::normalizeColumn("  _NeedItemID1 "), std::string("needitemid1"));

    auto expectRel = [](const char* src, const char* col, const char* target, std::optional<const char*> keyCol,
                        std::initializer_list<const char*> labels, int line) {
        const Relation* r = DntRelations::relationFor(src, col);
        bool ok = r != nullptr && r->targetFamily == target;
        if (ok) {
            if (keyCol.has_value()) ok = r->keyColumn.has_value() && *r->keyColumn == DntRelations::normalizeColumn(*keyCol);
            else ok = !r->keyColumn.has_value();
        }
        if (ok) {
            ok = r->labelColumns.size() == labels.size();
            if (ok) {
                size_t i = 0;
                for (const char* l : labels) {
                    if (r->labelColumns[i] != l) {
                        ok = false;
                        break;
                    }
                    ++i;
                }
            }
        }
        if (ok) {
            ++g_pass;
            return;
        }
        ++g_fail;
        std::cout << "  [FAIL] line " << line << ": relation(" << src << ", " << col << ") mismatch";
        if (r) {
            std::cout << " got target=" << r->targetFamily << " key=" << r->keyColumn << " labels=[";
            for (const auto& l : r->labelColumns) std::cout << l << " ";
            std::cout << "]";
        } else {
            std::cout << " got <null>";
        }
        std::cout << " expected target=" << target << "\n";
    };
#define EXPECT_REL(src, col, target, key, ...) expectRel((src), (col), (target), (key), {__VA_ARGS__}, __LINE__)
#define EXPECT_NOREL(src, col) check(DntRelations::relationFor((src), (col)) == nullptr, "no relation: " src " " col, __LINE__)

    EXPECT_REL("npctable", "_ActorIndex", "actortable", std::nullopt, "_StaticName");
    EXPECT_REL("stageentertable", "_NeedItemID", "itemtable", std::nullopt, "_NameID");
    EXPECT_REL("stageentertable.dnt", "_NeedIgnoreItemID", "itemtable", std::nullopt, "_NameID");
    EXPECT_REL("itemtable", "_SkillID", "skilltable", std::nullopt, "_NameID");
    EXPECT_REL("itemtable", "_ItemCategoryType", "itemcategorytable", std::nullopt, "_NameID");
    EXPECT_REL("itemtable", "_NeedJobClass", "jobtable", std::nullopt, "_JobName");
    EXPECT_REL("maptable", "_EnterConditionTableID", "stageentertable", std::nullopt, "_StageGradeToolTip");
    EXPECT_REL("monstertable", "_ActorTableID", "actortable", std::nullopt, "_StaticName");
    EXPECT_REL("skillleveltable_characterwarriorpve", "_SkillIndex", "skilltable", std::nullopt, "_NameID");
    // hand-written COLUMN-key rules (cells hold target column values, not ItemIDs)
    EXPECT_REL("itemtable", "_EnchantID", "enchanttable", std::optional<const char*>("_EnchantID"));
    EXPECT_REL("itemtable_cash", "_EnchantID", "enchanttable", std::optional<const char*>("_EnchantID")); // prefix rule inherited
    EXPECT_REL("itemcompoundtable", "_CompoundGroupID", "itemcompoundgrouptable", std::optional<const char*>("_CompoundGroupID"));
    EXPECT_REL("itemcompoundtable", "_CompoundPotentialID", "potentialtable", std::optional<const char*>("_PotentialID"));
    EXPECT_REL("enchanttable", "_PotentialID", "potentialtable", std::optional<const char*>("_PotentialID"));
    EXPECT_REL("itemtable", "_DropGroupID", "itemdropgrouptable", std::optional<const char*>("_DropGroupID"));
    EXPECT_REL("itemtable", "_DisjointDrop", "itemdroptable_disjoint", std::nullopt);
    EXPECT_REL("itemtable", "_DisjointDrop1", "itemdroptable_disjoint", std::nullopt);
    EXPECT_REL("itemtable", "_SealID", "sealcounttable", std::nullopt);
    EXPECT_NOREL("itemtable", "_TypeParam3"); // NEVER (typeparam\d) wins over the charmcounttable rule, as in the reference
    EXPECT_REL("vehicletable", "_PetLevelTypeID", "petleveltable", std::optional<const char*>("_PetLevelTypeID"));
    EXPECT_REL("itemdropgrouptable", "_DropID", "itemdroptable", std::nullopt);
    EXPECT_REL("stagecleardroptable", "_DropID", "itemdroptable", std::nullopt); // mined verified_data rule wins over the RULE fallback
    EXPECT_REL("questrewardtable", "_ItemID", "itemtable", std::nullopt, "_NameID", "_StaticName", "_Name");
    EXPECT_REL("combinedshoptable_bloodsweattears", "_itemindex", "itemtable", std::nullopt, "_NameID"); // mined label wins over the RULE label list
    // NEVER exclusions and uistring columns
    EXPECT_NOREL("accounteffecttable", "_Effect");
    EXPECT_NOREL("accounteffecttable", "_Explanation");
    EXPECT_NOREL("itemtable", "_Type");
    EXPECT_NOREL("itemtable", "_TypeParam1");
    EXPECT_NOREL("itemtable", "_ShopID");
    EXPECT_NOREL("itemtable", "_NameID");
    EXPECT_NOREL("itemtable", "_NeedCoin");
    EXPECT_NOREL("itemtable", "_UnknownColumnXYZ");
    EXPECT_NOREL("maptable", "_AllowMapTypes");
    EXPECT(DntRelations::isNeverLinked("_Effect"));
    EXPECT(DntRelations::isNeverLinked("_TypeParam3"));
    EXPECT(DntRelations::isNeverLinked("_NameID"));
    EXPECT(DntRelations::isNeverLinked("_Explanation"));
    EXPECT(!DntRelations::isNeverLinked("_EnchantID"));
    EXPECT(!DntRelations::isNeverLinked("_SkillID"));
    EXPECT(DntRelations::isUiStringColumn("accounteffecttable", "_Explanation"));
    EXPECT(DntRelations::isUiStringColumn("maptable", "_MapNameID"));
    EXPECT(DntRelations::isUiStringColumn("npctable", "_NameID"));
    EXPECT(DntRelations::isUiStringColumn("maptable", "_MapInfoString")); // mined uistring column, not text-like by name
    EXPECT(DntRelations::isUiStringColumn("itemtable", "_TierName"));
    EXPECT(!DntRelations::isUiStringColumn("itemtable", "_NeedCoin"));
    EXPECT(!DntRelations::isUiStringColumn("itemtable", "_SkillID"));

    // ---- instance: provider + non-blocking / blocking resolution ----
    CHECK(!rels.resolve("npctable.dnt", "_ActorIndex", 1002).has_value()); // nothing built yet: non-blocking returns null
    CHECK(!rels.resolve("npctable.dnt", "_MapIndex", 1).has_value());
    CHECK_EQ(rels.stats().families, size_t(0));

    auto t0 = std::chrono::steady_clock::now();
    CHECK_HIT(rels.resolveBlocking("npctable.dnt", "_ActorIndex", 1002), "actortable", "actortable.dnt", 1002, "NPC_Elder_Harold", 1);
    CHECK_HIT(rels.resolveBlocking("npctable.dnt", "_MapIndex", 1), "maptable", "maptable.dnt", 1, "Prairie Town", 1);
    CHECK_HIT(rels.resolveBlocking("npctable.dnt", "_MapIndex", 8), "maptable", "maptable.dnt", 8, "Calderock Village", 1);
    CHECK_HIT(rels.resolveBlocking("npctable.dnt", "_MapIndex", 11), "maptable", "maptable.dnt", 11, "Saint Haven", 1);
    CHECK_HIT(rels.resolveBlocking("npctable.dnt", "_NpcJobIndex", 3), "jobtable", "jobtable.dnt", 3, "Sorceress", 1);
    CHECK(!rels.resolveBlocking("npctable.dnt", "_MapIndex", 999999).has_value());
    CHECK(!rels.resolveBlocking("npctable.dnt", "_ActorIndex", 999999).has_value());
    double npcMs = msSince(t0);
    std::cout << "  npctable targets (actortable, maptable, jobtable) built+resolved in " << npcMs << " ms\n";

    // non-blocking resolve now works and returns the same hits
    CHECK_HIT(rels.resolve("npctable.dnt", "_ActorIndex", 1002), "actortable", "actortable.dnt", 1002, "NPC_Elder_Harold", 1);
    CHECK_HIT(rels.resolve("npctable.dnt", "_MapIndex", 1), "maptable", "maptable.dnt", 1, "Prairie Town", 1);

    auto t1 = std::chrono::steady_clock::now();
    CHECK_HIT(rels.resolveBlocking("stageentertable.dnt", "_NeedItemID", 268442016), "itemtable", "itemtable.dnt", 268442016, "Memory Fragment", 1);
    CHECK_HIT(rels.resolveBlocking("stageentertable.dnt", "_NeedItemID", 268478006), "itemtable", "itemtable_new.dnt", 268478006,
              "Trial Nest Entry Ticket (Chiron)", 1);
    // coverage of stageentertable._NeedItemID
    {
        DntTable se = loadCorpus("stageentertable.dnt");
        int ni = se.columnIndex("_NeedItemID");
        std::set<long long> vals;
        for (size_t r = 0; r < se.rowCount(); ++r) {
            long long v = se.getLong(r, size_t(ni));
            if (v > 0) vals.insert(v);
        }
        size_t resolved = 0, trialNest = 0, granom = 0;
        for (long long v : vals) {
            auto h = rels.resolve("stageentertable.dnt", "_NeedItemID", v);
            if (h && h->label && !h->label->empty()) ++resolved;
            if (h && h->label && h->label->find("Trial Nest Entry Ticket") != std::string::npos) {
                ++trialNest;
                if (h->label->find("Granom") != std::string::npos) ++granom;
            }
        }
        std::cout << "  stageentertable._NeedItemID: " << resolved << "/" << vals.size() << " distinct positive ids resolve ("
                  << trialNest << " Trial Nest Entry Ticket labels, " << granom << " Granom)\n";
        CHECK(vals.size() >= 80);
        CHECK(resolved * 100 >= vals.size() * 90);
        CHECK(trialNest >= 1);
        DntView sev(se, "stageentertable.dnt", &ui, &rels, true);
        int r71 = 71; // row with _NeedItemID = 268442016 (verified in the corpus)
        if (sev.table().getLong(size_t(r71), size_t(ni)) != 268442016) {
            for (size_t r = 0; r < se.rowCount(); ++r)
                if (se.getLong(r, size_t(ni)) == 268442016) {
                    r71 = int(r);
                    break;
                }
        }
        CHECK_EQ(sev.displayText(size_t(r71), size_t(ni)), std::string("Memory Fragment"));
    }
    CHECK_HIT(rels.resolveBlocking("itemtable.dnt", "_SkillID", 40001), "skilltable", "skilltable_item.dnt", 40001, "Small Red Potion", 1);
    CHECK_HIT(rels.resolveBlocking("itemtable.dnt", "_ItemCategoryType", 5), "itemcategorytable", "itemcategorytable.dnt", 5, "(Enhancement)", 1);
    CHECK_HIT(rels.resolveBlocking("maptable.dnt", "_EnterConditionTableID", 1), "stageentertable", "stageentertable.dnt", 1,
              "You can select dungeon\xE2\x80\x99s difficulty level. Select a suitable difficulty for yourself.", 1);
    CHECK_HIT(rels.resolveBlocking("monstertable.dnt", "_ActorTableID", 10301), "actortable", "actortable.dnt", 10301, "GoblinGreen", 1);
    CHECK_HIT(rels.resolveBlocking("itemtable.dnt", "_EnchantID", 20), "enchanttable", "enchanttable.dnt", 400, std::nullopt, 5);
    CHECK_HIT(rels.resolve("itemtable.dnt", "_EnchantID", 20), "enchanttable", "enchanttable.dnt", 400, std::nullopt, 5);
    CHECK(!rels.resolveBlocking("itemtable.dnt", "_EnchantID", 999999999).has_value());
    CHECK(!rels.resolveBlocking("itemtable.dnt", "_EnchantID", 0).has_value());
    CHECK(!rels.resolveBlocking("accounteffecttable.dnt", "_Effect", 388).has_value());
    CHECK(!rels.resolveBlocking("accounteffecttable.dnt", "_Explanation", 1000102000).has_value());
    CHECK(!rels.resolveBlocking("itemtable.dnt", "_SkillID", 0).has_value());
    CHECK(!rels.resolveBlocking("itemtable.dnt", "_SkillID", -5).has_value());
    CHECK(!rels.resolveBlocking("itemtable.dnt", "_SkillID", 4000000000LL).has_value());
    double restMs = msSince(t1);
    std::cout << "  itemtable/skilltable/enchanttable/stageentertable/monstertable targets built+resolved in " << restMs << " ms\n";

    // ---- memory compactness: only compact indexes are retained, raw table bytes were discarded ----
    DntRelations::Stats st = rels.stats();
    uint64_t rawItemtableFamily = 0;
    for (const auto& kv : g_files)
        if (kv.first.rfind("itemtable", 0) == 0) rawItemtableFamily += fs::file_size(kv.second);
    std::cout << "  stats: families=" << st.families << " indexes=" << st.indexes << " entries=" << st.entries
              << " indexBytes=" << st.indexBytes << " poolBytes=" << st.poolBytes << " filesParsed=" << st.filesParsed
              << " filesDiscarded=" << st.filesDiscarded << "\n";
    std::cout << "  raw itemtable* family files on disk = " << rawItemtableFamily << " B; retained index memory = "
              << st.indexMemoryBytes() << " B\n";
    CHECK(st.families >= 7);
    CHECK(st.indexes >= 7);
    CHECK(st.filesParsed > 40);
    CHECK_EQ(st.filesDiscarded, st.filesParsed);
    CHECK(st.indexMemoryBytes() * 8 < rawItemtableFamily);
    CHECK(st.indexMemoryBytes() < 64u * 1024 * 1024);
    // the index for enchanttable (COL key _EnchantID, ~222k rows) must be small compared with the 46 MB source file
    CHECK(rels.hasCachedFamily("enchanttable"));
    CHECK(rels.hasCachedFamily("itemtable"));
    CHECK(rels.hasCachedFamily("actortable"));

    // ---- background warm-up, prune on new table ----
    {
        DntRelations bg(&ui);
        bg.setProvider(makeFilesystemProvider(corpusDir));
        DntTable npc = loadCorpus("npctable.dnt");
        std::vector<std::string> npcCols;
        for (const auto& c : npc.columns()) npcCols.push_back(c.name);
        std::atomic<bool> done{false};
        auto tb = std::chrono::steady_clock::now();
        bg.warmUpAsync("npctable.dnt", npcCols, [&done] { done.store(true); });
        bg.waitForWarmUp();
        double bgMs = msSince(tb);
        CHECK(done.load());
        auto bst = bg.stats();
        std::cout << "  warmUpAsync(npctable.dnt, " << npcCols.size() << " cols) finished in " << bgMs << " ms: families=" << bst.families
                  << " indexes=" << bst.indexes << " entries=" << bst.entries << " bytes=" << bst.indexMemoryBytes() << "\n";
        CHECK_HIT(bg.resolve("npctable.dnt", "_ActorIndex", 1002), "actortable", "actortable.dnt", 1002, "NPC_Elder_Harold", 1);
        CHECK_HIT(bg.resolve("npctable.dnt", "_MapIndex", 8), "maptable", "maptable.dnt", 8, "Calderock Village", 1);
        CHECK(bg.hasCachedFamily("maptable"));
        CHECK(bg.hasCachedFamily("actortable"));
        CHECK(bg.hasCachedFamily("jobtable"));
        CHECK(bg.hasCachedFamily("questtable"));
        CHECK(!bg.hasCachedFamily("itemtable"));

        DntTable it = loadCorpus("itemtable.dnt");
        std::vector<std::string> itCols;
        for (const auto& c : it.columns()) itCols.push_back(c.name);
        std::atomic<bool> done2{false};
        auto tb2 = std::chrono::steady_clock::now();
        bg.warmUpAsync("itemtable.dnt", itCols, [&done2] { done2.store(true); });
        bg.waitForWarmUp();
        double bg2Ms = msSince(tb2);
        CHECK(done2.load());
        auto bst2 = bg.stats();
        std::cout << "  warmUpAsync(itemtable.dnt, " << itCols.size() << " cols) finished in " << bg2Ms << " ms: families=" << bst2.families
                  << " indexes=" << bst2.indexes << " entries=" << bst2.entries << " bytes=" << bst2.indexMemoryBytes() << "\n";
        CHECK_HIT(bg.resolve("itemtable.dnt", "_SkillID", 40001), "skilltable", "skilltable_item.dnt", 40001, "Small Red Potion", 1);
        CHECK_HIT(bg.resolve("itemtable.dnt", "_EnchantID", 20), "enchanttable", "enchanttable.dnt", 400, std::nullopt, 5);
        CHECK(!bg.hasCachedFamily("itemtable")); // itemtable is not a target family of its own relations
        CHECK(bg.hasCachedFamily("enchanttable"));
        CHECK(bg.hasCachedFamily("skilltable"));
        CHECK(!bg.hasCachedFamily("maptable"));  // old table's indexes were pruned
        CHECK(!bg.hasCachedFamily("actortable"));
        CHECK(!bg.resolve("npctable.dnt", "_ActorIndex", 1002).has_value());
        CHECK(!bg.resolve("npctable.dnt", "_MapIndex", 1).has_value());

        // synchronous warm-up + explicit prune
        DntRelations wb(&ui);
        wb.setProvider(makeFilesystemProvider(corpusDir));
        DntTable se = loadCorpus("stageentertable.dnt");
        std::vector<std::string> seCols;
        for (const auto& c : se.columns()) seCols.push_back(c.name);
        CHECK(wb.warmUpBlocking("stageentertable.dnt", seCols));
        CHECK_HIT(wb.resolve("stageentertable.dnt", "_NeedItemID", 268442016), "itemtable", "itemtable.dnt", 268442016, "Memory Fragment", 1);
        CHECK(wb.hasCachedFamily("itemtable"));
        CHECK(wb.hasCachedFamily("maptable"));
        wb.pruneExcept({"itemtable"});
        CHECK(wb.hasCachedFamily("itemtable"));
        CHECK(!wb.hasCachedFamily("maptable"));
        CHECK(!wb.resolve("stageentertable.dnt", "_ShareCountMap", 1).has_value()); // maptable index was pruned
        wb.clearCache();
        CHECK_EQ(wb.stats().families, size_t(0));
        CHECK(!wb.resolve("stageentertable.dnt", "_NeedItemID", 268442016).has_value());
    }
}

// ---------------------------------------------------------------------------- 5. viewer helpers

static std::vector<uint8_t> buildStringTable(const std::vector<std::pair<int32_t, std::vector<std::string>>>& rows, bool withInt) {
    std::vector<SynthCol> cols = {{"_Name", TYPE_STRING}, {"_Txt", TYPE_STRING}};
    if (withInt) cols.push_back({"_Num", TYPE_INT});
    std::vector<std::pair<int32_t, std::string>> srows;
    for (const auto& r : rows) {
        std::string payload;
        putStr16(payload, r.second[0]);
        putStr16(payload, r.second[1]);
        if (withInt) put32(payload, r.second.size() > 2 ? std::stoi(r.second[2]) : 0);
        srows.push_back({r.first, payload});
    }
    return toBytes(buildDntBlob(0, 0, cols, "", srows, true));
}

static void testView(const UiStringLookup& ui, DntRelations& rels) {
    std::cout << "[5] DntView (text modes, displayText, Connect IDs, placeholders, search, details)\n";

    // static text-column classification
    CHECK(DntView::isTextColumnName("_NameID"));
    CHECK(DntView::isTextColumnName("NameID"));
    CHECK(DntView::isTextColumnName("_DescriptionID"));
    CHECK(DntView::isTextColumnName("_SubTitleNameID"));
    CHECK(DntView::isTextColumnName("_TitleNameIDParam"));
    CHECK(DntView::isTextColumnName("_MapNameID"));
    CHECK(DntView::isTextColumnName("_Explanation"));
    CHECK(DntView::isTextColumnName("_ModeDescription"));
    CHECK(DntView::isTextColumnName("_SkillExplanationID"));
    CHECK(DntView::isTextColumnName("_CoreStatusNameID"));
    CHECK(DntView::isTextColumnName("_JobName"));
    CHECK(DntView::isTextColumnName("LevelUIString"));
    CHECK(DntView::isTextColumnName("_StageGradeToolTip"));
    CHECK(!DntView::isTextColumnName("_NeedCoin"));
    CHECK(!DntView::isTextColumnName("_NeedCoin64"));
    CHECK(!DntView::isTextColumnName("_Effect"));
    CHECK(!DntView::isTextColumnName("_EffectValue"));
    CHECK(!DntView::isTextColumnName("_MapInfoString"));
    CHECK(!DntView::isTextColumnName("_NeedItemID"));
    CHECK(!DntView::isTextColumnName("_TalkFile"));
    CHECK(!DntView::isTextColumnName("_ActorIndex"));
    CHECK_EQ(DntView::cleanHeader("_NameID"), std::string("NameID"));
    CHECK_EQ(DntView::cleanHeader("NameID"), std::string("NameID"));

    // ---- accounteffecttable: _Explanation is text mode by default, _Effect stays raw ----
    {
        DntTable t = loadCorpus("accounteffecttable.dnt");
        DntView v(t, "accounteffecttable.dnt", &ui, &rels, true);
        int cEffect = t.columnIndex("_Effect");
        int cMin = t.columnIndex("_MinLevel");
        int cExpl = t.columnIndex("_Explanation");
        CHECK_EQ(v.textModeCount(), size_t(5));
        CHECK(!v.textMode(size_t(cEffect)));
        CHECK(!v.textMode(size_t(cMin)));
        CHECK(v.textMode(size_t(cExpl)));
        CHECK_EQ(v.displayText(0, size_t(cExpl)), std::string("Hero Level EXP is increased by 100%."));
        CHECK_EQ(v.displayText(1, size_t(cExpl)), std::string("Hero Level EXP is increased by 100%."));
        CHECK_EQ(v.displayText(2, size_t(cExpl)), std::string("Lv90 character's Hero EXP attained is increased by 100%."));
        CHECK_EQ(v.displayText(0, size_t(cEffect)), std::string("388"));
        CHECK_EQ(v.displayText(0, size_t(cMin)), std::string("90"));
        // a plain numeric column is never mistranslated even when its value happens to be a uistring mid
        v.setTextMode(size_t(cMin), true); // 90 -> "Prairie Town" (uistring mid 90) when the user forces text mode
        CHECK_EQ(v.displayText(0, size_t(cMin)), std::string("Prairie Town"));
        v.setTextMode(size_t(cMin), false);
        CHECK_EQ(v.displayText(0, size_t(cMin)), std::string("90"));
        // search matches displayed text
        auto hits = v.search("Hero Level EXP");
        CHECK_EQ(hits.size(), size_t(2));
        CHECK(hits.size() == 2 && hits[0] == 0 && hits[1] == 1);
        CHECK(v.matchesRow(2, "lv90 character's hero exp"));
        CHECK(!v.matchesRow(0, "no such text"));
        CHECK_EQ(v.describeConnections("_Effect", "388"), std::string(""));
        CHECK_EQ(v.describeConnections("_Explanation", "1000102000"), std::string(""));
        // turning text mode off shows raw ids again
        v.toggleTextMode(size_t(cExpl));
        CHECK(!v.textMode(size_t(cExpl)));
        CHECK_EQ(v.displayText(0, size_t(cExpl)), std::string("1000102000"));
        v.toggleTextMode(size_t(cExpl));
        CHECK_EQ(v.displayText(0, size_t(cExpl)), std::string("Hero Level EXP is increased by 100%."));
    }

    // ---- npctable: Connect IDs, comma lists, toggles ----
    {
        DntTable t = loadCorpus("npctable.dnt");
        DntView v(t, "npctable.dnt", &ui, &rels, true);
        int cName = t.columnIndex("_NameID");
        int cMap = t.columnIndex("_MapIndex");
        int cActor = t.columnIndex("_ActorIndex");
        int cJob = t.columnIndex("_NpcJobIndex");
        int cQuests = t.columnIndex("_QuestUnmarked");
        CHECK(v.textMode(size_t(cName)));
        CHECK(!v.textMode(size_t(cMap))); // STRING column
        CHECK(!v.textMode(size_t(cActor)));
        CHECK(!v.textMode(size_t(cJob)));
        CHECK_EQ(t.columnType(size_t(cMap)), uint8_t(TYPE_STRING));
        CHECK_EQ(v.displayText(0, size_t(cName)), std::string("Mayor Harold"));
        CHECK_EQ(v.displayText(0, size_t(cMap)), std::string("Prairie Town"));
        CHECK_EQ(v.displayText(0, size_t(cActor)), std::string("NPC_Elder_Harold"));
        const size_t r62 = size_t(t.indexOfRowId(62));
        const size_t r100 = size_t(t.indexOfRowId(100));
        const size_t r201 = size_t(t.indexOfRowId(201));
        CHECK(r62 < t.rowCount() && r100 < t.rowCount() && r201 < t.rowCount());
        CHECK_EQ(t.getString(r62, size_t(cMap)), std::string("8,11"));
        CHECK_EQ(v.displayText(r62, size_t(cMap)), std::string("Calderock Village, Saint Haven"));
        CHECK_EQ(v.displayText(r100, size_t(cMap)), std::string("Prairie Town, Mana Ridge, Calderock Village, Saint Haven"));
        CHECK_EQ(v.displayText(r201, size_t(cMap)), std::string("Calderock Village, Saint Haven, Boundary of Darkness"));
        // json-like job label from the target row (jobtable._JobName mid 302 -> "Sorceress")
        CHECK_EQ(v.displayText(2, size_t(cJob)), std::string("Sorceress"));
        v.setTextMode(size_t(cJob), true); // value 3 -> uistring mid 3 -> "Checkbox" (text mode wins over Connect)
        CHECK_EQ(v.displayText(2, size_t(cJob)), std::string("Checkbox"));
        v.setTextMode(size_t(cJob), false);
        CHECK_EQ(v.displayText(2, size_t(cJob)), std::string("Sorceress"));
        // raw STRING cell (not placeholder, not numeric list) is untouched
        CHECK_EQ(v.displayText(0, size_t(cQuests)), t.getString(0, size_t(cQuests)));
        // Connect OFF -> raw ids
        v.setConnectIds(false);
        CHECK_EQ(v.displayText(0, size_t(cMap)), std::string("1"));
        CHECK_EQ(v.displayText(0, size_t(cActor)), std::string("1002"));
        CHECK_EQ(v.displayText(r62, size_t(cMap)), std::string("8,11"));
        CHECK_EQ(v.displayText(0, size_t(cName)), std::string("Mayor Harold")); // uistring text mode is independent of Connect
        auto plain = v.search("prairie town");
        CHECK(std::find(plain.begin(), plain.end(), 0u) == plain.end());
        v.setConnectIds(true);
        CHECK_EQ(v.displayText(0, size_t(cMap)), std::string("Prairie Town"));
        auto linked = v.search("prairie town");
        CHECK(std::find(linked.begin(), linked.end(), 0u) != linked.end());
        CHECK(linked.size() > plain.size());
        auto harold = v.search("  HAROLD ");
        std::cout << "  search npctable 'harold' (Connect ON): " << harold.size() << " rows; 'prairie town': " << linked.size()
                  << " rows (Connect OFF: " << plain.size() << ")\n";
        CHECK(std::find(harold.begin(), harold.end(), 0u) != harold.end());
        CHECK(!harold.empty());
        // details
        CHECK_EQ(v.describeConnections("_ActorIndex", "1002"),
                 std::string("linked actortable.dnt[ItemID 1002] \xE2\x86\x92 \"NPC_Elder_Harold\""));
        CHECK_EQ(v.describeConnections("_MapIndex", "8,11"),
                 std::string("linked maptable.dnt[ItemID 8] \xE2\x86\x92 \"Calderock Village\"; linked maptable.dnt[ItemID 11] \xE2\x86\x92 \"Saint Haven\""));
        CHECK_EQ(v.describeConnections("_NameID", "1000000356"), std::string("")); // uistring column -> not a DNT link
        std::string det = v.describeCell(0, size_t(cActor));
        std::cout << "  describeCell(npctable row 0 _ActorIndex): " << det << "\n";
        CHECK(det.find("Row 0  \xE2\x80\xA2  ItemID 1  \xE2\x80\xA2  _ActorIndex = 1002") != std::string::npos);
        CHECK(det.find("linked actortable.dnt[ItemID 1002] \xE2\x86\x92 \"NPC_Elder_Harold\"") != std::string::npos);
        std::string detName = v.describeCell(0, size_t(cName));
        CHECK(detName.find("uistring mid=1000000356 \xE2\x86\x92 \"Mayor Harold\"") != std::string::npos);
        CHECK_EQ(v.resolveConnectedString("_MapIndex", "8,11"), std::optional<std::string>("Calderock Village, Saint Haven"));
        CHECK_EQ(v.resolveConnectedString("_MapIndex", "8, 999999, 11"), std::optional<std::string>("Calderock Village, 999999, Saint Haven"));
        CHECK_EQ(v.resolveConnectedString("_MapIndex", "999999"), std::optional<std::string>());
        CHECK_EQ(v.resolveConnectedString("_MapIndex", "x,y"), std::optional<std::string>());
        // row id is part of the search
        CHECK(v.matchesRow(0, "1"));
    }

    // ---- maptable: _MapNameID default text mode + toggle; _MapInfoString mined uistring column ----
    {
        DntTable t = loadCorpus("maptable.dnt");
        DntView v(t, "maptable.dnt", &ui, &rels, true);
        int cName = t.columnIndex("_MapNameID");
        int cInfo = t.columnIndex("_MapInfoString");
        CHECK(v.textMode(size_t(cName)));
        CHECK_EQ(t.columnType(size_t(cInfo)), uint8_t(TYPE_INT));
        CHECK(v.textMode(size_t(cInfo))); // mined uistring column (not text-like by name) -> text mode default ON
        CHECK_EQ(v.displayText(0, size_t(cInfo)), std::string("0")); // row 0 value is 0 -> raw 0
        CHECK_EQ(v.displayText(2, size_t(cInfo)), std::string("Prairie Town Side")); // 1000191 -> uistring
        CHECK_EQ(v.displayText(0, size_t(cName)), std::string("Prairie Town"));
        CHECK_EQ(v.displayText(1, size_t(cName)), std::string("Shadow Forest"));
        v.setTextMode(size_t(cName), false);
        CHECK_EQ(v.displayText(0, size_t(cName)), std::string("90"));
        v.setTextMode(size_t(cName), true);
        CHECK_EQ(v.displayText(0, size_t(cName)), std::string("Prairie Town"));
        int cEc = t.columnIndex("_EnterConditionTableID");
        CHECK(!v.textMode(size_t(cEc)));
        size_t rowEc = 0;
        while (rowEc < t.rowCount() && t.getLong(rowEc, size_t(cEc)) != 1) ++rowEc;
        CHECK(rowEc < t.rowCount());
        CHECK_EQ(v.displayText(rowEc, size_t(cEc)), std::string("You can select dungeon\xE2\x80\x99s difficulty level. Select a suitable difficulty for yourself."));
        std::string det = v.describeConnections("_EnterConditionTableID", "1");
        CHECK(det.find("linked stageentertable.dnt[ItemID 1] \xE2\x86\x92 \"You can select dungeon") == 0);
        CHECK_EQ(v.displayText(rowEc, size_t(cEc)), std::string("You can select dungeon\xE2\x80\x99s difficulty level. Select a suitable difficulty for yourself."));
        int cAir = t.columnIndex("_IsBattleField");
        CHECK_EQ(v.displayText(0, size_t(cAir)), std::string("false"));
        int cWater = t.columnIndex("_WaterFarProb");
        CHECK_EQ(v.displayText(0, size_t(cWater)), std::string("0.500000"));
    }

    // ---- itemtable: placeholders, numeric field -> skill/enchant labels, INT64 untouched ----
    {
        DntTable t = loadCorpus("itemtable.dnt");
        DntView v(t, "itemtable.dnt", &ui, &rels, true);
        int cName = t.columnIndex("_NameID");
        int cParam = t.columnIndex("_DescriptionIDParam");
        int cSkill = t.columnIndex("_SkillID");
        int cGroup = t.columnIndex("_Disjointamount64");
        CHECK(v.textMode(size_t(cName)));
        CHECK(!v.textMode(size_t(cParam)));
        CHECK_EQ(v.displayText(0, size_t(cName)), std::string("Beginner HP Potion"));
        CHECK_EQ(t.getString(0, size_t(cParam)), std::string("{1714},{17},150"));
        CHECK_EQ(v.displayText(0, size_t(cParam)), std::string("Potion,HP,150"));
        CHECK_EQ(v.translatePlaceholders("{1000000356}"), std::string("Mayor Harold"));
        CHECK_EQ(v.translatePlaceholders("{1714} {999999999} {abc}"), std::string("Potion {999999999} {abc}"));
        CHECK_EQ(v.translatePlaceholders("no placeholders"), std::string("no placeholders"));
        CHECK_EQ(v.translatePlaceholders("{-1}"), std::string("{-1}"));
        // find the first item row whose _SkillID is 40001 -> skilltable_item row 40001 -> "Small Red Potion"
        size_t rowSmall = t.rowCount();
        for (size_t r = 0; r < t.rowCount(); ++r)
            if (t.getLong(r, size_t(cSkill)) == 40001) {
                rowSmall = r;
                break;
            }
        CHECK(rowSmall < t.rowCount());
        if (rowSmall < t.rowCount()) {
            CHECK_EQ(v.displayText(rowSmall, size_t(cSkill)), std::string("Small Red Potion"));
            std::cout << "  itemtable row " << rowSmall << " (id " << t.rowId(rowSmall) << ") _SkillID 40001 -> "
                      << v.displayText(rowSmall, size_t(cSkill)) << "\n";
            CHECK(v.describeCell(rowSmall, size_t(cSkill)).find("linked skilltable_item.dnt[ItemID 40001] \xE2\x86\x92 \"Small Red Potion\"") !=
                  std::string::npos);
        }
        // find a row with _ItemCategoryType == 5 -> "(Enhancement)"
        int cCat = t.columnIndex("_ItemCategoryType");
        size_t rowCat = t.rowCount();
        for (size_t r = 0; r < t.rowCount(); ++r)
            if (t.getLong(r, size_t(cCat)) == 5) {
                rowCat = r;
                break;
            }
        CHECK(rowCat < t.rowCount());
        if (rowCat < t.rowCount()) CHECK_EQ(v.displayText(rowCat, size_t(cCat)), std::string("(Enhancement)"));
        // INT64 value 10 formatted as plain integer (not uistring "Cancel")
        if (cGroup >= 0 && t.columnType(size_t(cGroup)) == TYPE_INT64) {
            for (size_t r = 0; r < std::min<size_t>(t.rowCount(), 200); ++r) {
                if (t.getLong(r, size_t(cGroup)) == 10) {
                    CHECK_EQ(v.displayText(r, size_t(cGroup)), std::string("10"));
                    CHECK_EQ(t.format(r, size_t(cGroup)), std::string("10"));
                    break;
                }
            }
        }
        // row 0 _NameIDParam cell contains a comma -> CSV quoting is covered by the export test
    }
    // ---- itemtable._EnchantID details: non-unique COL key (5 rows) ----
    {
        DntTable t = loadCorpus("itemtable.dnt");
        DntView v(t, "itemtable.dnt", &ui, &rels, true);
        int cEnch = t.columnIndex("_EnchantID");
        size_t rowEnch = t.rowCount();
        for (size_t r = 0; r < t.rowCount(); ++r)
            if (t.getLong(r, size_t(cEnch)) == 20) {
                rowEnch = r;
                break;
            }
        CHECK(rowEnch < t.rowCount());
        if (rowEnch < t.rowCount()) {
            // no name column on enchanttable -> cell keeps the raw id, details still show the link
            CHECK_EQ(v.displayText(rowEnch, size_t(cEnch)), std::string("20"));
            std::string conn = v.describeConnections("_EnchantID", "20");
            CHECK_EQ(conn, std::string("linked enchanttable.dnt[ItemID 400, 5 rows]"));
            std::cout << "  itemtable _EnchantID 20 -> " << conn << "\n";
        }
    }
    // ---- synthetic STRING table: #N/A blank, {mid} placeholders, search ----
    {
        auto bytes = buildStringTable({{1, {"#N/A", "x"}}, {2, {"#N/A something", "y"}}, {3, {"{1000000356} says hi", "plain"}}, {4, {"", " "}}}, true);
        DntTable t = DntTable::parse(std::move(bytes));
        DntView v(t, "synthetic.dnt", &ui, nullptr, true);
        CHECK_EQ(v.displayText(0, 0), std::string(""));
        CHECK_EQ(v.displayText(1, 0), std::string(""));
        CHECK_EQ(v.displayText(2, 0), std::string("Mayor Harold says hi"));
        CHECK_EQ(v.displayText(3, 0), std::string(""));
        CHECK_EQ(v.displayText(3, 1), std::string(" "));
        CHECK(v.matchesRow(2, "harold says"));
        CHECK(v.matchesRow(0, "#n/a")); // raw string cells still match literally (reference: cellContains on raw text)
        CHECK(v.matchesRow(0, "1")); // row id
        auto h = v.search("mayor");
        CHECK_EQ(h.size(), size_t(1));
        CHECK(h.size() == 1 && h[0] == 2);
        // XLSX raw-numeric classification
        CHECK(v.isRawNumericCell(0, 2)); // _Num
        int cNameID = t.columnIndex("_Num");
        CHECK(cNameID == 2);
    }
}

// ---------------------------------------------------------------------------- 6. exports

struct StoredZip {
    bool ok = false;
    std::map<std::string, std::string> parts;
};

static uint16_t rd16(const std::string& z, size_t p) { return uint16_t(uint8_t(z[p]) | (uint8_t(z[p + 1]) << 8)); }
static uint32_t rd32(const std::string& z, size_t p) {
    return uint32_t(uint8_t(z[p])) | (uint32_t(uint8_t(z[p + 1])) << 8) | (uint32_t(uint8_t(z[p + 2])) << 16) | (uint32_t(uint8_t(z[p + 3])) << 24);
}

/** Minimal ZIP reader for stored entries (verifies signatures, sizes and CRC32). */
static StoredZip readStoredZip(const std::string& z) {
    StoredZip r;
    if (z.size() < 22) return r;
    size_t eocd = std::string::npos;
    for (size_t p = z.size() - 22;; --p) {
        if (rd32(z, p) == 0x06054b50u) {
            eocd = p;
            break;
        }
        if (p == 0) break;
    }
    if (eocd == std::string::npos) return r;
    uint16_t count = rd16(z, eocd + 10);
    uint32_t cdSize = rd32(z, eocd + 12);
    uint32_t cdOffset = rd32(z, eocd + 16);
    if (size_t(cdOffset) + cdSize > eocd) return r;
    size_t p = cdOffset;
    for (uint16_t i = 0; i < count; ++i) {
        if (p + 46 > z.size() || rd32(z, p) != 0x02014b50u) return r;
        uint16_t method = rd16(z, p + 10);
        uint32_t crc = rd32(z, p + 16);
        uint32_t csize = rd32(z, p + 20);
        uint32_t usize = rd32(z, p + 24);
        uint16_t nlen = rd16(z, p + 28);
        uint16_t elen = rd16(z, p + 30);
        uint16_t clen = rd16(z, p + 32);
        uint32_t loff = rd32(z, p + 42);
        std::string name = z.substr(p + 46, nlen);
        p += 46 + nlen + elen + clen;
        if (method != 0 || csize != usize) return r;
        if (size_t(loff) + 30 > z.size() || rd32(z, loff) != 0x04034b50u) return r;
        uint16_t lnlen = rd16(z, loff + 26);
        uint16_t lelen = rd16(z, loff + 28);
        size_t dataOff = size_t(loff) + 30 + lnlen + lelen;
        if (dataOff + usize > z.size()) return r;
        std::string data = z.substr(dataOff, usize);
        if (crc32(reinterpret_cast<const uint8_t*>(data.data()), data.size()) != crc) return r;
        r.parts.emplace(name, std::move(data));
    }
    r.ok = true;
    return r;
}

static size_t countOccurrences(std::string_view hay, std::string_view needle) {
    size_t n = 0, pos = 0;
    while ((pos = hay.find(needle, pos)) != std::string_view::npos) {
        ++n;
        pos += needle.size();
    }
    return n;
}

static void testExports(const UiStringLookup& ui, DntRelations& rels) {
    std::cout << "[6] exports (CSV / XLSX / XML)\n";
    fs::create_directories(g_outDir);
    CHECK_EQ(crc32(reinterpret_cast<const uint8_t*>("123456789"), 9), 0xCBF43926u);
    CHECK_EQ(csvEscapeCell("plain"), std::string("plain"));
    CHECK_EQ(csvEscapeCell(""), std::string(""));
    CHECK_EQ(csvEscapeCell("a,b"), std::string("\"a,b\""));
    CHECK_EQ(csvEscapeCell("a\"b"), std::string("\"a\"\"b\""));
    CHECK_EQ(csvEscapeCell("a\nb"), std::string("\"a\nb\""));
    CHECK_EQ(csvEscapeCell("a\r\nb"), std::string("\"a\r\nb\""));
    CHECK_EQ(xlsxColumnRef(0, 1), std::string("A1"));
    CHECK_EQ(xlsxColumnRef(25, 2), std::string("Z2"));
    CHECK_EQ(xlsxColumnRef(26, 3), std::string("AA3"));
    CHECK_EQ(xmlEscape("a<b>&\"c\"", true), std::string("a&lt;b&gt;&amp;&quot;c&quot;"));
    CHECK_EQ(xmlEscape("a<b>&\"c\"", false), std::string("a&lt;b&gt;&amp;\"c\""));

    // ---- accounteffecttable: CSV (BOM, CRLF, resolved Explanation) ----
    {
        DntTable t = loadCorpus("accounteffecttable.dnt");
        DntView v(t, "accounteffecttable.dnt", &ui, &rels, true);
        std::string csv = exportCsv(t, &v, nullptr);
        CHECK(writeFileBytes(g_outDir + "\\accounteffecttable.csv", csv));
        CHECK(csv.size() > 3 && (unsigned char)csv[0] == 0xEF && (unsigned char)csv[1] == 0xBB && (unsigned char)csv[2] == 0xBF);
        size_t hdrEnd = csv.find("\r\n");
        CHECK(hdrEnd != std::string::npos);
        CHECK_EQ(csv.substr(3, hdrEnd - 3), std::string("id,Effect,EffectValue,MinLevel,MaxLevel,Explanation"));
        CHECK(csv.find("1,388,100,90,95,Hero Level EXP is increased by 100%.\r\n") != std::string::npos);
        CHECK(csv.find("3,388,100,90,90,Lv90 character's Hero EXP attained is increased by 100%.\r\n") != std::string::npos);
        CHECK_EQ(countOccurrences(csv, "\r\n"), size_t(1 + 20)); // header + 20 rows
        // raw (no view) uses raw values
        std::string rawCsv = exportCsv(t, nullptr, nullptr);
        CHECK(rawCsv.find("1,388,100,90,95,1000102000\r\n") != std::string::npos);
        // filtered rows: export only rows 0..1
        std::vector<uint32_t> subset = {0, 1};
        std::string subCsv = exportCsv(t, &v, &subset);
        CHECK_EQ(countOccurrences(subCsv, "\r\n"), size_t(1 + 2));

        // ---- XML (raw values, same schema as writeXml) ----
        std::string xml = exportXml(t, nullptr, "accounteffecttable");
        CHECK(writeFileBytes(g_outDir + "\\accounteffecttable.xml", xml));
        CHECK(xml.rfind("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<dnt name=\"accounteffecttable\" layout=\"dnt\" version=\"0\" columns=\"5\" rows=\"20\">", 0) == 0);
        CHECK(xml.find("<column name=\"_Effect\" type=\"INT\"/>") != std::string::npos);
        CHECK(xml.find("<column name=\"_Explanation\" type=\"INT\"/>") != std::string::npos);
        CHECK_EQ(countOccurrences(xml, "<column "), size_t(5));
        CHECK_EQ(countOccurrences(xml, "<row id=\""), size_t(20));
        CHECK_EQ(countOccurrences(xml, "</row>"), size_t(20));
        CHECK(xml.find("<row id=\"1\"><v>388</v><v>100</v><v>90</v><v>95</v><v>1000102000</v></row>") != std::string::npos);
        CHECK(xml.find("Hero Level EXP") == std::string::npos); // XML always raw values
        CHECK(xml.rfind("</rows>\n</dnt>") == xml.size() - 14);

        // ---- XLSX ----
        std::string xlsx = exportXlsx(t, &v, nullptr, "accounteffecttable");
        CHECK(writeFileBytes(g_outDir + "\\accounteffecttable.xlsx", xlsx));
        CHECK(xlsx.size() > 4 && xlsx[0] == 'P' && xlsx[1] == 'K' && xlsx[2] == 3 && xlsx[3] == 4);
        StoredZip zip = readStoredZip(xlsx);
        CHECK(zip.ok);
        CHECK_EQ(zip.parts.size(), size_t(6));
        CHECK(zip.parts.count("[Content_Types].xml") == 1);
        CHECK(zip.parts.count("xl/workbook.xml") == 1);
        CHECK(zip.parts.count("xl/worksheets/sheet1.xml") == 1);
        const std::string& sheet = zip.parts["xl/worksheets/sheet1.xml"];
        CHECK(sheet.find("<sheetData>") != std::string::npos);
        CHECK_EQ(countOccurrences(sheet, "<row "), size_t(21));
        CHECK(sheet.find("<c r=\"A1\" s=\"1\" t=\"inlineStr\"><is><t xml:space=\"preserve\">id</t></is></c>") != std::string::npos);
        CHECK(sheet.find("<c r=\"F1\" s=\"1\" t=\"inlineStr\"><is><t xml:space=\"preserve\">Explanation</t></is></c>") != std::string::npos);
        CHECK(sheet.find("<row r=\"2\"><c r=\"A2\"><v>1</v></c><c r=\"B2\"><v>388</v></c><c r=\"C2\"><v>100</v></c><c r=\"D2\"><v>90</v></c><c r=\"E2\"><v>95</v></c>") != std::string::npos);
        CHECK(sheet.find("<c r=\"F2\" s=\"0\" t=\"inlineStr\"><is><t xml:space=\"preserve\">Hero Level EXP is increased by 100%.</t></is></c>") != std::string::npos);
        CHECK(sheet.find("<c r=\"F4\" s=\"0\" t=\"inlineStr\"><is><t xml:space=\"preserve\">Lv90 character's Hero EXP attained is increased by 100%.</t></is></c>") != std::string::npos);
        CHECK(zip.parts["xl/workbook.xml"].find("<sheet name=\"accounteffecttable\" sheetId=\"1\" r:id=\"rId1\"/>") != std::string::npos);
        CHECK(zip.parts["[Content_Types].xml"].find("spreadsheetml.sheet.main+xml") != std::string::npos);
        // filtered XLSX (2 rows)
        std::string subXlsx = exportXlsx(t, &v, &subset, "sub");
        StoredZip subZip = readStoredZip(subXlsx);
        CHECK(subZip.ok);
        CHECK_EQ(countOccurrences(subZip.parts["xl/worksheets/sheet1.xml"], "<row "), size_t(3));
    }

    // ---- npctable: displayText in CSV (Connect ON vs OFF), STRING relation, comma cell, tooltip with newline ----
    {
        DntTable t = loadCorpus("npctable.dnt");
        DntView v(t, "npctable.dnt", &ui, &rels, true);
        int cName = t.columnIndex("_NameID");
        int cMap = t.columnIndex("_MapIndex");
        int cActor = t.columnIndex("_ActorIndex");
        std::vector<uint32_t> rows = {uint32_t(t.indexOfRowId(1)), uint32_t(t.indexOfRowId(62))};
        std::string csvOn = exportCsv(t, &v, &rows);
        CHECK(writeFileBytes(g_outDir + "\\npctable_connect.csv", csvOn));
        CHECK(csvOn.find("\r\n1,Mayor Harold,") != std::string::npos);
        CHECK(csvOn.find(",Prairie Town,") != std::string::npos);
        CHECK(csvOn.find(",NPC_Elder_Harold,") != std::string::npos);
        // row 62 _MapIndex "8,11" -> "Calderock Village, Saint Haven" contains a comma -> quoted
        CHECK(csvOn.find("\"Calderock Village, Saint Haven\"") != std::string::npos);
        CHECK(csvOn.find("\r\n62,") != std::string::npos);
        v.setConnectIds(false);
        std::string csvOff = exportCsv(t, &v, &rows);
        CHECK(writeFileBytes(g_outDir + "\\npctable_raw.csv", csvOff));
        CHECK(csvOff.find("\r\n62,") != std::string::npos);
        CHECK(csvOff.find("\"8,11\"") != std::string::npos); // comma cell quoted: "8,11"
        CHECK(csvOff.find(",1,") != std::string::npos);
        CHECK(csvOff.find("NPC_Elder_Harold") == std::string::npos);
        CHECK(csvOff.find("Prairie Town") == std::string::npos);
        (void)cName;
        (void)cMap;
        (void)cActor;
        // XLSX with Connect OFF (raw): numeric FK cells stay numeric (isRawNumericCell), _NameID text mode -> inline string
        std::string xlsx = exportXlsx(t, &v, &rows, "npctable");
        CHECK(writeFileBytes(g_outDir + "\\npctable_raw.xlsx", xlsx));
        StoredZip zip = readStoredZip(xlsx);
        CHECK(zip.ok);
        const std::string& sheet = zip.parts["xl/worksheets/sheet1.xml"];
        CHECK(sheet.find("<row r=\"2\"><c r=\"A2\"><v>1</v></c>") != std::string::npos);
        CHECK(sheet.find(">Mayor Harold</t>") != std::string::npos);
        CHECK(countOccurrences(sheet, "<row ") == 3);
        v.setConnectIds(true);
        std::string xlsxOn = exportXlsx(t, &v, &rows, "npctable");
        StoredZip zipOn = readStoredZip(xlsxOn);
        CHECK(zipOn.ok);
        // numeric columns keep numeric cells even when Connect shows a label in the grid (reference behaviour)
        CHECK(zipOn.parts["xl/worksheets/sheet1.xml"].find(">Mayor Harold</t>") != std::string::npos);
        CHECK(zipOn.parts["xl/worksheets/sheet1.xml"].find("NPC_Elder_Harold") == std::string::npos);
    }
    // ---- stageentertable: tooltip with newline is quoted in CSV; XML escaping of raw values ----
    {
        DntTable t = loadCorpus("stageentertable.dnt");
        DntView v(t, "stageentertable.dnt", &ui, &rels, true);
        int cTip = t.columnIndex("_StageGradeToolTip");
        CHECK(v.textMode(size_t(cTip)));
        std::vector<uint32_t> rows = {0};
        std::string csv = exportCsv(t, &v, &rows);
        CHECK(writeFileBytes(g_outDir + "\\stageentertable_row0.csv", csv));
        CHECK(csv.find("\"You can select dungeon\xE2\x80\x99s difficulty level.\nSelect a suitable difficulty for yourself.\"") != std::string::npos);
        std::string xlsx = exportXlsx(t, &v, &rows, "stageentertable");
        CHECK(writeFileBytes(g_outDir + "\\stageentertable_row0.xlsx", xlsx));
        StoredZip zip = readStoredZip(xlsx);
        CHECK(zip.ok);
        CHECK(zip.parts["xl/worksheets/sheet1.xml"].find("You can select dungeon\xE2\x80\x99s difficulty level.\nSelect a suitable difficulty for yourself.") != std::string::npos);
    }
    // ---- synthetic edge-case table: quotes, commas, newlines, XML specials, #N/A ----
    {
        auto bytes = buildStringTable({{1, {"a,b", "He said \"hi\"\nline2 & <tag>", "1"}}, {2, {"plain", "", "2"}}, {3, {"x", "#N/A", "3"}}}, true);
        DntTable t = DntTable::parse(std::move(bytes));
        DntView v(t, "synthetic.dnt", &ui, nullptr, true);
        std::string csv = exportCsv(t, &v, nullptr);
        CHECK(writeFileBytes(g_outDir + "\\synthetic.csv", csv));
        CHECK(csv.rfind("\xEF\xBB\xBFid,Name,Txt,Num\r\n", 0) == 0);
        CHECK(csv.find("1,\"a,b\",\"He said \"\"hi\"\"\nline2 & <tag>\",1\r\n") != std::string::npos);
        CHECK(csv.find("2,plain,,2\r\n") != std::string::npos);
        CHECK(csv.find("3,x,,3\r\n") != std::string::npos); // #N/A -> blank

        std::string xml = exportXml(t, nullptr, "synthetic");
        CHECK(writeFileBytes(g_outDir + "\\synthetic.xml", xml));
        CHECK(xml.find("<row id=\"1\"><v>a,b</v><v>He said \"hi\"\nline2 &amp; &lt;tag&gt;</v><v>1</v></row>") != std::string::npos);
        CHECK(xml.find("<row id=\"2\"><v>plain</v><v>2</v></row>") != std::string::npos);
        CHECK(xml.find("<row id=\"3\"><v>x</v><v>#N/A</v><v>3</v></row>") != std::string::npos);

        std::string xlsx = exportXlsx(t, &v, nullptr, "synthetic");
        CHECK(writeFileBytes(g_outDir + "\\synthetic.xlsx", xlsx));
        StoredZip zip = readStoredZip(xlsx);
        CHECK(zip.ok);
        const std::string& sheet = zip.parts["xl/worksheets/sheet1.xml"];
        CHECK(sheet.find("<c r=\"B2\" s=\"0\" t=\"inlineStr\"><is><t xml:space=\"preserve\">a,b</t></is></c>") != std::string::npos);
        CHECK(sheet.find("<c r=\"C2\" s=\"0\" t=\"inlineStr\"><is><t xml:space=\"preserve\">He said \"hi\"\nline2 &amp; &lt;tag&gt;</t></is></c>") != std::string::npos);
        CHECK(sheet.find("<c r=\"D2\"><v>1</v></c>") != std::string::npos);
        CHECK(sheet.find("<c r=\"D3\"><v>2</v></c>") != std::string::npos);
        // #N/A cell is blank -> no C4 cell
        CHECK(sheet.find("r=\"C4\"") == std::string::npos);
        CHECK(sheet.find("<c r=\"B4\" s=\"0\" t=\"inlineStr\"><is><t xml:space=\"preserve\">x</t></is></c>") != std::string::npos);
    }
    // ---- XML export of a synthetic table with sheet-name sanitisation ----
    {
        auto bytes = buildStringTable({{7, {"v", "w"}}}, false);
        DntTable t = DntTable::parse(std::move(bytes));
        DntView v(t, "x.dnt", &ui, nullptr, false);
        std::string xlsx = exportXlsx(t, &v, nullptr, "a/b:c*[d]?\\e_very_long_sheet_name_1234567890");
        StoredZip zip = readStoredZip(xlsx);
        CHECK(zip.ok);
        CHECK(zip.parts["xl/workbook.xml"].find("name=\"a_b_c__d___e_very_long_sheet_na\" sheetId=\"1\"") != std::string::npos);
    }
}

// ---------------------------------------------------------------------------- main

int main(int argc, char** argv) {
    std::string corpusDir = "J:\\Temp\\opencode\\dn_fixtures\\dnt_current_all";
    std::string uistringPath = "J:\\Temp\\opencode\\dn_fixtures\\uistring27\\resource\\uistring\\uistring.xml";
    g_outDir = "J:\\Temp\\opencode\\dnt_cpp_test_out";
    if (argc > 1) corpusDir = argv[1];
    if (argc > 2) uistringPath = argv[2];
    if (argc > 3) g_outDir = argv[3];

    std::cout << "DNT C++ core test\n  corpus  = " << corpusDir << "\n  uistring= " << uistringPath << "\n  out     = " << g_outDir << "\n";
    auto t0 = std::chrono::steady_clock::now();
    try {
        testSyntheticTables();
        indexCorpus(corpusDir);
        testCorpusParse(corpusDir);

        UiStringLookup ui = UiStringLookup::loadFromFile(uistringPath);
        testUiString(uistringPath);
        DntRelations rels(&ui);
        rels.setProvider(makeFilesystemProvider(corpusDir));
        testRelations(corpusDir, ui, rels);
        testView(ui, rels);
        testExports(ui, rels);
    } catch (const std::exception& e) {
        ++g_fail;
        std::cout << "  [FATAL] unexpected exception: " << e.what() << "\n";
    }
    double totalMs = msSince(t0);
    std::cout << "\n========================================\n";
    std::cout << (g_fail == 0 ? "ALL PASS" : "FAILURES") << ": " << g_pass << " passed, " << g_fail << " failed, total " << totalMs
              << " ms\n";
    std::cout << "exported samples in " << g_outDir << "\n";
    return g_fail == 0 ? 0 : 1;
}
