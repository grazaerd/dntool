#include "pak_tool.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <regex>
#include <sstream>
#include <system_error>

#include "ewaf256.hpp"
#include "pak_repacker.hpp"
#include "pak_writer.hpp"
#include "shader_pack.hpp"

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

bool parseLevelArg(const std::string& arg, int& level, bool& ok) {
    ok = true;
    try {
        std::size_t used = 0;
        const int v = std::stoi(arg, &used);
        if (used != arg.size()) {
            ok = false;
            return false;
        }
        level = v;
    } catch (...) {
        ok = false;
        return false;
    }
    return true;
}

std::filesystem::path relativePathFromPakEntry(std::string_view fullPath) {
    std::filesystem::path rel;
    std::size_t start = 0;
    while (start <= fullPath.size()) {
        std::size_t pos = fullPath.find_first_of("\\/", start);
        if (pos == std::string_view::npos) {
            pos = fullPath.size();
        }
        const std::string_view comp = fullPath.substr(start, pos - start);
        if (!comp.empty() && comp != ".") {
            if (comp == "..") {
                throw PakError("Refusing to extract unsafe PAK path: " + std::string(fullPath));
            }
            rel /= utf8ToPath(comp);
        }
        start = pos + 1;
    }
    return rel;
}

void printHelp(std::ostream& out) {
    out << "Available commands:\n";
    out << "  help\n\tPrints this list\n";
    out << "  ls file...\n\tPrints the file paths in the pak(s)\n";
    out << "  find [-r] string file\n\tFinds all paths in the pak whose file name matches the string (or regex with -r)\n";
    out << "  dump [-f pattern] [-r] src... dest\n\tExtracts all files from the src paks into the dest directory; "
           "a src ending in /* expands to the .pak files in that directory\n";
    out << "  pack [-l level] [-e] folder output.pak\n\tPacks a folder recursively into a .pak using libdeflate "
           "(level 0-12, default 12); -e wraps entries in EwAF256\n";
    out << "  repack [-l level] [-e] src... output.pak\n\tDecrypts EwAF256 entries and recompresses all subfiles "
           "with zlib-turbo; -e re-encrypts. src may be .pak files or directories of .pak files"
        << (kRepackEnabled ? "\n" : " (DISABLED)\n");
    out << "  strip-enc src... output.pak\n\tAlias for repack without encryption (removes EwAF256, level 12)"
        << (kRepackEnabled ? "\n" : " (DISABLED)\n");
    out << "  shaders file.dat [outDir]\n\tInspects/extracts compiled Dragon Nest shader packs (SHD0 DnShaders.dat, SHD1 DnShaders2.dat)\n";
}

std::vector<std::string> expandSources(const std::vector<std::string>& raw) {
    std::vector<std::string> out;
    for (const std::string& s : raw) {
        if (s.size() >= 2 && (s.compare(s.size() - 2, 2, "/*") == 0 || s.compare(s.size() - 2, 2, "\\*") == 0)) {
            const std::filesystem::path dir = utf8ToPath(std::string_view(s).substr(0, s.size() - 2));
            for (const auto& p : resolveInputs(dir)) {
                out.push_back(pathToUtf8(p));
            }
        } else {
            out.push_back(s);
        }
    }
    return out;
}

int cmdLs(const std::vector<std::string>& args, std::ostream& out, std::ostream& err) {
    if (args.size() < 2) {
        err << "Usage: ls file...\n";
        return 1;
    }
    int rc = 0;
    for (std::size_t a = 1; a < args.size(); ++a) {
        try {
            const PakFile pak = PakFile::open(utf8ToPath(args[a]));
            const auto effective = pak.effectiveEntryIndices();
            out << "-- FILE LIST --\n" << args[a] << "\nRead " << effective.size() << " files\n";
            std::vector<const Entry*> sorted;
            sorted.reserve(effective.size());
            for (std::size_t i : effective) {
                sorted.push_back(&pak.entry(i));
            }
            std::sort(sorted.begin(), sorted.end(), [](const Entry* x, const Entry* y) {
                const std::string lx = lowerAscii(x->fullPath);
                const std::string ly = lowerAscii(y->fullPath);
                return lx != ly ? lx < ly : x->fullPath < y->fullPath;
            });
            for (const Entry* e : sorted) {
                out << e->fullPath;
                if (e->isTombstone()) {
                    out << "\t[tombstone]";
                }
                out << "\t" << e->decompressedSize << "\t" << e->diskSize << "\n";
            }
            out << "---------------\n";
        } catch (const std::exception& ex) {
            err << "Error reading " << args[a] << ": " << ex.what() << "\n";
            rc = 1;
        }
    }
    return rc;
}

