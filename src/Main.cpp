// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ambroise Leclerc
/**
 * @file Main.cpp
 * @brief Entry point: cache management commands and launcher mode.
 */
import std;
import cppmcache.cache;
import cppmcache.http;
import cppmcache.macros;
import cppmcache.process;
import cppmcache.run;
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
constexpr std::array<std::pair<std::string_view, std::string_view>, 5> remedies{
    {
     {"unsupported option /Zi",
         "/Zi writes to a PDB shared by the compilations of a target. /Z7 is cached:"
         " -DCMAKE_MSVC_DEBUG_INFORMATION_FORMAT=Embedded with CMake"},
     {"unsupported option /ZI",
         "/ZI writes to a PDB shared by the compilations of a target. /Z7 is cached:"
         " -DCMAKE_MSVC_DEBUG_INFORMATION_FORMAT=Embedded with CMake"},
     {"unsupported option -E", "preprocessing, such as a dependency scan that RULE_LAUNCH_COMPILE prefixes: nothing to cache"},
     {"unsupported option /E", "preprocessing, such as a dependency scan that RULE_LAUNCH_COMPILE prefixes: nothing to cache"},
     {"the working directory changed",
         "their outputs record the directory. If only debug information does, with GCC or Clang and CPPMCACHE_BASEDIR set,"
         " -ffile-prefix-map=<the base directory>=. removes it (docs/usage.md, \"Sharing a cache between locations\")"},
     }
};

void usage() {
    std::println("Usage:");
    std::println("  cppmcache [key=value...] <compiler> [arguments...]   compiles through the cache");
    std::println("  cppmcache clang-tidy [options] <source> -- <compiler> [arguments...]");
    std::println("                                  analyses through the cache");
    std::println("  cppmcache run [options] -- <command> [arguments...]  caches a command whose inputs and");
    std::println("                                  outputs are declared: --input <file>, --input-list <file>,");
    std::println("                                  --output <file>, --env <name>, --check");
    std::println("  cppmcache -s | --show-stats     shows the statistics");
    std::println("  cppmcache --print-stats         statistics in 'name<TAB>value' format");
    std::println("  cppmcache --show-config         shows each setting, its value and where it comes from");
    std::println("  cppmcache -z | --zero-stats     resets the counters to zero");
    std::println("  cppmcache -c | --cleanup        evicts the least recently used entries if the cache");
    std::println("                                  exceeds CPPMCACHE_MAXSIZE");
    std::println("  cppmcache -C | --clear          empties the cache");
    std::println("  cppmcache -V | --version        shows the version");
    std::println("  cppmcache -h | --help           shows this text");
    std::println("");
    std::println("Settings of one compilation, in front of the compiler (they win over the environment):");
    std::println("  basedir=, compilercheck=, disable=, ignore_comments=, ignore_macros=, log=, recache=");
    std::println("                                  as the variable of the same name after CPPMCACHE_");
    std::println("  extra_files_to_hash=            files added to the key, separated as in the PATH");
    std::println("");
    std::println("Environment:");
    std::println("  CPPMCACHE_DIR                   cache directory");
    std::println("  CPPMCACHE_MAXSIZE               size beyond which the least recently used entries are evicted");
    std::println("  CPPMCACHE_LOG                   file to which each call appends its outcome");
    std::println("  CPPMCACHE_DISABLE               run the compiler directly (0, false, no and off: not set)");
    std::println("  CPPMCACHE_RECACHE               ignore existing entries and replace them (same values)");
    std::println("  CPPMCACHE_VERIFY                check the digest of every blob served (same values)");
    std::println("  CPPMCACHE_BASEDIR               absolute directory under which paths are made relative");
    std::println("  CPPMCACHE_COMPILERCHECK         'content': identify the compiler by its content");
    std::println("  CPPMCACHE_IGNORE_COMMENTS       a header of which only comments changed is the same (0, false, no and off: not set)");
    std::println("  CPPMCACHE_IGNORE_MACROS         macros left out of the key of a unit that does not use them");
    std::println("  CPPMCACHE_REMOTE                URL of a remote cache");
    std::println("  CPPMCACHE_REMOTE_READ_ONLY      fetch from the remote cache, never publish (same values)");
    std::println("  CPPMCACHE_REMOTE_TIMEOUT_MS     time allowed for one remote operation");
    std::println("  CPPMCACHE_REMOTE_COMPRESSION    'zstd': upload blobs compressed");
    std::println("  CPPMCACHE_COMPRESSION           stored blobs: 'zstd', 'none' or 'auto' (default: zstd unless the file system clones)");
    std::println("  CPPMCACHE_REMOTE_CA_CERT        PEM file of the only roots trusted over https");
    std::println("  CPPMCACHE_REMOTE_TOKEN          bearer token (or CPPMCACHE_REMOTE_TOKEN_FILE, a file that holds it)");
    std::println("  CPPMCACHE_REMOTE_USER           user name of Basic authentication");
    std::println("  CPPMCACHE_REMOTE_PASSWORD       its password (or CPPMCACHE_REMOTE_PASSWORD_FILE)");
}

