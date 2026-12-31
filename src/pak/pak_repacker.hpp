#ifndef PAK_REPACKER_HPP
#define PAK_REPACKER_HPP

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "ewaf256.hpp"
#include "zlib_codec.hpp"

namespace pak {

// Feature switch: repack / strip-encryption is disabled in both the GUI and CLI.
// The implementation stays in tree; flipping this to true re-enables every entry point.
inline constexpr bool kRepackEnabled = false;
inline constexpr const char* kRepackDisabledMessage = "Repack / strip-encryption is currently disabled";

// Result counters for packFolder / repack / stripEncryption (PakRepacker.Stats + extras).
struct Stats {
    std::uint64_t files = 0;             // entries written to the output PAK
    std::uint64_t encryptedStripped = 0; // input entries that were EwAF256-encrypted (regardless of output mode)
    std::uint64_t encryptedOutput = 0;   // output entries written with EwAF256 wrapping
    std::uint64_t inputBytes = 0;        // packFolder: sum of source file sizes; repack: sum of input .pak sizes
    std::uint64_t outputBytes = 0;       // final size of the output PAK file
    std::uint64_t decompressedBytes = 0; // sum of uncompressed payload sizes written

    std::string toString() const;
};

// Packs a folder recursively into `outputPak` using libdeflate zlib compression.
// The selected folder's PARENT is used as the PAK root so the selected folder name is preserved:
// selecting "...\DNresource\resource" produces "\resource\ui\..." entry paths.
// `level` is clamped to 0..12 (default 12). When `encrypt` is true every entry is wrapped in
// EwAF256 with `keyId` (default 0x9BA1A303). Files are added sorted by PAK path.
Stats packFolder(const std::filesystem::path& folder, const std::filesystem::path& outputPak,
                 int level = zlib::DEFAULT_LEVEL, bool encrypt = false, std::uint32_t keyId = ewaf::DEFAULT_KEY_ID);

// Recommended parallel worker count for repack/strip based on CPU logical threads and currently
// available physical memory (bounded to keep in-flight entry buffers within a safe RAM budget).
unsigned suggestRepackWorkers();

// Reads one or more PAKs (plain or EwAF256-encrypted), decrypts and decompresses every entry and
// recompresses it with zlib-turbo at `level` using `suggestRepackWorkers()` worker threads and
// bounded-memory batches, preserving exact entry order and disk offsets. Duplicate paths across (or within) inputs are
// resolved first-wins: the first occurrence is kept. `outputPak` must not be one of the inputs.
// encrypt == false strips all EwAF256 wrapping; encrypt == true re-encrypts with `keyId`.
// `workers`: 0 = auto (suggestRepackWorkers, CPU + available RAM), 1 = single-threaded (lowest RAM).
Stats repack(const std::vector<std::filesystem::path>& inputs, const std::filesystem::path& outputPak,
             int level = zlib::DEFAULT_LEVEL, bool encrypt = false, std::uint32_t keyId = ewaf::DEFAULT_KEY_ID,
             unsigned workers = 0);

// repack(inputs, outputPak, 12, false): removes EwAF256 encryption and recompresses at level 12.
Stats stripEncryption(const std::vector<std::filesystem::path>& inputs, const std::filesystem::path& outputPak);

// Expands `path`: a directory yields its *.pak files (case-insensitive extension) sorted by path;
// anything else yields the path itself.
std::vector<std::filesystem::path> resolveInputs(const std::filesystem::path& path);
// Expands each input in order (directories expanded, duplicates are not removed).
std::vector<std::filesystem::path> resolveInputs(const std::vector<std::filesystem::path>& paths);

} // namespace pak

#endif // PAK_REPACKER_HPP
