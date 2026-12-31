// persist_test.cpp - standalone tests for src/ui/persist.{hpp,cpp} (UI state persistence).
//
// Core test (no ImWindow linkage):
//   clang++ -std=c++20 -O2 -Wall -Wextra -I J:\dntool\src -DDNTUI_PERSIST_NO_IMWINDOW ^
//       J:\dntool\test\persist_test.cpp J:\dntool\src\ui\persist.cpp -o J:\dntool\test\persist_test.exe
//
// ImWindow integration test (real ImwWindowManagerDX11 + layout save/load + window rect):
//   clang++ -std=c++20 -O2 -Wall -Wextra -DDNTUI_PERSIST_TEST_IMWINDOW ^
//       -I J:\dntool\src -I J:\dntool\lib\ImWindow ^
//       J:\dntool\test\persist_test.cpp J:\dntool\src\ui\persist.cpp ^
//       J:\dntool\build-release\lib\ImWindow\libImWindow.a ^
//       J:\dntool\build-release\lib\ImWindow\Externals\imgui\libimgui.a ^
//       -ld3d11 -ldxgi -ldcomp -ld3dcompiler -lole32 -ldwmapi -lgdi32 -luser32 -lshell32 -ladvapi32 ^
//       -o J:\dntool\test\persist_test_imw.exe
//
// Uses %TEMP%\dntool_persist_test_<pid> (removed on exit); never touches the real state file
// (path/env tests only call state_file_path() / use the DNTOOL_STATE_FILE override).
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

#include "ui/persist.hpp"

#ifdef DNTUI_PERSIST_TEST_IMWINDOW
#include "ImWindow/ImwContainer.h"
#include "ImWindow/ImwPlatformWindow.h"
#include "ImWindow/ImwWindowManager.h"
#include "ImWindowDX11/ImwWindowManagerDX11.h"
#endif

// ---------------------------------------------------------------------------------------------
// Tiny check harness
// ---------------------------------------------------------------------------------------------
namespace {

int g_checks = 0;
int g_failed = 0;
int g_skipped = 0;

void expect_impl(bool ok, const char* what, const char* file, int line) {
    ++g_checks;
    if (!ok) {
        ++g_failed;
        std::fprintf(stderr, "FAIL %s:%d: %s\n", file, line, what);
    }
}

void expect_contains_impl(const std::string& hay, const std::string& needle, const char* what, const char* file, int line) {
    ++g_checks;
    if (hay.find(needle) == std::string::npos) {
        ++g_failed;
        std::fprintf(stderr, "FAIL %s:%d: %s (missing \"%s\" in: %.600s)\n", file, line, what, needle.c_str(), hay.c_str());
    }
}

#define EXPECT(cond) expect_impl(static_cast<bool>(cond), #cond, __FILE__, __LINE__)
#define EXPECT_CONTAINS(hay, needle) expect_contains_impl((hay), (needle), #hay " contains " #needle, __FILE__, __LINE__)

// ---------------------------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------------------------
std::wstring to_wide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

std::string to_utf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<std::size_t>(n), '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

struct TempDir {
    std::filesystem::path root;

    TempDir() {
        wchar_t buf[MAX_PATH + 1];
        const DWORD n = GetTempPathW(MAX_PATH + 1, buf);
        const std::filesystem::path base =
            (n > 0 && n <= MAX_PATH) ? std::filesystem::path(std::wstring(buf, n)) : std::filesystem::temp_directory_path();
        root = base / (L"dntool_persist_test_" + std::to_wstring(GetCurrentProcessId()));
        std::error_code ec;
        std::filesystem::remove_all(root, ec);
        std::filesystem::create_directories(root, ec);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(root, ec);
    }
    std::filesystem::path wide_path(const std::string& rel) const { return rel.empty() ? root : root / to_wide(rel); }
    std::string path_utf8(const std::string& rel) const { return to_utf8(wide_path(rel).wstring()); }
    std::wstring path_wide(const std::string& rel) const { return wide_path(rel).wstring(); }

