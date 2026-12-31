#include "pak_repacker.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <system_error>
#include <thread>
#include <unordered_set>
#include <utility>
#include <vector>

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#endif

#include "pak_core.hpp"
#include "pak_error.hpp"
#include "pak_writer.hpp"

namespace pak {
namespace {

std::string lowerAscii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return s;
}

// True when two filesystem paths refer to the same file location (existing or not).
bool sameFilePath(const std::filesystem::path& a, const std::filesystem::path& b) {
    std::error_code e1;
    std::error_code e2;
    const auto ca = std::filesystem::weakly_canonical(a, e1);
    const auto cb = std::filesystem::weakly_canonical(b, e2);
    if (e1 || e2) {
        return false;
    }
    std::string sa = pathToUtf8(ca);
    std::string sb = pathToUtf8(cb);
#ifdef _WIN32
    sa = lowerAscii(std::move(sa)); // Windows paths are case-insensitive
    sb = lowerAscii(std::move(sb));
#endif
    return sa == sb;
}

struct PackItem {
    std::filesystem::path file;
    std::string pakPath; // normalized, leading '\'
};

} // namespace

std::string Stats::toString() const {
    char buf[320];
    const double pct =
        inputBytes == 0 ? 0.0 : 100.0 * static_cast<double>(outputBytes) / static_cast<double>(inputBytes);
    std::snprintf(buf, sizeof(buf),
                  "files=%llu, encryptedStripped=%llu, encryptedOutput=%llu, input=%llu bytes, output=%llu bytes (%.1f%%)",
                  static_cast<unsigned long long>(files), static_cast<unsigned long long>(encryptedStripped),
                  static_cast<unsigned long long>(encryptedOutput), static_cast<unsigned long long>(inputBytes),
                  static_cast<unsigned long long>(outputBytes), pct);
    return std::string(buf);
}

Stats packFolder(const std::filesystem::path& folder, const std::filesystem::path& outputPak, int level, bool encrypt,
                 std::uint32_t keyId) {
    std::error_code ec;
    std::filesystem::path absFolder = std::filesystem::absolute(folder, ec).lexically_normal();
    if (ec) {
        throw PakError("Unable to resolve folder '" + pathToUtf8(folder) + "': " + ec.message());
    }
    // Strip trailing separators (lexically_normal keeps them), but never strip a root path.
    while (absFolder.has_parent_path() && absFolder != absFolder.parent_path() && absFolder.filename().empty()) {
        absFolder = absFolder.parent_path();
    }
    if (!std::filesystem::is_directory(absFolder, ec) || ec) {
        throw PakError("Folder does not exist or is not a directory: " + pathToUtf8(folder));
    }

    // Use the selected folder's parent as the PAK root so the folder name is preserved.
    const std::filesystem::path base = absFolder.has_parent_path() ? absFolder.parent_path() : absFolder;

    std::vector<PackItem> items;
    std::filesystem::recursive_directory_iterator it(absFolder, std::filesystem::directory_options::skip_permission_denied, ec);
    const std::filesystem::recursive_directory_iterator end;
    if (ec) {
        throw PakError("Unable to enumerate folder '" + pathToUtf8(absFolder) + "': " + ec.message());
    }
    for (; it != end; it.increment(ec)) {
        if (ec) {
            throw PakError("Unable to enumerate folder '" + pathToUtf8(absFolder) + "': " + ec.message());
        }
        std::error_code fec;
        if (!it->is_regular_file(fec) || fec) {
            continue;
        }
        const std::filesystem::path fileAbs = std::filesystem::absolute(it->path(), fec).lexically_normal();
        if (fec) {
            throw PakError("Unable to resolve file '" + pathToUtf8(it->path()) + "': " + fec.message());
        }
        if (sameFilePath(fileAbs, outputPak)) {
            continue; // never pack the output PAK into itself
        }
        const std::filesystem::path rel = fileAbs.lexically_relative(base);
        if (rel.empty() || *rel.begin() == "..") {
            throw PakError("Unable to compute PAK path for '" + pathToUtf8(fileAbs) + "' relative to '" + pathToUtf8(base) + "'");
        }
        items.push_back(PackItem{fileAbs, normalizePakPath(pathToUtf8(rel))});
    }
    std::sort(items.begin(), items.end(), [](const PackItem& a, const PackItem& b) { return a.pakPath < b.pakPath; });

    const int lvl = zlib::clampLevel(level);
    Stats stats;
    {
        PakWriter writer(outputPak, lvl);
        writer.create();
        for (const PackItem& item : items) {
            const std::vector<std::uint8_t> data = readFileBytes(item.file);
            if (encrypt) {
                writer.addEncrypted(data.data(), data.size(), item.pakPath, keyId);
                ++stats.encryptedOutput;
            } else {
                writer.add(data.data(), data.size(), item.pakPath, lvl);
            }
            ++stats.files;
            stats.inputBytes += data.size();
            stats.decompressedBytes += data.size();
        }
        writer.finish();
    }
    stats.outputBytes = std::filesystem::file_size(outputPak, ec);
    if (ec) {
        stats.outputBytes = 0;
    }
    return stats;
}