int cmdFind(const std::vector<std::string>& args, std::ostream& out, std::ostream& err) {
    bool regex = false;
    std::string pattern;
    std::string file;
    if (args.size() == 3) {
        pattern = args[1];
        file = args[2];
    } else if (args.size() == 4 && lowerAscii(args[1]) == "-r") {
        regex = true;
        pattern = args[2];
        file = args[3];
    } else {
        err << "Usage: find [-r] string file\n";
        return 1;
    }
    const PakFile pak = PakFile::open(utf8ToPath(file));
    const auto indices = findEntries(pak, pattern, regex, false);
    out << "Found " << indices.size() << " files\n";
    std::vector<const Entry*> hits;
    hits.reserve(indices.size());
    for (std::size_t i : indices) {
        hits.push_back(&pak.entry(i));
    }
    std::sort(hits.begin(), hits.end(), [](const Entry* x, const Entry* y) {
        const std::string lx = lowerAscii(x->fullPath);
        const std::string ly = lowerAscii(y->fullPath);
        return lx != ly ? lx < ly : x->fullPath < y->fullPath;
    });
    for (const Entry* e : hits) {
        const std::size_t slash = e->fullPath.rfind('\\');
        const std::string name = slash == std::string::npos ? e->fullPath : e->fullPath.substr(slash + 1);
        const std::string dir = slash == std::string::npos ? std::string("\\") : e->fullPath.substr(0, slash);
        out << name << "\n\tin " << dir << "\n";
    }
    return 0;
}

int cmdDump(const std::vector<std::string>& args, std::ostream& out, std::ostream& err) {
    bool regex = false;
    bool find = false;
    bool patternSet = false;
    std::string pattern;
    std::vector<std::string> positional;
    for (std::size_t i = 1; i < args.size(); ++i) {
        const std::string& s = args[i];
        if (s.size() > 1 && s[0] == '-') {
            const std::string flags = s.substr(1);
            for (char c : flags) {
                if (c == 'r') {
                    regex = true;
                    find = true;
                } else if (c == 'f') {
                    find = true;
                } else if (c == 's') {
                    // accepted for CLI compatibility (no deletion prompt here)
                } else if (c == 'd') {
                    err << "Error: option -d (delete destination) is not supported by this CLI helper\n";
                    return 1;
                } else {
                    err << "Unknown option -" << c << "\n";
                    return 1;
                }
            }
        } else if (find && !patternSet) {
            pattern = s;
            patternSet = true;
        } else {
            positional.push_back(s);
        }
    }
    if (positional.size() < 2 || (find && !patternSet)) {
        err << "Usage: dump [-f pattern] [-r] src... dest\n";
        return 1;
    }
    const std::filesystem::path dest = utf8ToPath(positional.back());
    positional.pop_back();
    const std::vector<std::string> sources = expandSources(positional);

    DumpOptions options;
    if (find) {
        options.filter = makeEntryFilter(pattern, regex, true);
    }

    int rc = 0;
    for (const std::string& src : sources) {
        try {
            const PakFile pak = PakFile::open(utf8ToPath(src));
            out << "Dumping " << src << " into " << pathToUtf8(dest) << "\n";
            out << "Read " << pak.fileCount() << " files\n";
            const DumpStats st = dumpPak(pak, dest, options);
            out << "Dumped " << st.written << "/" << st.total << " files (" << st.bytes << " bytes; tombstones skipped="
                << st.skippedTombstone << ", filtered=" << st.skippedFiltered << ")\n";
            out << "Files dumped\n";
        } catch (const std::exception& ex) {
            err << "Error dumping " << src << ": " << ex.what() << "\n";
            rc = 1;
        }
    }
    return rc;
}