    std::vector<std::string> entries(const std::string& rel = {}) const {
        std::vector<std::string> out;
        std::error_code ec;
        for (std::filesystem::directory_iterator it(wide_path(rel), ec), end; !ec && it != end; it.increment(ec)) {
            out.push_back(to_utf8(it->path().filename().wstring()));
        }
        return out;
    }
};

std::string read_bytes(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}

void write_bytes(const std::filesystem::path& p, const std::string& data) {
    std::error_code ec;
    std::filesystem::create_directories(p.parent_path(), ec);
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f.write(data.data(), static_cast<std::streamsize>(data.size()));
}

bool state_equal(const dntui::PersistedState& a, const dntui::PersistedState& b) {
    return a.layout_json == b.layout_json && a.win_x == b.win_x && a.win_y == b.win_y && a.win_w == b.win_w && a.win_h == b.win_h &&
           a.win_maximized == b.win_maximized && a.last_paks == b.last_paks && a.last_file == b.last_file &&
           a.connect_ids == b.connect_ids && a.auto_fit_all == b.auto_fit_all && a.row_height == b.row_height &&
           a.log_wrap == b.log_wrap && a.mesh_grid == b.mesh_grid && a.repack_multi_thread == b.repack_multi_thread &&
           a.last_dirs == b.last_dirs && a.version == b.version;
}

void expect_state_equal(const dntui::PersistedState& actual, const dntui::PersistedState& expected, const char* what, const char* file, int line) {
    ++g_checks;
    if (!state_equal(actual, expected)) {
        ++g_failed;
        std::fprintf(stderr,
                     "FAIL %s:%d: %s (states differ: layout %zu/%zu bytes, win %d,%d %dx%d max=%d vs %d,%d %dx%d max=%d, "
                     "paks %zu/%zu file '%s'/'%s' rowHeight %.3f/%.3f flags %d%d%d%d%d/%d%d%d%d%d ver %d/%d)\n",
                     file, line, what, actual.layout_json.size(), expected.layout_json.size(), actual.win_x, actual.win_y, actual.win_w,
                     actual.win_h, static_cast<int>(actual.win_maximized), expected.win_x, expected.win_y, expected.win_w, expected.win_h,
                     static_cast<int>(expected.win_maximized), actual.last_paks.size(), expected.last_paks.size(), actual.last_file.c_str(),
                     expected.last_file.c_str(), actual.row_height, expected.row_height, static_cast<int>(actual.connect_ids),
                     static_cast<int>(actual.auto_fit_all), static_cast<int>(actual.log_wrap), static_cast<int>(actual.mesh_grid),
                     static_cast<int>(actual.win_maximized), static_cast<int>(expected.connect_ids), static_cast<int>(expected.auto_fit_all),
                     static_cast<int>(expected.log_wrap), static_cast<int>(expected.mesh_grid), static_cast<int>(expected.win_maximized),
                     actual.version, expected.version);
    }
}

// UTF-8 literals built from byte escapes (compiler-encoding independent):
//   "한글 파일.pak", "디렉", emoji U+1F600.
const std::string kHan = "\xED\x95\x9C";      // 한
const std::string kGeul = "\xEA\xB8\x80";     // 글
const std::string kFile = "\xED\x8C\x8C\xEC\x9D\xBC"; // 파일
const std::string kDir = "\xEB\x94\x94\xEB\xA0\x89";  // 디렉
const std::string kKoreanPak = kHan + kGeul + " " + kFile + ".pak";
const std::string kKoreanDir = kDir + " " + kFile;
const std::string kEmoji = "\xF0\x9F\x98\x80"; // U+1F600

dntui::PersistedState sample_state() {
    dntui::PersistedState st;
    st.layout_json = "{\"MainPlatformWindow\": {\"Width\": 1600, \"Height\": 900, \"Left\": 10, \"Top\": 20, \"Maximized\": false, "
                     "\"Container\": {\"Vertical\": false, \"SplitRatio\": 0.5, \"Windows\": [{\"Class\": \"Files\"}, "
                     "\"{\\\"Class\\\": \\\"Viewer\\\"}\"]}}";
    st.layout_json += "\n\t\r\b\f\x01\x1F " + kHan + kGeul + " " + kEmoji;
    st.win_x = -1920;
    st.win_y = 40;
    st.win_w = 1600;
    st.win_h = 900;
    st.win_maximized = true;
    st.last_paks = {"C:\\Games\\DragonNest\\" + kKoreanPak, "D:\\a \"quoted\" \\ path\\b.pak", "\\\\server\\share\\" + kHan + ".pak",
                    std::string("C:\\ctrl\x01\x1F\t\n.pak")};
    st.last_file = "resource\\ext\\" + kGeul + "\\itemtable.dnt";
    st.last_dirs = {"C:\\dir with spaces\\sub", "D:\\" + kKoreanDir, "E:\\quote\"dir"};
    st.connect_ids = false;
    st.auto_fit_all = false;
    st.row_height = 31.5f;
    st.log_wrap = false;
    st.mesh_grid = false;
    st.repack_multi_thread = true;
    return st;
}

// sample_state() sets the legacy last_paks/last_file fields. They are no longer persisted, so a
// state loaded back from JSON always has them empty; everything else must round-trip exactly.
dntui::PersistedState without_legacy(dntui::PersistedState st) {
    st.last_paks.clear();
    st.last_file.clear();
    return st;
}

// ---------------------------------------------------------------------------------------------
// Core tests
// ---------------------------------------------------------------------------------------------
void test_defaults_and_missing_file(const TempDir& tmp) {
    const dntui::PersistedState def;
    EXPECT(def.layout_json.empty());
    EXPECT(def.win_x == 0 && def.win_y == 0 && def.win_w == 0 && def.win_h == 0);
    EXPECT(!def.win_maximized);
    EXPECT(def.last_paks.empty() && def.last_file.empty() && def.last_dirs.empty());
    EXPECT(def.connect_ids && def.auto_fit_all);
    EXPECT(def.row_height == 26.0f);
    EXPECT(def.log_wrap && def.mesh_grid);
    EXPECT(!def.repack_multi_thread);
    EXPECT(def.version == 1);
    EXPECT(!dntui::has_window_rect(def));

    const std::string missing = tmp.path_utf8("does/not/exist/state.json");
    dntui::PersistedState st = sample_state();
    std::string err = "sentinel";
    const bool ok = dntui::load_state_file(missing, st, &err);
    EXPECT(!ok);
    EXPECT(err.empty()); // absent file is not an error
    ++g_checks;
    if (!state_equal(st, dntui::PersistedState{})) {
        ++g_failed;
        std::fprintf(stderr, "FAIL: missing state file did not reset `out` to defaults\n");
    }

    // nullptr error pointer must be accepted.
    EXPECT(!dntui::load_state_file(missing, st, nullptr));
}

void test_roundtrip_and_escaping(const TempDir& tmp) {
    const dntui::PersistedState st = sample_state();
    const std::string path = tmp.path_utf8("roundtrip/state.json");
    std::string err;
    EXPECT(dntui::save_state_file(path, st, &err));
    EXPECT(err.empty());

    const std::string raw = read_bytes(tmp.wide_path("roundtrip/state.json"));
    EXPECT(raw.size() > 200);
    EXPECT(raw.rfind("{\n", 0) == 0);
    EXPECT(raw.back() == '\n');
    EXPECT(raw.find("\xEF\xBB\xBF") == std::string::npos); // no BOM
    EXPECT_CONTAINS(raw, "\"version\": 1");
    EXPECT_CONTAINS(raw, "\"layout\": \"{\\\"MainPlatformWindow\\\"");
    EXPECT_CONTAINS(raw, "\\n\\t\\r\\b\\f\\u0001\\u001f");
    // lastDirs (dialog MRU) is still persisted: backslashes/quotes escaped, UTF-8 raw.
    EXPECT_CONTAINS(raw, "\"lastDirs\"");
    EXPECT_CONTAINS(raw, "\\\\dir with spaces\\\\sub");
    EXPECT_CONTAINS(raw, "quote\\\"dir");
    EXPECT_CONTAINS(raw, kKoreanDir); // UTF-8 written raw, not \u-escaped
    EXPECT_CONTAINS(raw, kEmoji);
    // Legacy "what was opened last session" keys are never written, even when set in the struct.
    EXPECT(raw.find("lastPaks") == std::string::npos);
    EXPECT(raw.find("lastFile") == std::string::npos);
    EXPECT(raw.find(kKoreanPak) == std::string::npos);
    EXPECT(raw.find("itemtable.dnt") == std::string::npos);
    EXPECT_CONTAINS(raw, "\"x\": -1920");
    EXPECT_CONTAINS(raw, "\"maximized\": true");
    EXPECT_CONTAINS(raw, "\"rowHeight\": 31.5");
    EXPECT_CONTAINS(raw, "\"logWrap\": false");
    EXPECT(raw.find('\x01') == std::string::npos && raw.find('\x1F') == std::string::npos); // control chars only as \u escapes

    dntui::PersistedState back;
    err = "sentinel";
    EXPECT(dntui::load_state_file(path, back, &err));
    EXPECT(err.empty());
    EXPECT(back.last_paks.empty() && back.last_file.empty()); // legacy fields not restored
    expect_state_equal(back, without_legacy(st), "roundtrip sample_state", __FILE__, __LINE__);

    // Serializing the loaded state must reproduce the exact same bytes (canonical, idempotent).
    EXPECT(dntui::serialize_state(back) == raw);

    // Overwrite: atomic replacement, no temp files left behind.
    dntui::PersistedState st2 = st;
    st2.layout_json = "{\"MainPlatformWindow\":{}}";
    st2.last_paks = {"only.pak"};
    st2.last_file.clear();
    st2.win_x = 12;
    st2.win_y = 34;
    st2.win_w = 1024;
    st2.win_h = 768;
    st2.win_maximized = false;
    st2.connect_ids = true;
    st2.auto_fit_all = true;
    st2.row_height = 26.0f;
    st2.log_wrap = true;
    st2.mesh_grid = true;
    st2.last_dirs.clear();
    EXPECT(dntui::save_state_file(path, st2, &err));
    EXPECT(err.empty());
    dntui::PersistedState back2;
    EXPECT(dntui::load_state_file(path, back2, &err));
    expect_state_equal(back2, without_legacy(st2), "roundtrip overwritten state", __FILE__, __LINE__);
    const std::string raw2 = read_bytes(tmp.wide_path("roundtrip/state.json"));
    EXPECT(raw2.find("lastPaks") == std::string::npos);
    EXPECT(raw2.find("lastFile") == std::string::npos);
    EXPECT(raw2.find("only.pak") == std::string::npos); // legacy last_paks never written
    const std::vector<std::string> files = tmp.entries("roundtrip");
    ++g_checks;
    if (files.size() != 1 || files[0] != "state.json") {
        ++g_failed;
        std::fprintf(stderr, "FAIL: expected only state.json in roundtrip dir, got %zu entries (first: %s)\n", files.size(),
                     files.empty() ? "" : files[0].c_str());
    }

    // Parent directories are created by save_state_file.
    const std::string deep = tmp.path_utf8("deep/a/b/c/state.json");
    EXPECT(dntui::save_state_file(deep, st2, &err));
    EXPECT(std::filesystem::exists(tmp.wide_path("deep/a/b/c/state.json")));

    // UTF-8 (Korean) directory + file names go through the wide Win32 APIs.
    const std::string korean_path = tmp.path_utf8(kKoreanDir + "/" + kHan + kGeul + "_state.json");
    EXPECT(dntui::save_state_file(korean_path, st, &err));
    dntui::PersistedState back3;
    EXPECT(dntui::load_state_file(korean_path, back3, &err));
    expect_state_equal(back3, without_legacy(st), "roundtrip korean path", __FILE__, __LINE__);
    EXPECT(std::filesystem::exists(tmp.wide_path(kKoreanDir + "/" + kHan + kGeul + "_state.json")));
}

void test_parse_defaults_and_partial() {
    dntui::PersistedState st = sample_state();
    std::string err = "sentinel";
    EXPECT(dntui::parse_state("{}", st, &err));
    EXPECT(err.empty());
    expect_state_equal(st, dntui::PersistedState{}, "parse_state {}", __FILE__, __LINE__);

    const std::string partial = R"json({
      "window": {"w": 1024, "h": 700, "maximized": true},
      "files": {"lastPaks": ["x.pak", "y.pak"], "lastFile": "old\\file.dnt", "lastDirs": ["C:\\mru"]},
      "viewer": {"rowHeight": 31.5, "connectIds": false},
      "future": {"nested": [1, 2.5, true, false, null, {"a": "b"}]}
    })json";
    EXPECT(dntui::parse_state(partial, st, &err));
    EXPECT(err.empty());
    EXPECT(st.win_x == 0 && st.win_y == 0 && st.win_w == 1024 && st.win_h == 700);
    EXPECT(st.win_maximized);
    EXPECT(st.last_paks.empty()); // legacy files.lastPaks ignored
    EXPECT(st.last_file.empty()); // legacy files.lastFile ignored
    EXPECT(st.last_dirs.size() == 1 && st.last_dirs[0] == "C:\\mru");
    EXPECT(!st.connect_ids && st.auto_fit_all);
    EXPECT(st.row_height == 31.5f);
    EXPECT(st.log_wrap && st.mesh_grid);
    EXPECT(st.layout_json.empty());
    EXPECT(st.version == 1);

    // Newer schema version: read best-effort, unknown fields ignored.
    EXPECT(dntui::parse_state(R"json({"version": 7, "viewer": {"meshGrid": false}})json", st, &err));
    EXPECT(st.version == 7);
    EXPECT(!st.mesh_grid);
    EXPECT(st.connect_ids);

    // Duplicate keys: last one wins.
    EXPECT(dntui::parse_state(R"json({"viewer": {"rowHeight": 20, "rowHeight": 33.25}})json", st, &err));
    EXPECT(st.row_height == 33.25f);

    // Integral floats are accepted for integer fields; integer rowHeight accepted too.
    EXPECT(dntui::parse_state(R"json({"window": {"x": 100.0, "y": -20, "w": 800, "h": 600}, "viewer": {"rowHeight": 30}})json", st, &err));
    EXPECT(st.win_x == 100 && st.win_y == -20 && st.win_w == 800 && st.win_h == 600);
    EXPECT(st.row_height == 30.0f);

    // rowHeight clamping on load.
    EXPECT(dntui::parse_state(R"json({"viewer": {"rowHeight": 0.5}})json", st, &err));
    EXPECT(st.row_height == dntui::kMinRowHeight);
    EXPECT(dntui::parse_state(R"json({"viewer": {"rowHeight": -5}})json", st, &err));
    EXPECT(st.row_height == dntui::kMinRowHeight);
    EXPECT(dntui::parse_state(R"json({"viewer": {"rowHeight": 1e9}})json", st, &err));
    EXPECT(st.row_height == dntui::kMaxRowHeight);
    EXPECT(dntui::parse_state(R"json({"viewer": {"rowHeight": 1e300}})json", st, &err));
    EXPECT(st.row_height == dntui::kMaxRowHeight);

    // Empty arrays / empty strings.
    EXPECT(dntui::parse_state(R"json({"layout": "", "files": {"lastPaks": [], "lastFile": "", "lastDirs": []}})json", st, &err));
    expect_state_equal(st, dntui::PersistedState{}, "parse_state empty values", __FILE__, __LINE__);

    // UTF-8 BOM tolerance.
    std::string with_bom = "\xEF\xBB\xBF" + dntui::serialize_state(sample_state());
    dntui::PersistedState bom;
    EXPECT(dntui::parse_state(with_bom, bom, &err));
    expect_state_equal(bom, without_legacy(sample_state()), "parse_state BOM", __FILE__, __LINE__);

    // \uXXXX escapes incl. Hangul, surrogate pair (emoji), controls and solidus: decoded for
    // lastDirs; the legacy lastFile/lastPaks keys with the same escapes are ignored (not loaded).
    const std::string esc = R"json({"files":{"lastFile":"\uD55C\uAE00 \uD83D\uDE00 \"q\" \\ \/ \b\f\n\r\t \u0001","lastPaks":["\uD55C.pak"],"lastDirs":["\uD55C\uAE00 \uD83D\uDE00 \"q\" \\ \/ \b\f\n\r\t \u0001"]}})json";
    EXPECT(dntui::parse_state(esc, st, &err));
    const std::string expect_dir = kHan + kGeul + " " + kEmoji + " \"q\" \\ / \b\f\n\r\t \x01";
    EXPECT(st.last_file.empty());
    EXPECT(st.last_paks.empty());
    EXPECT(st.last_dirs.size() == 1 && st.last_dirs[0] == expect_dir);
    // Writer emits the decoded UTF-8 raw (plus escapes for controls) and it parses back identically.
    dntui::PersistedState esc2;
    const std::string esc_out = dntui::serialize_state(st);
    EXPECT(esc_out.find("lastFile") == std::string::npos && esc_out.find("lastPaks") == std::string::npos);
    EXPECT(dntui::parse_state(esc_out, esc2, &err));
    EXPECT(esc2.last_dirs == st.last_dirs);
    EXPECT(esc2.last_file.empty() && esc2.last_paks.empty());

    // Line endings in whitespace, empty containers.
    EXPECT(dntui::parse_state("\r\n\t {\r\n \"window\" : { } , \"files\" : { } , \"viewer\" : { } }\r\n", st, &err));
    expect_state_equal(st, dntui::PersistedState{}, "parse_state empty objects", __FILE__, __LINE__);

    // rowHeight: NaN/Inf/out-of-range values are sanitised by the writer so save -> load is canonical.
    dntui::PersistedState weird;
    weird.row_height = -3.0f;
    dntui::PersistedState weird2;
    EXPECT(dntui::parse_state(dntui::serialize_state(weird), weird2, &err));
    EXPECT(weird2.row_height == dntui::kMinRowHeight);
    weird.row_height = std::numeric_limits<float>::quiet_NaN();
    EXPECT(dntui::parse_state(dntui::serialize_state(weird), weird2, &err));
    EXPECT(weird2.row_height == 26.0f);
    EXPECT(dntui::serialize_state(weird).find("nan") == std::string::npos);
    weird.row_height = 26.1f;
    EXPECT(dntui::parse_state(dntui::serialize_state(weird), weird2, &err));
    EXPECT(weird2.row_height == 26.1f);
}

