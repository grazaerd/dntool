#ifndef DNT_VIEWERS_STAGE_INI_HPP
#define DNT_VIEWERS_STAGE_INI_HPP

// Bounds-checked structured parser + human-readable formatter for Dragon Nest
// binary stage/sector ".ini" files found under mapdata\grid\<grid>\<x>_<y>\
// (and mapdata\grid\<grid>\CopyInfo.ini).
//
// Structured formats (reversed from J:\dn-src and IDA on dragonnest_x64.exe):
//   default.ini          int32 length (including NUL) + ASCII label, exact EOF
//   grasstable.ini       12 floats + 2 floats + std::string texture + int32 byte count + bytes
//   colbuild.ini         "Eternity Engine Kd-Tree File" 1024-byte header + primitives/splits/leaves/AABB
//   navigation.ini       0xEFEFEFEF header + NavigationCell v0/v10/v11/v12 + neighbor/link tables
//   copyinfo.ini         64-byte CopyInfo_Header: NUL-terminated source grid name + padding
//   bakeventareainfo.ini opaque baked editor format: detected-header observations + hex fallback
//
// All functions are bounds-checked, never throw on malformed input, and require exact EOF for
// formats whose layout implies one. `text` is a human-readable dump suitable for TextView.

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace dnt::viewers {

struct StageIniResult {
    bool ok = false;
    std::string kind;   // e.g. "default.ini", "navigation.ini"
    std::string error;
    std::string text;   // formatted human-readable dump
};

// Lower-cased basename check against the known binary stage .ini file names.
bool is_stage_ini_file(std::string_view fileName);

// Parses `fileName` (full path or basename, case-insensitive) using `data`.
StageIniResult parse_stage_ini(std::string_view fileName, std::span<const std::uint8_t> data);

} // namespace dnt::viewers

#endif // DNT_VIEWERS_STAGE_INI_HPP