namespace {

std::uint64_t availablePhysicalBytes() {
#ifdef _WIN32
    MEMORYSTATUSEX st{};
    st.dwLength = sizeof(st);
    if (GlobalMemoryStatusEx(&st)) return static_cast<std::uint64_t>(st.ullAvailPhys);
    return 0;
#else
    return 0; // unknown: fall back to CPU-only worker cap
#endif
}

// One batch holds decompressed payloads + prepared blobs for its entries. Cap the batch by
// currently available RAM (and a hard ceiling) so repacking a 425 MB patch never OOMs.
constexpr std::uint64_t kPerWorkerBudget = 32ull << 20; // measured ~24 MiB/worker at level 12 + batch share
constexpr std::uint64_t kMinBatchBytes = 8ull << 20;    // 8 MiB
constexpr std::uint64_t kMaxBatchBytes = 64ull << 20;   // 64 MiB decompressed per batch (saturates workers, bounded heap)
constexpr std::size_t kMaxBatchEntries = 512;

} // namespace

unsigned suggestRepackWorkers() {
    // Optional override for diagnostics / memory-constrained hosts.
    if (const char* env = std::getenv("DNTOOL_REPACK_THREADS")) {
        const long v = std::strtol(env, nullptr, 10);
        if (v > 0) return static_cast<unsigned>(std::min<long>(v, 64));
    }
    unsigned cpu = std::thread::hardware_concurrency();
    if (cpu == 0) cpu = 4;
    cpu = std::min(cpu, 16u);
    const std::uint64_t avail = availablePhysicalBytes();
    if (avail == 0) return std::min(cpu, 4u);
    // Keep at most 40% of available physical memory reserved for worker entry buffers.
    const std::uint64_t byMemory = std::max<std::uint64_t>(1, (avail * 40u / 100u) / kPerWorkerBudget);
    return static_cast<unsigned>(std::min<std::uint64_t>(cpu, byMemory));
}