int cmdPack(const std::vector<std::string>& args, std::ostream& out, std::ostream& err) {
    int level = zlib::DEFAULT_LEVEL;
    bool encrypt = false;
    std::vector<std::string> positional;
    for (std::size_t i = 1; i < args.size(); ++i) {
        const std::string& arg = args[i];
        if ((lowerAscii(arg) == "-l" || lowerAscii(arg) == "-level") && i + 1 < args.size()) {
            bool ok = false;
            const std::string val = args[++i];
            if (!parseLevelArg(val, level, ok) || !ok) {
                err << "Invalid compression level: " << val << "\n";
                return 1;
            }
        } else if (arg.size() > 2 && lowerAscii(arg.substr(0, 2)) == "-l") {
            bool ok = false;
            if (!parseLevelArg(arg.substr(2), level, ok) || !ok) {
                err << "Invalid compression level: " << arg << "\n";
                return 1;
            }
        } else if (lowerAscii(arg) == "-e") {
            encrypt = true;
        } else if (!arg.empty() && arg[0] != '-') {
            positional.push_back(arg);
        } else {
            err << "Unknown option " << arg << "\n";
            return 1;
        }
    }
    if (positional.size() != 2) {
        err << "Usage: pack [-l level] [-e] folder output.pak\n";
        return 1;
    }
    const auto t0 = std::chrono::steady_clock::now();
    const Stats stats = packFolder(utf8ToPath(positional[0]), utf8ToPath(positional[1]), level, encrypt);
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    out << "Packed " << positional[0] << " -> " << positional[1] << ": " << stats.toString() << " (" << ms << " ms)\n";
    return 0;
}

int cmdRepack(const std::vector<std::string>& args, std::ostream& out, std::ostream& err, bool stripOnly) {
    if (!kRepackEnabled) {
        err << kRepackDisabledMessage << "\n";
        return 1;
    }
    int level = zlib::DEFAULT_LEVEL;
    bool encrypt = false;
    std::vector<std::string> positional;
    for (std::size_t i = 1; i < args.size(); ++i) {
        const std::string& arg = args[i];
        if ((lowerAscii(arg) == "-l" || lowerAscii(arg) == "-level") && i + 1 < args.size()) {
            bool ok = false;
            const std::string val = args[++i];
            if (!parseLevelArg(val, level, ok) || !ok) {
                err << "Invalid compression level: " << val << "\n";
                return 1;
            }
        } else if (arg.size() > 2 && lowerAscii(arg.substr(0, 2)) == "-l") {
            bool ok = false;
            if (!parseLevelArg(arg.substr(2), level, ok) || !ok) {
                err << "Invalid compression level: " << arg << "\n";
                return 1;
            }
        } else if (lowerAscii(arg) == "-e" && !stripOnly) {
            encrypt = true;
        } else if (!arg.empty() && arg[0] != '-') {
            positional.push_back(arg);
        } else {
            err << "Unknown option " << arg << "\n";
            return 1;
        }
    }
    if (positional.size() < 2) {
        err << "Usage: repack [-l level] [-e] src... output.pak\n";
        return 1;
    }
    const std::filesystem::path output = utf8ToPath(positional.back());
    positional.pop_back();
    const std::vector<std::string> sources = expandSources(positional);
    std::vector<std::filesystem::path> inputs;
    for (const std::string& s : sources) {
        const auto expanded = resolveInputs(utf8ToPath(s));
        inputs.insert(inputs.end(), expanded.begin(), expanded.end());
    }
    if (inputs.empty()) {
        err << "No .pak files found in inputs\n";
        return 1;
    }
    const auto t0 = std::chrono::steady_clock::now();
    const Stats stats = stripOnly ? stripEncryption(inputs, output) : repack(inputs, output, level, encrypt);
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    out << "Repacked " << inputs.size() << " input(s) -> " << pathToUtf8(output) << ": " << stats.toString() << " (" << ms
        << " ms)\n";
    return 0;
}

} // namespace