void test_parse_errors() {
    struct Case {
        const char* json;
        const char* needle;
    };
    const Case cases[] = {
        {"", "unexpected end of input"},
        {"   \n\t ", "unexpected end of input"},
        {"[]", "top-level JSON value must be an object"},
        {"null", "top-level JSON value must be an object"},
        {"{\"version\":1", "unexpected end of input"},
        {R"({"version":1} trailing)", "unexpected trailing characters"},
        {R"({"version":1}{})", "unexpected trailing characters"},
        {R"({"layout":"\q"})", "invalid escape sequence"},
        {R"({"layout":"abc)", "unterminated string"},
        {"{\"layout\":\"a\nb\"}", "unescaped control character"},
        {R"({"window":{"x":01}})", "leading zero"},
        {R"({"window":{"x":1e999}})", "number out of range"},
        {R"({"window":{"x":-}})", "invalid number"},
        {R"({"window":{"x":1.}})", "invalid number"},
        {R"({"window":{"x":1,}})", "expected string key"},
        {R"({"window":{"x":1} "y":2})", "expected ',' or '}'"},
        {R"({"window":[1,2,})", "unexpected"},
        {R"({"window":{"x":1.5}})", "field 'window.x' must be a 32-bit integer"},
        {R"({"window":{"x":2147483648}})", "field 'window.x' must be a 32-bit integer"},
        {R"({"window":{"w":-5}})", "must not be negative"},
        {R"({"window":{"w":"wide"}})", "field 'window.w' must be a 32-bit integer"},
        {R"({"window":{"maximized":1}})", "field 'window.maximized' must be a boolean"},
        {R"({"window":[]})", "field 'window' must be an object"},
        {R"({"files":[]})", "field 'files' must be an object"},
        {R"({"files":{"lastDirs":["a",2]}})", "field 'files.lastDirs[1]' must be a string"},
        {R"({"files":{"lastDirs":"C:\\dir"}})", "field 'files.lastDirs' must be an array of strings"},
        {R"({"viewer":{"rowHeight":"tall"}})", "field 'viewer.rowHeight' must be a number"},
        {R"({"viewer":{"connectIds":1}})", "field 'viewer.connectIds' must be a boolean"},
        {R"({"viewer":{"logWrap":"yes"}})", "field 'viewer.logWrap' must be a boolean"},
        {R"({"layout":"\uD800"})", "surrogate"},
        {R"({"layout":"\uDC00"})", "surrogate"},
        {R"({"layout":"\uD800\u0041"})", "surrogate"},
        {R"({"layout":"\u12G4"})", "\\u escape"},
        {R"({"layout":"\u12"})", "\\u escape"},
        {R"({"version":0})", "field 'version' must be >= 1"},
        {R"({"version":true})", "field 'version' must be an integer"},
        {R"({"version":1.5})", "field 'version' must be an integer"},
        {R"({"window":{"x":1},})", "expected string key"},
        {R"({"window" 1})", "expected ':'"},
        {R"({window:1})", "expected string key"},
    };
    for (const Case& c : cases) {
        dntui::PersistedState st = sample_state();
        std::string err = "sentinel";
        const bool ok = dntui::parse_state(c.json, st, &err);
        ++g_checks;
        if (ok) {
            ++g_failed;
            std::fprintf(stderr, "FAIL: parse_state accepted invalid JSON: %.120s\n", c.json);
            continue;
        }
        if (err.find(c.needle) == std::string::npos) {
            ++g_failed;
            std::fprintf(stderr, "FAIL: error for %.80s = \"%s\" (expected to contain \"%s\")\n", c.json, err.c_str(), c.needle);
        }
        if (!state_equal(st, dntui::PersistedState{})) {
            ++g_failed;
            std::fprintf(stderr, "FAIL: out not reset to defaults after error for %.80s\n", c.json);
        }
    }

    // Error location format: line / column / byte offset.
    dntui::PersistedState st;
    std::string err;
    EXPECT(!dntui::parse_state("{\n  \"version\": 1,\n  \"layout\": \"\\q\"\n}", st, &err));
    EXPECT_CONTAINS(err, "JSON parse error at line 3, column 14 (byte offset 31): invalid escape sequence '\\q'");

    // Nesting depth limit (JSON arrays nested 80 deep).
    std::string deep(80, '[');
    deep += std::string(80, ']');
    EXPECT(!dntui::parse_state(deep, st, &err));
    EXPECT_CONTAINS(err, "nesting too deep");
    // Moderate nesting is fine (arrays are ignored at root-level unknown member).
    EXPECT(dntui::parse_state(R"json({"future":[[[[[[[[[[1]]]]]]]]]]})json", st, &err));
}

