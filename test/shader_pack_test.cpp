// Standalone tests for the C++20 shader pack reader (src/pak/shader_pack.*), the C++ port of
// ShaderPackReader (SHD0 DnShaders.dat / SHD1 DnShaders2.dat).
//
// Build (from PowerShell):
//   & "J:\clang\bin\clang++.exe" -std=c++20 -O2 -I J:\dntool\src -I J:\dntool\lib\libdeflate ^
//       "J:\dntool\test\shader_pack_test.cpp" "J:\dntool\src\pak\shader_pack.cpp" ^
//       "J:\dntool\src\pak\pak_io.cpp" "J:\dntool\src\pak\aes256.cpp" "J:\dntool\src\pak\ewaf256.cpp" ^
//       "J:\dntool\src\pak\zlib_codec.cpp" "J:\dntool\build-release\lib\libdeflate\libdeflate.a" ^
//       -o "J:\dntool\test\shader_pack_test.exe"
//
// Real-sample tests (skipped with a message when a sample is absent):
//   K:\dnshader\DnShaders.dat                               SHD0, 106,976 B, 9 entries
//   J:\Temp\opencode\dn_fixtures\dnshaders2.dat                                 SHD1, 1,205,051 B, 170 entries / 170 DXBC
//   L:\DragonNest\Resource10.pak:\resource\sharedeffect\dnshaders.dat
//                                                           SHD0, 17,691,380 B, 456 entries
// When the CLI reference outputs exist in J:\Temp\opencode (shd0_ref.txt, shd1_ref.txt,
// shd_pak_ref.txt) the C++ summary is compared line-for-line against them.

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <vector>

#include "pak/pak_core.hpp"
#include "pak/pak_error.hpp"
#include "pak/shader_pack.hpp"