// What a setting that cannot be read said, on the standard error of a management command.
void warnAboutSettings(const cppmcache::Config& config) {
    for (const auto& setting : config.settings) {
        if (!setting.problem.empty()) {
            std::println(std::cerr, "cppmcache: warning: {}: {}", setting.name, setting.problem);
        }
    }
}

void showConfig(const cppmcache::Config& config) {
    for (const auto& setting : config.settings) {
        std::println("{:<32} {:<40} {}", setting.name, setting.value.empty() ? std::string{"(not set)"} : setting.value, setting.source);
        if (!setting.problem.empty()) {
            std::println("{:<32} ! {}", "", setting.problem);
        }
    }
}

std::string mebibytes(std::uintmax_t bytes) {
    return std::format("{:.1f} MiB", static_cast<double>(bytes) / (1024.0 * 1024.0));
}

// Whether a reason says that the value of a macro changed which CPPMCACHE_IGNORE_MACROS could name.
bool blamesMacro(std::string_view reason, const cppmcache::Config& config) {
    constexpr std::string_view changed = ": value changed";
    if (!reason.ends_with(changed) || !(reason.starts_with("option -D") || reason.starts_with("option /D"))) {
        return false;
    }
    const std::string_view name = reason.substr(9, reason.size() - 9 - changed.size());
    return cppmcache::ignorableName(name) && !std::ranges::contains(config.ignoreMacros, name);
}

void showStats(const cppmcache::Store& store, const cppmcache::Config& config) {
    const std::uintmax_t maxSize = config.maxSize;
    const auto           hits    = store.counter("hit");
    const auto           misses  = store.counter("miss");
    std::println("Cache directory: {}", store.root().string());
    if (const auto zeroed = store.countersZeroed()) {
        std::println("Counted since: {:%F %T} UTC", std::chrono::sys_seconds{std::chrono::seconds{*zeroed}});
    }
    for (const auto& [name, label] : counters) {
        std::println("{:<32} {:>8}", label, store.counter(name));
    }
    if (hits + misses > 0) {
        std::println("{:<32} {:>7.1f} %", "Hit rate", 100.0 * static_cast<double>(hits) / static_cast<double>(hits + misses));
    }
    const auto [bytes, files] = store.usage();
    std::println("{:<32} {:>8} files, {} of {}", "Cache size", files, mebibytes(bytes), maxSize == 0 ? std::string{"no limit"} : mebibytes(maxSize));
    const auto evicted = store.evictions();
    if (evicted.entries > 0) {
        std::println("{:<32} {:>8}, {}", "Results evicted", evicted.entries, mebibytes(evicted.bytes));
    }
    if (evicted.current > 0) {
        std::println("This build needs more than CPPMCACHE_MAXSIZE: {} of its own results were evicted. Raise the limit.", evicted.current);
    }
    // Why compilations were not cached, the most frequent reasons first.
    constexpr std::size_t shown = 10;
    for (const auto& [outcome, heading] : {
             std::pair{       "miss",         "Misses, by reason"},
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
        if (config.baseDirectory.empty() && std::ranges::any_of(reasons, [](const auto& reason) {
                return reason.first == "compiled from another directory";
            })) {
            std::println("CPPMCACHE_BASEDIR is not set: builds in different directories share nothing (docs/usage.md, \"Sharing a cache between locations\")");
        }
        if (std::string_view{outcome} == "miss" && std::ranges::any_of(reasons, [&](const auto& reason) {
                return blamesMacro(reason.first, config);
            })) {
            std::println("A macro whose value changes from one build to the next can be left out of the units that do not use it: CPPMCACHE_IGNORE_MACROS "
                         "(docs/usage.md, \"Macros that change with every commit\")");
        }
    }
}

}  // namespace