void test_file_errors(const TempDir& tmp) {
    std::string err;

    // Corrupt / truncated JSON file.
    const std::string corrupt = tmp.path_utf8("errors/corrupt.json");
    write_bytes(tmp.wide_path("errors/corrupt.json"), "{\"version\":1, \"window\": {");
    dntui::PersistedState st = sample_state();
    err = "sentinel";
    EXPECT(!dntui::load_state_file(corrupt, st, &err));
    EXPECT_CONTAINS(err, "state file '");
    EXPECT_CONTAINS(err, "JSON parse error at line 1");
    EXPECT_CONTAINS(err, "unexpected end of input");
    EXPECT(state_equal(st, dntui::PersistedState{}));

    // Empty file.
    write_bytes(tmp.wide_path("errors/empty.json"), "");
    EXPECT(!dntui::load_state_file(tmp.path_utf8("errors/empty.json"), st, &err));
    EXPECT_CONTAINS(err, "unexpected end of input");

    // Valid JSON, wrong types.
    write_bytes(tmp.wide_path("errors/types.json"), R"({"viewer":{"rowHeight":"tall"}})");
    EXPECT(!dntui::load_state_file(tmp.path_utf8("errors/types.json"), st, &err));
    EXPECT_CONTAINS(err, "field 'viewer.rowHeight' must be a number");

    // Target path is a directory -> atomic replace fails, clear error, temp file cleaned up.
    std::error_code ec;
    std::filesystem::create_directories(tmp.wide_path("errors/dir_target/state.json"), ec);
    err = "sentinel";
    EXPECT(!dntui::save_state_file(tmp.path_utf8("errors/dir_target/state.json"), sample_state(), &err));
    EXPECT(!err.empty());
    EXPECT_CONTAINS(err, "state");
    for (const std::string& name : tmp.entries("errors/dir_target")) {
        if (name.find(".tmp.") != std::string::npos) {
            ++g_failed;
            std::fprintf(stderr, "FAIL: temp file left behind after failed save: %s\n", name.c_str());
        }
        ++g_checks;
    }

    // Parent path component is an existing file -> directory creation fails cleanly.
    write_bytes(tmp.wide_path("errors/blocker"), "i am a file");
    err = "sentinel";
    EXPECT(!dntui::save_state_file(tmp.path_utf8("errors/blocker/state.json"), sample_state(), &err));
    EXPECT(!err.empty());
    EXPECT_CONTAINS(err, "state directory");
    EXPECT(read_bytes(tmp.wide_path("errors/blocker")) == "i am a file");

    // Read-only target -> replace fails, previous content untouched, temp file cleaned up.
    const std::string ro_dir = "errors/ro";
    const std::string ro_name = "state.json";
    write_bytes(tmp.wide_path(ro_dir + "/" + ro_name), "OLD-CONTENT");
    SetFileAttributesW(tmp.wide_path(ro_dir + "/" + ro_name).c_str(), FILE_ATTRIBUTE_READONLY);
    err = "sentinel";
    const bool ro_saved = dntui::save_state_file(tmp.path_utf8(ro_dir + "/" + ro_name), sample_state(), &err);
    EXPECT(!ro_saved);
    EXPECT(!err.empty());
    EXPECT_CONTAINS(err, "cannot replace state file");
    EXPECT(read_bytes(tmp.wide_path(ro_dir + "/" + ro_name)) == "OLD-CONTENT");
    const std::vector<std::string> ro_files = tmp.entries(ro_dir);
    ++g_checks;
    if (ro_files.size() != 1 || ro_files[0] != ro_name) {
        ++g_failed;
        std::fprintf(stderr, "FAIL: read-only target dir has %zu entries (expected only %s)\n", ro_files.size(), ro_name.c_str());
    }
    SetFileAttributesW(tmp.wide_path(ro_dir + "/" + ro_name).c_str(), FILE_ATTRIBUTE_NORMAL);
}

void test_state_path_and_env_override(const TempDir& tmp) {
    // Preserve an existing DNTOOL_STATE_FILE.
    wchar_t buf[32768];
    const DWORD prev_len = GetEnvironmentVariableW(L"DNTOOL_STATE_FILE", buf, 32768);
    const bool had_prev = prev_len > 0 && prev_len < 32768;
    const std::wstring prev(had_prev ? std::wstring(buf, prev_len) : std::wstring());

    // Override: state_file_path() returns it verbatim and creates the parent directory.
    const std::string override_rel = "env/deep/nested/state.json";
    const std::string override_path = tmp.path_utf8(override_rel);
    const std::wstring override_w = to_wide(override_path);
    EXPECT(SetEnvironmentVariableW(L"DNTOOL_STATE_FILE", override_w.c_str()) != 0);
    const std::string got_path = dntui::state_file_path();
    EXPECT(got_path == override_path);
    EXPECT(std::filesystem::exists(tmp.wide_path("env/deep/nested")));

    // save_state / load_state round-trip through the override.
    const dntui::PersistedState st = sample_state();
    std::string err;
    EXPECT(dntui::save_state(st, &err));
    EXPECT(err.empty());
    EXPECT(std::filesystem::exists(tmp.wide_path(override_rel)));
    dntui::PersistedState back;
    EXPECT(dntui::load_state(back, &err));
    EXPECT(err.empty());
    EXPECT(back.last_paks.empty() && back.last_file.empty());
    expect_state_equal(back, without_legacy(st), "save_state/load_state via DNTOOL_STATE_FILE", __FILE__, __LINE__);

    // Default path (override removed): %APPDATA%\dntool\state.json, directory created.
    SetEnvironmentVariableW(L"DNTOOL_STATE_FILE", nullptr);
    const std::string def_path = dntui::state_file_path();
    std::wstring appdata;
    wchar_t abuf[32768];
    const DWORD alen = GetEnvironmentVariableW(L"APPDATA", abuf, 32768);
    if (alen > 0 && alen < 32768) {
        appdata.assign(abuf, alen);
        std::wstring expect = appdata;
        if (expect.back() != L'\\' && expect.back() != L'/') expect.push_back(L'\\');
        expect += L"dntool\\state.json";
        EXPECT(def_path == to_utf8(expect));
        EXPECT(std::filesystem::exists(std::filesystem::path(expect).parent_path()));
    } else {
        // No APPDATA on this machine: must fall back to the same "dntool\state.json" leaf.
        EXPECT_CONTAINS(def_path, "state.json");
    }
    EXPECT(def_path.find("dntool") != std::string::npos);
    EXPECT_CONTAINS(def_path, "state.json");

    if (had_prev) {
        SetEnvironmentVariableW(L"DNTOOL_STATE_FILE", prev.c_str());
    } else {
        SetEnvironmentVariableW(L"DNTOOL_STATE_FILE", nullptr);
    }
}

