// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ambroise Leclerc
/**
 * @file Main.cpp
 * @brief Entry point: cache management commands and launcher mode.
 */
import std;
import cppmcache.cache;
import cppmcache.store;

namespace {

// The names are those of --print-stats, which other programs read: docs/usage.md lists them, and
// they do not change.
constexpr std::array<std::pair<const char*, const char*>, 10> counters{
    {
     {"hit", "Hits"},
     {"miss", "Misses (compiled, then stored)"},
     {"uncacheable", "Uncacheable (compiled, not stored)"},
     {"passthrough", "Passed through (not cacheable)"},
     {"failed", "Failed compilations"},
     {"remote_hit", "Hits served by the remote cache"},
     {"remote_miss", "Remote cache misses"},
     {"remote_store", "Results stored remotely"},
     {"remote_error", "Remote cache errors"},
     {"damaged_blob", "Damaged blobs removed"},
     }
};

// What a user can do about the most common reasons, shown under them by -s.
constexpr std::array<std::pair<std::string_view, std::string_view>, 4> remedies{
    {
     {"unsupported option /Zi",
         "/Zi writes to a PDB shared by the compilations of a target. /Z7 is cached:"
         " -DCMAKE_MSVC_DEBUG_INFORMATION_FORMAT=Embedded with CMake"},
     {"unsupported option /ZI",
         "/ZI writes to a PDB shared by the compilations of a target. /Z7 is cached:"
         " -DCMAKE_MSVC_DEBUG_INFORMATION_FORMAT=Embedded with CMake"},
     {"unsupported option -E", "preprocessing, such as a dependency scan that RULE_LAUNCH_COMPILE prefixes: nothing to cache"},
     {"unsupported option /E", "preprocessing, such as a dependency scan that RULE_LAUNCH_COMPILE prefixes: nothing to cache"},
     }
};

void usage() {
    std::println("Usage:");
    std::println("  cppmcache [key=value...] <compiler> [arguments...]   compiles through the cache");
    std::println("  cppmcache -s | --show-stats     shows the statistics");
    std::println("  cppmcache --print-stats         statistics in 'name<TAB>value' format");
    std::println("  cppmcache -z | --zero-stats     resets the counters to zero");
    std::println("  cppmcache -c | --cleanup        evicts the least recently used entries if the cache");
    std::println("                                  exceeds CPPMCACHE_MAXSIZE");
    std::println("  cppmcache -C | --clear          empties the cache");
    std::println("  cppmcache --version             shows the version");
    std::println("");
    std::println("Environment: CPPMCACHE_DIR, CPPMCACHE_MAXSIZE, CPPMCACHE_DISABLE, CPPMCACHE_RECACHE, CPPMCACHE_VERIFY, CPPMCACHE_LOG,");
    std::println("             CPPMCACHE_BASEDIR, CPPMCACHE_COMPILERCHECK,");
    std::println("             CPPMCACHE_REMOTE, CPPMCACHE_REMOTE_READ_ONLY, CPPMCACHE_REMOTE_TIMEOUT_MS");
}

std::string mebibytes(std::uintmax_t bytes) {
    return std::format("{:.1f} MiB", static_cast<double>(bytes) / (1024.0 * 1024.0));
}

void showStats(const cppmcache::Store& store, std::uintmax_t maxSize) {
    const auto hits   = store.counter("hit");
    const auto misses = store.counter("miss");
    std::println("Cache directory: {}", store.root().string());
    for (const auto& [name, label] : counters) {
        std::println("{:<32} {:>8}", label, store.counter(name));
    }
    if (hits + misses > 0) {
        std::println("{:<32} {:>7.1f} %", "Hit rate", 100.0 * static_cast<double>(hits) / static_cast<double>(hits + misses));
    }
    const auto [bytes, files] = store.usage();
    std::println("{:<32} {:>8} files, {} of {}", "Cache size", files, mebibytes(bytes), maxSize == 0 ? std::string{"no limit"} : mebibytes(maxSize));
    // Why compilations were not cached, the most frequent reasons first.
    constexpr std::size_t shown = 10;
    for (const auto& [outcome, heading] : {
             std::pair{"passthrough", "Passed through, by reason"},
             std::pair{"uncacheable",    "Uncacheable, by reason"}
    }) {
        const auto reasons = store.reasons(outcome);
        if (reasons.empty()) {
            continue;
        }
        std::println("{}:", heading);
        for (const auto& [reason, count] : reasons | std::views::take(shown)) {
            std::println("  {:<54} {:>8}", reason, count);
            for (const auto& [known, remedy] : remedies) {
                if (reason == known) {
                    std::println("    {}", remedy);
                }
            }
        }
        if (reasons.size() > shown) {
            std::uintmax_t others = 0;
            for (const auto& [reason, count] : reasons | std::views::drop(shown)) {
                others += count;
            }
            std::println("  {:<54} {:>8}", std::format("{} other reasons", reasons.size() - shown), others);
        }
    }
}

}  // namespace

int run(int argc, char** argv) {
    const std::vector<std::string> arguments{argv + 1, argv + argc};
    if (arguments.empty() || arguments.front() == "-h" || arguments.front() == "--help") {
        usage();
        return arguments.empty() ? 1 : 0;
    }
    const cppmcache::Config config = cppmcache::loadConfig();
    const std::string&      first  = arguments.front();
    if (first == "--version" || first == "-V") {
        std::println("cppmcache version {}", CPPMCACHE_VERSION);
        return 0;
    }
    if (first == "-s" || first == "--show-stats") {
        showStats(cppmcache::Store{config.directory}, config.maxSize);
        return 0;
    }
    if (first == "--print-stats") {
        const cppmcache::Store store{config.directory};
        for (const auto& [name, label] : counters) {
            std::println("{}\t{}", name, store.counter(name));
        }
        std::println("cache_size\t{}", store.usage().first);
        std::println("max_size\t{}", config.maxSize);
        for (const char* outcome : {"passthrough", "uncacheable"}) {
            for (const auto& [reason, count] : store.reasons(outcome)) {
                std::println("{}:{}\t{}", outcome, reason, count);
            }
        }
        return 0;
    }
    if (first == "-z" || first == "--zero-stats") {
        cppmcache::Store{config.directory}.zeroCounters();
        return 0;
    }
    if (first == "-c" || first == "--cleanup") {
        cppmcache::Store store{config.directory};
        if (const auto eviction = store.cleanup(config.maxSize)) {
            std::println("Cache size {} before, {} after; {} files removed (limit {})",
                         mebibytes(eviction->before),
                         mebibytes(eviction->after),
                         eviction->removed,
                         config.maxSize == 0 ? std::string{"none"} : mebibytes(config.maxSize));
            return 0;
        }
        std::println(std::cerr, "cppmcache: another process is cleaning the cache up");
        return 1;
    }
    if (first == "-C" || first == "--clear") {
        cppmcache::Store{config.directory}.clear();
        return 0;
    }
    return cppmcache::runCompiler(config, arguments);
}

// An exception that escapes is reported rather than left to terminate the process with no word.
int main(int argc, char** argv) {
    try {
        return run(argc, argv);
    } catch (const std::exception& exception) {
        try {
            std::println(std::cerr, "cppmcache: {}", exception.what());
        } catch (...) {
            return 1;
        }
    } catch (...) {
        return 1;
    }
    return 1;
}