Stats repack(const std::vector<std::filesystem::path>& inputs, const std::filesystem::path& outputPak, int level,
             bool encrypt, std::uint32_t keyId, unsigned workers) {
    for (const auto& input : inputs) {
        if (sameFilePath(input, outputPak)) {
            throw PakError("Output PAK must differ from the input PAK: " + pathToUtf8(outputPak));
        }
    }

    const int lvl = zlib::clampLevel(level);
    if (workers == 0) workers = suggestRepackWorkers();
    else workers = std::max(1u, workers);
    const std::uint64_t avail = availablePhysicalBytes();
    const std::uint64_t batchCap = avail
        ? std::clamp<std::uint64_t>(avail * 25u / 100u, kMinBatchBytes, kMaxBatchBytes)
        : kMinBatchBytes;

    struct WorkItem {
        const PakFile* pak = nullptr;
        const Entry* entry = nullptr;
        std::string pakPath;
        bool wasEncrypted = false;
    };
    struct Prepared {
        std::vector<std::uint8_t> blob;
        std::uint32_t realSize = 0;
        bool wasEncrypted = false;
    };

    Stats stats;
    std::unordered_set<std::string> seen;
    std::vector<WorkItem> batch;
    std::uint64_t batchBytes = 0;
    std::vector<std::shared_ptr<PakFile>> openPaks;

    auto flushBatch = [&](PakWriter& writer) {
        if (batch.empty()) return;
        std::vector<Prepared> out(batch.size());
        std::atomic<std::size_t> next{0};
        auto worker = [&]() {
            for (;;) {
                const std::size_t i = next.fetch_add(1, std::memory_order_relaxed);
                if (i >= batch.size()) break;
                const WorkItem& w = batch[i];
                std::vector<std::uint8_t> payload;
                w.pak->readSubfile(*w.entry, payload); // empty buffer for tombstones
                Prepared& p = out[i];
                p.realSize = static_cast<std::uint32_t>(payload.size());
                p.wasEncrypted = w.wasEncrypted;
                zlib::Compressor comp(lvl);
                std::vector<std::uint8_t> z = comp.compress(payload.data(), payload.size()); // empty -> valid empty zlib stream
                p.blob = encrypt ? ewaf::encrypt(z.data(), z.size(), keyId) : std::move(z);
            }
        };
        std::vector<std::thread> pool;
        if (batch.size() > 1 && workers > 1) {
            pool.reserve(workers - 1);
            for (unsigned t = 0; t + 1 < workers; ++t) pool.emplace_back(worker);
        }
        worker();
        for (auto& t : pool) t.join();

        // Sequential write: exact PAK layout, blob order and diskOffsets.
        for (std::size_t i = 0; i < batch.size(); ++i) {
            Prepared& p = out[i];
            writer.addPrepared(p.blob.data(), p.blob.size(), batch[i].pakPath, p.realSize);
            ++stats.files;
            stats.decompressedBytes += p.realSize;
            if (encrypt) ++stats.encryptedOutput;
            if (p.wasEncrypted) ++stats.encryptedStripped;
        }
        batch.clear();
        batchBytes = 0;
    };

    {
        PakWriter writer(outputPak, lvl);
        writer.create();
        for (const auto& input : inputs) {
            std::error_code ec;
            const auto inputSize = std::filesystem::file_size(input, ec);
            if (!ec) stats.inputBytes += inputSize;
            auto pakPtr = std::make_shared<PakFile>(PakFile::open(input));
            openPaks.push_back(pakPtr);
            const PakFile& pak = *pakPtr;
            if (workers == 1) {
                // Single-threaded streaming path: only one entry's payload + blob in memory at a time.
                zlib::Compressor comp(lvl);
                std::vector<std::uint8_t> payload, z;
                for (const Entry& e : pak.entries()) {
                    const std::string pakPath = normalizePakPath(e.fullPath);
                    if (!seen.insert(pakPath).second) continue;
                    const bool wasEncrypted = pak.isEncrypted(e);
                    pak.readSubfile(e, payload);
                    z.clear();
                    comp.compress(payload.data(), payload.size(), z);
                    if (encrypt) {
                        auto enc = ewaf::encrypt(z.data(), z.size(), keyId);
                        writer.addPrepared(enc.data(), enc.size(), pakPath, static_cast<std::uint32_t>(payload.size()));
                        ++stats.encryptedOutput;
                    } else {
                        writer.addPrepared(z.data(), z.size(), pakPath, static_cast<std::uint32_t>(payload.size()));
                    }
                    ++stats.files;
                    stats.decompressedBytes += payload.size();
                    if (wasEncrypted) ++stats.encryptedStripped;
                }
                continue;
            }
            for (const Entry& e : pak.entries()) {
                // \foo\bar and foo/bar normalize to the same key; first occurrence wins.
                const std::string pakPath = normalizePakPath(e.fullPath);
                if (!seen.insert(pakPath).second) continue;
                const std::uint64_t sz = e.isTombstone() ? 0 : static_cast<std::uint64_t>(e.decompressedSize);
                if (!batch.empty() && (batch.size() >= kMaxBatchEntries || batchBytes + sz > batchCap)) {
                    flushBatch(writer);
                }
                batch.push_back(WorkItem{&pak, &e, std::move(pakPath), pak.isEncrypted(e)});
                batchBytes += sz;
            }
            flushBatch(writer); // do not hold payloads from two PAKs at once
        }
        writer.finish();
    }

    std::error_code ec;
    stats.outputBytes = std::filesystem::file_size(outputPak, ec);
    if (ec) stats.outputBytes = 0;
    return stats;
}

Stats stripEncryption(const std::vector<std::filesystem::path>& inputs, const std::filesystem::path& outputPak) {
    return repack(inputs, outputPak, zlib::DEFAULT_LEVEL, false);
}

std::vector<std::filesystem::path> resolveInputs(const std::filesystem::path& path) {
    std::vector<std::filesystem::path> out;
    std::error_code ec;
    if (std::filesystem::is_directory(path, ec) && !ec) {
        std::filesystem::directory_iterator it(path, ec);
        const std::filesystem::directory_iterator end;
        if (ec) {
            throw PakError("Unable to list directory '" + pathToUtf8(path) + "': " + ec.message());
        }
        for (; it != end; it.increment(ec)) {
            if (ec) {
                throw PakError("Unable to list directory '" + pathToUtf8(path) + "': " + ec.message());
            }
            std::error_code fec;
            if (!it->is_regular_file(fec) || fec) {
                continue;
            }
            const std::string name = pathToUtf8(it->path().filename());
            if (name.size() >= 4 && lowerAscii(name.substr(name.size() - 4)) == ".pak") {
                out.push_back(it->path());
            }
        }
        std::sort(out.begin(), out.end());
    } else {
        out.push_back(path);
    }
    return out;
}

std::vector<std::filesystem::path> resolveInputs(const std::vector<std::filesystem::path>& paths) {
    std::vector<std::filesystem::path> out;
    for (const auto& p : paths) {
        const auto expanded = resolveInputs(p);
        out.insert(out.end(), expanded.begin(), expanded.end());
    }
    return out;
}

} // namespace pak