// Started under a compiler's name, through a link or a copy that comes first in the PATH: every
// argument is the compiler's, `-c` and `-C` included, and the compiler is the next one of that name.
int runAsCompiler(const std::filesystem::path& invoked, std::vector<std::string> arguments) {
    const std::string name = invoked.filename().string();
    if (!cppmcache::enterLink()) {
        std::println(std::cerr, "cppmcache: {} keeps starting itself: the {} found in the PATH runs the link again", name, name);
        return 1;
    }
    const cppmcache::Config config = cppmcache::loadConfig();
    cppmcache::Store        store{config.directory};
    const auto              compiler = cppmcache::findProgram(name, [&](const std::filesystem::path& program) {
        return cppmcache::runsCppmcache(store, program);
    });
    if (!compiler) {
        std::println(std::cerr,
                     "cppmcache: started as {}, and the PATH holds no compiler of that name. To run cppmcache itself, give it a name that "
                     "starts with cppmcache: cppmcache <compiler> …",
                     name);
        return 127;
    }
    arguments.insert(arguments.begin(), compiler->string());
    return cppmcache::runCompiler(config, arguments);
}

int run(int argc, char** argv) {
    const std::vector<std::string> arguments{argv + 1, argv + argc};
    if (argc > 0 && *argv[0] != '\0' && !cppmcache::namesCppmcache(argv[0])) {
        return runAsCompiler(argv[0], arguments);
    }
    if (arguments.empty() || arguments.front() == "-h" || arguments.front() == "--help") {
        usage();
        return arguments.empty() ? 1 : 0;
    }
    cppmcache::Config config = cppmcache::loadConfig();
    // A URL that the remote client would reject is a setting that cannot be read, as far as the
    // user is concerned: the remote cache is not used, and this says why.
    if (!config.remoteUrl.empty() && !cppmcache::parseHttpUrl(config.remoteUrl)) {
        for (auto& setting : config.settings) {
            if (setting.name == "CPPMCACHE_REMOTE") {
                setting.problem = cppmcache::describeRejectedUrl(config.remoteUrl) + ": the remote cache is not used";
                // Whatever such a value holds is not repeated: it may be a credential written in a way
                // that no rule of masking foresees.
                setting.value = "(rejected, not shown)";
            }
        }
    }
    const std::string& first = arguments.front();
    if (first == "--version" || first == "-V") {
        std::println("cppmcache version {}", CPPMCACHE_VERSION);
        return 0;
    }
    if (first == "--show-config") {
        showConfig(config);
        return 0;
    }
    // A compiler is never named like an option: say so, instead of trying to launch it.
    static constexpr std::array<std::string_view, 11>
        options{"-s", "--show-stats", "--print-stats", "-z", "--zero-stats", "-c", "--cleanup", "-C", "--clear", "--version", "-V"};
    if (first.starts_with('-') && !std::ranges::contains(options, first)) {
        std::println(std::cerr, "cppmcache: unknown option {} (see --help)", first);
        return 2;
    }
    if (std::ranges::contains(options, first) && first != "--print-stats" && first != "--version" && first != "-V") {
        warnAboutSettings(config);
    }
    if (first == "-s" || first == "--show-stats") {
        showStats(cppmcache::Store{config.directory}, config);
        return 0;
    }
    if (first == "--print-stats") {
        const cppmcache::Store store{config.directory};
        for (const auto& [name, label] : counters) {
            std::println("{}\t{}", name, store.counter(name));
        }
        std::println("cache_size\t{}", store.usage().first);
        std::println("max_size\t{}", config.maxSize);
        const auto evicted = store.evictions();
        std::println("evicted\t{}", evicted.entries);
        std::println("evicted_bytes\t{}", evicted.bytes);
        std::println("evicted_current_build\t{}", evicted.current);
        std::println("stats_zeroed\t{}", store.countersZeroed().value_or(0));
        for (const char* outcome : {"miss", "passthrough", "uncacheable"}) {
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
            // Run before a build, as the setup action does: what follows is that build's.
            store.markBuild();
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
    if (first == "run") {
        std::string problem;
        const auto  request = cppmcache::parseRun(std::span{arguments}.subspan(1), problem);
        if (!request) {
            std::println(std::cerr, "cppmcache: run: {}", problem);
            return 2;
        }
        return cppmcache::runDeclared(config, *request);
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