namespace {

int gChecks = 0;
int gFailures = 0;

std::string show(const std::vector<std::uint8_t>& v) {
    std::ostringstream os;
    os << "bytes[" << v.size() << "]{";
    for (std::size_t i = 0; i < std::min<std::size_t>(v.size(), 16); ++i) {
        os << (i != 0 ? " " : "") << std::hex << std::setw(2) << std::setfill('0') << static_cast<int>(v[i]);
    }
    os << "}";
    return os.str();
}

template <typename T>
std::string show(const T& v) {
    std::ostringstream os;
    if constexpr (std::is_same_v<std::decay_t<T>, std::uint8_t> || std::is_same_v<std::decay_t<T>, unsigned char> ||
                  std::is_same_v<std::decay_t<T>, char>) {
        os << static_cast<int>(v);
    } else if constexpr (std::is_enum_v<std::decay_t<T>>) {
        os << static_cast<long long>(v);
    } else {
        os << v;
    }
    return os.str();
}

void checkImpl(bool ok, const char* expr, const char* file, int line) {
    ++gChecks;
    if (!ok) {
        ++gFailures;
        std::cout << "  FAIL " << std::filesystem::path(file).filename().string() << ":" << line << ": " << expr << "\n";
    }
}

template <typename A, typename B>
void checkEqImpl(const A& actual, const B& expected, const char* aExpr, const char* bExpr, const char* file, int line) {
    ++gChecks;
    if (!(actual == expected)) {
        ++gFailures;
        std::cout << "  FAIL " << std::filesystem::path(file).filename().string() << ":" << line << ": " << aExpr
                  << " == " << bExpr << "\n       actual:   [" << show(actual) << "]\n       expected: [" << show(expected)
                  << "]\n";
    }
}

void checkStartsWith(const std::string& actual, const std::string& prefix, const char* expr, const char* prefixExpr,
                     const char* file, int line) {
    ++gChecks;
    if (actual.rfind(prefix, 0) != 0) {
        ++gFailures;
        std::cout << "  FAIL " << std::filesystem::path(file).filename().string() << ":" << line << ": " << expr
                  << " starts with " << prefixExpr << "\n       actual:   [" << actual << "]\n       expected prefix: ["
                  << prefix << "]\n";
    }
}

#define CHECK(cond) checkImpl(static_cast<bool>(cond), #cond, __FILE__, __LINE__)
#define CHECK_EQ(actual, expected) checkEqImpl((actual), (expected), #actual, #expected, __FILE__, __LINE__)
#define CHECK_STARTS_WITH(actual, prefix) checkStartsWith((actual), (prefix), #actual, #prefix, __FILE__, __LINE__)

const std::filesystem::path kWork = pak::utf8ToPath("J:\\Temp\\opencode\\shader_pack_test_out");
const std::filesystem::path kShd0 = pak::utf8ToPath("K:\\dnshader\\DnShaders.dat");
const std::filesystem::path kShd1 = pak::utf8ToPath("J:\\Temp\\opencode\\dn_fixtures\\dnshaders2.dat");
const std::filesystem::path kResource10 = pak::utf8ToPath("L:\\DragonNest\\Resource10.pak");
const std::filesystem::path kRefShd0 = pak::utf8ToPath("J:\\Temp\\opencode\\shd0_ref.txt");
const std::filesystem::path kRefShd1 = pak::utf8ToPath("J:\\Temp\\opencode\\shd1_ref.txt");
const std::filesystem::path kRefPak = pak::utf8ToPath("J:\\Temp\\opencode\\shd_pak_ref.txt");
const std::filesystem::path kRefShd1Extracted = pak::utf8ToPath("J:\\Temp\\opencode\\shader_re\\dnshaders2_extracted");

constexpr std::uint32_t kFxbMagic = 0xFEFF0901u;

// --- Byte builders -------------------------------------------------------------------------------

void appendBytes(std::vector<std::uint8_t>& v, std::string_view s) { v.insert(v.end(), s.begin(), s.end()); }

void appendU16(std::vector<std::uint8_t>& v, std::uint16_t x) {
    v.push_back(static_cast<std::uint8_t>(x & 0xFF));
    v.push_back(static_cast<std::uint8_t>((x >> 8) & 0xFF));
}

void appendU32(std::vector<std::uint8_t>& v, std::uint32_t x) {
    for (int i = 0; i < 4; ++i) {
        v.push_back(static_cast<std::uint8_t>((x >> (8 * i)) & 0xFF));
    }
}

std::vector<std::uint8_t> shd0NameField(std::string_view name, std::uint8_t filler) {
    std::vector<std::uint8_t> f(64, filler);
    const std::size_t n = std::min(name.size(), std::size_t{63});
    std::memcpy(f.data(), name.data(), n);
    f[n] = 0;
    return f;
}

void appendShd1Name(std::vector<std::uint8_t>& d, std::string_view name) {
    std::vector<std::uint8_t> f(68, 0xCC); // garbage after the NUL must be ignored
    const std::size_t n = std::min(name.size(), std::size_t{63});
    std::memcpy(f.data(), name.data(), n);
    f[n] = 0;
    appendBytes(d, std::string_view(reinterpret_cast<const char*>(f.data()), f.size()));
}

void addShd0Entry(std::vector<std::uint8_t>& d, std::string_view name, std::int32_t quality,
                  const std::vector<std::uint8_t>& payload) {
    const auto field = shd0NameField(name, 0xAA);
    appendBytes(d, std::string_view(reinterpret_cast<const char*>(field.data()), field.size()));
    appendU32(d, static_cast<std::uint32_t>(quality));
    appendU32(d, static_cast<std::uint32_t>(payload.size()));
    appendBytes(d, std::string_view(reinterpret_cast<const char*>(payload.data()), payload.size()));
}

void addShd1Entry(std::vector<std::uint8_t>& d, std::string_view name, const std::vector<std::uint8_t>& blob,
                  std::uint32_t trailer) {
    appendShd1Name(d, name);
    appendU32(d, static_cast<std::uint32_t>(blob.size() + 4));
    appendBytes(d, std::string_view(reinterpret_cast<const char*>(blob.data()), blob.size()));
    appendU32(d, trailer);
}

std::vector<std::uint8_t> buildSyntheticShd0() {
    std::vector<std::uint8_t> d;
    appendBytes(d, "SHD0");
    appendU32(d, 2);
    // Entry 0: NUL-terminated name followed by 0xAA garbage (real packs carry stale stack bytes there).
    addShd0Entry(d, "BakeDepth.fx", 0, {0x01, 0x09, 0xFF, 0xFE, 0x11, 0x22, 0x33, 0x44});
    // Entry 1: leading/trailing spaces (trimmed) and path separators (sanitized when extracting).
    addShd0Entry(d, "  Sub/Dir\\Thing.fx  ", 2, {0x01, 0x09, 0xFF, 0xFE});
    return d;
}

std::vector<std::uint8_t> buildWrapperA(std::vector<std::uint8_t>& dxbcOut) {
    std::vector<std::uint8_t> blob;
    appendBytes(blob, std::string_view("VSH\t", 4));
    appendU32(blob, 0x12345678u);
    appendU32(blob, 0u);
    appendU16(blob, 2);
    auto addParam = [&](std::string_view nm, std::uint16_t type, std::uint16_t offset, std::uint16_t regs,
                        std::uint16_t pad) {
        blob.push_back(static_cast<std::uint8_t>(nm.size()));
        appendBytes(blob, nm);
        appendU16(blob, type);
        appendU16(blob, offset);
        appendU16(blob, regs);
        appendU16(blob, pad);
    };
    addParam("u_alphaRef4", 0x0002, 0, 1, 0);
    addParam("g_DiffuseTex", 0x0003, 16, 2, 0xABCD);
    dxbcOut = {'D', 'X', 'B', 'C', 0xDE, 0xAD, 0xBE, 0xEF};
    appendU32(blob, static_cast<std::uint32_t>(dxbcOut.size()));
    appendBytes(blob, std::string_view(reinterpret_cast<const char*>(dxbcOut.data()), dxbcOut.size()));
    appendBytes(blob, std::string_view("\x00\x02\x01\x00", 4)); // VS vertex-input descriptor (trailing bytes)
    return blob;
}

std::vector<std::uint8_t> buildSyntheticShd1() {
    std::vector<std::uint8_t> d;
    appendBytes(d, "SHD1");
    appendU32(d, 6);

    std::vector<std::uint8_t> dxbcA;
    const std::vector<std::uint8_t> blobA = buildWrapperA(dxbcA);
    addShd1Entry(d, "vs_test.bin", blobA, (32u << 16) | 0x10u);

    // Short blob (< 14 bytes): no wrapper header at all.
    addShd1Entry(d, "short_blob.bin", {'A', 'B', 'C', 'D'}, 0u);

    // Wrapper header declaring 65535 params but no parameter data.
    std::vector<std::uint8_t> blobC;
    appendBytes(blobC, std::string_view("FSH\t", 4));
    appendU32(blobC, 0xCAFEBABEu);
    appendU32(blobC, 7u);
    appendU16(blobC, 0xFFFFu);
    addShd1Entry(d, "huge_param_count.bin", blobC, 0u);

    // name_len larger than the remaining blob -> stop safely.
    std::vector<std::uint8_t> blobD;
    appendBytes(blobD, std::string_view("VSH\t", 4));
    appendU32(blobD, 0u);
    appendU32(blobD, 0u);
    appendU16(blobD, 1);
    blobD.push_back(0xFF);
    blobD.push_back(0x41);
    blobD.push_back(0x42);
    addShd1Entry(d, "bad_name_len.bin", blobD, 0u);

    // dxbc_size = INT32_MAX -> dxbc absent.
    std::vector<std::uint8_t> blobE;
    appendBytes(blobE, std::string_view("CSH\t", 4));
    appendU32(blobE, 0u);
    appendU32(blobE, 0u);
    appendU16(blobE, 0);
    appendU32(blobE, 0x7FFFFFFFu);
    addShd1Entry(d, "huge_dxbc.bin", blobE, 0u);

    // dxbc_size = -1 -> dxbc absent (reference: dxbcSize > 0 check).
    std::vector<std::uint8_t> blobF;
    appendBytes(blobF, std::string_view("FSH\t", 4));
    appendU32(blobF, 0u);
    appendU32(blobF, 0u);
    appendU16(blobF, 0u);
    appendU32(blobF, 0xFFFFFFFFu);
    addShd1Entry(d, "negative_dxbc.bin", blobF, 0x00000005u);
    return d;
}

// reference-compatible expected entry line (used for synthetic packs; real packs are compared against
// actual CLI output instead).
std::string expectedLine(std::size_t idx, const std::string& name, std::uint32_t size, const std::string& extra) {
    std::ostringstream os;
    os << "  " << std::right << std::setw(3) << idx << " " << std::left << std::setw(40) << name << " size=" << std::left
       << std::setw(7) << size << extra;
    return os.str();
}

std::string stripCr(std::string s) {
    s.erase(std::remove(s.begin(), s.end(), '\r'), s.end());
    return s;
}

std::string readTextIfExists(const std::filesystem::path& p) {
    std::error_code ec;
    if (!std::filesystem::exists(p, ec)) {
        return {};
    }
    const auto bytes = pak::readFileBytes(p);
    return stripCr(std::string(bytes.begin(), bytes.end()));
}

void compareWithReference(const std::filesystem::path& refPath, const std::string& ourOutput, const char* label) {
    std::error_code ec;
    if (!std::filesystem::exists(refPath, ec)) {
        std::cout << "  (skip reference diff for " << label << ": " << pak::pathToUtf8(refPath) << " missing)\n";
        return;
    }
    const std::string ref = readTextIfExists(refPath);
    const bool same = ref == stripCr(ourOutput);
    CHECK(same);
    if (!same) {
        std::istringstream ra(ref), rb(stripCr(ourOutput));
        std::string la, lb;
        std::size_t lineNo = 0;
        while (std::getline(ra, la) && std::getline(rb, lb)) {
            ++lineNo;
            if (la != lb) {
                std::cout << "  first diff at line " << lineNo << "\n    ref: [" << la << "]\n    c++ : [" << lb << "]\n";
                return;
            }
        }
        std::cout << "  outputs differ in length (ref=" << ref.size() << " c++=" << ourOutput.size() << ")\n";
    }
}

// --- Synthetic SHD0 ------------------------------------------------------------------------------

void testSyntheticShd0() {
    std::cout << "[synthetic SHD0]\n";
    const auto data = buildSyntheticShd0();

    pak::ShaderPack pack;
    std::string error = "sentinel";
    CHECK(pak::parseShaderPack(data, pack, &error));
    CHECK(error.empty());
    CHECK(pack.format == pak::ShaderFormat::SHD0);
    CHECK_EQ(pack.magic, std::string("SHD0"));
    CHECK_EQ(pack.count, 2u);
    CHECK_EQ(pack.entries.size(), std::size_t{2});
    CHECK_EQ(pack.totalBytes, data.size());
    CHECK_EQ(pack.consumed, data.size());
    CHECK(pack.exactEof());
    CHECK_EQ(pack.trailingBytes(), std::size_t{0});
    CHECK_EQ(pack.dxbcCount(), std::size_t{0});

    const pak::ShaderEntry& e0 = pack.entries[0];
    CHECK_EQ(e0.name, std::string("BakeDepth.fx"));
    CHECK_EQ(e0.quality, 0);
    CHECK_EQ(e0.size, 8u);
    CHECK_EQ(e0.payload.size(), std::size_t{8});
    const std::vector<std::uint8_t> p0 = {0x01, 0x09, 0xFF, 0xFE, 0x11, 0x22, 0x33, 0x44};
    CHECK(e0.payload == p0);
    CHECK_EQ(e0.payloadMagic(), kFxbMagic);
    CHECK(e0.payloadIsFxb());
    CHECK(!e0.payloadIsDxbc());
    CHECK(!pak::isDxbcMagic(e0.payload));
    CHECK_EQ(e0.trailer, 0u);
    CHECK(e0.stage.empty());
    CHECK(e0.params.empty());
    CHECK(e0.dxbc.empty());
    CHECK(!e0.hasDxbc());

    const pak::ShaderEntry& e1 = pack.entries[1];
    CHECK_EQ(e1.name, std::string("Sub/Dir\\Thing.fx"));
    CHECK_EQ(e1.quality, 2);
    CHECK_EQ(e1.size, 4u);
    CHECK_EQ(e1.payload.size(), std::size_t{4});
    CHECK_EQ(e1.payloadMagic(), kFxbMagic);
    CHECK(e1.payloadIsFxb());

    // reference-compatible summary text.
    const std::string summary = pak::formatShaderPackSummary(pack, "synthetic0.dat");
    const std::string expected = "synthetic0.dat: magic=SHD0 count=2 bytes=" + std::to_string(data.size()) +
                                 " consumed=" + std::to_string(data.size()) + " (exact EOF)\n" +
                                 expectedLine(0, "BakeDepth.fx", 8, " quality=0 fxb=0xFEFF0901") + "\n" +
                                 expectedLine(1, "Sub/Dir\\Thing.fx", 4, " quality=2 fxb=0xFEFF0901") + "\n";
    CHECK_EQ(summary, expected);
    CHECK_EQ(pak::formatShaderEntryLine(pack, 0),
             expectedLine(0, "BakeDepth.fx", 8, " quality=0 fxb=0xFEFF0901"));
    // Hard-coded line copied from the reference's output layout for the same entry.
    CHECK_EQ(pak::formatShaderEntryLine(pack, 0),
             std::string("    0 BakeDepth.fx                             size=8       quality=0 fxb=0xFEFF0901"));

    // Trailing bytes after the last entry: parsed OK, consumed < total.
    auto withTrailing = data;
    appendBytes(withTrailing, "xyz");
    pak::ShaderPack trailing;
    CHECK(pak::parseShaderPack(withTrailing, trailing, &error));
    CHECK_EQ(trailing.consumed, data.size());
    CHECK_EQ(trailing.totalBytes, withTrailing.size());
    CHECK(!trailing.exactEof());
    CHECK_EQ(trailing.trailingBytes(), std::size_t{3});
    CHECK_EQ(pak::formatShaderPackSummary(trailing, "t.dat").substr(0, pak::formatShaderPackSummary(trailing, "t.dat").find('\n')),
             std::string("t.dat: magic=SHD0 count=2 bytes=" + std::to_string(withTrailing.size()) + " consumed=" +
                         std::to_string(data.size()) + " (trailing 3 bytes)"));

    // Extraction and the CLI helper (file + outDir).
    const auto datPath = kWork / "synthetic0.dat";
    pak::writeFileBytes(datPath, data.data(), data.size());
    const std::string datArg = pak::pathToUtf8(datPath);
    const auto outDir = kWork / "shd0_extract";
    const std::string outDirArg = pak::pathToUtf8(outDir);

    std::ostringstream out, err;
    CHECK_EQ(pak::runShadersCli({"shaders", datArg}, out, err), 0);
    CHECK(err.str().empty());
    // Output filename is the file name only (not the full path).
    CHECK_EQ(out.str(), "synthetic0.dat: magic=SHD0 count=2 bytes=" + std::to_string(data.size()) + " consumed=" +
                            std::to_string(data.size()) + " (exact EOF)\n" +
                            expectedLine(0, "BakeDepth.fx", 8, " quality=0 fxb=0xFEFF0901") + "\n" +
                            expectedLine(1, "Sub/Dir\\Thing.fx", 4, " quality=2 fxb=0xFEFF0901") + "\n");

    // Without the leading "shaders" token the first arg is treated as the file.
    std::ostringstream out2, err2;
    CHECK_EQ(pak::runShadersCli({datArg}, out2, err2), 0);
    CHECK_EQ(out2.str(), out.str());

    // Extraction via CLI.
    std::ostringstream out3, err3;
    CHECK_EQ(pak::runShadersCli({"shaders", datArg, outDirArg}, out3, err3), 0);
    CHECK(err3.str().empty());
    CHECK_STARTS_WITH(out3.str(), out.str());
    CHECK_EQ(out3.str().substr(out.str().size()), "Extracted 2 entries to " + outDirArg + "\n");
    std::error_code ec;
    CHECK(std::filesystem::exists(outDir / "000_BakeDepth.fx.fxb", ec));
    CHECK(std::filesystem::exists(outDir / "001_Sub_Dir_Thing.fx.fxb", ec));
    CHECK(!std::filesystem::exists(outDir / "001_Sub/Dir", ec));
    CHECK_EQ(pak::readFileBytes(outDir / "000_BakeDepth.fx.fxb"), p0);
    CHECK_EQ(std::filesystem::file_size(outDir / "001_Sub_Dir_Thing.fx.fxb", ec), std::uintmax_t{4});
    CHECK_EQ(static_cast<int>(std::filesystem::file_size(outDir / "001_Sub_Dir_Thing.fx.fxb", ec)), 4);

    // Extraction API stats.
    const auto outDir2 = kWork / "shd0_extract_api";
    const pak::ShaderExtractStats stats = pak::extractShaderPack(pack, outDir2);
    CHECK_EQ(stats.payloads, std::size_t{2});
    CHECK_EQ(stats.dxbc, std::size_t{0});
    CHECK_EQ(stats.bytes, std::uint64_t{12});
    CHECK(std::filesystem::exists(outDir2 / "000_BakeDepth.fx.fxb", ec));
    CHECK(std::filesystem::exists(outDir2 / "001_Sub_Dir_Thing.fx.fxb", ec));

    // Payload shorter than 4 bytes: magic helpers must not read out of bounds.
    std::vector<std::uint8_t> tiny;
    appendBytes(tiny, "SHD0");
    appendU32(tiny, 1);
    addShd0Entry(tiny, "tiny.fx", 0, {0x01, 0x09});
    pak::ShaderPack tinyPack;
    CHECK(pak::parseShaderPack(tiny, tinyPack, &error));
    CHECK_EQ(tinyPack.entries.size(), std::size_t{1});
    CHECK_EQ(tinyPack.entries[0].payloadMagic(), 0u);
    CHECK(!tinyPack.entries[0].payloadIsFxb());
    CHECK_EQ(pak::formatShaderEntryLine(tinyPack, 0),
             expectedLine(0, "tiny.fx", 2, " quality=0 fxb=0x00000000"));

    // Empty pack (count 0) is valid and exact-EOF.
    std::vector<std::uint8_t> empty;
    appendBytes(empty, "SHD0");
    appendU32(empty, 0);
    pak::ShaderPack emptyPack;
    CHECK(pak::parseShaderPack(empty, emptyPack, &error));
    CHECK_EQ(emptyPack.count, 0u);
    CHECK(emptyPack.entries.empty());
    CHECK(emptyPack.exactEof());
    CHECK_EQ(pak::formatShaderPackSummary(emptyPack, "empty.dat"),
             std::string("empty.dat: magic=SHD0 count=0 bytes=8 consumed=8 (exact EOF)\n"));

    // Helper predicates.
    CHECK(pak::isDxbcMagic(std::vector<std::uint8_t>{'D', 'X', 'B', 'C'}));
    CHECK(!pak::isDxbcMagic(std::vector<std::uint8_t>{'D', 'X', 'B'}));
    CHECK(!pak::isDxbcMagic(std::vector<std::uint8_t>{'D', 'X', 'B', 'X'}));
    CHECK(pak::isFxbMagic(std::vector<std::uint8_t>{0x01, 0x09, 0xFF, 0xFE}));
    CHECK(!pak::isFxbMagic(std::vector<std::uint8_t>{0x01, 0x09, 0xFF}));
    CHECK(!pak::isFxbMagic(std::vector<std::uint8_t>{'D', 'X', 'B', 'C'}));
    CHECK_EQ(pak::shaderFormatName(pak::ShaderFormat::SHD0), std::string_view("SHD0"));
    CHECK_EQ(pak::shaderFormatName(pak::ShaderFormat::SHD1), std::string_view("SHD1"));
    CHECK_EQ(pak::shaderFormatName(pak::ShaderFormat::Unknown), std::string_view("UNKNOWN"));
    CHECK_EQ(pak::shaderSafeFileName(" resource\\a/b.fx "), std::string("resource_a_b.fx"));
    CHECK_EQ(pak::shaderSafeFileName("plain.fx"), std::string("plain.fx"));
}

// --- Synthetic SHD1 ------------------------------------------------------------------------------

void testSyntheticShd1() {
    std::cout << "[synthetic SHD1]\n";
    const auto data = buildSyntheticShd1();

    pak::ShaderPack pack;
    std::string error = "sentinel";
    CHECK(pak::parseShaderPack(data, pack, &error));
    CHECK(error.empty());
    CHECK(pack.format == pak::ShaderFormat::SHD1);
    CHECK_EQ(pack.magic, std::string("SHD1"));
    CHECK_EQ(pack.count, 6u);
    CHECK_EQ(pack.entries.size(), std::size_t{6});
    CHECK_EQ(pack.consumed, data.size());
    CHECK(pack.exactEof());
    CHECK_EQ(pack.dxbcCount(), std::size_t{1});
    CHECK_EQ(pack.stageCount("VSH"), std::size_t{2});
    CHECK_EQ(pack.stageCount("FSH"), std::size_t{2});
    CHECK_EQ(pack.stageCount("CSH"), std::size_t{1});
    CHECK_EQ(pack.stageCount(""), std::size_t{1});
    CHECK_EQ(pack.paramCount(), std::size_t{2});

    const pak::ShaderEntry& a = pack.entries[0];
    CHECK_EQ(a.name, std::string("vs_test.bin"));
    CHECK_EQ(a.quality, 0);
    CHECK_EQ(a.size, 75u); // blob (71) + trailer (4)
    CHECK_EQ(a.payload.size(), std::size_t{71});
    CHECK_EQ(a.trailer, (32u << 16) | 0x10u);
    CHECK_EQ(a.cbufferBytes(), 32u);
    CHECK_EQ(a.lowFlags(), 0x10u);
    CHECK_EQ(a.stage, std::string("VSH"));
    CHECK_EQ(a.wrapperHash, 0x12345678u);
    CHECK_EQ(a.wrapperReserved, 0u);
    CHECK_EQ(a.declaredParamCount, 2u);
    CHECK_EQ(a.params.size(), std::size_t{2});
    CHECK_EQ(a.params[0].name, std::string("u_alphaRef4"));
    CHECK_EQ(a.params[0].type, 0x0002u);
    CHECK_EQ(a.params[0].byteOffset, 0u);
    CHECK_EQ(a.params[0].registerCount, 1u);
    CHECK_EQ(a.params[0].pad, 0u);
    CHECK_EQ(a.params[1].name, std::string("g_DiffuseTex"));
    CHECK_EQ(a.params[1].type, 0x0003u);
    CHECK_EQ(a.params[1].byteOffset, 16u);
    CHECK_EQ(a.params[1].registerCount, 2u);
    CHECK_EQ(a.params[1].pad, 0xABCDu);
    const std::vector<std::uint8_t> dxbcA = {'D', 'X', 'B', 'C', 0xDE, 0xAD, 0xBE, 0xEF};
    CHECK(a.hasDxbc());
    CHECK_EQ(a.dxbc.size(), std::size_t{8});
    CHECK(a.dxbc == dxbcA);
    CHECK(pak::isDxbcMagic(a.dxbc));
    CHECK(!a.payloadIsDxbc()); // payload starts with the "VSH\t" wrapper, not DXBC
    // Wrapper layout: 14 header + 20 param1 + 21 param2 + 4 dxbc_size = 59 -> DXBC at offset 59,
    // followed by the 4-byte VS descriptor.
    CHECK_EQ(a.payload[55], 8); // dxbc_size (LE) sits at offset 55..58
    CHECK(pak::isDxbcMagic(std::span<const std::uint8_t>(a.payload).subspan(59)));
    CHECK_EQ(a.payload[0], 'V');
    CHECK_EQ(a.payload[3], 0x09);
    // Trailing VS descriptor bytes are kept inside payload but excluded from dxbc.
    CHECK_EQ(a.payload[a.payload.size() - 1], 0x00);
    CHECK_EQ(a.payload[a.payload.size() - 4], 0x00);

    const pak::ShaderEntry& b = pack.entries[1];
    CHECK_EQ(b.name, std::string("short_blob.bin"));
    CHECK_EQ(b.size, 8u);
    CHECK_EQ(b.payload.size(), std::size_t{4});
    CHECK(b.stage.empty());
    CHECK(b.params.empty());
    CHECK(!b.hasDxbc());
    CHECK_EQ(b.declaredParamCount, 0u);
    CHECK_EQ(b.trailer, 0u);

    const pak::ShaderEntry& c = pack.entries[2];
    CHECK_EQ(c.name, std::string("huge_param_count.bin"));
    CHECK_EQ(c.stage, std::string("FSH"));
    CHECK_EQ(c.wrapperHash, 0xCAFEBABEu);
    CHECK_EQ(c.wrapperReserved, 7u);
    CHECK_EQ(c.declaredParamCount, 0xFFFFu);
    CHECK(c.params.empty());
    CHECK(!c.hasDxbc());

    const pak::ShaderEntry& d = pack.entries[3];
    CHECK_EQ(d.stage, std::string("VSH"));
    CHECK_EQ(d.declaredParamCount, 1u);
    CHECK(d.params.empty());
    CHECK(!d.hasDxbc());
    CHECK_EQ(d.payload.size(), std::size_t{17});

    const pak::ShaderEntry& e = pack.entries[4];
    CHECK_EQ(e.stage, std::string("CSH"));
    CHECK(!e.hasDxbc());
    CHECK_EQ(e.payload.size(), std::size_t{18});

    const pak::ShaderEntry& f = pack.entries[5];
    CHECK_EQ(f.stage, std::string("FSH"));
    CHECK(!f.hasDxbc());
    CHECK_EQ(f.trailer, 5u);
    CHECK_EQ(f.cbufferBytes(), 0u);
    CHECK_EQ(f.lowFlags(), 5u);

    // Summary text.
    const std::string summary = pak::formatShaderPackSummary(pack, "synthetic1.dat");
    const std::string expected =
        "synthetic1.dat: magic=SHD1 count=6 bytes=" + std::to_string(data.size()) + " consumed=" +
        std::to_string(data.size()) + " (exact EOF)\n" +
        expectedLine(0, "vs_test.bin", 75, " stage=VSH params=2 dxbc=8 cb=32 flags=0x10") + "\n" +
        expectedLine(1, "short_blob.bin", 8, " stage= params=0 dxbc=0 cb=0 flags=0x0") + "\n" +
        expectedLine(2, "huge_param_count.bin", 18, " stage=FSH params=0 dxbc=0 cb=0 flags=0x0") + "\n" +
        expectedLine(3, "bad_name_len.bin", 21, " stage=VSH params=0 dxbc=0 cb=0 flags=0x0") + "\n" +
        expectedLine(4, "huge_dxbc.bin", 22, " stage=CSH params=0 dxbc=0 cb=0 flags=0x0") + "\n" +
        expectedLine(5, "negative_dxbc.bin", 22, " stage=FSH params=0 dxbc=0 cb=0 flags=0x5") + "\n";
    CHECK_EQ(summary, expected);
    CHECK_EQ(pak::formatShaderEntryLine(pack, 0),
             std::string("    0 vs_test.bin                              size=75      stage=VSH params=2 dxbc=8 cb=32 flags=0x10"));

    // Extraction: .bin for every payload, .dxbc only when dxbc is present.
    const auto outDir = kWork / "shd1_extract";
    const pak::ShaderExtractStats stats = pak::extractShaderPack(pack, outDir);
    CHECK_EQ(stats.payloads, std::size_t{6});
    CHECK_EQ(stats.dxbc, std::size_t{1});
    CHECK_EQ(stats.bytes, std::uint64_t{71 + 8 + 4 + 14 + 17 + 18 + 18});
    std::error_code ec;
    // Output naming: "<%03d>_<entry name><ext>" (entry names already end in ".bin", so the payload
    // file is "000_vs_test.bin.bin"; the DXBC file is "000_vs_test.bin.dxbc").
    CHECK(std::filesystem::exists(outDir / "000_vs_test.bin.bin", ec));
    CHECK(std::filesystem::exists(outDir / "000_vs_test.bin.dxbc", ec));
    CHECK_EQ(pak::readFileBytes(outDir / "000_vs_test.bin.dxbc"), dxbcA);
    CHECK_EQ(pak::readFileBytes(outDir / "000_vs_test.bin.bin"), a.payload);
    CHECK(std::filesystem::exists(outDir / "001_short_blob.bin.bin", ec));
    CHECK(!std::filesystem::exists(outDir / "001_short_blob.bin.dxbc", ec));
    for (std::size_t i = 0; i < pack.entries.size(); ++i) {
        const auto expectedFile = outDir / (std::string(i < 10 ? "00" : "0") + std::to_string(i) + "_" +
                                            pak::shaderSafeFileName(pack.entries[i].name) + ".bin");
        CHECK(std::filesystem::exists(expectedFile, ec));
    }

    // Empty SHD1 pack.
    std::vector<std::uint8_t> empty;
    appendBytes(empty, "SHD1");
    appendU32(empty, 0);
    pak::ShaderPack emptyPack;
    CHECK(pak::parseShaderPack(empty, emptyPack, &error));
    CHECK(emptyPack.exactEof());
    CHECK_EQ(emptyPack.format, pak::ShaderFormat::SHD1);

    // CLI extraction of this pack from disk.
    const auto datPath = kWork / "synthetic1.dat";
    pak::writeFileBytes(datPath, data.data(), data.size());
    const auto cliDir = kWork / "shd1_cli_extract";
    std::ostringstream out, err;
    CHECK_EQ(pak::runShadersCli({"SHADERS", pak::pathToUtf8(datPath), pak::pathToUtf8(cliDir)}, out, err), 0);
    CHECK(err.str().empty());
    CHECK_STARTS_WITH(out.str(), summary);
    CHECK_EQ(out.str().substr(summary.size()),
             "Extracted 6 entries to " + pak::pathToUtf8(cliDir) + "\n");
    CHECK(std::filesystem::exists(cliDir / "000_vs_test.bin.dxbc", ec));
}

// --- Malformed input -----------------------------------------------------------------------------

void expectParseFailure(const std::vector<std::uint8_t>& data, const std::string& expectedError, int line) {
    pak::ShaderPack pack;
    pack.format = pak::ShaderFormat::SHD1; // prefill: parser must reset `out` on failure
    pack.magic = "junk";
    pack.consumed = 12345;
    pack.entries.resize(3);
    std::string error = "sentinel";
    const bool ok = pak::parseShaderPack(data, pack, &error);
    ++gChecks;
    if (ok) {
        ++gFailures;
        std::cout << "  FAIL line " << line << ": expected parse failure [" << expectedError << "] but parse succeeded\n";
        return;
    }
    ++gChecks;
    if (error != expectedError) {
        ++gFailures;
        std::cout << "  FAIL line " << line << ": error mismatch\n       actual:   [" << error << "]\n       expected: ["
                  << expectedError << "]\n";
    }
    ++gChecks;
    if (pack.format != pak::ShaderFormat::Unknown || pack.count != 0 || pack.consumed != 0 || !pack.entries.empty() ||
        !pack.magic.empty() || pack.totalBytes != 0) {
        ++gFailures;
        std::cout << "  FAIL line " << line << ": `out` was not cleared on failure\n";
    }
}

#define EXPECT_FAIL(bytes, msg) expectParseFailure((bytes), (msg), __LINE__)

std::vector<std::uint8_t> bytesOf(std::string_view s) { return std::vector<std::uint8_t>(s.begin(), s.end()); }

std::vector<std::uint8_t> shd1WithBlobSize(std::uint32_t blobSize, std::size_t extraBytesAfterSize) {
    std::vector<std::uint8_t> d;
    appendBytes(d, "SHD1");
    appendU32(d, 1);
    appendShd1Name(d, "x.bin");
    appendU32(d, blobSize);
    for (std::size_t i = 0; i < extraBytesAfterSize; ++i) {
        d.push_back(0x55);
    }
    return d;
}

void testMalformed() {
    std::cout << "[malformed / truncated input]\n";

    EXPECT_FAIL(std::vector<std::uint8_t>{}, "Shader pack too short");
    EXPECT_FAIL(bytesOf("SHD0"), "Shader pack too short");
    EXPECT_FAIL(bytesOf("SHD0\x01\x02\x03"), "Shader pack too short");
    EXPECT_FAIL(bytesOf("SHD1\0\0\0"), "Shader pack too short");

    {
        auto d = bytesOf("SHD0");
        appendU32(d, 100001);
        EXPECT_FAIL(d, "Invalid shader count: 100001");
    }
    {
        auto d = bytesOf("SHD0");
        appendU32(d, 0x80000000u);
        EXPECT_FAIL(d, "Invalid shader count: -2147483648");
    }
    {
        auto d = bytesOf("SHD0");
        appendU32(d, 0xFFFFFFFFu);
        EXPECT_FAIL(d, "Invalid shader count: -1");
    }
    {
        auto d = bytesOf("SHD1");
        appendU32(d, 100001);
        EXPECT_FAIL(d, "Invalid shader count: 100001");
    }
    {
        auto d = bytesOf("SHDX");
        appendU32(d, 0);
        EXPECT_FAIL(d, "Unknown shader pack magic: SHDX");
    }
    {
        std::vector<std::uint8_t> d(4, 0);
        appendU32(d, 0);
        EXPECT_FAIL(d, std::string("Unknown shader pack magic: ") + std::string(4, '\0'));
    }
    {
        auto d = bytesOf("SHD1");
        appendU32(d, 200000);
        EXPECT_FAIL(d, "Invalid shader count: 200000");
    }

    // SHD0 truncations.
    {
        auto d = bytesOf("SHD0");
        appendU32(d, 1);
        d.insert(d.end(), 63, 'A');
        EXPECT_FAIL(d, "Truncated shader entry at 8 (need 64)");
    }
    {
        auto d = bytesOf("SHD0");
        appendU32(d, 1);
        const auto field = shd0NameField("a.fx", 0);
        d.insert(d.end(), field.begin(), field.end());
        d.insert(d.end(), 4, 0); // quality only, size missing
        EXPECT_FAIL(d, "Truncated shader entry at 72 (need 8)");
    }
    {
        auto d = bytesOf("SHD0");
        appendU32(d, 1);
        const auto field = shd0NameField("a.fx", 0);
        d.insert(d.end(), field.begin(), field.end());
        appendU32(d, 0);
        appendU32(d, 10);
        d.insert(d.end(), 5, 0x77);
        EXPECT_FAIL(d, "Truncated shader entry at 80 (need 10)");
    }
    {
        auto d = bytesOf("SHD0");
        appendU32(d, 1);
        const auto field = shd0NameField("a.fx", 0);
        d.insert(d.end(), field.begin(), field.end());
        appendU32(d, 0);
        appendU32(d, 0xFFFFFFFBu); // size = -5
        EXPECT_FAIL(d, "Truncated shader entry at 80 (need -5)");
    }
    {
        auto d = bytesOf("SHD0");
        appendU32(d, 1);
        const auto field = shd0NameField("a.fx", 0);
        d.insert(d.end(), field.begin(), field.end());
        appendU32(d, 0);
        appendU32(d, 0x7FFFFFFFu);
        d.insert(d.end(), 16, 0);
        EXPECT_FAIL(d, "Truncated shader entry at 80 (need 2147483647)");
    }
    {
        // count = 2 but only one complete entry present.
        auto d = bytesOf("SHD0");
        appendU32(d, 2);
        addShd0Entry(d, "a.fx", 0, {0x01, 0x09, 0xFF, 0xFE});
        const std::string expected = "Truncated shader entry at " + std::to_string(d.size()) + " (need 64)";
        EXPECT_FAIL(d, expected);
    }

    // SHD1 truncations.
    {
        auto d = bytesOf("SHD1");
        appendU32(d, 1);
        d.insert(d.end(), 67, 'A');
        EXPECT_FAIL(d, "Truncated shader entry at 8 (need 68)");
    }
    {
        auto d = bytesOf("SHD1");
        appendU32(d, 1);
        appendShd1Name(d, "x.bin");
        d.push_back(0);
        d.push_back(0);
        EXPECT_FAIL(d, "Truncated shader entry at 76 (need 4)");
    }
    EXPECT_FAIL(shd1WithBlobSize(3, 0), "Invalid blob_size 3 at entry 0");
    EXPECT_FAIL(shd1WithBlobSize(0, 0), "Invalid blob_size 0 at entry 0");
    EXPECT_FAIL(shd1WithBlobSize(0xFFFFFFFFu, 0), "Invalid blob_size -1 at entry 0");
    EXPECT_FAIL(shd1WithBlobSize(0xFFFFFFFCu, 0), "Invalid blob_size -4 at entry 0");
    // Blob size + trailer claimed but one byte short (4 blob + 4 trailer = 8 needed, 7 supplied).
    EXPECT_FAIL(shd1WithBlobSize(8, 7), "Truncated shader entry at 80 (need 8)");
    // Blob complete (4 bytes) but trailer missing.
    EXPECT_FAIL(shd1WithBlobSize(8, 4 + 3), "Truncated shader entry at 80 (need 8)");
    EXPECT_FAIL(shd1WithBlobSize(0x7FFFFFFFu, 64), "Truncated shader entry at 80 (need 2147483647)");
    {
        // Two entries declared, only one present.
        auto d = bytesOf("SHD1");
        appendU32(d, 2);
        addShd1Entry(d, "a.bin", {'A', 'B', 'C', 'D'}, 0);
        const std::string expected = "Truncated shader entry at " + std::to_string(d.size()) + " (need 68)";
        EXPECT_FAIL(d, expected);
    }
    {
        // Valid first entry followed by a blob with a <4 blob_size.
        auto d = bytesOf("SHD1");
        appendU32(d, 2);
        addShd1Entry(d, "a.bin", {'A', 'B', 'C', 'D'}, 0);
        appendShd1Name(d, "b.bin");
        appendU32(d, 1);
        EXPECT_FAIL(d, "Invalid blob_size 1 at entry 1");
    }

    // parseShaderPackFile error handling and CLI errors.
    {
        pak::ShaderPack pack;
        std::string error;
        bool threw = false;
        try {
            pak::parseShaderPackFile(kWork / "does_not_exist.dat", pack, &error);
        } catch (const pak::PakError&) {
            threw = true;
        }
        CHECK(threw);
    }
    {
        std::ostringstream out, err;
        CHECK_EQ(pak::runShadersCli({}, out, err), 0);
        CHECK_EQ(out.str(), std::string("Usage: ShaderPackReader <DnShaders.dat|DnShaders2.dat> [outDir]\n"));
        CHECK(err.str().empty());
    }
    {
        std::ostringstream out, err;
        CHECK_EQ(pak::runShadersCli({"shaders"}, out, err), 0);
        CHECK_EQ(out.str(), std::string("Usage: ShaderPackReader <DnShaders.dat|DnShaders2.dat> [outDir]\n"));
        CHECK(err.str().empty());
    }
    {
        std::ostringstream out, err;
        const std::string missing = pak::pathToUtf8(kWork / "missing.dat");
        CHECK_EQ(pak::runShadersCli({"shaders", missing}, out, err), 1);
        CHECK(out.str().empty());
        CHECK_STARTS_WITH(err.str(), "Error reading shader pack: ");
        CHECK(err.str().find("missing.dat") != std::string::npos);
    }
    {
        const auto badPath = kWork / "malformed1.dat";
        const auto bad = shd1WithBlobSize(3, 0);
        pak::writeFileBytes(badPath, bad.data(), bad.size());
        std::ostringstream out, err;
        CHECK_EQ(pak::runShadersCli({"shaders", pak::pathToUtf8(badPath)}, out, err), 1);
        CHECK(out.str().empty());
        CHECK_EQ(err.str(), std::string("Error reading shader pack: Invalid blob_size 3 at entry 0\n"));
    }
}

// --- Real samples---------------------------------------------------------------------------------

void testRealShd0File() {
    std::error_code ec;
    if (!std::filesystem::exists(kShd0, ec)) {
        std::cout << "[K:\\dnshader\\DnShaders.dat] SKIPPED (file not present)\n";
        return;
    }
    std::cout << "[K:\\dnshader\\DnShaders.dat]\n";
    const auto data = pak::readFileBytes(kShd0);
    CHECK_EQ(data.size(), std::size_t{106976});

    pak::ShaderPack pack;
    std::string error;
    CHECK(pak::parseShaderPack(data, pack, &error));
    CHECK(error.empty());
    CHECK(pack.format == pak::ShaderFormat::SHD0);
    CHECK_EQ(pack.magic, std::string("SHD0"));
    CHECK_EQ(pack.count, 9u);
    CHECK_EQ(pack.entries.size(), std::size_t{9});
    CHECK_EQ(pack.totalBytes, std::size_t{106976});
    CHECK_EQ(pack.consumed, std::size_t{106976});
    CHECK(pack.exactEof());
    CHECK_EQ(pack.dxbcCount(), std::size_t{0});
    CHECK_EQ(pack.paramCount(), std::size_t{0});

    std::uint64_t payloadSum = 0;
    for (const pak::ShaderEntry& e : pack.entries) {
        CHECK(e.payloadIsFxb());
        CHECK_EQ(e.payloadMagic(), kFxbMagic);
        CHECK_EQ(e.quality, 0);
        CHECK_EQ(e.size, static_cast<std::uint32_t>(e.payload.size()));
        CHECK(e.dxbc.empty());
        CHECK(e.stage.empty());
        CHECK(e.params.empty());
        CHECK_EQ(e.trailer, 0u);
        payloadSum += e.payload.size();
        CHECK(e.name.size() >= 3 && e.name.substr(e.name.size() - 3) == ".fx");
        CHECK(pak::shaderSafeFileName(e.name) == e.name);
    }
    CHECK_EQ(payloadSum, std::uint64_t{106976 - 8 - 9 * (64 + 8)});
    CHECK_EQ(pack.entries[0].name, std::string("BakeDepth.fx"));
    CHECK_EQ(pack.entries[0].size, 22728u);
    CHECK_EQ(pack.entries[7].name, std::string("Default.fx"));
    CHECK_EQ(pack.entries[7].size, 25996u);
    CHECK_EQ(pack.entries[8].name, std::string("Diffuse.fx"));
    CHECK_EQ(pack.entries[8].size, 26984u);

    const std::string summary = pak::formatShaderPackSummary(pack, "DnShaders.dat");
    compareWithReference(kRefShd0, summary, "DnShaders.dat");

    // End-to-end CLI on the real path.
    std::ostringstream out, err;
    CHECK_EQ(pak::runShadersCli({"shaders", pak::pathToUtf8(kShd0)}, out, err), 0);
    CHECK(err.str().empty());
    CHECK_EQ(out.str(), summary);

    // Extraction roundtrip of the real SHD0 sample.
    const auto outDir = kWork / "real_shd0_extract";
    const pak::ShaderExtractStats stats = pak::extractShaderPack(pack, outDir);
    CHECK_EQ(stats.payloads, std::size_t{9});
    CHECK_EQ(stats.dxbc, std::size_t{0});
    CHECK_EQ(stats.bytes, payloadSum);
    CHECK(std::filesystem::exists(outDir / "000_BakeDepth.fx.fxb", ec));
    CHECK(std::filesystem::exists(outDir / "008_Diffuse.fx.fxb", ec));
    for (std::size_t i = 0; i < pack.entries.size(); ++i) {
        std::ostringstream nm;
        nm << std::setw(3) << std::setfill('0') << i << "_" << pack.entries[i].name << ".fxb";
        const auto bytes = pak::readFileBytes(outDir / nm.str());
        CHECK_EQ(bytes.size(), static_cast<std::size_t>(pack.entries[i].size));
        CHECK(bytes == pack.entries[i].payload);
        CHECK(bytes.size() >= 4);
        if (bytes.size() >= 4) {
            CHECK_EQ(bytes[0], 0x01);
            CHECK_EQ(bytes[1], 0x09);
            CHECK_EQ(bytes[2], 0xFF);
            CHECK_EQ(bytes[3], 0xFE);
        }
    }

    // Every truncation must fail cleanly; never returns partial success.
    std::size_t truncationRuns = 0;
    const std::size_t step = 137;
    for (std::size_t len = 0; len < data.size(); len += (len < 600 ? 1 : step)) {
        pak::ShaderPack truncated;
        std::string truncErr;
        const bool ok = pak::parseShaderPack(std::span<const std::uint8_t>(data.data(), len), truncated, &truncErr);
        CHECK(!ok);
        CHECK(truncated.entries.empty());
        CHECK(!truncErr.empty());
        ++truncationRuns;
        if (len >= 600 && len + step >= data.size()) {
            break;
        }
    }
    std::cout << "  truncation sweep: " << truncationRuns << " prefixes rejected\n";

    // Deterministic mutation fuzz: must never crash; successful parses must stay self-consistent.
    std::uint32_t rng = 0x12345678u;
    auto next = [&]() {
        rng = rng * 1664525u + 1013904223u;
        return rng;
    };
    std::size_t mutatedOk = 0;
    const int kIterations = 400;
    for (int it = 0; it < kIterations; ++it) {
        auto copy = data;
        const int flips = 1 + static_cast<int>(next() % 4u);
        for (int k = 0; k < flips; ++k) {
            const std::size_t pos = (next() % 4u == 0u) ? (next() % copy.size()) : (next() % 512u) % copy.size();
            copy[pos] = static_cast<std::uint8_t>(next() >> 24);
        }
        pak::ShaderPack mutated;
        std::string mutErr;
        if (pak::parseShaderPack(copy, mutated, &mutErr)) {
            ++mutatedOk;
            CHECK_EQ(mutated.entries.size(), static_cast<std::size_t>(mutated.count));
            CHECK(mutated.consumed <= mutated.totalBytes);
            CHECK_EQ(mutated.totalBytes, copy.size());
            // Summary formatting must handle whatever was parsed.
            for (std::size_t i = 0; i < mutated.entries.size(); ++i) {
                (void)pak::formatShaderEntryLine(mutated, i);
            }
        } else {
            CHECK(!mutErr.empty());
            CHECK(mutated.entries.empty());
        }
    }
    std::cout << "  mutation fuzz: " << kIterations << " variants (" << mutatedOk << " still parsed)\n";
}

void testRealShd1File() {
    std::error_code ec;
    if (!std::filesystem::exists(kShd1, ec)) {
        std::cout << "[J:\\Temp\\opencode\\dn_fixtures\\dnshaders2.dat] SKIPPED (file not present)\n";
        return;
    }
    std::cout << "[J:\\Temp\\opencode\\dn_fixtures\\dnshaders2.dat]\n";
    const auto data = pak::readFileBytes(kShd1);
    CHECK_EQ(data.size(), std::size_t{1205051});

    pak::ShaderPack pack;
    std::string error;
    CHECK(pak::parseShaderPack(data, pack, &error));
    CHECK(error.empty());
    CHECK(pack.format == pak::ShaderFormat::SHD1);
    CHECK_EQ(pack.magic, std::string("SHD1"));
    CHECK_EQ(pack.count, 170u);
    CHECK_EQ(pack.entries.size(), std::size_t{170});
    CHECK_EQ(pack.totalBytes, std::size_t{1205051});
    CHECK_EQ(pack.consumed, std::size_t{1205051});
    CHECK(pack.exactEof());
    CHECK_EQ(pack.dxbcCount(), std::size_t{170});
    CHECK_EQ(pack.stageCount("CSH"), std::size_t{1});
    CHECK_EQ(pack.stageCount("VSH"), std::size_t{60});
    CHECK_EQ(pack.stageCount("FSH"), std::size_t{109});

    std::uint64_t dxbcBytes = 0;
    std::uint64_t blobBytes = 0;
    std::map<std::uint16_t, std::size_t> flagCounts;
    for (std::size_t i = 0; i < pack.entries.size(); ++i) {
        const pak::ShaderEntry& e = pack.entries[i];
        CHECK_EQ(e.size, static_cast<std::uint32_t>(e.payload.size() + 4));
        CHECK_EQ(e.declaredParamCount, static_cast<std::uint32_t>(e.params.size()));
        CHECK(e.hasDxbc());
        CHECK(pak::isDxbcMagic(e.dxbc));
        CHECK(e.dxbc.size() <= e.payload.size());
        CHECK(e.stage == "CSH" || e.stage == "VSH" || e.stage == "FSH");
        CHECK(e.stage.size() == 3);
        if (e.dxbc.size() >= 4) {
            CHECK_EQ(e.dxbc[0], 'D');
            CHECK_EQ(e.dxbc[1], 'X');
            CHECK_EQ(e.dxbc[2], 'B');
            CHECK_EQ(e.dxbc[3], 'C');
        }
        // trailer high word == max const-buffer end offset derived from the wrapper params
        // (same invariant verified by J:\Temp\opencode\shader_re\dnshaders2_parse.py).
        std::uint32_t cbBytes = 0;
        for (const pak::ShaderParam& p : e.params) {
            if (p.type == 1 || p.type == 0x130) {
                break;
            }
            cbBytes = std::max<std::uint32_t>(cbBytes, p.byteOffset + p.registerCount * 16u);
        }
        CHECK_EQ(static_cast<std::uint32_t>(e.cbufferBytes()), cbBytes);
        ++flagCounts[e.lowFlags()];
        dxbcBytes += e.dxbc.size();
        blobBytes += e.payload.size();
        CHECK(e.name.size() >= 5 && e.name.substr(e.name.size() - 4) == ".bin");
    }
    CHECK_EQ(blobBytes, std::uint64_t{1205051 - 8 - 170 * (68 + 4 + 4)});
    CHECK(dxbcBytes > 0);
    // Low trailer flag distribution observed in the CLI output.
    CHECK_EQ(flagCounts.size(), std::size_t{8});
    CHECK_EQ(flagCounts[0x0], std::size_t{110});
    CHECK_EQ(flagCounts[0xF], std::size_t{35});
    CHECK_EQ(flagCounts[0x10], std::size_t{15});
    CHECK_EQ(flagCounts[0x14], std::size_t{4});
    CHECK_EQ(flagCounts[0x11], std::size_t{3});
    CHECK_EQ(flagCounts[0x15], std::size_t{1});
    CHECK_EQ(flagCounts[0x1], std::size_t{1});
    CHECK_EQ(flagCounts[0x16], std::size_t{1});
    CHECK_EQ(pack.entries[117].lowFlags(), 0x1u);

    // Specific entries (values cross-checked against the CLI / dnshaders2_entries.tsv).
    const pak::ShaderEntry& first = pack.entries[0];
    CHECK_EQ(first.name, std::string("cs_particle_indirect.bin"));
    CHECK_EQ(first.size, 366u);
    CHECK_EQ(first.stage, std::string("CSH"));
    CHECK_EQ(first.params.size(), std::size_t{1});
    CHECK_EQ(first.params[0].name, std::string("u_Value"));
    CHECK_EQ(first.params[0].type, 0x0002u);
    CHECK_EQ(first.params[0].byteOffset, 0u);
    CHECK_EQ(first.params[0].registerCount, 1u);
    CHECK_EQ(first.declaredParamCount, 1u);
    CHECK_EQ(first.wrapperHash, 0u);
    CHECK_EQ(first.wrapperReserved, 0u);
    CHECK_EQ(first.dxbc.size(), std::size_t{328});
    CHECK_EQ(first.trailer, 0x00100000u);
    CHECK_EQ(first.cbufferBytes(), 16u);
    CHECK_EQ(first.lowFlags(), 0u);

    const pak::ShaderEntry& second = pack.entries[1];
    CHECK_EQ(second.name, std::string("fs_bg_diffuseemissive.bin"));
    CHECK_EQ(second.size, 12188u);
    CHECK_EQ(second.stage, std::string("FSH"));
    CHECK_EQ(second.params.size(), std::size_t{33});
    CHECK_EQ(second.dxbc.size(), std::size_t{11388});
    CHECK_EQ(second.trailer, 0x04800000u);
    CHECK_EQ(second.cbufferBytes(), 1152u);
    CHECK_EQ(second.params[0].name, std::string("u_alphaRef4"));
    CHECK_EQ(second.params[0].type, 0x0012u);
    CHECK_EQ(second.params[0].byteOffset, 0u);
    CHECK_EQ(second.params[0].registerCount, 1u);
    CHECK_EQ(second.params[1].name, std::string("u_Time"));
    CHECK_EQ(second.params[1].byteOffset, 16u);
    CHECK_EQ(second.params[3].name, std::string("g_CascadeLightMat"));
    CHECK_EQ(second.params[3].byteOffset, 48u);
    CHECK_EQ(second.params[3].registerCount, 16u);
    CHECK_EQ(second.params[3].type, 0x0414u);

    const pak::ShaderEntry& last = pack.entries[169];
    CHECK_EQ(last.name, std::string("vs_water_r.bin"));
    CHECK_EQ(last.size, 2743u);
    CHECK_EQ(last.stage, std::string("VSH"));
    CHECK_EQ(last.params.size(), std::size_t{5});
    CHECK_EQ(last.dxbc.size(), std::size_t{2620});
    CHECK_EQ(last.trailer, (2256u << 16) | 0x11u);
    CHECK_EQ(last.cbufferBytes(), 2256u);
    CHECK_EQ(last.lowFlags(), 0x11u);

    const std::string summary = pak::formatShaderPackSummary(pack, "dnshaders2.dat");
    compareWithReference(kRefShd1, summary, "dnshaders2.dat");
    CHECK_EQ(pak::formatShaderEntryLine(pack, 0),
             std::string("    0 cs_particle_indirect.bin                 size=366     stage=CSH params=1 dxbc=328 cb=16 flags=0x0"));
    CHECK_EQ(pak::formatShaderEntryLine(pack, 169),
             std::string("  169 vs_water_r.bin                           size=2743    stage=VSH params=5 dxbc=2620 cb=2256 flags=0x11"));

    // CLI output for the real SHD1 file.
    std::ostringstream out, err;
    CHECK_EQ(pak::runShadersCli({"shaders", pak::pathToUtf8(kShd1)}, out, err), 0);
    CHECK(err.str().empty());
    CHECK_EQ(out.str(), summary);

    // Extraction roundtrip: 170 .bin + 170 .dxbc, sizes/magic and payload bytes match.
    const auto outDir = kWork / "real_shd1_extract";
    const pak::ShaderExtractStats stats = pak::extractShaderPack(pack, outDir);
    CHECK_EQ(stats.payloads, std::size_t{170});
    CHECK_EQ(stats.dxbc, std::size_t{170});
    CHECK_EQ(stats.bytes, blobBytes + dxbcBytes);
    std::size_t extractedFiles = 0;
    for (const auto& de : std::filesystem::directory_iterator(outDir, ec)) {
        if (de.is_regular_file(ec)) {
            ++extractedFiles;
        }
    }
    CHECK_EQ(extractedFiles, std::size_t{340});
    for (std::size_t i = 0; i < pack.entries.size(); ++i) {
        const pak::ShaderEntry& e = pack.entries[i];
        std::ostringstream base;
        base << std::setw(3) << std::setfill('0') << i << "_" << e.name;
        const auto bin = pak::readFileBytes(outDir / (base.str() + ".bin"));
        const auto dxbc = pak::readFileBytes(outDir / (base.str() + ".dxbc"));
        CHECK(bin == e.payload);
        CHECK(dxbc == e.dxbc);
        CHECK_EQ(bin.size(), e.payload.size());
        CHECK(dxbc.size() >= 4);
        if (dxbc.size() >= 4) {
            CHECK_EQ(dxbc[0], 'D');
            CHECK_EQ(dxbc[1], 'X');
            CHECK_EQ(dxbc[2], 'B');
            CHECK_EQ(dxbc[3], 'C');
        }
    }
    // Cross-check extracted DXBC files against the reference extraction made by the Python prototype
    // (the Python script used "<name>.dxbc" without the index prefix, the CLI uses
    // "<idx>_<entry name>.dxbc").
    if (std::filesystem::exists(kRefShd1Extracted / "cs_particle_indirect.dxbc", ec)) {
        const auto ref = pak::readFileBytes(kRefShd1Extracted / "cs_particle_indirect.dxbc");
        CHECK(pak::readFileBytes(outDir / "000_cs_particle_indirect.bin.dxbc") == ref);
    }
    if (std::filesystem::exists(kRefShd1Extracted / "vs_water_r.dxbc", ec)) {
        const auto ref = pak::readFileBytes(kRefShd1Extracted / "vs_water_r.dxbc");
        CHECK(pak::readFileBytes(outDir / "169_vs_water_r.bin.dxbc") == ref);
    }
}

void testPakShaders() {
    std::error_code ec;
    if (!std::filesystem::exists(kResource10, ec)) {
        std::cout << "[Resource10.pak shader pack] SKIPPED (PAK not present)\n";
        return;
    }
    std::cout << "[L:\\DragonNest\\Resource10.pak -> resource\\sharedeffect\\dnshaders.dat]\n";
    pak::PakFile pak;
    try {
        pak = pak::PakFile::open(kResource10);
    } catch (const std::exception& ex) {
        std::cout << "  SKIPPED: cannot open Resource10.pak: " << ex.what() << "\n";
        return;
    }
    const pak::Entry* entry = pak.find("resource\\sharedeffect\\dnshaders.dat");
    if (entry == nullptr) {
        entry = pak.findIgnoreCase("resource\\sharedeffect\\dnshaders.dat");
    }
    CHECK(entry != nullptr);
    if (entry == nullptr) {
        return;
    }
    CHECK(!entry->isTombstone());
    CHECK_EQ(entry->decompressedSize, std::uint64_t{17691380});

    const auto data = pak.readSubfile(*entry);
    CHECK_EQ(data.size(), std::size_t{17691380});

    pak::ShaderPack pack;
    std::string error;
    CHECK(pak::parseShaderPack(data, pack, &error));
    CHECK(error.empty());
    CHECK(pack.format == pak::ShaderFormat::SHD0);
    CHECK_EQ(pack.magic, std::string("SHD0"));
    CHECK_EQ(pack.count, 456u);
    CHECK_EQ(pack.entries.size(), std::size_t{456});
    CHECK_EQ(pack.totalBytes, std::size_t{17691380});
    CHECK_EQ(pack.consumed, std::size_t{17691380});
    CHECK(pack.exactEof());
    CHECK_EQ(pack.trailingBytes(), std::size_t{0});
    CHECK_EQ(pack.dxbcCount(), std::size_t{0});
    CHECK_EQ(pack.paramCount(), std::size_t{0});

    std::uint64_t payloadSum = 0;
    std::size_t quality0 = 0, quality1 = 0, quality2 = 0, otherQuality = 0, nonFxb = 0, oddSizes = 0;
    for (std::size_t i = 0; i < pack.entries.size(); ++i) {
        const pak::ShaderEntry& e = pack.entries[i];
        if (!e.payloadIsFxb() || e.payloadMagic() != kFxbMagic) {
            ++nonFxb;
        }
        if (e.size != static_cast<std::uint32_t>(e.payload.size())) {
            ++oddSizes;
        }
        if (e.quality == 0) {
            ++quality0;
        } else if (e.quality == 1) {
            ++quality1;
        } else if (e.quality == 2) {
            ++quality2;
        } else {
            ++otherQuality;
        }
        payloadSum += e.payload.size();
        CHECK_EQ(e.trailer, 0u);
        CHECK(e.stage.empty());
        CHECK(e.params.empty());
        CHECK(e.dxbc.empty());
        CHECK(!e.hasDxbc());
    }
    CHECK_EQ(nonFxb, std::size_t{0});
    CHECK_EQ(oddSizes, std::size_t{0});
    CHECK_EQ(quality0, std::size_t{152});
    CHECK_EQ(quality1, std::size_t{152});
    CHECK_EQ(quality2, std::size_t{152});
    CHECK_EQ(otherQuality, std::size_t{0});
    CHECK_EQ(payloadSum, std::uint64_t{17691380 - 8 - 456 * (64 + 8)});
    CHECK_EQ(payloadSum, std::uint64_t{17658540});

    // Spot-check entries against the CLI reference.
    CHECK_EQ(pack.entries[0].name, std::string("AmbientMap.fx"));
    CHECK_EQ(pack.entries[0].size, 37228u);
    CHECK_EQ(pack.entries[4].name, std::string("BG_Diffuse.fx"));
    CHECK_EQ(pack.entries[4].size, 55140u);
    CHECK_EQ(pack.entries[152].name, std::string("AmbientMap.fx"));
    CHECK_EQ(pack.entries[152].quality, 1);
    CHECK_EQ(pack.entries[153].name, std::string("BakeDepth.fx"));
    CHECK_EQ(pack.entries[304].quality, 2);
    CHECK_EQ(pack.entries[453].name, std::string("Water.fx"));
    CHECK_EQ(pack.entries[453].quality, 2);
    CHECK_EQ(pack.entries[455].name, std::string("Water_R.fx"));
    CHECK_EQ(pack.entries[455].size, 18296u);

    const std::string summary = pak::formatShaderPackSummary(pack, "dnshaders.dat");
    compareWithReference(kRefPak, summary, "Resource10.pak dnshaders.dat");

    // Extraction roundtrip: write all 456 payloads and compare every byte with the parsed vectors.
    const auto outDir = kWork / "pak_dnshaders_extract";
    const pak::ShaderExtractStats stats = pak::extractShaderPack(pack, outDir);
    CHECK_EQ(stats.payloads, std::size_t{456});
    CHECK_EQ(stats.dxbc, std::size_t{0});
    CHECK_EQ(stats.bytes, payloadSum);
    std::size_t extractedFiles = 0;
    std::uint64_t extractedBytes = 0;
    for (const auto& de : std::filesystem::directory_iterator(outDir, ec)) {
        if (de.is_regular_file(ec)) {
            ++extractedFiles;
            extractedBytes += std::filesystem::file_size(de.path(), ec);
        }
    }
    CHECK_EQ(extractedFiles, std::size_t{456});
    CHECK_EQ(extractedBytes, payloadSum);
    CHECK(std::filesystem::exists(outDir / "000_AmbientMap.fx.fxb", ec));
    CHECK(std::filesystem::exists(outDir / "152_AmbientMap.fx.fxb", ec));
    CHECK(std::filesystem::exists(outDir / "304_AmbientMap.fx.fxb", ec));
    CHECK(std::filesystem::exists(outDir / "455_Water_R.fx.fxb", ec));
    for (std::size_t i = 0; i < pack.entries.size(); ++i) {
        const pak::ShaderEntry& e = pack.entries[i];
        std::ostringstream nm;
        nm << std::setw(3) << std::setfill('0') << i << "_" << pak::shaderSafeFileName(e.name) << ".fxb";
        const auto bytes = pak::readFileBytes(outDir / nm.str());
        CHECK_EQ(bytes.size(), e.payload.size());
        CHECK(bytes == e.payload);
        CHECK(bytes.size() >= 4 && bytes[0] == 0x01 && bytes[1] == 0x09 && bytes[2] == 0xFF && bytes[3] == 0xFE);
    }

    // CLI extraction end-to-end on the PAK-extracted file.
    const auto datPath = kWork / "dnshaders_pak.dat";
    pak::writeFileBytes(datPath, data.data(), data.size());
    const auto cliDir = kWork / "pak_cli_extract";
    std::ostringstream out, err;
    CHECK_EQ(pak::runShadersCli({"shaders", pak::pathToUtf8(datPath), pak::pathToUtf8(cliDir)}, out, err), 0);
    CHECK(err.str().empty());
    CHECK_EQ(out.str(), "dnshaders_pak.dat: magic=SHD0 count=456 bytes=17691380 consumed=17691380 (exact EOF)\n" +
                            summary.substr(summary.find('\n') + 1) + "Extracted 456 entries to " +
                            pak::pathToUtf8(cliDir) + "\n");
    CHECK(std::filesystem::exists(cliDir / "455_Water_R.fx.fxb", ec));
}

} // namespace

int main() {
    std::error_code ec;
    std::filesystem::remove_all(kWork, ec);
    std::filesystem::create_directories(kWork, ec);
    if (ec) {
        std::cout << "Cannot create work directory " << pak::pathToUtf8(kWork) << ": " << ec.message() << "\n";
        return 2;
    }
    std::cout << "work dir: " << pak::pathToUtf8(kWork) << "\n";

    try {
        testSyntheticShd0();
        testSyntheticShd1();
        testMalformed();
        testRealShd0File();
        testRealShd1File();
        testPakShaders();
    } catch (const std::exception& ex) {
        ++gFailures;
        std::cout << "\n[FATAL] uncaught exception: " << ex.what() << "\n";
    }

    std::cout << "\n==================================================\n";
    std::cout << "checks: " << gChecks << ", failures: " << gFailures << "\n";
    if (gFailures == 0) {
        std::cout << "ALL TESTS PASSED\n";
        std::filesystem::remove_all(kWork, ec);
    } else {
        std::cout << "TESTS FAILED (work directory kept: " << pak::pathToUtf8(kWork) << ")\n";
    }
    return gFailures == 0 ? 0 : 1;
}
