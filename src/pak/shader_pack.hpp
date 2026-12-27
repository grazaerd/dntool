#ifndef PAK_SHADER_PACK_HPP
#define PAK_SHADER_PACK_HPP

// Reader for Dragon Nest compiled shader packs (SHD0 / SHD1 formats):
//
//   SHD0  DnShaders.dat   (DX9)  : char[4] "SHD0", u32 count, count x
//                                  { char name[64], i32 quality, u32 size, u8 payload[size] (D3DX .fxb) }
//   SHD1  DnShaders2.dat  (DX11) : char[4] "SHD1", u32 count, count x
//                                  { char name[68], u32 blob_size,
//                                    u8 blob[blob_size - 4], u32 trailer }
//     blob = SHD wrapper: char stage[4] ("CSH\t"/"VSH\t"/"FSH\t"), u32 hash, u32 reserved,
//            u16 param_count, param_count x { u8 name_len, char name[name_len],
//                                            u16 type, u16 byteOffset, u16 regCount, u16 pad },
//            u32 dxbc_size, u8 dxbc[dxbc_size], [VS vertex-input descriptor]
//     trailer = (cbufferBytes << 16) | lowFlags
//
// All reads are bounds-checked: malformed or truncated input makes parseShaderPack() return
// false with an error message instead of crashing.

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <iosfwd>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace pak {

inline constexpr std::size_t SHD0_NAME_FIELD_SIZE = 64;
inline constexpr std::size_t SHD1_NAME_FIELD_SIZE = 68;
// First little-endian dword of a D3DX9 compiled .fx effect (SHD0 payload): bytes 01 09 FF FE.
inline constexpr std::uint32_t SHD0_FXB_MAGIC = 0xFEFF0901u;
// Same limit as the reference reader (rejects absurd entry counts on corrupt input).
inline constexpr std::uint32_t MAX_SHADER_COUNT = 100000u;

enum class ShaderFormat { Unknown, SHD0, SHD1 };

// True when bytes start with "DXBC" (DX11 bytecode container).
bool isDxbcMagic(std::span<const std::uint8_t> bytes) noexcept;
// True when bytes start with the LE dword 0xFEFF0901 (D3DX9 compiled .fxb).
bool isFxbMagic(std::span<const std::uint8_t> bytes) noexcept;

// One SHD1 wrapper parameter record (ShaderPackReader.Param).
struct ShaderParam {
    std::string name;             // ASCII/Latin-1 bytes (not NUL-terminated on disk)
    std::uint16_t type = 0;       // raw type code (0x0/0x1/0x2/0x3...)
    std::uint16_t byteOffset = 0; // cbuffer byte offset (register * 16)
    std::uint16_t registerCount = 0;
    std::uint16_t pad = 0;        // trailing pad u16 (always 0 in known packs; preserved raw)
};

// One entry of a shader pack (ShaderPackReader.Entry).
struct ShaderEntry {
    std::string name;                  // NUL-terminated name field (64 B for SHD0, 68 B for SHD1), trimmed
    std::int32_t quality = 0;          // SHD0: nQualityLevel; SHD1: always 0 (field does not exist)
    std::uint32_t size = 0;            // SHD0: payload size; SHD1: blob_size (INCLUDES the 4-byte trailer)
    std::uint32_t trailer = 0;         // SHD1 only: (cbufferBytes << 16) | lowFlags
    std::vector<std::uint8_t> payload; // SHD0: D3DX .fxb; SHD1: SHD wrapper blob without the trailer
    std::vector<std::uint8_t> dxbc;    // SHD1 only: DXBC bytecode (empty when absent)
    std::string stage;                 // SHD1: first 3 bytes of the stage field ("CSH"/"VSH"/"FSH"); SHD0: empty
    std::vector<ShaderParam> params;   // SHD1 wrapper parameters (SHD0: empty)

    // SHD1 wrapper header extras (not exposed by the reference; 0 when absent/truncated).
    std::uint32_t wrapperHash = 0;
    std::uint32_t wrapperReserved = 0;
    std::uint32_t declaredParamCount = 0; // param_count from the wrapper header (may exceed params.size())

    bool hasDxbc() const noexcept { return !dxbc.empty(); }
    std::uint16_t cbufferBytes() const noexcept { return static_cast<std::uint16_t>((trailer >> 16) & 0xFFFFu); }
    std::uint16_t lowFlags() const noexcept { return static_cast<std::uint16_t>(trailer & 0xFFFFu); }
    // Little-endian u32 at payload[0..4), or 0 when the payload is shorter than 4 bytes.
    std::uint32_t payloadMagic() const noexcept;
    bool payloadIsDxbc() const noexcept { return isDxbcMagic(payload); }
    bool payloadIsFxb() const noexcept { return isFxbMagic(payload); }
};

// A fully parsed shader pack (ShaderPackReader.Pack + format/EOF info).
struct ShaderPack {
    ShaderFormat format = ShaderFormat::Unknown;
    std::string magic;        // "SHD0" or "SHD1"
    std::uint32_t count = 0;  // count field from the header (== entries.size() on success)
    std::size_t consumed = 0; // bytes consumed by header + entries
    std::size_t totalBytes = 0;
    std::vector<ShaderEntry> entries;

    bool exactEof() const noexcept { return consumed == totalBytes; }
    std::size_t trailingBytes() const noexcept { return totalBytes > consumed ? totalBytes - consumed : 0; }
    std::size_t dxbcCount() const noexcept;                        // entries with non-empty dxbc
    std::size_t stageCount(std::string_view stage) const noexcept; // entries whose stage == stage
    std::size_t paramCount() const noexcept;                       // sum of params.size()
};

// "SHD0" / "SHD1" / "UNKNOWN".
std::string_view shaderFormatName(ShaderFormat format) noexcept;

// Bounds-checked parser. On failure returns false, fills *error (when non-null) with a message
// matching the reference error text, and clears `out`. On success `out` holds
// the pack and consumed may be < data.size() when trailing bytes follow the last entry.
bool parseShaderPack(std::span<const std::uint8_t> data, ShaderPack& out, std::string* error = nullptr);
// Reads the file (throws PakError on I/O failure) and parses it; parse errors go to *error.
bool parseShaderPackFile(const std::filesystem::path& file, ShaderPack& out, std::string* error = nullptr);

// CLI-compatible summary text. `fileName` is the display name (normally the file name only).
//   "<fileName>: magic=SHD1 count=170 bytes=1205051 consumed=1205051 (exact EOF)"
//   "    0 cs_particle_indirect.bin                 size=366     stage=CSH params=1 dxbc=328 cb=16 flags=0x0"
//   "    0 BakeDepth.fx                             size=22728   quality=0 fxb=0xFEFF0901"
std::string formatShaderPackSummary(const ShaderPack& pack, std::string_view fileName);
void printShaderPackSummary(const ShaderPack& pack, std::string_view fileName, std::ostream& out);
std::string formatShaderEntryLine(const ShaderPack& pack, std::size_t index);

// Extraction naming: replace '\' and '/' with '_', trim, then "<%03d>_<safe><ext>" (.fxb for SHD0,
// .bin for SHD1; plus "<%03d>_<safe>.dxbc" when dxbc is present).
std::string shaderSafeFileName(std::string_view name);

struct ShaderExtractStats {
    std::size_t payloads = 0;
    std::size_t dxbc = 0;
    std::uint64_t bytes = 0;
};
// Writes every payload (and DXBC blob) of `pack` into outDir (created if missing).
// Throws PakError on I/O failure.
ShaderExtractStats extractShaderPack(const ShaderPack& pack, const std::filesystem::path& outDir);

// CLI helper for `pak::runCli`:
//   args[0] == "shaders" (case-insensitive), args[1] == file.dat, args[2] == optional outDir.
//   (If args[0] is not "shaders", args are treated as <file.dat> [outDir], like the reference
//    ShaderPackReader.main.)
// Output matches `dntools-cli shaders <file> [outDir]`. Returns 0 on success (including the
// no-argument usage message), 1 on read/parse/write errors ("Error reading shader pack: ...").
int runShadersCli(const std::vector<std::string>& args, std::ostream& out, std::ostream& err);

} // namespace pak

#endif // PAK_SHADER_PACK_HPP