void test_clamp_window_rect() {
    using dntui::WindowRect;
    using dntui::WorkArea;
    const WorkArea m0{0, 0, 1920, 1040};       // primary
    const WorkArea m1{1920, 0, 1280, 984};      // secondary right
    const WorkArea m2{-1920, 0, 1920, 1040};    // secondary left
    const std::vector<WorkArea> mons{m0, m1, m2};

    auto eq = [](const WindowRect& a, int x, int y, int w, int h) { return a.x == x && a.y == y && a.w == w && a.h == h; };

    // Fully inside: untouched.
    EXPECT(eq(dntui::clamp_window_rect({100, 50, 1600, 900}, mons), 100, 50, 1600, 900));
    EXPECT(eq(dntui::clamp_window_rect({2100, 80, 1000, 700}, mons), 2100, 80, 1000, 700));
    EXPECT(eq(dntui::clamp_window_rect({-1500, 100, 1200, 800}, mons), -1500, 100, 1200, 800));

    // Overlapping two monitors: the one with the larger overlap wins, then fully clamped into it.
    EXPECT(eq(dntui::clamp_window_rect({1700, 100, 1000, 700}, mons), 1920, 100, 1000, 700)); // mostly on m1
    EXPECT(eq(dntui::clamp_window_rect({1400, 100, 700, 600}, mons), 1220, 100, 700, 600));  // mostly on m0
    EXPECT(eq(dntui::clamp_window_rect({-2500, 100, 1200, 800}, mons), -1920, 100, 1200, 800)); // mostly on m2

    // Off-screen rectangle (monitor removed): falls back to the primary monitor and is clamped.
    EXPECT(eq(dntui::clamp_window_rect({6000, 3000, 1000, 700}, mons), 920, 340, 1000, 700));
    EXPECT(eq(dntui::clamp_window_rect({-9000, -9000, 800, 600}, mons), 0, 0, 800, 600));

    // Larger than any monitor: shrunk to the work area of the containing monitor.
    EXPECT(eq(dntui::clamp_window_rect({100, 50, 5000, 4000}, mons), 0, 0, 1920, 1040));
    EXPECT(eq(dntui::clamp_window_rect({1900, 0, 5000, 4000}, mons, 0), 1920, 0, 1280, 984)); // 20px on m0, rest on m1
    EXPECT(eq(dntui::clamp_window_rect({960, 0, 1920, 900}, mons), 0, 0, 1920, 900));       // equal overlap tie -> first (m0)
    EXPECT(eq(dntui::clamp_window_rect({1950, 0, 5000, 4000}, mons), 1920, 0, 1280, 984));  // majority on m1

    // Smaller than the minimum: raised to kMinWindow*.
    EXPECT(eq(dntui::clamp_window_rect({300, 200, 100, 50}, mons), 300, 200, 480, 320));
    EXPECT(eq(dntui::clamp_window_rect({100, 900, 10, 10}, mons), 100, 720, 480, 320));
    EXPECT(eq(dntui::clamp_window_rect({2000, 100, 0, 0}, mons), 2000, 100, 480, 320)); // zero size, top-left in m1

    // Work area smaller than the minimum size (tiny monitor).
    const WorkArea tiny{0, 0, 400, 300};
    EXPECT(eq(dntui::clamp_window_rect({-50, -50, 480, 320}, {tiny}), 0, 0, 400, 300));

    // Invalid (zero-sized) monitor entries are skipped; invalid primary_index falls back to the first valid monitor.
    const std::vector<WorkArea> with_invalid{{0, 0, 0, 0}, m1, {5, 5, -3, 10}, m0};
    EXPECT(eq(dntui::clamp_window_rect({1950, 0, 5000, 4000}, with_invalid, 0), 1920, 0, 1280, 984));
    EXPECT(eq(dntui::clamp_window_rect({9000, 9000, 800, 600}, with_invalid, 99), 2400, 384, 800, 600)); // first valid = m1
    EXPECT(eq(dntui::clamp_window_rect({9000, 9000, 800, 600}, mons, 99), 1120, 440, 800, 600));          // first = m0
    EXPECT(eq(dntui::clamp_window_rect({9000, 9000, 800, 600}, mons, 1), 2400, 384, 800, 600));           // explicit primary = m1

    // Empty monitor list: position kept, minimum size enforced.
    EXPECT(eq(dntui::clamp_window_rect({500, 400, 100, 50}, {}), 500, 400, 480, 320));
    EXPECT(eq(dntui::clamp_window_rect({500, 400, 1000, 700}, {}), 500, 400, 1000, 700));

    // Real desktop: every clamped result fits in one actual monitor work area.
    std::size_t primary = 0;
    const std::vector<WorkArea> real = dntui::desktop_work_areas(&primary);
    ++g_checks;
    if (real.empty()) {
        ++g_failed;
        std::fprintf(stderr, "FAIL: desktop_work_areas() returned no monitors\n");
    } else {
        EXPECT(primary < real.size());
        for (const WindowRect& desired : {WindowRect{100, 50, 1600, 900}, WindowRect{-12345, 54321, 9000, 9000}, WindowRect{0, 0, 1, 1}}) {
            const WindowRect r = dntui::clamp_window_rect(desired, real, primary);
            bool inside = false;
            for (const WorkArea& a : real) {
                if (r.x >= a.x && r.y >= a.y && r.x + r.w <= a.x + a.w && r.y + r.h <= a.y + a.h) inside = true;
            }
            ++g_checks;
            if (!inside) {
                ++g_failed;
                std::fprintf(stderr, "FAIL: clamped rect %d,%d %dx%d is not inside any monitor work area\n", r.x, r.y, r.w, r.h);
            }
            EXPECT(r.w >= std::min(dntui::kMinWindowWidth, 9000));
            EXPECT(r.h >= dntui::kMinWindowHeight);
            const WindowRect direct = dntui::clamp_window_rect_to_desktop(desired);
            EXPECT(direct.x == r.x && direct.y == r.y && direct.w == r.w && direct.h == r.h);
        }
    }
}

void test_legacy_files_keys_ignored() {
    // State files written before the change contain files.lastPaks / files.lastFile:
    // they must still load (same schema version 1), the keys are ignored (struct fields stay
    // empty) and re-saving omits them while keeping lastDirs and all other fields.
    const std::string old_json = R"json({
      "version": 1,
      "layout": "{\"MainPlatformWindow\": {}}",
      "window": {"x": 10, "y": 20, "w": 1000, "h": 700, "maximized": false},
      "files": {
        "lastPaks": ["C:\\Games\\a.pak", "D:\\b.pak"],
        "lastFile": "resource\\ext\\x.dnt",
        "lastDirs": ["C:\\Games", "D:\\"]
      },
      "viewer": {"connectIds": false, "autoFitAll": false, "rowHeight": 30, "logWrap": false, "meshGrid": false}
    })json";
    dntui::PersistedState st = sample_state();
    std::string err = "sentinel";
    EXPECT(dntui::parse_state(old_json, st, &err));
    EXPECT(err.empty());
    EXPECT(st.version == 1);
    EXPECT(st.layout_json == "{\"MainPlatformWindow\": {}}");
    EXPECT(st.win_x == 10 && st.win_y == 20 && st.win_w == 1000 && st.win_h == 700 && !st.win_maximized);
    EXPECT(st.last_paks.empty());
    EXPECT(st.last_file.empty());
    EXPECT(st.last_dirs.size() == 2 && st.last_dirs[0] == "C:\\Games" && st.last_dirs[1] == "D:\\");
    EXPECT(!st.connect_ids && !st.auto_fit_all && st.row_height == 30.0f && !st.log_wrap && !st.mesh_grid);

    const std::string resaved = dntui::serialize_state(st);
    EXPECT(resaved.find("lastPaks") == std::string::npos);
    EXPECT(resaved.find("lastFile") == std::string::npos);
    EXPECT_CONTAINS(resaved, "\"lastDirs\": [\"C:\\\\Games\", \"D:\\\\\"]");

    dntui::PersistedState st2 = sample_state();
    EXPECT(dntui::parse_state(resaved, st2, &err));
    EXPECT(err.empty());
    EXPECT(st2.last_paks.empty() && st2.last_file.empty());
    EXPECT(st2.last_dirs == st.last_dirs);
    EXPECT(st2.version == st.version && st2.layout_json == st.layout_json && st2.win_w == st.win_w &&
           st2.row_height == st.row_height && st2.connect_ids == st.connect_ids);

    // Legacy keys are ignored regardless of their value/type (unknown-field policy);
    // lastDirs and the files object itself are still validated.
    EXPECT(dntui::parse_state(R"json({"files": {"lastPaks": "not-an-array", "lastFile": ["x"], "lastDirs": ["C:\\ok"]}})json", st, &err));
    EXPECT(err.empty());
    EXPECT(st.last_paks.empty() && st.last_file.empty());
    EXPECT(st.last_dirs.size() == 1 && st.last_dirs[0] == "C:\\ok");
    EXPECT(!dntui::parse_state(R"json({"files": {"lastDirs": [1]}})json", st, &err));
    EXPECT_CONTAINS(err, "field 'files.lastDirs[0]' must be a string");
    EXPECT(!dntui::parse_state(R"json({"files": {"lastDirs": "x"}})json", st, &err));
    EXPECT_CONTAINS(err, "field 'files.lastDirs' must be an array of strings");
}

} // namespace

