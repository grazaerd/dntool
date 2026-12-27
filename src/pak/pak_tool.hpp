#ifndef PAK_TOOL_HPP
#define PAK_TOOL_HPP

#include <cstdint>
#include <filesystem>
#include <functional>
#include <iosfwd>
#include <string>
#include <string_view>
#include <vector>

#include "pak_core.hpp"

namespace pak {

struct DumpOptions {
    // Optional entry filter; when empty every non-tombstone entry is extracted.
    std::function<bool(const Entry&)> filter;
};

struct DumpStats {
    std::uint64_t total = 0;            // entries inspected
    std::uint64_t written = 0;          // files written
    std::uint64_t skippedTombstone = 0; // zero-length tombstones (diskSize == 0 || decompressedSize == 0)
    std::uint64_t skippedFiltered = 0;  // rejected by the filter
    std::uint64_t bytes = 0;            // decompressed bytes written
};

// Builds an entry filter: plain substring or ECMAScript regex, matched against entry.fileName()
// when fileNameOnly is true, otherwise against entry.fullPath. Case-sensitive (matches the reference).
// Throws PakError for an invalid regex.
std::function<bool(const Entry&)> makeEntryFilter(std::string_view pattern, bool useRegex, bool fileNameOnly = true);

// Case-sensitive substring / ECMAScript regex search over the effective (last-wins) entries of one
// PAK. Returns indices into pak.entries().
std::vector<std::size_t> findEntries(const PakFile& pak, std::string_view pattern, bool useRegex = false,
                                     bool matchFullPath = false);

// Extracts the effective (last-wins, one per path) non-tombstone entries of `pak` into
// destDir/<fullPath> (backslashes become directories). Throws PakError on the first error.
DumpStats dumpPak(const PakFile& pak, const std::filesystem::path& destDir, const DumpOptions& options = {});
DumpStats dumpPak(const std::filesystem::path& pakPath, const std::filesystem::path& destDir,
                  const DumpOptions& options = {});

// Library CLI entry point (independent of any executable's main). args[0] is one of:
//   help | ls | find | dump (alias extract) | pack | repack | strip-enc
// Returns 0 on success, 1 on error. Normal output goes to `out`, errors to `err`.
//   ls file...
//   find [-r] string file
//   dump [-f pattern] [-r] src... dest
//   pack [-l level] [-e] folder output.pak
//   repack [-l level] [-e] src... output.pak
//   strip-enc src... output.pak
// A src argument ending in "/*" or "\*" expands to the .pak files in that directory.
int runCli(const std::vector<std::string>& args, std::ostream& out, std::ostream& err);

} // namespace pak

#endif // PAK_TOOL_HPP