std::function<bool(const Entry&)> makeEntryFilter(std::string_view pattern, bool useRegex, bool fileNameOnly) {
    const std::string pat(pattern);
    if (useRegex) {
        std::regex re;
        try {
            re = std::regex(pat, std::regex::ECMAScript);
        } catch (const std::regex_error& ex) {
            throw PakError("Invalid regex '" + pat + "': " + ex.what());
        }
        return [re = std::move(re), fileNameOnly](const Entry& e) {
            const std::string name = fileNameOnly ? std::string(e.fileName()) : e.fullPath;
            return std::regex_search(name, re);
        };
    }
    return [pat, fileNameOnly](const Entry& e) {
        const std::string_view hay = fileNameOnly ? e.fileName() : std::string_view(e.fullPath);
        return hay.find(pat) != std::string_view::npos;
    };
}

std::vector<std::size_t> findEntries(const PakFile& pak, std::string_view pattern, bool useRegex, bool matchFullPath) {
    // Finds entries: searches the directory tree, i.e. the effective (last-wins)
    // entry for each path, and matches the file name only unless matchFullPath is set.
    const auto filter = makeEntryFilter(pattern, useRegex, !matchFullPath);
    std::vector<std::size_t> hits;
    for (std::size_t i : pak.effectiveEntryIndices()) {
        if (filter(pak.entry(i))) {
            hits.push_back(i);
        }
    }
    return hits;
}

DumpStats dumpPak(const PakFile& pak, const std::filesystem::path& destDir, const DumpOptions& options) {
    // Dumps entries: walks the tree (effective entries, last record wins per path),
    // skips zero-length tombstones, and extracts everything else.
    DumpStats stats;
    std::vector<std::uint8_t> data; // reused buffer, never caches more than one subfile
    for (std::size_t i : pak.effectiveEntryIndices()) {
        const Entry& e = pak.entry(i);
        ++stats.total;
        if (e.isTombstone()) {
            ++stats.skippedTombstone;
            continue;
        }
        if (options.filter && !options.filter(e)) {
            ++stats.skippedFiltered;
            continue;
        }
        pak.readSubfile(e, data);
        const std::filesystem::path outFile = destDir / relativePathFromPakEntry(e.fullPath);
        writeFileBytes(outFile, data.data(), data.size(), true);
        ++stats.written;
        stats.bytes += data.size();
    }
    return stats;
}

DumpStats dumpPak(const std::filesystem::path& pakPath, const std::filesystem::path& destDir, const DumpOptions& options) {
    const PakFile pak = PakFile::open(pakPath);
    return dumpPak(pak, destDir, options);
}

int runCli(const std::vector<std::string>& args, std::ostream& out, std::ostream& err) {
    if (args.empty()) {
        printHelp(out);
        return 0;
    }
    const std::string cmd = lowerAscii(args[0]);
    try {
        if (cmd == "help" || cmd == "h" || cmd == "-h" || cmd == "--help" || cmd == "-?" || cmd == "/?" || cmd == "/h") {
            printHelp(out);
            return 0;
        }
        if (cmd == "ls") {
            return cmdLs(args, out, err);
        }
        if (cmd == "find") {
            return cmdFind(args, out, err);
        }
        if (cmd == "dump" || cmd == "extract") {
            return cmdDump(args, out, err);
        }
        if (cmd == "pack") {
            return cmdPack(args, out, err);
        }
        if (cmd == "repack") {
            return cmdRepack(args, out, err, false);
        }
        if (cmd == "strip-enc") {
            return cmdRepack(args, out, err, true);
        }
        if (cmd == "shaders") {
            return runShadersCli(args, out, err);
        }
        err << "Unknown command \"" << args[0] << "\". Try \"help\"\n";
        return 1;
    } catch (const std::exception& ex) {
        err << "Error: " << ex.what() << "\n";
        return 1;
    }
}

} // namespace pak