// =============================================================================================
// ImWindow integration test (optional compile-time switch)
// =============================================================================================
#ifdef DNTUI_PERSIST_TEST_IMWINDOW

// ImwConfig.h (IMW_CUSTOM_FONTS) calls this from ImwWindowManager::Init(); the real app links
// theme.cpp for it - here a default font is enough (no CJK text is rendered).
namespace dntui {
void install_fonts_before_init(ImGuiIO& io) { io.Fonts->AddFontDefault(); }
}

namespace {

int g_created_a = 0;
int g_created_b = 0;
int g_created_c = 0;
bool g_request_exit_once = false;

class TestPanelA : public ImWindow::ImwWindow {
public:
    TestPanelA() {
        SetTitle("Panel A");
        SetClosable(false);
        ++g_created_a;
    }
    void OnGui() override {
        ImGui::TextUnformatted("A");
        if (g_request_exit_once) {
            g_request_exit_once = false;
            // Same call DntApp::requestExit() makes from the menu handler during OnGui:
            if (ImWindow::ImwWindowManager::GetInstance()) ImWindow::ImwWindowManager::GetInstance()->Destroy();
        }
    }
};

class TestPanelB : public ImWindow::ImwWindow {
public:
    TestPanelB() {
        SetTitle("Panel B");
        SetClosable(false);
        ++g_created_b;
    }
    void OnGui() override { ImGui::TextUnformatted("B"); }
};

class TestPanelC : public ImWindow::ImwWindow {
public:
    TestPanelC() {
        SetTitle("Panel C");
        SetClosable(false);
        ++g_created_c;
    }
    void OnGui() override { ImGui::TextUnformatted("C"); }
};

const char* test_get_class(ImWindow::ImwWindow* w) {
    if (dynamic_cast<TestPanelA*>(w) != nullptr) return "TestA";
    if (dynamic_cast<TestPanelB*>(w) != nullptr) return "TestB";
    if (dynamic_cast<TestPanelC*>(w) != nullptr) return "TestC";
    return nullptr;
}

bool test_can_create(const char* name) {
    return std::strcmp(name, "TestA") == 0 || std::strcmp(name, "TestB") == 0 || std::strcmp(name, "TestC") == 0;
}

ImWindow::ImwWindow* test_create(const char* name) {
    if (std::strcmp(name, "TestA") == 0) return new TestPanelA();
    if (std::strcmp(name, "TestB") == 0) return new TestPanelB();
    if (std::strcmp(name, "TestC") == 0) return new TestPanelC();
    return nullptr;
}

ImWindow::ImwWindowManager::ClassNameFunctions make_class_functions() {
    ImWindow::ImwWindowManager::ClassNameFunctions f;
    f.m_pGetClassName = &test_get_class;
    f.m_pCanCreateWindowByClassName = &test_can_create;
    f.m_pCreateWindowByClassName = &test_create;
    return f;
}

bool pump(ImWindow::ImwWindowManagerDX11& mgr, int frames) {
    for (int i = 0; i < frames; ++i) {
        if (!mgr.Run(false)) return false;
        if (!mgr.Run(true)) return false;
    }
    return true;
}

std::string rect_text(const dntui::WindowRect& r) {
    return std::to_string(r.x) + "," + std::to_string(r.y) + " " + std::to_string(r.w) + "x" + std::to_string(r.h);
}

bool rect_matches(const dntui::PersistedState& got, const dntui::WindowRect& expected, bool expected_max, const char* label) {
    ++g_checks;
    const bool ok = got.win_x == expected.x && got.win_y == expected.y && got.win_w == expected.w && got.win_h == expected.h &&
                    got.win_maximized == expected_max;
    if (!ok) {
        ++g_failed;
        std::fprintf(stderr, "FAIL [%s]: window rect %d,%d %dx%d max=%d, expected %s max=%d\n", label, got.win_x, got.win_y, got.win_w,
                     got.win_h, static_cast<int>(got.win_maximized), rect_text(expected).c_str(), static_cast<int>(expected_max));
    }
    return ok;
}

// Captures into `seed` (keeping its previous normal rect when the window is maximized) and checks the result.
bool capture_matches(ImWindow::ImwPlatformWindow& win, dntui::PersistedState seed, const dntui::WindowRect& expected, bool expected_max,
                     const char* label) {
    if (!dntui::capture_window_rect(win, seed)) {
        std::fprintf(stderr, "FAIL [%s]: capture_window_rect returned false\n", label);
        ++g_checks;
        ++g_failed;
        return false;
    }
    return rect_matches(seed, expected, expected_max, label);
}

void test_imwindow_integration(const TempDir& tmp) {
    dntui::PersistedState saved_normal;
    dntui::PersistedState saved_floating;
    bool have_normal = false;
    bool have_floating = false;

    // ---------------- Phase 1: default layout, capture, window rect, floating panel ----------------
    {
        ImWindow::ImwWindowManagerDX11 mgr(true);
        if (!mgr.Init()) {
            ++g_skipped;
            std::printf("SKIP: ImwWindowManagerDX11::Init() failed (no DX11 device / desktop?)\n");
            return;
        }
        mgr.SetMainTitle("DNTool persist_test");
        const ImWindow::ImwWindowManager::ClassNameFunctions funcs = make_class_functions();
        mgr.SetClassNameFunctions(&funcs);

        // Empty main container: capture_layout must refuse (ImwContainer::Save would crash on NULL splits);
        // capture_state still captures the window rectangle but leaves layout_json empty.
        dntui::PersistedState empty_st;
        EXPECT(!dntui::capture_layout(mgr, empty_st));
        EXPECT(empty_st.layout_json.empty());
        EXPECT(dntui::capture_state(mgr, empty_st));
        EXPECT(empty_st.layout_json.empty());
        EXPECT(empty_st.win_w > 0 && empty_st.win_h > 0);

        auto* a = new TestPanelA();
        auto* b = new TestPanelB();
        auto* c = new TestPanelC();
        mgr.Dock(a);
        mgr.DockWith(b, a, ImWindow::E_DOCK_ORIENTATION_RIGHT, 0.78f);
        mgr.DockWith(c, a, ImWindow::E_DOCK_ORIENTATION_BOTTOM, 0.32f);
        // Before the first Run(false) the dock actions are queued, windows are orphans -> must still refuse.
        dntui::PersistedState pre_st;
        EXPECT(!dntui::capture_layout(mgr, pre_st));

        EXPECT(pump(mgr, 2));
        EXPECT(mgr.GetWindowList().size() == 3);

        ImWindow::ImwPlatformWindow* main = mgr.GetMainPlatformWindow();
        EXPECT(main != nullptr);

        // Give the window a deterministic rectangle before capturing the layout (the ImWindow layout
        // JSON also records the main platform window bounds).
        dntui::PersistedState seed_rect_state;
        seed_rect_state.win_x = 130;
        seed_rect_state.win_y = 80;
        seed_rect_state.win_w = 1200;
        seed_rect_state.win_h = 800;
        EXPECT(dntui::apply_window_rect(*main, seed_rect_state));
        EXPECT(pump(mgr, 1));

        dntui::PersistedState st;
        EXPECT(dntui::capture_state(mgr, st));
        st.win_maximized = false;
        const dntui::WindowRect layout_rect{st.win_x, st.win_y, st.win_w, st.win_h};
        EXPECT(layout_rect.w > 0 && layout_rect.h > 0);
        EXPECT(!st.layout_json.empty());
        EXPECT_CONTAINS(st.layout_json, "\"MainPlatformWindow\"");
        EXPECT_CONTAINS(st.layout_json, "\"Container\"");
        EXPECT_CONTAINS(st.layout_json, "\"Class\": \"TestA\"");
        EXPECT_CONTAINS(st.layout_json, "\"Class\": \"TestB\"");
        EXPECT_CONTAINS(st.layout_json, "\"Class\": \"TestC\"");
        EXPECT_CONTAINS(st.layout_json, "\"Windows\"");
        EXPECT_CONTAINS(st.layout_json, "\"Splits\"");
        EXPECT_CONTAINS(st.layout_json, "\"Width\"");
        EXPECT_CONTAINS(st.layout_json, "\"Height\"");
        EXPECT_CONTAINS(st.layout_json, "\"Left\"");
        EXPECT_CONTAINS(st.layout_json, "\"Top\"");
        EXPECT_CONTAINS(st.layout_json, "\"Maximized\"");
        std::printf("layout JSON sample (first 320 bytes):\n%.320s\n", st.layout_json.c_str());

        // Layout round-trip through the state file.
        const std::string path = tmp.path_utf8("imw/state.json");
        std::string err;
        EXPECT(dntui::save_state_file(path, st, &err));
        dntui::PersistedState loaded;
        EXPECT(dntui::load_state_file(path, loaded, &err));
        EXPECT(loaded.layout_json == st.layout_json);

        // Invalid layout text: apply_layout fails cleanly without touching the manager.
        dntui::PersistedState bad;
        bad.layout_json = "not json";
        EXPECT(!dntui::apply_layout(mgr, bad));
        bad.layout_json = R"({"MainPlatformWindow": {"Width": 1}})";
        EXPECT(!dntui::apply_layout(mgr, bad));
        EXPECT(mgr.GetWindowList().size() == 3);

        // ---- window rect capture/apply ----
        if (main != nullptr) {
            dntui::PersistedState ws;
            ws.win_x = 140;
            ws.win_y = 90;
            ws.win_w = 1024;
            ws.win_h = 700;
            ws.win_maximized = false;
            EXPECT(dntui::apply_window_rect(*main, ws));
            EXPECT(!main->IsWindowMaximized());
            EXPECT(dntui::apply_window_rect(*main, ws)); // idempotent second apply
            dntui::WindowRect exp = dntui::clamp_window_rect_to_desktop({140, 90, 1024, 700});
            EXPECT(capture_matches(*main, {}, exp, false, "apply normal rect"));

            // Maximized: flag is set; the caller's state keeps its recorded normal rectangle
            // (a fresh state has no normal rect, so capture only records the flag).
            dntui::PersistedState wcur;
            EXPECT(dntui::capture_window_rect(*main, wcur));
            EXPECT(rect_matches(wcur, exp, false, "capture normal rect"));
            dntui::PersistedState ms = ws;
            ms.win_maximized = true;
            EXPECT(dntui::apply_window_rect(*main, ms));
            EXPECT(main->IsWindowMaximized());
            EXPECT(capture_matches(*main, wcur, exp, true, "apply maximized keeps previous normal rect"));
            EXPECT(pump(mgr, 1));
            EXPECT(main->IsWindowMaximized());
            wcur.win_maximized = false; // stale flag is refreshed from the real window
            EXPECT(capture_matches(*main, wcur, exp, true, "pump while maximized keeps previous normal rect"));
            dntui::PersistedState fresh;
            EXPECT(dntui::capture_window_rect(*main, fresh));
            EXPECT(fresh.win_maximized && !dntui::has_window_rect(fresh)); // no previous rect known

            // Restore to a different normal rectangle.
            dntui::PersistedState ws2;
            ws2.win_x = 110;
            ws2.win_y = 70;
            ws2.win_w = 900;
            ws2.win_h = 620;
            ws2.win_maximized = false;
            EXPECT(dntui::apply_window_rect(*main, ws2));
            EXPECT(!main->IsWindowMaximized());
            exp = dntui::clamp_window_rect_to_desktop({110, 70, 900, 620});
            EXPECT(capture_matches(*main, {}, exp, false, "restore smaller normal rect"));

            // Off-screen rectangle is clamped onto a real monitor work area.
            dntui::PersistedState off;
            off.win_x = 60000;
            off.win_y = 60000;
            off.win_w = 5000;
            off.win_h = 4000;
            EXPECT(dntui::apply_window_rect(*main, off));
            exp = dntui::clamp_window_rect_to_desktop({60000, 60000, 5000, 4000});
            EXPECT(capture_matches(*main, {}, exp, false, "off-screen rect clamped"));

            // No rect and not maximized: nothing applied (returns false, window untouched).
            dntui::PersistedState none;
            EXPECT(!dntui::apply_window_rect(*main, none));
            EXPECT(capture_matches(*main, {}, exp, false, "invalid state leaves window untouched"));

            // Only-maximized state (no rectangle): maximizes; applying an empty state does not un-maximize.
            dntui::PersistedState max_only;
            max_only.win_maximized = true;
            EXPECT(dntui::apply_window_rect(*main, max_only));
            EXPECT(main->IsWindowMaximized());
            EXPECT(!dntui::apply_window_rect(*main, none));
            EXPECT(main->IsWindowMaximized());

            // Back to the layout rectangle for the remaining layout checks.
            EXPECT(dntui::apply_window_rect(*main, st));

            // capture_state grabs rect + layout together; the layout part is independent of window bounds.
            dntui::PersistedState cs;
            cs.win_x = 55;
            cs.win_y = 66;
            cs.win_w = 777;
            cs.win_h = 555;
            cs.win_maximized = true;
            EXPECT(dntui::capture_state(mgr, cs));
            EXPECT(cs.win_x == layout_rect.x && cs.win_y == layout_rect.y && cs.win_w == layout_rect.w && cs.win_h == layout_rect.h &&
                   !cs.win_maximized);
            EXPECT(cs.layout_json == st.layout_json);
        }

        // Save a normal-window state for the restore test (layout + rect captured together).
        saved_normal = st;
        have_normal = true;

        // Float panel B -> secondary platform window; layout JSON gets PlatformWindows.
        ImWindow::ImwWindow* bwin = nullptr;
        for (ImWindow::ImwWindow* w : mgr.GetWindowList()) {
            if (dynamic_cast<TestPanelB*>(w) != nullptr) bwin = w;
        }
        EXPECT(bwin != nullptr);
        if (bwin != nullptr) {
            mgr.Float(bwin, ImVec2(200, 150), ImVec2(420, 340));
            EXPECT(pump(mgr, 2));
            EXPECT(mgr.GetSecondariesPlatformWindows().size() == 1);
            dntui::PersistedState fst;
            if (dntui::capture_layout(mgr, fst)) {
                EXPECT_CONTAINS(fst.layout_json, "\"PlatformWindows\"");
                EXPECT_CONTAINS(fst.layout_json, "\"TestB\"");
                fst.win_x = layout_rect.x;
                fst.win_y = layout_rect.y;
                fst.win_w = layout_rect.w;
                fst.win_h = layout_rect.h;
                fst.win_maximized = false;
                saved_floating = fst;
                have_floating = true;
            } else {
                ++g_checks;
                ++g_failed;
                std::fprintf(stderr, "FAIL: capture_layout failed with a floating (secondary) platform window\n");
            }
        }
    } // mgr destroyed here (ImWindow singleton released before the next manager is created)

    // ---------------- Phase 2: restore docked layout into a fresh manager ----------------
    if (have_normal) {
        const int a0 = g_created_a, b0 = g_created_b, c0 = g_created_c;
        {
            ImWindow::ImwWindowManagerDX11 mgr(true);
            if (!mgr.Init()) {
                ++g_skipped;
                return;
            }
            mgr.SetMainTitle("DNTool persist_test 2");
            const ImWindow::ImwWindowManager::ClassNameFunctions funcs = make_class_functions();
            mgr.SetClassNameFunctions(&funcs);

            // Restore BEFORE creating/docking any default panel and before the first Run (recommended order).
            EXPECT(dntui::apply_layout(mgr, saved_normal));
            ImWindow::ImwPlatformWindow* main = mgr.GetMainPlatformWindow();
            EXPECT(dntui::apply_window_rect(*main, saved_normal));

            // ImWindow recreated the three panels through the class-name factory.
            EXPECT(g_created_a == a0 + 1 && g_created_b == b0 + 1 && g_created_c == c0 + 1);
            EXPECT(mgr.GetWindowList().size() == 3);
            EXPECT(mgr.GetSecondariesPlatformWindows().empty());

            const dntui::WindowRect exp = dntui::clamp_window_rect_to_desktop({130, 80, 1200, 800});
            EXPECT(capture_matches(*main, {}, exp, false, "restored normal rect"));

            // First frames paint the restored layout; no extra orphans/default panels appear.
            EXPECT(pump(mgr, 2));
            EXPECT(mgr.GetWindowList().size() == 3);
            EXPECT(g_created_a == a0 + 1 && g_created_b == b0 + 1 && g_created_c == c0 + 1);
            dntui::PersistedState again;
            EXPECT(dntui::capture_layout(mgr, again));
            ++g_checks;
            if (again.layout_json != saved_normal.layout_json) {
                ++g_failed;
                std::fprintf(stderr, "FAIL: re-captured layout differs from restored layout\n--- restored ---\n%s\n--- recaptured ---\n%s\n",
                             saved_normal.layout_json.c_str(), again.layout_json.c_str());
            }

            // Restoring a maximized state: normal rect kept, maximized flag honored.
            dntui::PersistedState maxst = saved_normal;
            maxst.win_maximized = true;
            dntui::PersistedState wcur = maxst;
            EXPECT(dntui::apply_window_rect(*main, maxst));
            EXPECT(main->IsWindowMaximized());
            EXPECT(capture_matches(*main, wcur, exp, true, "restored maximized keeps normal rect"));
            EXPECT(pump(mgr, 1));
            EXPECT(main->IsWindowMaximized());
            EXPECT(capture_matches(*main, wcur, exp, true, "pumped restored maximized"));

            // Re-applying a layout over already docked windows (Option A: first Run happened)
            // must also replace the windows cleanly and reproduce the same layout.
            if (have_floating) {
                const int ga = g_created_a, gb = g_created_b, gc = g_created_c;
                EXPECT(dntui::apply_layout(mgr, saved_floating));
                EXPECT(g_created_a == ga + 1 && g_created_b == gb + 1 && g_created_c == gc + 1);
                EXPECT(mgr.GetWindowList().size() == 3);
                EXPECT(mgr.GetSecondariesPlatformWindows().size() == 1);
                EXPECT(dntui::apply_window_rect(*main, saved_floating));
                EXPECT(pump(mgr, 2));
                EXPECT(mgr.GetWindowList().size() == 3);
                dntui::PersistedState again2;
                EXPECT(dntui::capture_layout(mgr, again2));
                ++g_checks;
                if (again2.layout_json != saved_floating.layout_json) {
                    ++g_failed;
                    std::fprintf(stderr, "FAIL: layout differs after re-applying over existing windows\n--- expected ---\n%s\n--- actual ---\n%s\n",
                                 saved_floating.layout_json.c_str(), again2.layout_json.c_str());
                }
            }
            (void)exp;
        }

        // ---------------- Phase 3: fresh manager, apply_state (layout + rect) at once ----------------
        if (have_floating) {
            const int a1 = g_created_a, b1 = g_created_b, c1 = g_created_c;
            {
                ImWindow::ImwWindowManagerDX11 mgr(true);
                if (mgr.Init()) {
                    mgr.SetMainTitle("DNTool persist_test 3");
                    const ImWindow::ImwWindowManager::ClassNameFunctions funcs = make_class_functions();
                    mgr.SetClassNameFunctions(&funcs);

                    bool layout_applied = false;
                    EXPECT(dntui::apply_state(mgr, saved_floating, &layout_applied));
                    EXPECT(layout_applied);
                    ImWindow::ImwPlatformWindow* main = mgr.GetMainPlatformWindow();
                    EXPECT(g_created_a == a1 + 1 && g_created_b == b1 + 1 && g_created_c == c1 + 1);
                    EXPECT(mgr.GetWindowList().size() == 3);
                    EXPECT(mgr.GetSecondariesPlatformWindows().size() == 1); // floating Panel B restored
                    const dntui::WindowRect exp = dntui::clamp_window_rect_to_desktop({130, 80, 1200, 800});
                    EXPECT(capture_matches(*main, {}, exp, false, "apply_state normal rect"));
                    EXPECT(pump(mgr, 2));
                    EXPECT(mgr.GetWindowList().size() == 3);
                    EXPECT(mgr.GetSecondariesPlatformWindows().size() == 1);
                    dntui::PersistedState again;
                    EXPECT(dntui::capture_layout(mgr, again));
                    ++g_checks;
                    if (again.layout_json != saved_floating.layout_json) {
                        ++g_failed;
                        std::fprintf(stderr, "FAIL: floating layout differs after apply_state\n--- saved ---\n%s\n--- recaptured ---\n%s\n",
                                     saved_floating.layout_json.c_str(), again.layout_json.c_str());
                    }
                    // apply_state with no layout and no rect is a no-op -> false.
                    dntui::PersistedState empty;
                    layout_applied = true;
                    EXPECT(!dntui::apply_state(mgr, empty, &layout_applied));
                    EXPECT(!layout_applied);
                    // Rect-only state applies the window rect but reports layout_applied = false,
                    // so the caller still creates its default panels.
                    dntui::PersistedState rect_only;
                    rect_only.win_x = 200;
                    rect_only.win_y = 120;
                    rect_only.win_w = 700;
                    rect_only.win_h = 500;
                    layout_applied = true;
                    EXPECT(dntui::apply_state(mgr, rect_only, &layout_applied));
                    EXPECT(!layout_applied);
                    const dntui::WindowRect rexp = dntui::clamp_window_rect_to_desktop({200, 120, 700, 500});
                    EXPECT(capture_matches(*main, {}, rexp, false, "apply_state rect-only"));
                }
            }
        }
    }

    // ---------------- Phase 4: exit requested from OnGui (DntApp::requestExit flow) ----------------
    {
        ImWindow::ImwWindowManagerDX11 mgr(true);
        if (mgr.Init()) {
            mgr.SetMainTitle("DNTool persist_test 4");
            const ImWindow::ImwWindowManager::ClassNameFunctions funcs = make_class_functions();
            mgr.SetClassNameFunctions(&funcs);
            mgr.Dock(new TestPanelA());
            EXPECT(pump(mgr, 1));
            dntui::PersistedState seed;
            seed.win_x = 150;
            seed.win_y = 100;
            seed.win_w = 800;
            seed.win_h = 600;
            EXPECT(dntui::apply_window_rect(*mgr.GetMainPlatformWindow(), seed));
            EXPECT(pump(mgr, 1));

            g_request_exit_once = true;
            EXPECT(mgr.Run(false)); // OnGui calls mgr.Destroy() -> DESTROY action is queued
            EXPECT(mgr.IsExiting());
            // Window + layout still exist between the close request and the next Run(false):
            // this is exactly where the app loop must capture/save.
            dntui::PersistedState exit_st;
            EXPECT(dntui::capture_state(mgr, exit_st));
            EXPECT(!exit_st.layout_json.empty());
            EXPECT(exit_st.win_w > 0 && exit_st.win_h > 0);
            // The next Run(false) processes DESTROY: the manager is gone, nothing can be captured.
            EXPECT(!mgr.Run(false));
            EXPECT(mgr.GetMainPlatformWindow() == nullptr);
            dntui::PersistedState dead = exit_st;
            EXPECT(!dntui::capture_state(mgr, dead));
            EXPECT(dead.layout_json == exit_st.layout_json);
        }
    }
}

} // namespace

#endif // DNTUI_PERSIST_TEST_IMWINDOW

int main() {
    TempDir tmp;
    std::printf("persist_test temp dir: %s\n", to_utf8(tmp.root.wstring()).c_str());

    test_defaults_and_missing_file(tmp);
    test_roundtrip_and_escaping(tmp);
    test_parse_defaults_and_partial();
    test_parse_errors();
    test_file_errors(tmp);
    test_state_path_and_env_override(tmp);
    test_clamp_window_rect();
    test_legacy_files_keys_ignored();
#ifdef DNTUI_PERSIST_TEST_IMWINDOW
    test_imwindow_integration(tmp);
#endif

    std::printf("persist_test: %d checks, %d failed, %d skipped\n", g_checks, g_failed, g_skipped);
    return g_failed == 0 ? 0 : 1;
}
