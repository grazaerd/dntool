#include "shader_pack.hpp"

#include <cstring>
#include <exception>
#include <iomanip>
#include <ostream>
#include <sstream>
#include <system_error>
#include <utility>

#include "pak_core.hpp"
#include "pak_error.hpp"

namespace pak {
namespace {

inline std::uint16_t readU16LE(const std::uint8_t* p) noexcept {
    return static_cast<std::uint16_t>(static_cast<std::uint16_t>(p[0]) | (static_cast<std::uint16_t>(p[1]) << 8));
}

inline std::uint32_t readU32LE(const std::uint8_t* p) noexcept {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

inline bool isTrimChar(unsigned char c) noexcept { return c <= 0x20u; } // String.trim: <= U+0020

// ISO-8859-1 field (NUL-terminated, fixed width) -> std::string, trimmed like ascii().
std::string parseAsciiField(const std::uint8_t* p, std::size_t fieldLen) noexcept {
    std::size_t end = 0;
    while (end < fieldLen && p[end] != 0) {
        ++end;
    }
    std::size_t start = 0;
    while (start < end && isTrimChar(p[start])) {
        ++start;
    }
    while (end > start && isTrimChar(p[end - 1])) {
        --end;
    }
    return std::string(reinterpret_cast<const char*>(p + start), end - start);
}

std::string trimLatin1(std::string_view s) {
    std::size_t start = 0;
    std::size_t end = s.size();
    while (start < end && isTrimChar(static_cast<unsigned char>(s[start]))) {
        ++start;
    }
    while (end > start && isTrimChar(static_cast<unsigned char>(s[end - 1]))) {
        --end;
    }
    return std::string(s.substr(start, end - start));
}

bool equalsIgnoreCaseAscii(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        auto lower = [](char c) {
            return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
        };
        if (lower(a[i]) != lower(b[i])) {
            return false;
        }
    }
    return true;
}

// Parses the SHD1 wrapper stored at the start of entry.payload (see ShaderPackReader).
// Never reads past blob.size(): stops early on a truncated parameter list.
void parseShd1Wrapper(ShaderEntry& e) {
    const std::span<const std::uint8_t> blob(e.payload);
    if (blob.size() < 14) {
        return;
    }
    e.stage.assign(reinterpret_cast<const char*>(blob.data()), 3); // 4th byte is the 0x09 tag
    e.wrapperHash = readU32LE(blob.data() + 4);
    e.wrapperReserved = readU32LE(blob.data() + 8);
    e.declaredParamCount = readU16LE(blob.data() + 12);

    std::size_t pos = 14;
    for (std::uint32_t p = 0; p < e.declaredParamCount && blob.size() - pos >= 12; ++p) {
        const std::size_t nameLen = blob[pos];
        ++pos;
        if (nameLen > blob.size() - pos) {
            break;
        }
        ShaderParam param;
        param.name.assign(reinterpret_cast<const char*>(blob.data() + pos), nameLen);
        pos += nameLen;
        if (blob.size() - pos < 8) {
            break; // throws BufferUnderflowException here; stay bounds-checked instead
        }
        param.type = readU16LE(blob.data() + pos);
        param.byteOffset = readU16LE(blob.data() + pos + 2);
        param.registerCount = readU16LE(blob.data() + pos + 4);
        param.pad = readU16LE(blob.data() + pos + 6);
        pos += 8;
        e.params.push_back(std::move(param));
    }

    if (blob.size() - pos >= 4) {
        const std::int32_t dxbcSize = static_cast<std::int32_t>(readU32LE(blob.data() + pos));
        pos += 4;
        if (dxbcSize > 0 && static_cast<std::size_t>(dxbcSize) <= blob.size() - pos) {
            e.dxbc.assign(blob.begin() + static_cast<std::ptrdiff_t>(pos),
                          blob.begin() + static_cast<std::ptrdiff_t>(pos + static_cast<std::size_t>(dxbcSize)));
        }
    }
}

} // namespace

// --- ShaderEntry / ShaderPack helpers ------------------------------------------------------------

std::uint32_t ShaderEntry::payloadMagic() const noexcept {
    return payload.size() >= 4 ? readU32LE(payload.data()) : 0u;
}

std::size_t ShaderPack::dxbcCount() const noexcept {
    std::size_t n = 0;
    for (const ShaderEntry& e : entries) {
        if (e.hasDxbc()) {
            ++n;
        }
    }
    return n;
}

std::size_t ShaderPack::stageCount(std::string_view stage) const noexcept {
    std::size_t n = 0;
    for (const ShaderEntry& e : entries) {
        if (e.stage == stage) {
            ++n;
        }
    }
    return n;
}

std::size_t ShaderPack::paramCount() const noexcept {
    std::size_t n = 0;
    for (const ShaderEntry& e : entries) {
        n += e.params.size();
    }
    return n;
}

std::string_view shaderFormatName(ShaderFormat format) noexcept {
    switch (format) {
    case ShaderFormat::SHD0:
        return "SHD0";
    case ShaderFormat::SHD1:
        return "SHD1";
    default:
        return "UNKNOWN";
    }
}

bool isDxbcMagic(std::span<const std::uint8_t> bytes) noexcept {
    return bytes.size() >= 4 && bytes[0] == 'D' && bytes[1] == 'X' && bytes[2] == 'B' && bytes[3] == 'C';
}

bool isFxbMagic(std::span<const std::uint8_t> bytes) noexcept {
    return bytes.size() >= 4 && readU32LE(bytes.data()) == SHD0_FXB_MAGIC;
}

// --- Parser --------------------------------------------------------------------------------------

bool parseShaderPack(std::span<const std::uint8_t> data, ShaderPack& out, std::string* error) {
    out = ShaderPack{};
    out.totalBytes = data.size();
    if (error != nullptr) {
        error->clear();
    }
    auto fail = [&](std::string msg) {
        if (error != nullptr) {
            *error = std::move(msg);
        }
        out = ShaderPack{};
        return false;
    };
    auto truncated = [&](std::size_t pos, std::int64_t need) {
        return fail("Truncated shader entry at " + std::to_string(pos) + " (need " + std::to_string(need) + ")");
    };

    if (data.size() < 8) {
        return fail("Shader pack too short");
    }
    const std::string magic(reinterpret_cast<const char*>(data.data()), 4);
    const std::uint32_t count = readU32LE(data.data() + 4);
    const std::int32_t signedCount = static_cast<std::int32_t>(count);
    if (signedCount < 0 || count > MAX_SHADER_COUNT) {
        return fail("Invalid shader count: " + std::to_string(signedCount));
    }

    std::size_t pos = 8;
    out.magic = magic;
    out.count = count;
    if (count <= 1024) {
        out.entries.reserve(count);
    }

    if (magic == "SHD0") {
        out.format = ShaderFormat::SHD0;
        for (std::uint32_t i = 0; i < count; ++i) {
            if (data.size() - pos < SHD0_NAME_FIELD_SIZE) {
                return truncated(pos, SHD0_NAME_FIELD_SIZE);
            }
            ShaderEntry e;
            e.name = parseAsciiField(data.data() + pos, SHD0_NAME_FIELD_SIZE);
            pos += SHD0_NAME_FIELD_SIZE;

            if (data.size() - pos < 8) {
                return truncated(pos, 8);
            }
            e.quality = static_cast<std::int32_t>(readU32LE(data.data() + pos));
            const std::int32_t size = static_cast<std::int32_t>(readU32LE(data.data() + pos + 4));
            pos += 8;
            if (size < 0 || static_cast<std::size_t>(size) > data.size() - pos) {
                return truncated(pos, size);
            }
            e.size = static_cast<std::uint32_t>(size);
            e.payload.assign(data.begin() + static_cast<std::ptrdiff_t>(pos),
                             data.begin() + static_cast<std::ptrdiff_t>(pos + static_cast<std::size_t>(size)));
            pos += static_cast<std::size_t>(size);
            out.entries.push_back(std::move(e));
        }
    } else if (magic == "SHD1") {
        out.format = ShaderFormat::SHD1;
        for (std::uint32_t i = 0; i < count; ++i) {
            if (data.size() - pos < SHD1_NAME_FIELD_SIZE) {
                return truncated(pos, SHD1_NAME_FIELD_SIZE);
            }
            ShaderEntry e;
            e.name = parseAsciiField(data.data() + pos, SHD1_NAME_FIELD_SIZE);
            pos += SHD1_NAME_FIELD_SIZE;

            if (data.size() - pos < 4) {
                return truncated(pos, 4);
            }
            const std::int32_t blobSize = static_cast<std::int32_t>(readU32LE(data.data() + pos));
            pos += 4;
            if (blobSize < 4) {
                return fail("Invalid blob_size " + std::to_string(blobSize) + " at entry " + std::to_string(i));
            }
            const std::size_t blobBytes = static_cast<std::size_t>(blobSize) - 4;
            // blob + trailer must both be present.
            if (blobBytes > data.size() - pos || data.size() - pos - blobBytes < 4) {
                return truncated(pos, blobSize);
            }
            e.size = static_cast<std::uint32_t>(blobSize);
            e.payload.assign(data.begin() + static_cast<std::ptrdiff_t>(pos),
                             data.begin() + static_cast<std::ptrdiff_t>(pos + blobBytes));
            pos += blobBytes;
            e.trailer = readU32LE(data.data() + pos);
            pos += 4;
            parseShd1Wrapper(e);
            out.entries.push_back(std::move(e));
        }
    } else {
        return fail("Unknown shader pack magic: " + magic);
    }

    out.consumed = pos;
    return true;
}

bool parseShaderPackFile(const std::filesystem::path& file, ShaderPack& out, std::string* error) {
    const std::vector<std::uint8_t> data = readFileBytes(file);
    return parseShaderPack(data, out, error);
}

// --- Formatting ----------------------------------------------------------------------------------

std::string formatShaderEntryLine(const ShaderPack& pack, std::size_t index) {
    const ShaderEntry& e = pack.entries.at(index);
    std::ostringstream os;
    os << "  " << std::right << std::setw(3) << index << " " << std::left << std::setw(40) << e.name << " size="
       << std::left << std::setw(7) << e.size;
    if (pack.format == ShaderFormat::SHD1) {
        os << " stage=" << e.stage << " params=" << e.params.size() << " dxbc=" << e.dxbc.size()
           << " cb=" << ((e.trailer >> 16) & 0xFFFFu) << " flags=0x" << std::uppercase << std::hex
           << (e.trailer & 0xFFFFu);
    } else {
        os << " quality=" << e.quality << " fxb=0x" << std::uppercase << std::hex << std::setw(8)
           << std::setfill('0') << e.payloadMagic();
    }
    return os.str();
}

std::string formatShaderPackSummary(const ShaderPack& pack, std::string_view fileName) {
    std::ostringstream os;
    os << fileName << ": magic=" << pack.magic << " count=" << pack.count << " bytes=" << pack.totalBytes
       << " consumed=" << pack.consumed << " ";
    if (pack.consumed == pack.totalBytes) {
        os << "(exact EOF)";
    } else {
        os << "(trailing " << (pack.totalBytes > pack.consumed ? pack.totalBytes - pack.consumed : 0) << " bytes)";
    }
    os << "\n";
    for (std::size_t i = 0; i < pack.entries.size(); ++i) {
        os << formatShaderEntryLine(pack, i) << "\n";
    }
    return os.str();
}

void printShaderPackSummary(const ShaderPack& pack, std::string_view fileName, std::ostream& out) {
    out << formatShaderPackSummary(pack, fileName);
}

// --- Extraction ----------------------------------------------------------------------------------

std::string shaderSafeFileName(std::string_view name) {
    std::string s;
    s.reserve(name.size());
    for (char c : name) {
        if (c == '\\' || c == '/') {
            s.push_back('_');
        } else if (c == '\0') {
            s.push_back(' ');
        } else {
            s.push_back(c);
        }
    }
    return trimLatin1(s);
}

ShaderExtractStats extractShaderPack(const ShaderPack& pack, const std::filesystem::path& outDir) {
    std::error_code ec;
    std::filesystem::create_directories(outDir, ec);
    if (ec && !std::filesystem::is_directory(outDir)) {
        throw PakError("Unable to create directory '" + pathToUtf8(outDir) + "': " + ec.message());
    }

    ShaderExtractStats stats;
    for (std::size_t i = 0; i < pack.entries.size(); ++i) {
        const ShaderEntry& e = pack.entries[i];
        std::ostringstream base;
        base << std::setw(3) << std::setfill('0') << i << "_" << shaderSafeFileName(e.name);
        const char* ext = pack.format == ShaderFormat::SHD0 ? ".fxb" : ".bin";
        writeFileBytes(outDir / (base.str() + ext), e.payload.data(), e.payload.size(), true);
        ++stats.payloads;
        stats.bytes += e.payload.size();
        if (e.hasDxbc()) {
            writeFileBytes(outDir / (base.str() + ".dxbc"), e.dxbc.data(), e.dxbc.size(), true);
            ++stats.dxbc;
            stats.bytes += e.dxbc.size();
        }
    }
    return stats;
}

// --- CLI -----------------------------------------------------------------------------------------

int runShadersCli(const std::vector<std::string>& args, std::ostream& out, std::ostream& err) {
    std::size_t base = 0;
    if (!args.empty() && equalsIgnoreCaseAscii(args[0], "shaders")) {
        base = 1;
    }
    if (args.size() <= base) {
        out << "Usage: ShaderPackReader <DnShaders.dat|DnShaders2.dat> [outDir]\n";
        return 0;
    }

    const std::string& inArg = args[base];
    try {
        const std::filesystem::path inPath = utf8ToPath(inArg);
        std::vector<std::uint8_t> data = readFileBytes(inPath);
        ShaderPack pack;
        std::string error;
        if (!parseShaderPack(data, pack, &error)) {
            err << "Error reading shader pack: " << error << "\n";
            return 1;
        }
        printShaderPackSummary(pack, pathToUtf8(inPath.filename()), out);
        if (args.size() > base + 1) {
            const std::string& outArg = args[base + 1];
            extractShaderPack(pack, utf8ToPath(outArg));
            out << "Extracted " << pack.entries.size() << " entries to " << outArg << "\n";
        }
        return 0;
    } catch (const std::exception& ex) {
        err << "Error reading shader pack: " << ex.what() << "\n";
        return 1;
    }
}

} // namespace pak
