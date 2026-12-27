// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ambroise Leclerc
/**
 * @file Cache.cppm
 * @brief Orchestration of a call: manifest key, lookup, restoration or compilation then storage.
 */
export module cppmcache.cache;

import std;
import cppmcache.args;
import cppmcache.comments;
import cppmcache.driver;
import cppmcache.explain;
import cppmcache.files;
import cppmcache.hash;
import cppmcache.macros;
import cppmcache.process;
import cppmcache.proto;
import cppmcache.reapi;
import cppmcache.remote;
import cppmcache.http;
import cppmcache.store;
import cppmcache.tidy;

namespace fs = std::filesystem;

using namespace std::string_view_literals;

export namespace cppmcache {

// A manifest entry describes a set of inputs already encountered for a given manifest key.
struct ManifestEntry {
    struct Dependency {
        std::string path;  // as written by the compiler, relative to the working directory or absolute
        Digest      digest;
        // Known only through an imported BMI, which records its path: the compiler reads it there
        // without any search, so that nothing can shadow it, and tests nothing in it.
        bool recordedByBmi = false;
        // The digest of its code without the comments that end a line, where CPPMCACHE_IGNORE_COMMENTS is
        // set and the unit allows it: a header with this digest is as good as the one read.
        std::string code{};
        friend bool operator==(const Dependency&, const Dependency&) = default;
    };
    struct Import {
        std::string name;
        Digest      digest;
        bool        direct                                   = false;  // imported by the unit itself, and not by an imported module
        friend bool operator==(const Import&, const Import&) = default;
    };

    std::vector<Dependency>  dependencies;
    std::vector<Import>      imports;
    std::vector<std::string> provides;
    // Files that existed, when the entry was made, where a header shadowing one of the dependencies
    // would be, or where a header tested with __has_include would be found. The entry is valid only
    // while exactly these exist there: one that appears can win an include or turn a test true, and
    // one that disappears can turn a test false without being a dependency.
    std::vector<std::string> knownShadows;
    // MSVC: the module the unit provides, as /sourceDependencies names it. The BMI is the
    // /ifcOutput of the command, so the name is needed only to write that report on a hit.
    std::string reportedModule;
    // MSVC: the header of each header unit imported, as its report names it, by module name.
    std::vector<std::pair<std::string, std::string>> headerUnitHeaders;
    // The macros of CPPMCACHE_IGNORE_MACROS that the command defines and this unit uses, with the
    // digest of their definitions. One that is not here is used by no file the compilation read.
    std::vector<std::pair<std::string, Digest>> usedMacros;
    // clang-tidy: the configuration files in effect for the files read, and those the command names. The
    // entry is valid only while exactly these are there.
    std::vector<std::pair<std::string, Digest>> configurations;

    friend bool operator==(const ManifestEntry&, const ManifestEntry&) = default;
};

std::string encodeManifest(const std::vector<ManifestEntry>& entries) {
    ProtoWriter manifest;
    for (const auto& entry : entries) {
        ProtoWriter writer;
        for (const auto& dependency : entry.dependencies) {
            ProtoWriter item;
            item.bytes(1, dependency.path);
            item.message(2, encodeDigest(dependency.digest));
            item.varint(3, dependency.recordedByBmi ? 1 : 0);
            if (!dependency.code.empty()) {
                item.bytes(4, dependency.code);
            }
            writer.message(1, item.take());
        }
        for (const auto& import : entry.imports) {
            ProtoWriter item;
            item.bytes(1, import.name);
            item.message(2, encodeDigest(import.digest));
            item.varint(3, import.direct ? 1 : 0);
            writer.message(2, item.take());
        }
        for (const auto& name : entry.provides) {
            writer.message(3, name);
        }
        for (const auto& path : entry.knownShadows) {
            writer.message(4, path);
        }
        if (!entry.reportedModule.empty()) {
            writer.message(5, entry.reportedModule);
        }
        for (const auto& [name, header] : entry.headerUnitHeaders) {
            ProtoWriter item;
            item.bytes(1, name);
            item.bytes(2, header);
            writer.message(6, item.take());
        }
        for (const auto& [name, definition] : entry.usedMacros) {
            ProtoWriter item;
            item.bytes(1, name);
            item.message(2, encodeDigest(definition));
            writer.message(7, item.take());
        }
        for (const auto& [path, digest] : entry.configurations) {
            ProtoWriter item;
            item.bytes(1, path);
            item.message(2, encodeDigest(digest));
            writer.message(8, item.take());
        }
        manifest.message(1, writer.take());
    }
    return manifest.take();
}

std::vector<ManifestEntry> decodeManifest(std::string_view encoded) {
    std::vector<ManifestEntry> entries;
    ProtoReader                manifest{encoded};
    while (const auto entryField = manifest.next()) {
        if (entryField->number != 1 || entryField->wire != 2) {
            continue;
        }
        ManifestEntry entry;
        bool          valid = true;
        ProtoReader   reader{entryField->data};
        while (const auto field = reader.next()) {
            if (field->wire != 2) {
                continue;
            }
            if (field->number == 3) {
                entry.provides.emplace_back(field->data);
                continue;
            }
            if (field->number == 4) {
                entry.knownShadows.emplace_back(field->data);
                continue;
            }
            if (field->number == 5) {
                entry.reportedModule = field->data;
                continue;
            }
            if (field->number == 6) {
                std::pair<std::string, std::string> unit;
                ProtoReader                         item{field->data};
                while (const auto part = item.next()) {
                    if (part->wire == 2 && part->number == 1) {
                        unit.first = part->data;
                    } else if (part->wire == 2 && part->number == 2) {
                        unit.second = part->data;
                    }
                }
                valid = valid && item.ok();
                entry.headerUnitHeaders.push_back(std::move(unit));
                continue;
            }
            std::string text;
            std::string code;
            Digest      digest;
            bool        flag = false;
            ProtoReader item{field->data};
            while (const auto part = item.next()) {
                if (part->number == 1 && part->wire == 2) {
                    text = part->data;
                } else if (part->number == 2 && part->wire == 2) {
                    if (const auto decoded = decodeDigest(part->data)) {
                        digest = *decoded;
                    } else {
                        valid = false;
                    }
                } else if (part->number == 3 && part->wire == 0) {
                    flag = part->value != 0;
                } else if (part->number == 4 && part->wire == 2) {
                    code = part->data;
                }
            }
            valid = valid && item.ok();
            if (field->number == 7) {
                entry.usedMacros.emplace_back(std::move(text), std::move(digest));
            } else if (field->number == 8) {
                entry.configurations.emplace_back(std::move(text), std::move(digest));
            } else if (field->number == 1) {
                entry.dependencies.push_back({std::move(text), std::move(digest), flag, std::move(code)});
            } else if (field->number == 2) {
                entry.imports.push_back({std::move(text), std::move(digest), flag});
            }
        }
        if (valid && reader.ok()) {
            entries.push_back(std::move(entry));
        }
    }
    return manifest.ok() ? entries : std::vector<ManifestEntry>{};
}

}  // namespace cppmcache

namespace cppmcache {

// "8": entries made before date and time macros were found by token pasting, in macro definitions
// of the command line and after a splice in a raw string could serve an object that uses one, and
// are not read. ("7": entries made before tested headers were recorded among the known shadows. "8": entries made
// before .incbin was looked for, whose object may hold an old version of the file. "9": entries made
// before `__has_embed` and embedded names were looked at, whose places are not watched.)
constexpr std::string_view formatVersion      = "10";
constexpr std::size_t      maxManifestEntries = 32;

#ifdef _WIN32
constexpr bool onWindows = true;
#else
constexpr bool onWindows = false;
#endif

// Environment variables that influence the compiler's output.
constexpr std::array<const char*, 18> hashedEnvironment{"CPATH",
                                                        "C_INCLUDE_PATH",
                                                        "CPLUS_INCLUDE_PATH",
                                                        "OBJC_INCLUDE_PATH",
                                                        "SOURCE_DATE_EPOCH",
                                                        "GCC_EXEC_PREFIX",
                                                        "COMPILER_PATH",
                                                        "LANG",
                                                        "LC_ALL",
                                                        "LC_MESSAGES",
                                                        "LC_CTYPE",
                                                        "GCC_COLORS",
                                                        "CCC_OVERRIDE_OPTIONS",
                                                        "INCLUDE",
                                                        "VSLANG",
                                                        "SDKROOT",
                                                        "CLANG_NO_DEFAULT_CONFIG",
                                                        "MACOSX_DEPLOYMENT_TARGET"};

fs::path absoluteNormal(const fs::path& cwd, const fs::path& path) {
    return (path.is_absolute() ? path : cwd / path).lexically_normal();
}

// Name, in the input tree of an Action, of a file that is not relocatable: its absolute path.
std::string virtualSource(const fs::path& absolute) {
    return "src/" + absolute.generic_string();
}

void emit(std::ostream& stream, std::string_view text) {
    if (!text.empty()) {
        stream.write(text.data(), static_cast<std::streamsize>(text.size()));
        stream.flush();
    }
}

bool writeText(const fs::path& path, std::string_view text) {
    std::error_code error;
    if (path.has_parent_path()) {
        fs::create_directories(path.parent_path(), error);
    }
    std::ofstream output{extendedPath(path), std::ios::binary | std::ios::trunc};
    output.write(text.data(), static_cast<std::streamsize>(text.size()));
    output.close();
    return !output.fail();
}

// A generator seeded once per process, for names that must not collide with existing files.
std::mt19937_64& randomEngine() {
    static std::mt19937_64 engine{(static_cast<std::uint64_t>(std::random_device{}()) << 32) ^ std::random_device{}()};
    return engine;
}

// Directories supplied by the environment are project directories too. An empty component denotes
// the working directory, as it does for GCC and Clang.
std::vector<std::string> environmentIncludeDirectories() {
    std::vector<std::string> directories;
#ifdef _WIN32
    constexpr char separator = ';';
#else
    constexpr char separator = ':';
#endif
    for (const char* name : {"CPATH", "C_INCLUDE_PATH", "CPLUS_INCLUDE_PATH", "OBJC_INCLUDE_PATH"}) {
        if (const auto value = environment(name)) {
            if (value->empty()) {
                directories.emplace_back(".");
                continue;
            }
            for (const auto part : std::views::split(std::string_view{*value}, separator)) {
                directories.emplace_back(part.empty() ? "." : std::string{part.begin(), part.end()});
            }
        }
    }
    return directories;
}

// Whether two paths name the same file: the same spelling once made comparable, or the same file
// on disk, which two spellings of a path can lead to.
bool sameFile(const fs::path& left, const fs::path& right) {
    if (comparablePath(left) == comparablePath(right)) {
        return true;
    }
    std::error_code error;
    return fs::equivalent(left, right, error) && !error;
}

// Name, in the input tree of an Action, of an imported module. The name of a header unit is the path
// of its header, which the tree would read as directories: it is named by its digest instead.
std::string moduleTreeName(std::string_view prefix, const std::string& name) {
    if (isHeaderUnitName(name)) {
        return std::format("{}-header-unit/{}", prefix, digestOf(name).hash);
    }
    return std::format("{}/{}", prefix, name);
}

// Everything that is common to lookup and storage for a given call.
struct Context {
    // Why the compilation was given up for the compiler alone, when the cache directory could not
    // hold its output: the capture files could not be created, or the disk filled up and the output
    // may be incomplete. The compiler is then run without the cache.
    std::string               abandoned;
    Store&                    store;
    const Config&             config;
    fs::path                  cwd;
    CompilerKind              kind   = CompilerKind::unknown;
    RemoteCache*              remote = nullptr;     // remote cache, when one is configured and usable
    std::optional<SearchPath> searchPath{};         // include search path of the command, once asked for
    bool                      searchPathAsked = false;
    fs::path                  baseDirectory{};      // relocation base, empty when relocation is off
    std::vector<std::string>  mappedDirectories{};  // old directories of the prefix maps relocated in the key
    std::vector<std::string>  compileCommand{};     // the command to run on a miss
    std::vector<std::string>  launchPrefix{};       // the scanner that the command is handed to, if any
    std::vector<std::string>  tidyCommand{};        // the whole clang-tidy command, if it is one
    std::vector<std::string>  tidyFiles{};          // the files that its options name
    Invocation                invocation{};
    ModuleMap                 modules{};
    fs::path                  sourceAbsolute{};
    Digest                    sourceDigest{};
    Command                   command{};
    Digest                    commandDigest{};
    std::vector<NameValue>    platform{};
    std::string               manifestKey{};
    // The macros that the command defines and that can be left out of its key, with the digest of their
    // definitions: those of CPPMCACHE_IGNORE_MACROS, and those that hold a path of the project.
    std::map<std::string, Digest> ignorable{};
    // CPPMCACHE_IGNORE_COMMENTS is set, and nothing in the command has the comments of a header matter.
    bool codeOnly = false;
    // The output that a matching entry holds and that could not be written, which makes the call a miss.
    std::string unrestored{};
    // Where the time of the call went, phase by phase, for the log.
    std::chrono::system_clock::time_point startedAt  = std::chrono::system_clock::now();
    std::chrono::steady_clock::time_point started    = std::chrono::steady_clock::now();
    std::chrono::steady_clock::time_point phaseStart = started;
    std::string                           timings{};

    // Ends the current phase of the call and records its duration under `name`.
    void phase(std::string_view name) {
        const auto now = std::chrono::steady_clock::now();
        timings       += std::format(" {}={:.1f}", name, std::chrono::duration<double, std::milli>(now - phaseStart).count());
        phaseStart     = now;
    }

    // One line per call: the time the call started, in UTC, the outcome, the object, the detail,
    // then the total time and the time of each phase, in milliseconds.
    void log(std::string_view outcome, std::string_view detail = {}, std::string_view last = {}) const {
        if (config.log.empty()) {
            return;
        }
        const double total = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
        const auto   start = std::chrono::floor<std::chrono::milliseconds>(startedAt);
        // In one write, so that the lines of concurrent compilations do not overwrite each other.
        appendText(config.log,
                   std::format("{:%FT%TZ}\t{}\t{}\t{}\ttotal={:.1f}{}{}{}\n",
                               start,
                               outcome,
                               invocation.object,
                               detail,
                               total,
                               timings,
                               last.empty() ? "" : "\t",
                               last));
    }

    // Name of an input file in the tree of an Action. A file under the relocation base is named by
    // its path relative to the working directory, so the tree is the same wherever the project is.
    std::string treePath(const std::string& path) const {
        const fs::path absolute = absoluteNormal(cwd, path);
        if (const auto relative = relocatablePath(absolute.generic_string(), cwd, baseDirectory)) {
            return "rel/" + *relative;
        }
        return virtualSource(absolute);
    }

    // A file whose path a relocated prefix map rewrites although it lies outside the map's
    // directory: the object then depends on where the checkout is, which the key does not say.
    std::optional<std::string> mappedOutside(const std::vector<std::string>& paths) const {
        for (const auto& path : paths) {
            const std::string absolute = absoluteNormal(cwd, path).generic_string();
            for (const auto& directory : mappedDirectories) {
                if (mapsOutside(directory, absolute)) {
                    return path;
                }
            }
        }
        return std::nullopt;
    }

    // The form in which a dependency path is recorded in a manifest: relative when it is relocatable.
    std::string storedPath(const std::string& path) const {
        return relocatablePath(path, cwd, baseDirectory).value_or(path);
    }

    // Digest of the REAPI Action corresponding to a manifest entry.
    std::pair<Action, Digest> action(const ManifestEntry& entry) const {
        InputTree tree;
        tree.add(treePath(invocation.source), sourceDigest);
        for (const auto& dependency : entry.dependencies) {
            tree.add(treePath(dependency.path), dependency.digest);
        }
        for (const auto& import : entry.imports) {
            tree.add(moduleTreeName("bmi", import.name), import.digest);
        }
        // GCC writes into a BMI the path of every BMI it imports, and an importer of that BMI loads
        // the modules it imports in turn from there, not from its own module map. A BMI compiled in
        // one target therefore points to the BMIs of that target: restored into another target, it
        // would make its importers read files that may not exist, or be stale. Where a unit provides
        // a module, the paths of its imports are part of its action, as the module map spells them
        // and GCC records them: relative ones are the same in every checkout, absolute ones are not,
        // even under the relocation base.
        if (kind == CompilerKind::gcc && !entry.provides.empty()) {
            for (const auto& import : entry.imports) {
                if (const auto found = modules.files.find(import.name); found != modules.files.end()) {
                    tree.add(moduleTreeName("bmi-path", import.name), digestOf(found->second));
                }
            }
        }
        for (const auto& [name, definition] : entry.usedMacros) {
            tree.add("macro/" + name, definition);
        }
        for (const auto& [path, digest] : entry.configurations) {
            tree.add("configuration/" + treePath(path), digest);
        }
        // Whether a tested header exists changes the object without changing any dependency: two
        // entries that differ only there must not share an ActionResult. Only existence matters, so
        // each such file is an empty entry of the tree.
        static const Digest present = digestOf("");
        for (const auto& path : entry.knownShadows) {
            tree.add("present/" + treePath(path), present);
        }
        Action result{digestOf(fullCommand(entry).encode()), tree.rootDigest(), platform};
        Digest digest = digestOf(result.encode());
        return {std::move(result), std::move(digest)};
    }

    Command fullCommand(const ManifestEntry& entry) const {
        Command full = command;
        if (writesObject()) {
            full.outputPaths.emplace_back("obj");
        }
        if (invocation.scan == Scan::gcc || invocation.scan == Scan::msvc) {
            full.outputPaths.emplace_back("ddi");
        }
        if (invocation.splitDwarf) {
            full.outputPaths.emplace_back("dwo");
        }
        if (invocation.coverageNotes) {
            full.outputPaths.emplace_back("gcno");
        }
        if (invocation.createsMsvcPch) {
            full.outputPaths.emplace_back("pch");
        }
        for (const auto& name : entry.provides) {
            full.outputPaths.push_back("bmi/" + name);
        }
        if (!invocation.moduleOutput.empty()) {
            full.outputPaths.emplace_back("bmi");
        }
        return full;
    }

    // -fmodule-only writes the BMI alone, and of the scans only GCC's writes a file in the place of
    // the object, its preprocessed text.
    bool writesObject() const {
        return !invocation.moduleOnly && (invocation.scan == Scan::none || invocation.scan == Scan::gcc);
    }

    bool tidy() const {
        return invocation.scan == Scan::tidy;
    }

    // Output path of a file of the ActionResult in the current command.
    std::optional<fs::path> outputPath(std::string_view logical) const {
        if (logical == "obj") {
            return cwd / invocation.object;
        }
        if (logical == "ddi" && !invocation.scanOutput.empty()) {
            return cwd / invocation.scanOutput;
        }
        if (logical == "pch" && invocation.createsMsvcPch) {
            return absoluteNormal(cwd, invocation.msvcPch);
        }
        if (logical == "dwo" || logical == "gcno") {
            return cwd / besideObject(invocation.object, logical == "dwo" ? ".dwo" : ".gcno");
        }
        if (logical == "bmi" && !invocation.moduleOutput.empty()) {
            return absoluteNormal(cwd, invocation.moduleOutput);
        }
        if (logical.starts_with("bmi/")) {
            if (const auto found = modules.files.find(std::string{logical.substr(4)}); found != modules.files.end()) {
                return absoluteNormal(cwd, found->second);
            }
        }
        return std::nullopt;
    }

    // Whether a file lies in a system directory that -MMD leaves out. GCC decides by how a header
    // was found, which the dependency file does not say: only the compiler's own directories count,
    // those of the search path that neither the command nor the environment names. A header under a
    // directory the command names, -isystem ones included, or beside the source, is always listed,
    // which can only add a dependency.
    bool systemHeader(const std::string& path) const {
        if (!searchPath) {
            return false;
        }
        std::vector<fs::path> named{comparablePath(sourceAbsolute.parent_path())};
        for (const auto& list : {invocation.includeDirectories, environmentIncludeDirectories()}) {
            for (const auto& directory : list) {
                named.push_back(comparablePath(absoluteNormal(cwd, directory)));
            }
        }
        const fs::path file   = comparablePath(absoluteNormal(cwd, path));
        const auto     inside = [&](const fs::path& directory) {
            const fs::path relative = file.lexically_relative(directory);
            return !relative.empty() && *relative.begin() != "..";
        };
        if (std::ranges::any_of(named, inside)) {
            return false;
        }
        for (const auto& list : {std::cref(searchPath->quote), std::cref(searchPath->angle)}) {
            for (const auto& directory : list.get()) {
                const fs::path system = comparablePath(absoluteNormal(cwd, directory));
                if (!std::ranges::contains(named, system) && inside(system)) {
                    return true;
                }
            }
        }
        return false;
    }

    // Writes the dependency file the command asks for. Returns false if it could not be written.
    bool writeDepfile(const ManifestEntry& entry) const {
        if (invocation.depfile.empty()) {
            return true;
        }
        if (kind == CompilerKind::msvc) {
            const auto native = [&](const std::string& path) {
                // The report is UTF-8, whatever the code page of the process.
                const std::u8string text = absoluteNormal(cwd, path).make_preferred().u8string();
                return std::string{text.begin(), text.end()};
            };
            std::vector<std::string> includes;
            for (const auto& dependency : entry.dependencies) {
                includes.push_back(native(dependency.path));
            }
            std::vector<std::pair<std::string, std::string>> imported;
            std::vector<std::pair<std::string, std::string>> units;
            for (const auto& import : entry.imports) {
                // A header unit is named by its header, the path MSVC reports it under.
                if (std::ranges::contains(invocation.unnamedModuleFiles, import.name)) {
                    const auto reported = std::ranges::find(entry.headerUnitHeaders, import.name, &std::pair<std::string, std::string>::first);
                    units.emplace_back(native(reported == entry.headerUnitHeaders.end() ? import.name : reported->second),
                                       native(modules.files.at(import.name)));
                } else {
                    imported.emplace_back(import.name, native(modules.files.at(import.name)));
                }
            }
            return writeText(cwd / invocation.depfile, renderSourceDependencies(native(invocation.source), includes, entry.reportedModule, imported, units));
        }
        std::vector<std::string> prerequisites{invocation.source};
        for (const auto& dependency : entry.dependencies) {
            if (!invocation.systemHeadersOmitted || !systemHeader(dependency.path)) {
                prerequisites.push_back(dependency.path);
            }
        }
        std::vector<std::string>                         direct;
        std::vector<std::pair<std::string, std::string>> provided;
        if (kind == CompilerKind::clang) {
            // Clang lists only some of the BMIs read: `direct` marks those it had listed.
            for (const auto& import : entry.imports) {
                if (import.direct) {
                    prerequisites.push_back(modules.files.at(import.name));
                }
            }
        } else {
            if (!invocation.moduleMap.empty()) {
                prerequisites.push_back(invocation.moduleMap);
            }
            for (const auto& import : entry.imports) {
                prerequisites.push_back(modules.files.at(import.name));
                if (import.direct && invocation.makeModuleRules) {
                    direct.push_back(import.name);
                }
            }
            if (invocation.makeModuleRules) {
                for (const auto& name : entry.provides) {
                    provided.emplace_back(name, modules.files.at(name));
                }
            }
        }
        return writeText(cwd / invocation.depfile, renderDepfile(invocation.depTarget, prerequisites, provided, direct, invocation.phonyTargets));
    }
};

// Name, in an ActionResult stored under a manifest key, of the output that holds the manifest.
constexpr std::string_view manifestOutput = "manifest";

// A manifest key names no action, so its digest has no size of its own. The gRPC interface wants
// one, and servers refuse zero for a hash that is not that of the empty blob: it gets a nominal 1.
constexpr std::int64_t manifestKeySize = 1;

// A blob of the local CAS that is not whole is removed and counted: it is then fetched from the
// remote cache or compiled again, and stored anew.
void reportDamagedBlob(Context& context, const Digest& digest) {
    context.log("damaged blob", std::format("{} is not what its digest says; removed", digest.hash));
    context.store.count("damaged_blob");
}

// Whether the local CAS holds this blob and it is whole. `checkContent` also compares the digest.
bool useLocalBlob(Context& context, const Digest& digest, bool checkContent) {
    bool       damaged = false;
    const bool usable  = context.store.casUsable(digest, checkContent, &damaged);
    if (damaged) {
        reportDamagedBlob(context, digest);
    }
    return usable;
}

// Content of a blob, from the local CAS or else from the remote cache. A blob that came from the
// remote cache is checked against its digest and kept locally.
std::optional<std::string> fetchBlob(Context& context, const Digest& digest) {
    // What this reads is small, a manifest: its content is checked as it is read.
    if (useLocalBlob(context, digest, false)) {
        if (auto content = context.store.casRead(digest); content && digestOf(*content) == digest) {
            return content;
        }
        reportDamagedBlob(context, digest);
        context.store.casRemove(digest);
    }
    if (context.remote == nullptr) {
        return std::nullopt;
    }
    auto content = context.remote->get("cas", digest.hash, digest.size);
    if (!content) {
        return std::nullopt;
    }
    if (digestOf(*content) != digest) {
        context.log("remote error", std::format("remote blob {} does not match its digest", digest.hash));
        context.store.count("remote_error");
        return std::nullopt;
    }
    context.store.casPut(*content);
    return content;
}

// Fetches blobs that the local CAS lacks from the remote cache, in one batch, checks them against
// their digests and keeps them locally. False unless all of them arrived intact.
bool fetchBlobs(Context& context, std::span<const Digest> digests) {
    if (context.remote == nullptr) {
        return false;
    }
    std::vector<RemoteCache::Operation> operations;
    for (const auto& digest : digests) {
        operations.push_back(RemoteCache::getting("cas", digest.hash, digest.size));
    }
    context.remote->run(operations);
    for (std::size_t i = 0; i < digests.size(); ++i) {
        if (!operations[i].found) {
            return false;
        }
        if (digestOf(operations[i].content) != digests[i]) {
            context.log("remote error", std::format("remote blob {} does not match its digest", digests[i].hash));
            context.store.count("remote_error");
            return false;
        }
        context.store.casPut(operations[i].content);
    }
    return true;
}

// The manifest the remote cache holds for the current manifest key. A manifest is not a REAPI
// notion: it is stored as the single output of an ActionResult filed under the manifest key, which
// any server of the protocol accepts.
std::optional<std::string> remoteManifest(Context& context) {
    if (context.remote == nullptr) {
        return std::nullopt;
    }
    const auto encoded = context.remote->get("ac", context.manifestKey, manifestKeySize);
    const auto result  = encoded ? ActionResult::decode(*encoded) : std::nullopt;
    if (!result) {
        return std::nullopt;
    }
    for (const auto& file : result->outputFiles) {
        if (file.path == manifestOutput) {
            return fetchBlob(context, file.digest);
        }
    }
    return std::nullopt;
}


// A clang-tidy command that analyses an empty file, to make Clang's driver inside it say something: it
// does not answer for itself as a compiler does. One harmless check is enabled, since it refuses to run
// with none, and the configuration files above the cache directory are left out.
std::vector<std::string> tidyProbe(const Context& context, const fs::path& emptySource, std::string_view extra) {
    return {context.tidyCommand.front(),
            "--config={}",
            "--checks=-*,misc-definitions-in-headers",
            std::format("--extra-arg={}", extra),
            emptySource.string(),
            "--",
            context.compileCommand.front()};
}

// Finds out where the compiler looks for included files. GCC and Clang are asked, with -v, and the
// answer is memoised for the compiler and the options; MSVC's search path follows from the command.
bool ensureSearchPath(Context& context) {
    if (context.searchPathAsked) {
        return context.searchPath.has_value();
    }
    context.searchPathAsked = true;
    if (context.kind == CompilerKind::msvc) {
        context.searchPath = msvcSearchPath(context.invocation.includeDirectories, environment("INCLUDE").value_or(""));
        return true;
    }
    const bool               clangCl     = context.kind == CompilerKind::clangCl;
    Store&                   store       = context.store;
    const fs::path           emptySource = store.temporaryFile(".cpp");
    std::vector<std::string> probe       = searchPathProbe(context.invocation, emptySource.string(), clangCl);
    if (context.tidy()) {
        // Preprocessing is not for clang-tidy to do.
        std::erase(probe, "-E");
    }
    KeyHasher key;
    key.field("cppmcache-search-path");
    for (const auto& [name, value] : context.platform) {
        key.field(name).field(value);
    }
    for (const auto& [name, value] : context.command.environment) {
        key.field(name).field(value);
    }
    // All of the probe but its last argument, the temporary file, whose name is random.
    for (const auto& argument : std::span{probe}.first(probe.size() - 1)) {
        key.field(argument);
    }
    // GCC and Clang omit directories that do not exist from their report. Re-probe when one is
    // created or removed, including when the same command is used from another working directory.
    auto directories = context.invocation.includeDirectories;
    std::ranges::copy(environmentIncludeDirectories(), std::back_inserter(directories));
    // clang-cl also searches the directories of INCLUDE.
    if (clangCl) {
        for (const auto part : std::views::split(std::string_view{environment("INCLUDE").value_or("")}, ';')) {
            if (!part.empty()) {
                directories.emplace_back(part.begin(), part.end());
            }
        }
    }
    for (const auto& directory : directories) {
        const fs::path  path = absoluteNormal(context.cwd, directory);
        std::error_code error;
        const bool      exists = fs::is_directory(path, error);
        if (error && error != std::errc::no_such_file_or_directory && error != std::errc::not_a_directory) {
            context.log("error", "cannot inspect an include directory");
            return false;
        }
        key.field(path.generic_string()).field(exists ? "present" : "absent");
    }
    const std::string memoKey = key.finishHex();
    if (const auto memo = store.searchPathGet(memoKey)) {
        context.searchPath = parseSearchPath(*memo);
        if (context.searchPath) {
            return true;
        }
    }
    const fs::path capturedOutput = store.temporaryFile(".out");
    const fs::path capturedError  = store.temporaryFile(".err");
    writeText(emptySource, "");
    // clang-tidy searches the headers of its own installation, not those of the compiler of the command.
    std::vector<std::string> commandLine = context.tidy() ? tidyProbe(context, emptySource, "-v") : std::vector{context.compileCommand.front()};
    std::ranges::copy(probe, std::back_inserter(commandLine));
    executeCaptured(commandLine, capturedOutput, capturedError);
    const std::string verbose = readFile(capturedError).value_or("");
    std::error_code   error;
    for (const auto& file : {emptySource, capturedOutput, capturedError}) {
        fs::remove(file, error);
    }
    context.searchPath = parseSearchPath(verbose);
    if (context.searchPath) {
        store.searchPathPut(memoKey, verbose);
        return true;
    }
    context.log("error", "the compiler did not report its include search path");
    return false;
}

// What `-march=native`, `-mtune=native` and `-mcpu=native` stand for on this machine, as the
// compiler says it. The key then holds the processor and not the word: a cache shared between
// machines of different processors, as the setup action and a remote cache make, never serves code
// for one to another. It costs a run of `-###` per call, which does not compile anything. The
// answer is not memoised, because a memo in the cache directory would travel with it, to a machine
// that has another processor. Nothing if the compiler does not say.
std::optional<std::string> nativeProcessor(Context& context) {
    Store&                         store       = context.store;
    const fs::path                 emptySource = store.temporaryFile(".cpp");
    const fs::path                 captured    = store.temporaryFile(".out");
    const fs::path                 report      = store.temporaryFile(".err");
    std::vector<std::string>       commandLine{context.compileCommand.front()};
    const std::vector<std::string> probe = nativeProcessorProbe(context.invocation, emptySource.string());
    writeText(emptySource, "");
    std::ranges::copy(probe, std::back_inserter(commandLine));
    executeCaptured(commandLine, captured, report);
    const std::string text = readFile(report).value_or("");
    std::error_code   error;
    for (const auto& file : {emptySource, captured, report}) {
        fs::remove(file, error);
    }
    return nativeProcessorOf(text);
}

// What the configuration files of Clang that a command does not name bring to it.
struct ClangConfiguration {
    std::string              digest;            // of the paths and contents of the files, empty if there are none
    std::vector<std::string> macroDefinitions;  // the macros they define, to be examined like those of the command
    // The directories they add to the search path, where a header could come to shadow another.
    std::vector<std::string> includeDirectories;
    std::vector<std::string> userIncludeDirectories;
};

// Reads every configuration file Clang could pick up by itself: beside the compiler and in the
// directories for the system's and the user's. Which of them apply depends on the target and on the
// name of the driver, so all count. The directories are asked from the compiler once, and memoised.
// An option the key or the analysis of the command would not follow is an error, naming it.
std::expected<ClangConfiguration, Reason> clangConfiguration(Context& context, const fs::path& compilerReal, std::string_view compilerIdentity) {
    Store&     store = context.store;
    const auto key   = KeyHasher{}
                         .field("clang-config-directories")
                         .field(context.compileCommand.front())
                         .field(compilerReal.generic_string())
                         .field(compilerIdentity)
                         .field(environment("HOME").value_or(""))
                         .finishHex();
    auto       report = store.searchPathGet(key);
    const bool asked  = !report;
    if (asked) {
        const fs::path  captured = store.temporaryFile(".out");
        const fs::path  errors   = store.temporaryFile(".err");
        std::error_code error;
        if (context.tidyCommand.empty()) {
            executeCaptured({context.compileCommand.front(), "--config=cppmcache-probe-of-the-directories.cfg", "-###"}, captured, errors);
            report = readFile(errors).value_or("");
        } else {
            // clang-tidy reports the missing file as a finding, on its standard output.
            const fs::path emptySource = store.temporaryFile(".cpp");
            writeText(emptySource, "");
            auto probe = tidyProbe(context, emptySource, "--config=cppmcache-probe-of-the-directories.cfg");
            probe.insert(probe.end(), {"-c", emptySource.string()});
            executeCaptured(probe, captured, errors);
            report = readFile(captured).value_or("") + readFile(errors).value_or("");
            fs::remove(emptySource, error);
        }
        fs::remove(captured, error);
        fs::remove(errors, error);
    }
    // Clang always searches at least the directory of its driver: a report that names none says
    // nothing about where files could be. It is not memoised.
    const std::vector<std::string> directories = clangConfigDirectories(*report);
    if (directories.empty()) {
        return std::unexpected{
            Reason{"the compiler does not say where it looks for configuration files", context.compileCommand.front()}
        };
    }
    if (asked) {
        store.searchPathPut(key, *report);
    }

    std::vector<fs::path> files;
    for (const auto& directory : directories) {
        std::error_code error;
        for (fs::directory_iterator item{directory, error}; !error && item != fs::directory_iterator{}; item.increment(error)) {
            std::error_code entryError;
            if (item->path().extension() == ".cfg" && item->is_regular_file(entryError)) {
                files.push_back(item->path());
            }
        }
        // A directory that is not there holds no file; one that cannot be read may.
        if (error && error != std::errc::no_such_file_or_directory) {
            return std::unexpected{
                Reason{"unreadable configuration directory", std::format("{}: {}", directory, error.message())}
            };
        }
    }
    std::ranges::sort(files);

    ClangConfiguration configuration;
    if (files.empty()) {
        return configuration;
    }
    const auto refused = [](const fs::path& file, std::string_view what) {
        return std::unexpected{
            Reason{"option in a Clang configuration file", std::format("{}: {}", file.generic_string(), what)}
        };
    };
    KeyHasher                hasher;
    std::vector<std::string> options;
    // The list grows as files include others.
    for (std::size_t next = 0; next < files.size(); ++next) {
        const fs::path file = files[next];
        const auto     text = readFile(file);
        if (!text) {
            return refused(file, "unreadable");
        }
        // The whole path: <CFGDIR> and relative includes make the same text name other files
        // elsewhere.
        hasher.field(file.generic_string()).field(*text);
        const auto include = [&](const std::string& name) {
            fs::path included{name};
            if (included.is_relative()) {
                included = file.parent_path() / included;
                // A bare name given to --config is searched for in the directories.
                for (std::size_t d = 0; d < directories.size() && !fs::exists(included); ++d) {
                    included = fs::path{directories[d]} / name;
                }
            }
            if (!std::ranges::contains(files, included)) {
                files.push_back(included);
            }
        };
        const std::vector<std::string> own = clangConfigOptions(*text, file.parent_path().generic_string());
        for (std::size_t i = 0; i < own.size(); ++i) {
            if (own[i].starts_with('@')) {
                include(own[i].substr(1));
            } else if (own[i].starts_with("--config=")) {
                include(own[i].substr(std::string_view{"--config="}.size()));
            } else if (own[i] == "--config" && i + 1 < own.size()) {
                include(own[++i]);
            } else {
                options.push_back(own[i]);
            }
        }
        if (files.size() > 64) {
            return refused(file, "too many included files");
        }
    }
    configuration.digest = hasher.finishHex();

    // The options are read as those of a command: what would pass the command through, or add an
    // input or an output to follow, passes it through here too.
    const bool msvc  = context.kind == CompilerKind::clangCl;
    const auto parse = [&](std::vector<std::string> arguments) {
        arguments.emplace_back(msvc ? "/c" : "-c");
        arguments.emplace_back("cppmcache-configuration.cpp");
        return msvc ? parseMsvc(arguments, true) : parseCommand(context.kind, arguments);
    };
    const Invocation read = parse(options);
    if (read.passthrough) {
        return refused(files.front(), std::format("{} {}", read.passthrough->category, read.passthrough->detail));
    }
    if (read.object != parse({}).object || !read.moduleFiles.empty() || !read.moduleOutput.empty() || !read.forcedIncludes.empty()
        || !read.includedPrecompiledHeaders.empty() || !read.depfile.empty() || read.writesPrecompiledHeader || read.splitDwarf || read.splitDwarfSingle
        || read.coverageData || read.coverageNotes || read.systemHeadersOmitted || std::ranges::any_of(read.keyArguments, namesNativeProcessor)
        || requestsDebugInformation(read.keyArguments) || std::ranges::contains(read.keyArguments, std::string{"-fcoverage-mapping"})) {
        return refused(files.front(), "an input or an output");
    }
    configuration.macroDefinitions       = read.macroDefinitions;
    configuration.includeDirectories     = read.includeDirectories;
    configuration.userIncludeDirectories = read.userIncludeDirectories;
    return configuration;
}

// The operator's names, split so that scanning this file finds nothing.
constexpr std::string_view hasIncludeName     = "__has_"
                                                "include";
constexpr std::string_view hasIncludeNextName = "__has_"
                                                "include_next";
constexpr std::string_view hasEmbedName       = "__has_"
                                                "embed";

// An `#embed` directive: the name it gives, with its quotes or angle brackets, and the directory of
// the file that holds it.
struct Embed {
    fs::path    directory;
    std::string written;
};

// The directories of `--embed-dir`, in the order of the command.
std::vector<fs::path> embedDirectories(const Context& context) {
    constexpr std::string_view option    = "--embed-dir";
    const auto&                arguments = context.invocation.keyArguments;
    std::vector<fs::path>      directories;
    for (std::size_t i = 0; i < arguments.size(); ++i) {
        if (arguments[i].starts_with(std::string{option} + "=")) {
            directories.push_back(absoluteNormal(context.cwd, arguments[i].substr(option.size() + 1)));
        } else if (arguments[i] == option && i + 1 < arguments.size()) {
            directories.push_back(absoluteNormal(context.cwd, arguments[++i]));
        }
    }
    return directories;
}

// The files among `dependencies` that the directives of `embeds` name, and the places searched before
// each, where a file would be read in its stead. A quoted name is looked for beside the file of the
// directive, then in the directories of --embed-dir; a name in angle brackets in those alone.
std::pair<std::set<fs::path>, std::vector<std::string>>
embeddedFiles(const Context& context, std::span<const Embed> embeds, const std::set<fs::path>& dependencies) {
    const std::vector<fs::path> directories = embedDirectories(context);
    std::set<fs::path>          found;
    std::vector<std::string>    earlier;
    for (const auto& embed : embeds) {
        if (embed.written.size() < 3) {
            continue;
        }
        const fs::path        name{embed.written.substr(1, embed.written.size() - 2)};
        std::vector<fs::path> places;
        if (name.is_absolute()) {
            places.push_back(name.lexically_normal());
        } else {
            if (embed.written.front() == '"') {
                places.push_back((embed.directory / name).lexically_normal());
            }
            for (const auto& directory : directories) {
                places.push_back((directory / name).lexically_normal());
            }
        }
        const auto read = std::ranges::find_if(places, [&](const fs::path& place) {
            return dependencies.contains(comparablePath(place));
        });
        if (read == places.end()) {
            continue;
        }
        found.insert(comparablePath(*read));
        for (auto place = places.begin(); place != read; ++place) {
            earlier.push_back(place->generic_string());
        }
    }
    return {std::move(found), std::move(earlier)};
}

// What a file tests that its own scan could not know: through another name of the operator, or, for a
// binary file that a `#embed` directive names, at all, since the directive does not say that the file
// is not also included, as a header with a stray NUL byte would be. The file is read again, and the
// result memoised for its content and the names, data being large at times.
std::optional<HeaderProbes> rereadProbes(Context& context, const fs::path& file, const Digest& digest, std::span<const std::string> aliases, bool binary) {
    KeyHasher hasher;
    hasher.field("cppmcache-reread-probes-2").field(binary ? "binary" : "textual").field(digest.hash);
    for (const auto& alias : aliases) {
        hasher.field(alias);
    }
    const std::string key = hasher.finishHex();
    HeaderProbes      probes;
    // One line per name, `n `, `q ` or `p ` before it as in the memo of a file, then `j` for a paste
    // that can spell a name, `x` for what cannot be followed, and `.` which ends a record written
    // whole.
    if (const auto memo = context.store.searchPathGet(key); memo && memo->ends_with(".")) {
        for (const auto part : std::views::split(std::string_view{*memo}, '\n')) {
            const std::string_view line{part.begin(), part.end()};
            if (line.starts_with("n ")) {
                probes.names.emplace_back(line.substr(2));
            } else if (line.starts_with("q ")) {
                probes.quoted.emplace_back(line.substr(2));
            } else if (line.starts_with("p ")) {
                probes.pieces.emplace_back(line.substr(2));
            } else if (line == "j") {
                probes.joins = true;
            } else if (line == "x") {
                probes.computed = true;
            }
        }
        return probes;
    }
    auto content = readFile(file);
    if (!content) {
        return std::nullopt;
    }
    const bool unchanged = digestOf(*content) == digest;
    if (binary) {
        // The compilers that read a NUL byte in a header read it as a space.
        std::ranges::replace(*content, '\0', ' ');
    }
    probes = scanHeaderProbes(*content, aliases);
    // A name of a name, `#define HAS_IT HAS`, is not followed.
    probes.computed = probes.computed || std::ranges::any_of(probes.aliases, [&](const std::string& name) {
                          return !std::ranges::contains(aliases, name);
                      });
    // What the memo of a textual file says, which that of a binary one does not.
    if (binary) {
        probes.computed = probes.computed || probes.joins || probes.untrackedEmbed || !probes.embeds.empty() || probes.timeMacros || probes.assemblerReads;
    }
    std::string record;
    for (const auto& name : probes.names) {
        record += "n " + name + "\n";
    }
    for (const auto& name : probes.quoted) {
        record += "q " + name + "\n";
    }
    for (const auto& name : probes.pieces) {
        record += "p " + name + "\n";
    }
    if (probes.joins) {
        record += "j\n";
    }
    if (probes.computed) {
        record += "x\n";
    }
    // A file that changed since its digest was taken is not remembered under that digest.
    if (unchanged) {
        context.store.searchPathPut(key, record + ".");
    }
    return probes;
}

// Whether `name` is a concatenation of `pieces`, each used any number of times.
bool spelledByPieces(std::string_view name, const std::vector<std::string>& pieces) {
    std::vector<bool> reachable(name.size() + 1, false);
    reachable[0] = true;
    for (std::size_t at = 0; at < name.size(); ++at) {
        if (!reachable[at]) {
            continue;
        }
        for (const auto& piece : pieces) {
            if (!piece.empty() && name.substr(at).starts_with(piece)) {
                reachable[at + piece.size()] = true;
            }
        }
    }
    return reachable[name.size()];
}

// The precompiled headers a command may read: those it names with -include-pch (Clang), and where
// GCC and Clang would find one in place of a header named by -include: the
// header's name with `.gch` or `.pch` appended, in the working directory, then in each directory of
// the search path, or beside it if the name is absolute. The compiler names neither the
// precompiled header nor what it holds in the dependency file, so these places are watched like
// those of a shadowing header, and a precompiled header found there is a dependency. The output of
// the command, when it writes a precompiled header itself, is not one of them.
std::vector<fs::path> precompiledHeaderCandidates(Context& context) {
    std::vector<fs::path> candidates;
    for (const auto& file : context.invocation.includedPrecompiledHeaders) {
        candidates.push_back(absoluteNormal(context.cwd, file));
    }
    // MSVC's, named by /Fp, when the command uses it.
    if (context.invocation.usesMsvcPch) {
        candidates.push_back(absoluteNormal(context.cwd, context.invocation.msvcPch));
    }
    if (context.invocation.forcedIncludes.empty() || !ensureSearchPath(context)) {
        return candidates;
    }
    std::vector<fs::path> directories{context.cwd};
    for (const auto& list : {std::cref(context.searchPath->quote), std::cref(context.searchPath->angle)}) {
        for (const auto& directory : list.get()) {
            directories.push_back(absoluteNormal(context.cwd, directory));
        }
    }
    const fs::path output = comparablePath(absoluteNormal(context.cwd, context.invocation.object));
    for (const auto& header : context.invocation.forcedIncludes) {
        for (const std::string_view extension : {".gch", ".pch"}) {
            const fs::path name{header + std::string{extension}};
            for (const auto& directory : name.is_absolute() ? std::vector<fs::path>{fs::path{}} : directories) {
                const fs::path candidate = name.is_absolute() ? name.lexically_normal() : absoluteNormal(directory, name);
                if (comparablePath(candidate) != output && !std::ranges::contains(candidates, candidate)) {
                    candidates.push_back(candidate);
                }
            }
        }
    }
    return candidates;
}

// The files that exist now where a header shadowing one of the entry's dependencies would be, in
// the form a manifest records them. Nothing if the search path of the compiler is unknown, or if a
// `__has_include` test could look where no candidate is; `obstacle` then says which. `resolved` is set if
// symbolic links decided of a place.
std::optional<std::vector<std::string>> presentShadows(Context&               context,
                                                       const ManifestEntry&   entry,
                                                       Reason*                obstacle = nullptr,
                                                       std::vector<fs::path>* watched  = nullptr,
                                                       std::set<std::string>* tested   = nullptr,
                                                       bool*                  resolved = nullptr) {
    const auto refuse = [&](std::string category, std::string detail = {}) -> std::optional<std::vector<std::string>> {
        if (obstacle != nullptr) {
            *obstacle = Reason{std::move(category), std::move(detail)};
        }
        return std::nullopt;
    };
    if (!ensureSearchPath(context)) {
        return refuse("include search path unknown");
    }
    // An imported BMI is recorded as a dependency; nothing shadows it and it tests nothing. Its
    // extension is not enough to tell it, since a textual header could share it: it must also be
    // binary, which a header is not.
    // So is a precompiled header the command names, whatever its extension (MSVC's /Fp).
    std::vector<fs::path> named;
    if (context.invocation.usesMsvcPch) {
        named.push_back(comparablePath(absoluteNormal(context.cwd, context.invocation.msvcPch)));
    }
    for (const auto& file : context.invocation.includedPrecompiledHeaders) {
        named.push_back(comparablePath(absoluteNormal(context.cwd, file)));
    }
    std::vector<std::string> headers;
    for (const auto& dependency : entry.dependencies) {
        // A standard library module records a thousand sources: seeking what could shadow them
        // would cost more than compiling their importer.
        if (dependency.recordedByBmi) {
            continue;
        }
        const std::string extension = fs::path{dependency.path}.extension().string();
        if (extension == ".gcm" || extension == ".bmi" || extension == ".pcm" || extension == ".ifc" || extension == ".gch" || extension == ".pch"
            || std::ranges::contains(named, comparablePath(absoluteNormal(context.cwd, dependency.path)))) {
            const auto info = context.store.fileInfo(absoluteNormal(context.cwd, dependency.path));
            if (!info) {
                return refuse("unreadable dependency", dependency.path);
            }
            if (info->binary) {
                continue;
            }
        }
        headers.push_back(dependency.path);
    }
    // The headers the source and those files tested for, found or not: one that was absent can
    // appear, and change the result of the test, without any file read before having changed.
    // A BMI given as the source, in the second phase of a two-phase compilation, is not preprocessed.
    std::vector<fs::path> scanned;
    if (!context.invocation.sourceIsBmi) {
        scanned.push_back(context.sourceAbsolute);
    }
    for (const auto& header : headers) {
        scanned.push_back(absoluteNormal(context.cwd, header));
    }
    std::vector<std::string> probedNames;
    std::vector<std::string> quotedNames;  // the names tested in quotes, which look beside the expanding file first
    std::string              joins;        // a file that pastes a macro argument into something that can spell the operator
    std::vector<std::string> pieces;       // the parts of the operator's name written where a paste could use them
    const auto               merge = [&](const std::vector<std::string>& names) {
        for (const auto& name : names) {
            if (!std::ranges::contains(probedNames, name)) {
                probedNames.push_back(name);
            }
        }
    };
    std::vector<Embed>                       embeds;
    std::vector<std::pair<fs::path, Digest>> binaries;  // accepted if a `#embed` names them
    std::vector<std::pair<fs::path, Digest>> textual;
    std::set<fs::path>                       read;      // every dependency, as `embeddedFiles` compares them
    std::vector<std::string>                 aliases;   // the other names of the operator that they define
    for (const auto& file : scanned) {
        const auto info = context.store.fileInfo(file);
        if (!info) {
            return refuse("unreadable dependency", file.generic_string());
        }
        if (context.invocation.trigraphs && info->trigraphs) {
            return refuse("trigraphs enabled, and a file holds one", file.generic_string());
        }
        if (info->binary) {
            binaries.emplace_back(file, info->digest);
            continue;
        }
        for (const auto& written : info->embeds) {
            embeds.push_back({file.parent_path(), written});
        }
        textual.emplace_back(file, info->digest);
        for (const auto& alias : info->aliases) {
            if (!std::ranges::contains(aliases, alias)) {
                aliases.push_back(alias);
            }
        }
        if (info->untrackedEmbed) {
            return refuse("__has_embed, or #embed with a computed operand", file.generic_string());
        }
        if (info->computedProbe) {
            return refuse("__has_include with a computed operand", file.generic_string());
        }
        merge(info->probedHeaders);
        for (const auto& name : info->quotedProbes) {
            if (!std::ranges::contains(quotedNames, name)) {
                quotedNames.push_back(name);
            }
        }
        if (joins.empty() && info->pasteJoin) {
            joins = file.generic_string();
        }
        for (const auto& piece : info->pastePieces) {
            if (!std::ranges::contains(pieces, piece)) {
                pieces.push_back(piece);
            }
        }
    }
    const auto definitionLine = [&](const std::string& definition) {
        std::string line = definition;
        if (const auto equals = line.find_first_of(msvcSyntax(context.kind) ? "=#" : "="); equals != std::string::npos) {
            line[equals] = ' ';
        } else {
            line += " 1";
        }
        return std::format("#define {}\n", line);
    };
    for (const auto& definition : context.invocation.macroDefinitions) {
        for (auto& alias : scanHeaderProbes(definitionLine(definition)).aliases) {
            if (!std::ranges::contains(aliases, alias)) {
                aliases.push_back(std::move(alias));
            }
        }
    }
    std::ranges::sort(aliases);
    // What the files that are read again test: the calls of the other names, wherever they are, and
    // everything that an embedded binary file would test.
    bool       aliasPaste = false;  // a paste that can spell another name of the operator
    const auto reread     = [&](const fs::path& file, const Digest& digest, bool binary) {
        const auto probes = rereadProbes(context, file, digest, aliases, binary);
        if (!probes || probes->computed) {
            return false;
        }
        merge(probes->names);
        for (const auto& name : probes->quoted) {
            if (!std::ranges::contains(quotedNames, name)) {
                quotedNames.push_back(name);
            }
        }
        for (const auto& piece : probes->pieces) {
            if (!std::ranges::contains(pieces, piece)) {
                pieces.push_back(piece);
            }
        }
        aliasPaste = aliasPaste || probes->joins;
        return true;
    };
    // Every dependency, whatever its name: data may be called like a BMI.
    for (const auto& dependency : entry.dependencies) {
        read.insert(comparablePath(absoluteNormal(context.cwd, dependency.path)));
    }
    const auto [embedded, embedPlaces] = embeddedFiles(context, embeds, read);
    for (const auto& [file, digest] : binaries) {
        if (!embedded.contains(comparablePath(file.lexically_normal())) || !reread(file, digest, true)) {
            return refuse("binary dependency that is not a BMI", file.generic_string());
        }
    }
    if (!aliases.empty()) {
        for (const auto& [file, digest] : textual) {
            if (!reread(file, digest, false)) {
                return refuse("__has_include with a computed operand", file.generic_string());
            }
        }
    }
    // A macro defined on the command line is read like a `#define` line of a file.
    for (const auto& definition : context.invocation.macroDefinitions) {
        const auto probes = scanHeaderProbes(definitionLine(definition), aliases);
        if (probes.untrackedEmbed) {
            return refuse("__has_embed, or #embed with a computed operand", std::format("-D{}", definition));
        }
        if (std::ranges::any_of(probes.aliases, [&](const std::string& name) {
                return !std::ranges::contains(aliases, name);
            })) {
            return refuse("__has_include with a computed operand", std::format("-D{}", definition));
        }
        if (probes.computed) {
            return refuse("__has_include with a computed operand", std::format("-D{}", definition));
        }
        merge(probes.names);
        for (const auto& name : probes.quoted) {
            if (!std::ranges::contains(quotedNames, name)) {
                quotedNames.push_back(name);
            }
        }
        aliasPaste = aliasPaste || (!aliases.empty() && probes.joins);
        if (joins.empty() && probes.joins) {
            joins = std::format("-D{}", definition);
        }
        for (const auto& piece : probes.pieces) {
            if (!std::ranges::contains(pieces, piece)) {
                pieces.push_back(piece);
            }
        }
    }
    // Pasting joins whole tokens: the operator can be built only if the pieces written somewhere
    // spell it end to end.
    if (!joins.empty() && (spelledByPieces(hasIncludeName, pieces) || spelledByPieces(hasIncludeNextName, pieces))) {
        return refuse("__has_include may be built by token pasting", joins);
    }
    if (!joins.empty() && spelledByPieces(hasEmbedName, pieces)) {
        return refuse("__has_embed may be built by token pasting", joins);
    }
    if (aliasPaste && std::ranges::any_of(aliases, [&](const std::string& alias) {
            return spelledByPieces(alias, pieces);
        })) {
        return refuse("__has_include may be built by token pasting", "through another of its names");
    }
    std::vector<std::string> present;
    std::error_code          error;
    auto                     userDirectories = context.invocation.includeDirectories;
    if (context.kind != CompilerKind::msvc) {
        std::ranges::copy(environmentIncludeDirectories(), std::back_inserter(userDirectories));
    }
    // clang-cl also finds the project's headers through INCLUDE.
    if (context.kind == CompilerKind::clangCl) {
        for (const auto part : std::views::split(std::string_view{environment("INCLUDE").value_or("")}, ';')) {
            if (!part.empty()) {
                userDirectories.emplace_back(part.begin(), part.end());
            }
        }
    }
    auto candidates =
        shadowCandidates(*context.searchPath, userDirectories, context.cwd, context.invocation.source, headers, probedNames, quotedNames, tested, resolved);
    for (const auto& candidate : precompiledHeaderCandidates(context)) {
        // A directory there holds several precompiled headers, of which the compiler picks one.
        if (fs::is_directory(candidate, error)) {
            return refuse("directory of precompiled headers", candidate.generic_string());
        }
        candidates.push_back(candidate.generic_string());
    }
    std::ranges::copy(embedPlaces, std::back_inserter(candidates));
    Listings listings;
    for (const auto& candidate : candidates) {
        if (watched != nullptr) {
            watched->emplace_back(candidate);
        }
        const PathState::Kind kind = listings.state(candidate).kind;
        if (kind == PathState::Kind::unknown) {
            context.log("error", "cannot inspect a shadow candidate");
            return std::nullopt;
        }
        if (kind == PathState::Kind::regular) {
            present.push_back(context.storedPath(candidate));
        }
    }
    std::ranges::sort(present);
    return present;
}

// The source files a Clang BMI was compiled from. With debug information, Clang reads those an
// importer's code comes from, to record their digest in the object: the object depends on them
// although their BMI may be unchanged, as after a comment edited in place. Asked of the compiler
// with -module-file-info, which needs the BMIs the module imports, and memoised for the BMI's
// content. Nothing if the compiler lists none.
std::optional<std::vector<std::string>> bmiInputFiles(Context& context, const fs::path& bmi, std::vector<std::string>* imports = nullptr) {
    const auto info = context.store.fileInfo(bmi);
    if (!info) {
        return std::nullopt;
    }
    const std::string key = KeyHasher{}.field("cppmcache-bmi-inputs-2").field(info->digest.hash).finishHex();
    std::string       listing;
    if (const auto memo = context.store.searchPathGet(key)) {
        listing = *memo;
    } else {
        std::vector<std::string> commandLine{context.compileCommand.front(), "-module-file-info", bmi.string()};
        for (const auto& [name, file] : context.modules.files) {
            const std::string path = absoluteNormal(context.cwd, file).string();
            commandLine.push_back(std::ranges::contains(context.invocation.unnamedModuleFiles, name) ? std::format("-fmodule-file={}", path)
                                                                                                     : std::format("-fmodule-file={}={}", name, path));
        }
        const fs::path capturedOutput = context.store.temporaryFile(".out");
        const fs::path capturedError  = context.store.temporaryFile(".err");
        executeCaptured(commandLine, capturedOutput, capturedError);
        const std::string output = readFile(capturedOutput).value_or("");
        for (const auto& input : parseModuleFileInputs(output)) {
            listing += "Input file: " + input + "\n";
        }
        for (const auto& imported : parseModuleFileImports(output)) {
            listing += "Imports module '': " + imported + "\n";
        }
        std::error_code error;
        fs::remove(capturedOutput, error);
        fs::remove(capturedError, error);
        if (listing.empty()) {
            return std::nullopt;
        }
        context.store.searchPathPut(key, listing);
    }
    auto inputs = parseModuleFileInputs(listing);
    if (inputs.empty()) {
        return std::nullopt;
    }
    if (imports != nullptr) {
        *imports = parseModuleFileImports(listing);
    }
    return inputs;
}

// The configuration files of clang-tidy that count for an analysis which read `entry`'s files, with their
// digests: those its options name, and each `.clang-tidy` in the directory of a file or above it.
// Nothing if one cannot be read; `problem` then names it.
std::optional<std::vector<std::pair<std::string, Digest>>> tidyConfigurations(Context& context, const ManifestEntry& entry, std::string* problem = nullptr) {
    std::vector<std::string> files{context.invocation.source};
    for (const auto& dependency : entry.dependencies) {
        files.push_back(dependency.path);
    }
    std::vector<std::pair<std::string, Digest>> configurations;
    const auto                                  add = [&](const fs::path& file) {
        const auto info = context.store.fileInfo(file);
        if (info) {
            configurations.emplace_back(file.generic_string(), info->digest);
        } else if (problem != nullptr) {
            *problem = file.generic_string();
        }
        return info.has_value();
    };
    for (const auto& file : context.tidyFiles) {
        if (!add(absoluteNormal(context.cwd, file))) {
            return std::nullopt;
        }
    }
    for (const auto& place : tidyConfigurationPlaces(context.cwd, files)) {
        std::error_code error;
        if (fs::exists(place, error) && !add(place)) {
            return std::nullopt;
        }
    }
    return configurations;
}

// What decides where a header could shadow a dependency of an entry, as a key: the paths and the digests of
// the dependencies, whose contents hold the names they test, the search path and the macros. The places
// filed under it hold for every build that finds the same contents, whenever its files were written.
std::string placesKey(Context& context, const ManifestEntry& entry) {
    KeyHasher key;
    key.field("cppmcache-places-1").field(context.manifestKey).field(context.cwd.generic_string()).field(context.baseDirectory.generic_string());
    if (ensureSearchPath(context)) {
        for (const auto& list : {std::cref(context.searchPath->quote), std::cref(context.searchPath->angle)}) {
            key.field(std::to_string(list.get().size()));
            for (const auto& directory : list.get()) {
                key.field(directory);
            }
        }
    }
    // Those of CPPMCACHE_IGNORE_MACROS are not in the manifest key.
    for (const auto& definition : context.invocation.macroDefinitions) {
        key.field(definition);
    }
    key.field("dependencies");
    for (const auto& dependency : entry.dependencies) {
        key.field(dependency.path).field(dependency.digest.hash).field(dependency.recordedByBmi ? "1" : "0");
    }
    return key.finishHex();
}

// The dependencies of an entry as they are on disk: their sizes and dates, with the digests that `places`
// holds. What is filed under this key says that files in this state have those digests, so that a hit
// does not open the memo of each. Nothing if one is not there, and the entry then does not match.
std::optional<std::string> stateKey(const Context& context, const ManifestEntry& entry, std::string_view places) {
    KeyHasher key;
    key.field("cppmcache-state-1").field(places);
    if (context.codeOnly) {
        key.field("code");
    }
    for (const auto& dependency : entry.dependencies) {
        // As the digest is asked for: `..` after a symbolic link is taken for what it is written as.
        const PathState state = pathState(dependency.path.contains("..") ? absoluteNormal(context.cwd, dependency.path).string() : dependency.path);
        if (state.kind != PathState::Kind::regular) {
            return std::nullopt;
        }
        key.field(std::format("{} {}", state.size, state.modified));
    }
    return key.finishHex();
}

// The places where a header could shadow a dependency, as a memo. Most of them are in directories that do
// not exist: `a<directory>` says that one, with all that would be below it, must still be absent. Of the
// others, `d<directory>` is followed by an `n<name>` for each name sought there. Nothing if a place cannot
// be written so.
std::optional<std::string> encodePlaces(std::span<const fs::path> places) {
    std::map<std::string, std::vector<std::string>> directories;
    for (const auto& place : places) {
        const std::string text      = place.generic_string();
        const auto        separator = text.rfind('/');
        if (separator == std::string::npos || text.contains('\n')) {
            return std::nullopt;
        }
        directories[text.substr(0, separator)].push_back(text.substr(separator + 1));
    }
    std::unordered_map<std::string, bool> there;
    const auto                            exists = [&](const std::string& directory) {
        const auto [known, fresh] = there.try_emplace(directory, true);
        if (fresh && directory.contains('/')) {
            known->second = pathState(directory).kind == PathState::Kind::directory;
        }
        return known->second;
    };
    std::set<std::string> absent;
    std::string           encoded;
    for (const auto& [directory, names] : directories) {
        if (exists(directory)) {
            encoded += "d" + directory + "\n";
            for (const auto& name : names) {
                encoded += "n" + name + "\n";
            }
            continue;
        }
        // The highest directory that is not there: the root of a path always counts as there.
        std::string top = directory;
        for (std::string above = top.substr(0, top.rfind('/')); !exists(above); above = above.substr(0, above.rfind('/'))) {
            top = above;
        }
        absent.insert(std::move(top));
    }
    for (const auto& directory : absent) {
        encoded += "a" + directory + "\n";
    }
    return encoded + "end\n";
}

// The places of such a memo where a file is, in the form a manifest records them: what presentShadows()
// would find. Nothing if a directory was created since, if a place cannot be inspected, or if the memo is
// not whole: the places are then worked out again.
std::optional<std::vector<std::string>> occupiedPlaces(const Context& context, std::string_view encoded) {
    if (!encoded.ends_with("end\n")) {
        return std::nullopt;
    }
    encoded.remove_suffix(4);
    std::vector<std::string> present;
    std::string              path;
    std::size_t              length = 0;  // of the directory at the start of `path`
    Listings                 listings;
    while (!encoded.empty()) {
        const auto             end  = encoded.find('\n');
        const std::string_view line = encoded.substr(0, end);
        if (end == std::string_view::npos || line.empty()) {
            return std::nullopt;
        }
        encoded.remove_prefix(end + 1);
        const std::string_view text = line.substr(1);
        switch (line.front()) {
            case 'a':
                // A file of that name holds nothing either.
                if (const auto kind = pathState(std::string{text}).kind; kind == PathState::Kind::directory || kind == PathState::Kind::unknown) {
                    return std::nullopt;
                }
                break;
            case 'd':
                path = text;
                path.push_back('/');
                length = path.size();
                break;
            case 'n': {
                path.resize(length);
                path            += text;
                const auto state = listings.state(path);
                if (state.kind == PathState::Kind::unknown) {
                    return std::nullopt;
                }
                if (state.kind == PathState::Kind::regular) {
                    present.push_back(context.storedPath(path));
                }
                break;
            }
            default:
                return std::nullopt;
        }
    }
    std::ranges::sort(present);
    return present;
}

// Files that the dependencies of an entry have the digests it expects for as long as their sizes and dates
// are those of `key`: only if the digest of each is memoised, and if none changed since its state was taken.
void rememberState(Context& context, const ManifestEntry& entry, std::string_view places, const std::string& key) {
    if (std::ranges::all_of(entry.dependencies,
                            [&](const auto& dependency) {
                                return context.store.memoised(absoluteNormal(context.cwd, dependency.path));
                            })
        && stateKey(context, entry, places) == key) {
        context.store.inputsPut(key, "same");
    }
}

// The digest of the code of a header, without the comments that end a line. Empty if they cannot be told
// from the code, or if the file is no longer the one `info` describes.
std::string codeDigest(Context& context, const fs::path& header, const FileInfo& info) {
    if (info.binary) {
        return {};
    }
    const std::string key = digestOf("cppmcache-code-1\n" + info.digest.hash).hash;
    if (auto known = context.store.searchPathGet(key)) {
        return *known == "none" ? std::string{} : *known;
    }
    const auto content = readFile(header);
    if (!content || digestOf(*content) != info.digest) {
        return {};
    }
    const auto        code   = withoutTrailingComments(*content);
    const std::string digest = code ? digestOf(*code).hash : std::string{};
    context.store.searchPathPut(key, digest.empty() ? "none" : digest);
    return digest;
}

// Whether a file is the one an entry was made with, or, where that is allowed, has the same code.
bool sameInput(Context& context, const ManifestEntry::Dependency& dependency) {
    const fs::path file = absoluteNormal(context.cwd, dependency.path);
    const auto     info = context.store.fileInfo(file);
    if (!info) {
        return false;
    }
    return info->digest == dependency.digest || (context.codeOnly && !dependency.code.empty() && codeDigest(context, file, *info) == dependency.code);
}

// Files the places that presentShadows() worked out, if the contents it read are those of the entry. Not for
// a command that may use a precompiled header: the compiler picks one in a directory at such a place, which
// presentShadows() refuses.
void rememberPlaces(Context& context, const ManifestEntry& entry, const std::string& key, std::span<const fs::path> places) {
    const auto source = context.store.fileInfo(context.sourceAbsolute);
    if (!source || source->digest != context.sourceDigest || !precompiledHeaderCandidates(context).empty()
        || !std::ranges::all_of(entry.dependencies, [&](const auto& dependency) {
               return sameInput(context, dependency);
           })) {
        return;
    }
    if (const auto encoded = encodePlaces(places)) {
        context.store.inputsPut(key, *encoded);
    }
}

// Whether a manifest entry describes the current state of the files.
bool entryMatches(Context& context, const ManifestEntry& entry) {
    // An entry made before the name of the provided module was recorded cannot write the
    // /sourceDependencies report of an interface.
    if (context.kind == CompilerKind::msvc && !context.invocation.depfile.empty() && !context.invocation.moduleOutput.empty() && !context.invocation.headerUnit
        && entry.reportedModule.empty()) {
        return false;
    }
    if (!context.mappedDirectories.empty()) {
        std::vector<std::string> paths{context.invocation.source};
        for (const auto& dependency : entry.dependencies) {
            paths.push_back(dependency.path);
        }
        if (context.mappedOutside(paths)) {
            return false;
        }
    }
    // A file is read once, and every question about it has the same answer.
    const auto        held   = context.store.holdInfos();
    const std::string places = placesKey(context, entry);
    const auto        state  = stateKey(context, entry, places);
    if (!state) {
        return false;
    }
    // Once the files were found in this state, they are not looked at one by one.
    const bool same = context.store.inputsGet(*state).has_value();
    for (const auto& dependency : same ? std::span<const ManifestEntry::Dependency>{} : std::span{entry.dependencies}) {
        if (!sameInput(context, dependency)) {
            return false;
        }
    }
    for (const auto& import : entry.imports) {
        const auto found = context.modules.files.find(import.name);
        const auto info  = found == context.modules.files.end() ? std::nullopt : context.store.fileInfo(absoluteNormal(context.cwd, found->second));
        if (!info || info->digest != import.digest) {
            return false;
        }
    }
    if (!std::ranges::all_of(entry.provides, [&](const std::string& name) {
            return context.modules.files.contains(name);
        })) {
        return false;
    }
    for (const auto& [name, definition] : entry.usedMacros) {
        const auto found = context.ignorable.find(name);
        if (found == context.ignorable.end() || found->second != definition) {
            return false;
        }
    }
    if (context.tidy() && tidyConfigurations(context, entry) != entry.configurations) {
        return false;
    }
    // Every recorded file is unchanged. A header created since, earlier in the search order, would
    // still change what the compiler reads, and a tested header created or removed would change the
    // result of the test: the entry is only valid if exactly the recorded files exist there.
    const auto            filed   = context.store.inputsGet(places);
    auto                  present = filed ? occupiedPlaces(context, *filed) : std::nullopt;
    const bool            known   = present.has_value();
    std::vector<fs::path> watched;
    bool                  resolved = false;
    if (!known) {
        present = presentShadows(context, entry, nullptr, &watched, nullptr, &resolved);
    }
    if (!present) {
        return false;
    }
    auto recorded = entry.knownShadows;
    std::ranges::sort(recorded);
    if (*present != recorded) {
        return false;
    }
    if (!known && !resolved) {
        rememberPlaces(context, entry, places, watched);
    }
    if (!same) {
        rememberState(context, entry, places, *state);
    }
    return true;
}

// Restores the outputs recorded for a matching entry. What the local store lacks is fetched from
// the remote cache. Returns nothing if the result is not available anywhere.
std::optional<int> serve(Context& context, const ManifestEntry& entry, std::size_t retries = 0) {
    Store& store                      = context.store;
    const auto [action, actionDigest] = context.action(entry);
    auto resultBytes                  = store.actionGet(actionDigest);
    bool fromRemote                   = false;
    if (!resultBytes && context.remote != nullptr) {
        resultBytes = context.remote->get("ac", actionDigest.hash, actionDigest.size);
        fromRemote  = resultBytes.has_value();
    }
    const auto result = resultBytes ? ActionResult::decode(*resultBytes) : std::nullopt;
    if (!result || result->exitCode != 0) {
        return std::nullopt;
    }
    // The outputs this machine lacks are asked for in one batch.
    std::vector<Digest> missing;
    for (const auto& file : result->outputFiles) {
        if (!context.outputPath(file.path).has_value()) {
            return std::nullopt;
        }
        if (!useLocalBlob(context, file.digest, false)) {
            missing.push_back(file.digest);
        }
    }
    if (!missing.empty()) {
        if (!fetchBlobs(context, missing)) {
            return std::nullopt;
        }
        fromRemote = true;
    }
    if (fromRemote) {
        store.actionPut(actionDigest, *resultBytes);
    }
    context.phase("fetch");
    const auto failed = std::ranges::find_if(result->outputFiles, [&](const auto& file) {
        return !store.casRestore(file.digest, *context.outputPath(file.path), context.config.verifyBlobs);
    });
    context.phase("restore");
    if (failed != result->outputFiles.end()) {
        // A blob the copy showed to be damaged was removed: it is counted, and fetched from the
        // remote cache, if there is one, by a second attempt.
        bool damaged = false;
        for (const auto& file : result->outputFiles) {
            if (!store.casHas(file.digest)) {
                reportDamagedBlob(context, file.digest);
                damaged = true;
            }
        }
        // Each attempt removes at least one blob, so the attempts end: one per output at most.
        if (damaged && retries < result->outputFiles.size()) {
            return serve(context, entry, retries + 1);
        }
        context.unrestored = context.outputPath(failed->path)->generic_string();
        context.log("error", std::format("restoration impossible: {}", context.unrestored));
        return std::nullopt;
    }
    // Without the dependency file it asked for, the build would not know what to rebuild: the
    // compiler is run instead, and will fail to write it in turn.
    if (!context.writeDepfile(entry)) {
        context.unrestored = absoluteNormal(context.cwd, context.invocation.depfile).generic_string();
        context.log("error", "the dependency file cannot be written");
        return std::nullopt;
    }
    emit(std::cout, result->stdoutRaw);
    emit(std::cerr, result->stderrRaw);
    // The eviction keeps the entries used most recently.
    store.actionUsed(actionDigest);
    store.manifestUsed(context.manifestKey);
    store.count("hit");
    if (fromRemote) {
        store.count("remote_hit");
    }
    context.log(fromRemote ? "remote hit" : "hit", actionDigest.hash);
    return result->exitCode;
}

// Looks for a manifest entry valid for the current state of the files and restores its outputs.
// The local manifest is tried first, so that a local hit costs no network request.
std::optional<int> lookup(Context& context) {
    auto entries = decodeManifest(context.store.manifestGet(context.manifestKey).value_or(""));
    for (const auto& entry : entries | std::views::reverse) {
        const bool matches = entryMatches(context, entry);
        context.phase("match");
        if (matches) {
            if (const auto exitCode = serve(context, entry)) {
                return exitCode;
            }
        }
    }
    if (context.remote == nullptr) {
        return std::nullopt;
    }
    // Entries another machine recorded: they are merged into the local manifest, then tried.
    std::vector<ManifestEntry> fresh;
    const auto                 remote = remoteManifest(context);
    context.phase("remote");
    if (remote) {
        for (auto& entry : decodeManifest(*remote)) {
            if (!std::ranges::contains(entries, entry)) {
                fresh.push_back(std::move(entry));
            }
        }
    }
    if (!fresh.empty()) {
        entries.insert(entries.end(), fresh.begin(), fresh.end());
        if (entries.size() > maxManifestEntries) {
            entries.erase(entries.begin(), entries.end() - static_cast<std::ptrdiff_t>(maxManifestEntries));
        }
        context.store.manifestPut(context.manifestKey, encodeManifest(entries));
        for (const auto& entry : fresh | std::views::reverse) {
            if (entryMatches(context, entry)) {
                if (const auto exitCode = serve(context, entry)) {
                    return exitCode;
                }
            }
        }
    }
    context.store.count("remote_miss");
    return std::nullopt;
}

// Publishes a freshly stored result to the remote cache: the output blobs, the ActionResult, then
// the manifest, merged with the one the server already holds. The requests go in four batches,
// each one round trip: what the server lacks and its manifest; the missing blobs and the content of
// that manifest; the ActionResult and the merged manifest; the entry that points to that manifest.
// Nothing is published before what it refers to has been stored.
void upload(Context& context, const std::vector<ManifestEntry>& localEntries, const Digest& actionDigest, const ActionResult& result) {
    using Operation     = RemoteCache::Operation;
    RemoteCache& remote = *context.remote;
    const auto   count  = result.outputFiles.size();

    std::vector<Operation> probe;
    for (const auto& file : result.outputFiles) {
        probe.push_back(RemoteCache::checking("cas", file.digest.hash, file.digest.size));
    }
    probe.push_back(RemoteCache::getting("ac", context.manifestKey, manifestKeySize));
    remote.run(probe);

    // The server's manifest, from the local CAS when this machine has it.
    std::optional<std::string> known;
    std::optional<Digest>      knownDigest;
    if (const auto holder = probe.back().found ? ActionResult::decode(probe.back().content) : std::nullopt) {
        for (const auto& file : holder->outputFiles) {
            if (file.path == manifestOutput) {
                knownDigest = file.digest;
            }
        }
    }
    if (knownDigest && useLocalBlob(context, *knownDigest, true)) {
        known = context.store.casRead(*knownDigest);
        // A damaged local copy must not replace the server's manifest with what it holds.
        if (known && digestOf(*known) != *knownDigest) {
            known.reset();
        }
    }

    // The contents are kept here while the batch refers to them: reserved, so never moved.
    std::vector<std::string> contents;
    contents.reserve(count);
    std::vector<Operation> blobs;
    bool                   stored = true;
    for (std::size_t i = 0; i < count; ++i) {
        if (probe[i].found) {
            continue;
        }
        auto content = context.store.casRead(result.outputFiles[i].digest);
        // A damaged blob is not sent: it would damage the cache of everyone.
        if (!content || digestOf(*content) != result.outputFiles[i].digest) {
            // Absent, or there but not what its digest says, or not to be decompressed.
            if (context.store.casHas(result.outputFiles[i].digest)) {
                reportDamagedBlob(context, result.outputFiles[i].digest);
                context.store.casRemove(result.outputFiles[i].digest);
            }
            stored = false;
            break;
        }
        contents.push_back(std::move(*content));
        blobs.push_back(RemoteCache::putting("cas", result.outputFiles[i].digest.hash, contents.back()));
    }
    // Last in the batch: the only request whose answer may be large.
    const bool fetchKnown = stored && knownDigest && !known;
    if (fetchKnown) {
        blobs.push_back(RemoteCache::getting("cas", knownDigest->hash, knownDigest->size));
    }
    if (!blobs.empty() && stored) {
        remote.run(blobs);
    }
    for (std::size_t i = 0; stored && i < contents.size(); ++i) {
        stored = blobs[i].found;
    }
    if (fetchKnown && blobs.back().found) {
        if (digestOf(blobs.back().content) == *knownDigest) {
            known = std::move(blobs.back().content);
        } else {
            context.log("remote error", std::format("remote blob {} does not match its digest", knownDigest->hash));
            context.store.count("remote_error");
        }
    }
    if (!stored) {
        return;
    }

    // Entries the server knows and this machine does not are kept, as the oldest ones.
    std::vector<ManifestEntry> merged;
    if (known) {
        for (auto& entry : decodeManifest(*known)) {
            if (!std::ranges::contains(localEntries, entry)) {
                merged.push_back(std::move(entry));
            }
        }
    }
    merged.insert(merged.end(), localEntries.begin(), localEntries.end());
    if (merged.size() > maxManifestEntries) {
        merged.erase(merged.begin(), merged.end() - static_cast<std::ptrdiff_t>(maxManifestEntries));
    }
    const std::string manifest = encodeManifest(merged);
    ActionResult      holder;
    holder.outputFiles.push_back({std::string{manifestOutput}, digestOf(manifest)});
    const std::string encodedResult = result.encode();
    const std::string encodedHolder = holder.encode();
    std::array        records{RemoteCache::putting("ac", actionDigest.hash, encodedResult, actionDigest.size),
                       RemoteCache::putting("cas", holder.outputFiles.front().digest.hash, manifest)};
    remote.run(records);
    if (!std::ranges::all_of(records, &Operation::found)) {
        return;
    }
    // Only now: an entry pointing to a manifest the server lacks would hide the entries it had.
    if (remote.put("ac", context.manifestKey, encodedHolder, manifestKeySize)) {
        context.store.count("remote_store");
    }
}

// Records in the entry those of the macros left out of the key that the unit uses: named in a file it
// read, or in the definition of another macro, and all of them where that cannot be told. One that the
// user did not list is also used where the words of those files could be pasted into its name.
bool recordUsedMacros(Context& context, ManifestEntry& entry) {
    if (context.ignorable.empty()) {
        return true;
    }
    // A unit that provides a module hands its macros to the BMI, which Clang records.
    bool                  all = !entry.provides.empty();
    std::vector<fs::path> files{context.sourceAbsolute};
    for (const auto& dependency : entry.dependencies) {
        files.push_back(absoluteNormal(context.cwd, dependency.path));
    }
    std::vector<std::string> pasted;  // those that nobody said are never built out of pieces
    std::vector<std::string> listed;
    KeyHasher                names;
    names.field("cppmcache-macro-uses-1");
    for (const auto& [name, definition] : context.ignorable) {
        const bool stated = std::ranges::contains(context.config.ignoreMacros, name);
        (stated ? listed : pasted).push_back(name);
        names.field(stated ? "listed" : "pasted").field(name);
    }
    const std::string                            asked = names.finishHex();
    std::map<std::string, MacroUse, std::less<>> uses;
    for (const auto& file : files) {
        const auto info = context.store.fileInfo(file);
        if (!info) {
            return false;
        }
        const std::string extension = file.extension().string();
        // A precompiled header holds macros that no scan sees.
        all = all || extension == ".gch" || extension == ".pch";
        if (all || info->binary) {
            continue;
        }
        const std::string key = KeyHasher{}.field(asked).field(info->digest.hash).finishHex();
        if (const auto known = context.store.searchPathGet(key)) {
            if (std::map<std::string, MacroUse, std::less<>> read; addMacroUses(*known, read)) {
                addMacroUses(*known, uses);
                continue;
            }
        }
        const auto content = readFile(file);
        if (!content) {
            return false;
        }
        const std::string described = describeMacroUses(*content, pasted, listed);
        addMacroUses(described, uses);
        if (digestOf(*content) == info->digest) {
            context.store.searchPathPut(key, described);
        }
    }
    for (const auto& [name, definition] : context.ignorable) {
        auto& [mentioned, pieces] = uses[name];
        for (const auto& other : context.invocation.macroDefinitions) {
            if (definedName(other) == name) {
                continue;
            }
            mentioned        = mentioned || mentionsMacro(other, name);
            std::string line = other;
            if (const auto separator = line.find_first_of("=#"); separator != std::string::npos) {
                line[separator] = ' ';
            }
            collectPieces("#define " + line, name, pieces);
        }
        if (all || mentioned || (std::ranges::contains(pasted, name) && spelledByPieces(name, pieces))) {
            entry.usedMacros.emplace_back(name, definition);
        }
    }
    return true;
}

// Whether the object or the BMI holds the macros of the command line, or the command line itself.
bool recordsMacros(const Context& context) {
    const auto& arguments = context.invocation.keyArguments;
    if (msvcSyntax(context.kind)) {
        // CodeView records the command line.
        return std::ranges::any_of(arguments,
                                   [](const std::string& argument) {
                                       return argument == "/Z7" || argument == "-Z7" || argument == "/Zi" || argument == "/ZI";
                                   })
               || (context.kind == CompilerKind::clangCl && requestsDebugInformation(arguments));
    }
    return std::ranges::any_of(arguments, [](const std::string& argument) {
        return (argument.starts_with("-g") && argument.ends_with("3")) || argument == "-fdebug-macro" || argument == "-grecord-command-line"
               || argument == "-frecord-command-line" || argument == "-frecord-gcc-switches" || argument == "-dD" || argument == "-dM";
    });
}

// Whether the compilation writes or reads a file that holds what other units declare, or is an analysis.
bool sharesDeclarations(const Context& context) {
    const Invocation& invocation = context.invocation;
    return !invocation.moduleOutput.empty() || invocation.precompile || invocation.headerUnit || invocation.moduleOnly || invocation.writesPrecompiledHeader
           || invocation.createsMsvcPch || invocation.usesMsvcPch || invocation.sourceIsBmi || !invocation.unnamedModuleFiles.empty()
           || !invocation.includedPrecompiledHeaders.empty() || context.tidy() || std::ranges::any_of(context.modules.files, [](const auto& module) {
                  return isHeaderUnitName(module.first);
              });
}

// Whether the compilation writes or reads something that holds macros, which then stay in its key.
bool holdsMacros(const Context& context) {
    return sharesDeclarations(context) || recordsMacros(context);
}

// Whether the comments of a header can change nothing in the outputs, as long as no token moves. They do
// where a digest of the file is recorded (CodeView, the DWARF of Clang), where a coverage mapping or a
// warning looks at them, in a file that other compilers read, and where an option hands the text to
// something else. withoutTrailingComments() reads C++14 and later.
bool commentsLeaveNoTrace(const Context& context) {
    const auto& arguments = context.invocation.keyArguments;
    // A precompiled header may stand in for a header named by -include, and is refused once one of the
    // headers it was made from changes.
    if (sharesDeclarations(context) || !context.invocation.forcedIncludes.empty() || context.invocation.scan != Scan::none || context.invocation.trigraphs
        || (context.kind != CompilerKind::gcc && (requestsDebugInformation(arguments) || recordsMacros(context)))) {
        return false;
    }
    const std::string extension = fs::path{context.invocation.source}.extension().string();
    if (extension == ".c" || extension == ".i" || extension == ".ii") {
        return false;
    }
    constexpr std::array refused{"-C"sv,
                                 "/TC"sv,
                                 "/Tc"sv,
                                 "/analyze"sv,
                                 "-analyze"sv,
                                 "-gcodeview"sv,
                                 "-fcoverage"sv,
                                 "-fplugin"sv,
                                 "-Xclang"sv,
                                 "-mllvm"sv,
                                 "-ansi"sv,
                                 "-Wdocumentation"sv,
                                 "-Weverything"sv,
                                 "-Wimplicit-fallthrough=1"sv,
                                 "-Wtrailing-whitespace"sv,
                                 "-Wleading-whitespace"sv};
    for (std::size_t i = 0; i < arguments.size(); ++i) {
        const std::string& argument = arguments[i];
        const auto         begins   = [&](std::string_view prefix) {
            return argument.starts_with(prefix);
        };
        // `-x c++` is what some build tools write for any source.
        if (std::ranges::any_of(refused, begins) || (begins("-x") && (argument != "-x" || i + 1 == arguments.size() || arguments[i + 1] != "c++"))) {
            return false;
        }
        for (const std::string_view prefix : {"-std=", "--std="}) {
            if (argument.starts_with(prefix)) {
                const std::string_view standard = std::string_view{argument}.substr(prefix.size());
                const auto             cxx      = standard.find("++");
                if (cxx == std::string_view::npos || std::ranges::contains(std::array<std::string_view, 4>{"98", "03", "0x", "11"}, standard.substr(cxx + 2))) {
                    return false;
                }
            }
        }
    }
    return true;
}

// Whether a compiler said something beyond the name of the source, which MSVC always prints: a diagnostic
// could quote a comment.
bool saidSomething(CompilerKind kind, std::string_view output, std::string_view errors) {
    if (!msvcSyntax(kind)) {
        return !output.empty() || !errors.empty();
    }
    // Every message has a code, `C4100:` or `D9002 :`, in any language; clang-cl writes `warning:`.
    for (const std::string_view text : {output, errors}) {
        if (text.contains("warning:")) {
            return true;
        }
        for (std::size_t at = 0; at + 6 < text.size(); ++at) {
            if (text[at] == ' ' && (text[at + 1] == 'C' || text[at + 1] == 'D') && std::ranges::all_of(text.substr(at + 2, 4), [](char c) {
                    return c >= '0' && c <= '9';
                })) {
                return true;
            }
        }
    }
    return false;
}

// The macros of the command that can be left out of its key: those of CPPMCACHE_IGNORE_MACROS and, when
// paths are made relative, those that hold a path under the base directory. Such a path cannot be rewritten
// as those of `-I` are, since it is part of the program, but most units never use it.
std::map<std::string, Digest> ignorableMacros(const Context& context) {
    const Invocation&                  invocation = context.invocation;
    std::map<std::string, std::string> definitions;
    std::set<std::string_view>         names{context.config.ignoreMacros.begin(), context.config.ignoreMacros.end()};
    // Where the command also undefines macros, the order of its options counts, and the key keeps it.
    const bool undefines = std::ranges::any_of(invocation.keyArguments, [](const std::string& argument) {
        return argument.starts_with("-U") || argument.starts_with("/U") || argument.starts_with("--undefine-macro");
    });
    for (const auto& definition : invocation.macroDefinitions) {
        if (!undefines && ignorableName(definedName(definition)) && holdsPathUnder(definition, context.baseDirectory.generic_string(), onWindows)) {
            names.insert(definedName(definition));
        }
    }
    // Every definition of such a name leaves the key, and the last one counts: the digest is that of all.
    for (const auto& definition : invocation.macroDefinitions) {
        const std::string_view name = definedName(definition);
        if (names.contains(name)) {
            definitions[std::string{name}] += definition + '\n';
        }
    }
    std::map<std::string, Digest> result;
    if (holdsMacros(context)) {
        return result;
    }
    for (const auto& [name, definition] : definitions) {
        result.emplace(name, digestOf(definition));
    }
    return result;
}

// The key of the current command, as recorded for its object.
KeyRecord keyRecord(const Context& context, const ManifestEntry& entry) {
    KeyRecord record;
    for (const auto& [name, value] : context.platform) {
        if (name == "cppmcache.compiler") {
            record.compiler = value;
        } else if (name == "cppmcache.format") {
            record.format = value;
        } else {
            record.platform.emplace_back(name, shortDigest(value));
        }
    }
    for (const auto& [name, value] : context.command.environment) {
        record.platform.emplace_back("env." + name, shortDigest(value));
    }
    std::vector<std::string> ignored;
    for (const auto& [name, definition] : context.ignorable) {
        ignored.push_back(name);
    }
    record.options     = namedOptions(withoutDefinitions(context.invocation.keyArguments, ignored, msvcSyntax(context.kind)), msvcSyntax(context.kind));
    record.source      = context.sourceDigest.hash;
    record.shape       = commandShape(withoutDefinitions(context.invocation.keyArguments, ignored, msvcSyntax(context.kind)), msvcSyntax(context.kind));
    record.manifestKey = context.manifestKey;
    record.entry       = digestOf(encodeManifest({entry})).hash;
    return record;
}

// The object a record is filed under: relative where the path is relocatable, so that checkouts
// share it as they share their entries. With `here`, by its absolute path: what this build directory
// stored last, whatever another checkout stored since.
std::string recordName(const Context& context, bool here = false) {
    const Invocation& invocation = context.invocation;
    const std::string output = !invocation.object.empty() ? invocation.object : !invocation.moduleOutput.empty() ? invocation.moduleOutput : invocation.source;
    // The scan of a unit and its compilation share the object, and nothing else.
    const std::string scan     = invocation.scan == Scan::none ? "" : context.tidy() ? "tidy:" : "scan:";
    const std::string absolute = absoluteNormal(context.cwd, output).generic_string();
    return digestOf(scan + (here ? absolute : context.storedPath(absolute))).hash;
}

// Whether the compilation writes a file that leads its readers to the sources by their absolute paths. A
// Clang BMI records them, which its importers and the second phase of a two-phase compilation read: one
// made in another checkout would lead them there. A precompiled header records them too, and Clang checks
// them when it reads one.
bool recordsSourcePaths(const Context& context) {
    const Invocation& invocation = context.invocation;
    return (context.kind == CompilerKind::clang && (!invocation.moduleOutput.empty() || invocation.precompile)) || invocation.writesPrecompiledHeader
           || invocation.createsMsvcPch;
}

// Where the working directory of a compilation is filed for all directories: by the path of the
// object from the working directory, the source, the compiler and what the command says apart from its
// paths, so that the same compilation from another directory finds it, and no other one does.
std::string elsewhereName(const Context& context, const KeyRecord& record) {
    const Invocation& invocation = context.invocation;
    const std::string output = !invocation.object.empty() ? invocation.object : !invocation.moduleOutput.empty() ? invocation.moduleOutput : invocation.source;
    const std::string scan   = invocation.scan == Scan::none ? "" : context.tidy() ? "tidy:" : "scan:";
    const fs::path    absolute = absoluteNormal(context.cwd, output);
    const fs::path    relative = absolute.lexically_relative(context.cwd);
    // What else the key holds, the environment included, but not the working directory. A file of
    // extra_files_to_hash is named by its path: its content alone is compared.
    std::string platform;
    for (const auto& [name, value] : record.platform) {
        if (name != "cppmcache.cwd") {
            platform += std::format("{}={}\n", name.starts_with("cppmcache.extra.") ? "cppmcache.extra" : name, value);
        }
    }
    // The source by its place from the working directory: two files of one content are two sources.
    const std::string source = absoluteNormal(context.cwd, context.invocation.source).lexically_relative(context.cwd).generic_string();
    return digestOf(std::format("elsewhere:{}{}\n{}\n{}\n{}\n{}\n{}\n{}",
                                scan,
                                (relative.empty() ? absolute.filename() : relative).generic_string(),
                                record.source,
                                record.compiler,
                                record.format,
                                record.shape,
                                platform,
                                source))
        .hash;
}

// What differs between the entry last stored for an object, `before`, and the one of this
// compilation. With nothing that does, it would have matched: it was evicted.
Reason entryDifference(const ManifestEntry& before, const ManifestEntry& after) {
    const auto isBmi = [](const std::string& path) {
        const std::string extension = fs::path{path}.extension().string();
        return extension == ".gcm" || extension == ".bmi" || extension == ".pcm" || extension == ".ifc";
    };
    constexpr std::string_view    bmiChanged = "the BMI of an imported module changed";
    std::map<std::string, Digest> dependencies;
    for (const auto& dependency : before.dependencies) {
        dependencies.emplace(dependency.path, dependency.digest);
    }
    std::optional<std::string> added;
    for (const auto& dependency : after.dependencies) {
        const auto found = dependencies.find(dependency.path);
        if (found == dependencies.end()) {
            added = added.value_or(dependency.path);
            continue;
        }
        if (found->second != dependency.digest) {
            return {std::string{isBmi(dependency.path) ? bmiChanged : "a header changed"}, dependency.path};
        }
        dependencies.erase(found);
    }
    std::map<std::string, Digest> imports;
    for (const auto& import : before.imports) {
        imports.emplace(import.name, import.digest);
    }
    std::optional<std::string> imported;
    for (const auto& import : after.imports) {
        const auto found = imports.find(import.name);
        if (found == imports.end()) {
            imported = imported.value_or(import.name);
            continue;
        }
        if (found->second != import.digest) {
            return {std::string{bmiChanged}, import.name};
        }
        imports.erase(found);
    }
    if (imported || !imports.empty()) {
        return {"the imported modules changed", imported ? *imported : imports.begin()->first};
    }
    if (added || !dependencies.empty()) {
        return {"the headers read changed", added ? *added : dependencies.begin()->first};
    }
    std::map<std::string, Digest> macros{before.usedMacros.begin(), before.usedMacros.end()};
    for (const auto& [name, definition] : after.usedMacros) {
        if (const auto found = macros.find(name); found != macros.end() && found->second != definition) {
            return {std::format("option -D{}: value changed", name)};
        }
    }
    if (before.configurations != after.configurations) {
        return {"the configuration of clang-tidy changed"};
    }
    std::vector<std::string> left = before.knownShadows;
    std::vector<std::string> now  = after.knownShadows;
    std::ranges::sort(left);
    std::ranges::sort(now);
    std::vector<std::string> moved;
    std::ranges::set_symmetric_difference(left, now, std::back_inserter(moved));
    if (!moved.empty()) {
        return {"a header that could shadow another appeared or left", moved.front()};
    }
    return {"the entry was evicted"};
}

// What to change in a command whose key holds the working directory, so that it no longer does: a prefix
// map of the base directory, if debug information is all that records it. Nothing where that does not help.
std::string directoryAdvice(const Context& context) {
    const auto& arguments = context.invocation.keyArguments;
    if (context.baseDirectory.empty() || msvcSyntax(context.kind) || recordsSourcePaths(context)) {
        return {};
    }
    const std::string map    = std::format("-ffile-prefix-map={}=.", context.baseDirectory.generic_string());
    auto              mapped = arguments;
    mapped.push_back(map);
    if (!embedsWorkingDirectory(context.kind, arguments, context.cwd) || embedsWorkingDirectory(context.kind, mapped, context.cwd)) {
        return {};
    }
    return std::format("debug information records it, unless {} is given", map);
}

// What to set where the value of a macro, named with its option, holds a path. The value is not said.
std::string macroAdvice(const Context& context, std::string_view option) {
    if (option.size() < 3 || option[1] != 'D' || holdsMacros(context)) {
        return {};
    }
    const std::string_view name = option.substr(2);
    if (!ignorableName(name) || context.ignorable.contains(std::string{name})
        || !std::ranges::any_of(context.invocation.macroDefinitions, [&](const std::string& definition) {
               return definedName(definition) == name && holdsAbsolutePath(definition);
           })) {
        return {};
    }
    return std::format("it holds a path; CPPMCACHE_IGNORE_MACROS={} leaves it out of the units that do not use it", name);
}

// Why this compilation was not served: the first of the things that differ from what was last
// stored for the same object, in this build directory if it stored one.
Reason missReason(Context& context, const KeyRecord& current, const ManifestEntry& entry) {
    if (context.config.recache) {
        return {"compiled again on request (CPPMCACHE_RECACHE)"};
    }
    if (!context.unrestored.empty()) {
        return {"an output could not be restored", context.unrestored};
    }
    auto before = decodeRecord(context.store.lastGet(recordName(context, true)).value_or(""));
    if (!before) {
        before = decodeRecord(context.store.lastGet(recordName(context)).value_or(""));
    }
    if (!before) {
        if (const auto directory = context.store.lastGet(elsewhereName(context, current)); directory && *directory != context.cwd.generic_string()) {
            return {"compiled from another directory", *directory};
        }
        return {"no earlier entry for this object"};
    }
    if (before->compiler != current.compiler) {
        return {"the compiler changed"};
    }
    if (before->format != current.format) {
        return {"cppmcache changed the format of its keys"};
    }
    if (const auto option = firstDifference(before->options, current.options)) {
        return {std::format("option {}: {}", option->first, option->second), option->second == "value changed" ? macroAdvice(context, option->first) : ""};
    }
    if (const auto value = firstDifference(before->platform, current.platform)) {
        const std::string& name = value->first;
        if (name == "cppmcache.ignorable") {
            return {"the macros that can be left out of the key changed"};
        }
        if (name == "cppmcache.cwd") {
            return {"the working directory changed", directoryAdvice(context)};
        }
        if (name == "cppmcache.tidy") {
            return {"clang-tidy changed"};
        }
        if (name == "cppmcache.processor") {
            return {"the processor changed"};
        }
        if (name.starts_with("env.")) {
            return {std::format("environment variable {}: {}", name.substr(4), value->second)};
        }
        if (name.starts_with("cppmcache.extra.")) {
            return {"a file of extra_files_to_hash changed", name.substr(std::string_view{"cppmcache.extra."}.size())};
        }
        return {"the key changed", name};
    }
    if (before->options != current.options) {
        return {"the order of the options changed"};
    }
    if (before->source != current.source) {
        return {"the source changed"};
    }
    for (const auto& previous : decodeManifest(context.store.manifestGet(before->manifestKey).value_or(""))) {
        if (digestOf(encodeManifest({previous})).hash == before->entry) {
            return entryDifference(previous, entry);
        }
    }
    return {"the entry was evicted"};
}

// Actually compiles, then records the result if all the inputs could be identified.
int compileAndStore(Context& context) {
    Store&            store      = context.store;
    const Invocation& invocation = context.invocation;

    // The inputs are read from a report of the compiler: a make-style dependency file for GCC and
    // Clang, a JSON one for MSVC. It is requested here when the command does not ask for it.
    const bool               msvc        = context.kind == CompilerKind::msvc;
    std::vector<std::string> commandLine = context.launchPrefix;
    std::ranges::copy(context.compileCommand, std::back_inserter(commandLine));
    fs::path   depfile    = context.cwd / invocation.depfile;
    const bool ownDepfile = invocation.depfile.empty();
    if (msvc && ownDepfile) {
        depfile = store.temporaryFile(".json");
        commandLine.insert(commandLine.end(), {"/sourceDependencies", depfile.string()});
    } else if (context.kind == CompilerKind::clangCl) {
        // clang-cl writes Clang's dependency file when Clang's options reach it.
        depfile = store.temporaryFile(".d");
        commandLine.insert(commandLine.end(), {"/clang:-MD", "/clang:-MF" + depfile.string()});
    } else if (context.tidy()) {
        // clang-tidy drops the dependency options of a compilation, but for this form of them, which
        // Clang's driver reads later. Its report names what the analysis read.
        depfile     = store.temporaryFile(".d");
        commandLine = context.tidyCommand;
        commandLine.insert(commandLine.begin() + 1, "--extra-arg=-Wp,-MD," + depfile.string());
    } else if (ownDepfile && !invocation.sourceIsBmi) {
        depfile = store.temporaryFile(".d");
        commandLine.insert(commandLine.end(), {"-MD", "-MF", depfile.string()});
    }
    const fs::path capturedOutput = store.temporaryFile(".out");
    const fs::path capturedError  = store.temporaryFile(".err");

    // State of the table's BMIs before the compilation: those that change are those the unit provides.
    // The dependency file does not always say so (see Invocation::makeModuleRules).
    struct FileState {
        bool               exists = false;
        std::uintmax_t     size   = 0;
        fs::file_time_type modified{};
        bool               operator==(const FileState&) const = default;
    };
    const auto stateOf = [&](const std::string& file) {
        std::error_code ignored;
        const fs::path  path = absoluteNormal(context.cwd, file);
        FileState       state;
        state.exists = fs::is_regular_file(path, ignored);
        if (state.exists) {
            state.size     = fs::file_size(path, ignored);
            state.modified = fs::last_write_time(path, ignored);
        }
        return state;
    };
    std::map<std::string, FileState> before;
    for (const auto& [name, file] : context.modules.files) {
        before[name] = stateOf(file);
    }

    // Writing the outputs changes the dates of the directories that receive them, so the date of
    // such a directory cannot reveal a tested header removed from it while the compiler runs: what
    // they hold is listed beforehand instead.
    std::vector<fs::path> outputDirectories;
    // With GCC, the BMIs of the module map are where a provided one is written, a header unit's
    // or that of -fmodule-only among them.
    std::vector<std::string> outputs{invocation.object, invocation.depfile, invocation.moduleOutput, invocation.scanOutput};
    if (!invocation.moduleMap.empty()) {
        for (const auto& [name, file] : context.modules.files) {
            outputs.push_back(file);
        }
    }
    for (const std::string& output : outputs) {
        if (!output.empty()) {
            if (const fs::path directory = comparablePath(absoluteNormal(context.cwd, output).parent_path());
                !std::ranges::contains(outputDirectories, directory)) {
                outputDirectories.push_back(directory);
            }
        }
    }
    std::set<fs::path> outputEntries;
    for (const auto& directory : outputDirectories) {
        std::error_code listing;
        for (fs::directory_iterator item{directory, listing}; !listing && item != fs::directory_iterator{}; item.increment(listing)) {
            outputEntries.insert(comparablePath(item->path()));
        }
    }
    // So does the rest of the build to the working directory, which a build tool and its other jobs
    // write to at any time: it is listed as well. Nothing if it cannot be, and its date is then used
    // for the files present there.
    const fs::path                    workingDirectory = comparablePath(context.cwd);
    std::optional<std::set<fs::path>> workingEntries;
    if (!std::ranges::contains(outputDirectories, workingDirectory)) {
        std::error_code listing;
        workingEntries.emplace();
        for (fs::directory_iterator item{context.cwd, listing}; !listing && item != fs::directory_iterator{}; item.increment(listing)) {
            workingEntries->insert(comparablePath(item->path()));
        }
        if (listing) {
            workingEntries.reset();
        }
    }

    // A configuration that comes or goes above the source while clang-tidy runs.
    const auto sourceConfigurations = context.tidy() ? tidyConfigurations(context, {}) : std::nullopt;

    // A `.dwo` or `.gcno` file is not written by every such command: Clang writes no `.dwo` without
    // -g. The previous one is set aside while the compiler runs, so that one present afterwards is
    // this compilation's, which no comparison of dates can tell on a file system with coarse times.
    // It is put back if the compiler wrote none, as it would have stayed without the cache.
    // Anything but a regular file, such as a symbolic link or a directory, is left alone for the
    // compiler to handle as it would without the cache, and so is a file that cannot be moved: the
    // result is then not stored.
    std::vector<std::pair<fs::path, fs::path>> setAside;
    std::optional<Reason>                      sidecarUnknown;
    for (const auto& [wanted, logical] : {
             std::pair{   invocation.splitDwarf,  "dwo"},
             std::pair{invocation.coverageNotes, "gcno"}
    }) {
        std::error_code error;
        const fs::path  path = *context.outputPath(logical);
        if (!wanted || !fs::exists(fs::symlink_status(path, error))) {
            continue;
        }
        if (!fs::is_regular_file(fs::symlink_status(path, error))) {
            sidecarUnknown = Reason{std::format("existing .{} path is not a regular file", logical), path.generic_string()};
            continue;
        }
        // A name of its own, so that no file of the user is replaced.
        fs::path aside;
        do {
            aside = siblingPath(path, std::format(".cppmcache-{:016x}", std::uniform_int_distribution<std::uint64_t>{}(randomEngine())));
        } while (fs::exists(fs::symlink_status(aside, error)));
        fs::rename(path, aside, error);
        if (error) {
            sidecarUnknown = Reason{std::format("existing .{} file cannot be set aside", logical), path.generic_string()};
        } else {
            setAside.emplace_back(path, aside);
        }
    }

    const auto started = fs::file_time_type::clock::now();
    context.phase("prepare");
    std::string captureProblem;
    const auto  captured = tryExecuteCaptured(commandLine, capturedOutput, capturedError, captureProblem);
    if (!captured) {
        // The probe of the cache directory was right when it was made: this is a disk that has
        // since filled up, run out of inodes or become unwritable.
        std::error_code error;
        for (const auto& [path, aside] : setAside) {
            fs::rename(aside, path, error);
        }
        context.abandoned = captureProblem;
        return 0;
    }
    const int exitCode = *captured;
    // Asked before the capture files are removed: they may be what keeps the disk full.
    const bool captureSpaceLow = store.captureSpaceLow();
    context.phase("compile");
    std::set<std::string> sidecarsWritten;
    for (const auto& [wanted, logical] : {
             std::pair{   invocation.splitDwarf,  "dwo"},
             std::pair{invocation.coverageNotes, "gcno"}
    }) {
        std::error_code error;
        if (wanted && fs::exists(*context.outputPath(logical), error)) {
            sidecarsWritten.insert(logical);
        }
    }
    for (const auto& [path, aside] : setAside) {
        std::error_code error;
        if (fs::exists(path, error)) {
            fs::remove(aside, error);
        } else {
            fs::rename(aside, path, error);
        }
    }
    const std::string standardOutput = readFile(capturedOutput).value_or("");
    const std::string standardError  = readFile(capturedError).value_or("");
    // The second phase of a two-phase compilation reads the BMI it compiles and those of the
    // command, and Clang writes no dependency file for it: the BMIs are the inputs, as for any
    // Clang command.
    const bool      noReport = invocation.sourceIsBmi && ownDepfile;
    const auto      depText  = noReport ? std::optional<std::string>{std::string{}} : readFile(depfile);
    std::error_code error;
    fs::remove(capturedOutput, error);
    fs::remove(capturedError, error);
    if (ownDepfile && !noReport) {
        fs::remove(depfile, error);
    }
    if (captureSpaceLow) {
        context.abandoned = std::make_error_code(std::errc::no_space_on_device).message();
        return exitCode;
    }
    emit(std::cout, standardOutput);
    emit(std::cerr, standardError);

    if (exitCode != 0) {
        store.count("failed");
        context.log("failed", std::format("code {}", exitCode));
        return exitCode;
    }
    const auto uncacheable = [&](std::string category, std::string detail = {}) {
        const Reason reason{std::move(category), std::move(detail)};
        store.count("uncacheable");
        store.countReason("uncacheable", reason);
        context.log("uncacheable", reason.text());
        return exitCode;
    };
    if (store.readOnly()) {
        return uncacheable("the cache directory is read-only");
    }
    if (sidecarUnknown) {
        return uncacheable(sidecarUnknown->category, sidecarUnknown->detail);
    }
    if (!depText) {
        return uncacheable("dependency file missing");
    }

    // Classification of the files read by the compiler: headers on one side, imported BMIs on the other.
    const auto parsedDeps = msvc ? parseSourceDependencies(*depText) : std::optional{parseDepfile(*depText)};
    if (!parsedDeps) {
        return uncacheable("unreadable dependency report");
    }
    if (parsedDeps->headerUnits) {
        return uncacheable("the unit imports header units");
    }
    // MSVC names the provided module in its report, but the BMI is the /ifcOutput of the command.
    DepInfo     deps = *parsedDeps;
    std::string reportedModule;
    // A scan reads no BMI and writes none: what its report says of modules is the scan's own result.
    if (invocation.scan == Scan::msvc) {
        deps.provides.clear();
        deps.imports.clear();
    }
    if (msvc) {
        if (!deps.provides.empty() && invocation.moduleOutput.empty()) {
            return uncacheable("the unit provides a module but the command has no /ifcOutput");
        }
        if (!deps.provides.empty()) {
            reportedModule = deps.provides.front();
        }
        deps.provides.clear();
    }
    std::map<fs::path, std::string> moduleOfFile;
    for (const auto& [name, file] : context.modules.files) {
        moduleOfFile[absoluteNormal(context.cwd, file)] = name;
    }
    const fs::path moduleMapAbsolute = invocation.moduleMap.empty() ? fs::path{} : absoluteNormal(context.cwd, invocation.moduleMap);

    ManifestEntry entry;
    entry.provides       = deps.provides;
    entry.reportedModule = reportedModule;
    for (const auto& [name, file] : context.modules.files) {
        const FileState after = stateOf(file);
        if (after.exists && after != before[name] && !std::ranges::contains(entry.provides, name)) {
            entry.provides.push_back(name);
        }
    }
    std::ranges::sort(entry.provides);
    std::vector<std::string> importNames;
    std::vector<std::string> listedImports;  // BMIs of the table listed in the dependency file
    for (const auto& prerequisite : deps.prerequisites) {
        const fs::path absolute = absoluteNormal(context.cwd, prerequisite);
        if (absolute == context.sourceAbsolute || absolute == moduleMapAbsolute) {
            continue;
        }
        if (const auto found = moduleOfFile.find(absolute); found != moduleOfFile.end()) {
            if (std::ranges::contains(entry.provides, found->second)) {
                return uncacheable("the unit reads the BMI it produces", found->second);
            }
            importNames.push_back(found->second);
            listedImports.push_back(found->second);
            continue;
        }
        const auto info = store.fileInfo(absolute);
        if (!info) {
            return uncacheable("unreadable dependency", prerequisite);
        }
        // A BMI absent from the table is an indirect import: GCC finds it through the path recorded
        // in the BMI that imports it. It is therefore tied to its path, like a header.
        // Only a binary file is taken for one: a textual header may share the extension, and must be
        // checked as a header.
        const bool binaryInterface = info->binary
                                     && (absolute.extension() == ".gcm" || absolute.extension() == ".bmi" || absolute.extension() == ".pcm"
                                         || absolute.extension() == ".ifc" || absolute.extension() == ".gch" || absolute.extension() == ".pch");
        if (binaryInterface) {
            entry.dependencies.push_back({context.storedPath(prerequisite), info->digest});
            continue;
        }
        if (info->timeMacros) {
            return uncacheable("date or time macro in a header", prerequisite);
        }
        if (info->assemblerReads) {
            return uncacheable(".inc"
                               "bin or .inc"
                               "lude in a header",
                               prerequisite);
        }
        if (fs::last_write_time(absolute, error) >= started) {
            return uncacheable("input changed during the compilation", prerequisite);
        }
        entry.dependencies.push_back({context.storedPath(prerequisite), info->digest});
    }
    for (const auto& name : deps.imports) {
        if (!std::ranges::contains(importNames, name)) {
            importNames.push_back(name);
        }
    }
    if (context.kind == CompilerKind::clang) {
        // Clang does not say which BMIs it actually read: all those of the command count.
        for (const auto& [name, file] : context.modules.files) {
            if (!std::ranges::contains(importNames, name)) {
                importNames.push_back(name);
            }
        }
    }
    // MSVC's header units, named in its report by their header and BMI: the BMI is one of the
    // command's /headerUnit, and the header, which MSVC looked up in the search path, is a
    // dependency, so that one that comes to shadow it is seen.
    for (const auto& [header, bmi] : deps.headerUnitImports) {
        // The report and the command may spell one file differently, as a short 8.3 name on Windows.
        const fs::path bmiPath = absoluteNormal(context.cwd, bmi);
        const auto     found   = std::ranges::find_if(context.modules.files, [&](const auto& module) {
            return sameFile(absoluteNormal(context.cwd, module.second), bmiPath);
        });
        if (found == context.modules.files.end()) {
            return uncacheable("header unit absent from the command", header);
        }
        if (!std::ranges::contains(importNames, found->first)) {
            importNames.push_back(found->first);
        }
        const std::string stored = context.storedPath(header);
        entry.headerUnitHeaders.emplace_back(found->first, stored);
        if (!std::ranges::any_of(entry.dependencies, [&](const auto& dependency) {
                return dependency.path == stored;
            })) {
            const auto info = store.fileInfo(absoluteNormal(context.cwd, header));
            if (!info) {
                return uncacheable("header of an imported header unit not found", header);
            }
            if (fs::last_write_time(absoluteNormal(context.cwd, header), error) >= started) {
                return uncacheable("input changed during the compilation", header);
            }
            entry.dependencies.push_back({stored, info->digest});
        }
    }
    const auto& directImports = context.kind == CompilerKind::clang ? listedImports : deps.imports;
    for (const auto& name : importNames) {
        const auto found = context.modules.files.find(name);
        if (found == context.modules.files.end()) {
            return uncacheable("imported module absent from the module table", name);
        }
        const auto info = store.fileInfo(absoluteNormal(context.cwd, found->second));
        if (!info) {
            return uncacheable("unreadable BMI", found->second);
        }
        entry.imports.push_back({name, info->digest, std::ranges::contains(directImports, name)});
    }
    std::ranges::sort(entry.imports, {}, &ManifestEntry::Import::name);
    // A header unit is found by looking its header up in the search path, then its BMI by the
    // header's path: the header is a dependency, so that one that shadows it is seen, as for an
    // include. The dependency file names only the BMI.
    for (const auto& import : entry.imports) {
        if (context.kind != CompilerKind::gcc || !isHeaderUnitName(import.name)) {
            continue;
        }
        const fs::path    header = absoluteNormal(context.cwd, import.name);
        const std::string stored = context.storedPath(header.generic_string());
        if (std::ranges::any_of(entry.dependencies, [&](const auto& dependency) {
                return dependency.path == stored;
            })) {
            continue;
        }
        const auto info = store.fileInfo(header);
        if (!info) {
            return uncacheable("header of an imported header unit not found", import.name);
        }
        if (fs::last_write_time(header, error) >= started) {
            return uncacheable("input changed during the compilation", import.name);
        }
        entry.dependencies.push_back({stored, info->digest});
    }
    // A precompiled header used in place of a header named by -include, which the dependency file
    // does not name.
    for (const auto& candidate : precompiledHeaderCandidates(context)) {
        if (!fs::is_regular_file(candidate, error)) {
            continue;
        }
        const std::string stored = context.storedPath(candidate.generic_string());
        if (std::ranges::any_of(entry.dependencies, [&](const auto& dependency) {
                return dependency.path == stored;
            })) {
            continue;
        }
        const auto info = store.fileInfo(candidate);
        if (!info) {
            return uncacheable("unreadable precompiled header", candidate.generic_string());
        }
        if (fs::last_write_time(candidate, error) >= started) {
            return uncacheable("input changed during the compilation", candidate.generic_string());
        }
        entry.dependencies.push_back({stored, info->digest});
        // Clang checks the headers a precompiled header holds when it reads it, and refuses one
        // whose headers have changed: they are dependencies too, so that such a change recompiles
        // the unit and gives the compiler's answer.
        if (context.kind == CompilerKind::clang) {
            const auto inputs = bmiInputFiles(context, candidate);
            if (!inputs) {
                return uncacheable("the headers of a precompiled header are unknown", candidate.generic_string());
            }
            for (const auto& input : *inputs) {
                const std::string inputStored = context.storedPath(absoluteNormal(context.cwd, input).generic_string());
                if (std::ranges::any_of(entry.dependencies, [&](const auto& dependency) {
                        return dependency.path == inputStored;
                    })) {
                    continue;
                }
                const auto inputInfo = store.fileInfo(absoluteNormal(context.cwd, input));
                if (!inputInfo) {
                    return uncacheable("unreadable header of a precompiled header", input);
                }
                if (fs::last_write_time(absoluteNormal(context.cwd, input), error) >= started) {
                    return uncacheable("input changed during the compilation", input);
                }
                entry.dependencies.push_back({inputStored, inputInfo->digest});
            }
        }
    }
    // With debug information, Clang reads the sources of the modules it imports, and the object
    // depends on them: they are dependencies, although no dependency file names them. So are those
    // of the BMI the second phase of a two-phase compilation compiles, with or without it.
    // A BMI given by its path, as a header unit is, is found by its header, which Clang looks up in
    // the search path: its sources are dependencies too, so that a header that comes to shadow it is
    // seen.
    const bool debug = requestsDebugInformation(invocation.keyArguments);
    // So does an analysis, which can look at the code of a module and report it.
    const bool everySource = debug || invocation.sourceIsBmi || context.tidy();
    if (context.kind == CompilerKind::clang && (everySource || !invocation.unnamedModuleFiles.empty())) {
        std::vector<fs::path> bmis;
        if (invocation.sourceIsBmi) {
            bmis.push_back(context.sourceAbsolute);
        }
        for (const auto& import : entry.imports) {
            if (everySource || std::ranges::contains(invocation.unnamedModuleFiles, import.name)) {
                bmis.push_back(absoluteNormal(context.cwd, context.modules.files.at(import.name)));
            }
        }
        for (const auto& bmi : bmis) {
            std::vector<std::string> loaded;
            const auto               inputs = bmiInputFiles(context, bmi, &loaded);
            if (!inputs) {
                return uncacheable("the sources of an imported BMI are unknown", bmi.generic_string());
            }
            // Clang loads a BMI that another imports from the path recorded in it, even when the
            // command does not name it: such a BMI would not be followed.
            for (const auto& path : loaded) {
                const fs::path file = absoluteNormal(context.cwd, path);
                if (!std::ranges::any_of(context.modules.files, [&](const auto& module) {
                        return sameFile(absoluteNormal(context.cwd, module.second), file);
                    })) {
                    return uncacheable("BMI loaded through another, not named by the command", path);
                }
            }
            // A BMI given by its path was found by its header, which Clang looks up in the search
            // path: its sources can be shadowed, unlike those of a module found by its name.
            const bool searched = std::ranges::any_of(invocation.unnamedModuleFiles, [&](const std::string& name) {
                return sameFile(absoluteNormal(context.cwd, context.modules.files.at(name)), bmi);
            });
            for (const auto& input : *inputs) {
                const std::string stored = context.storedPath(absoluteNormal(context.cwd, input).generic_string());
                const auto        known  = std::ranges::find(entry.dependencies, stored, &ManifestEntry::Dependency::path);
                if (known != entry.dependencies.end()) {
                    known->recordedByBmi = known->recordedByBmi && !searched;
                    continue;
                }
                const auto inputInfo = store.fileInfo(absoluteNormal(context.cwd, input));
                if (!inputInfo) {
                    return uncacheable("unreadable source of an imported BMI", input);
                }
                if (fs::last_write_time(absoluteNormal(context.cwd, input), error) >= started) {
                    return uncacheable("input changed during the compilation", input);
                }
                entry.dependencies.push_back({stored, inputInfo->digest, !searched});
            }
        }
    }
    if (fs::last_write_time(context.sourceAbsolute, error) >= started) {
        return uncacheable("input changed during the compilation", invocation.source);
    }
    if (!context.mappedDirectories.empty()) {
        std::vector<std::string> paths{invocation.source};
        for (const auto& dependency : entry.dependencies) {
            paths.push_back(dependency.path);
        }
        if (const auto outside = context.mappedOutside(paths)) {
            return uncacheable("prefix map rewrites a path outside its directory", *outside);
        }
    }
    if (context.tidy()) {
        std::string problem;
        auto        configurations = tidyConfigurations(context, entry, &problem);
        if (!configurations) {
            return uncacheable("unreadable configuration of clang-tidy", problem);
        }
        if (tidyConfigurations(context, {}) != sourceConfigurations) {
            return uncacheable("input changed during the compilation", ".clang-tidy");
        }
        for (const auto& [path, digest] : *configurations) {
            if (fs::last_write_time(path, error) >= started) {
                return uncacheable("input changed during the compilation", path);
            }
        }
        // Only those of the file analysed add arguments: beside a header, they change nothing.
        for (const auto& [path, digest] : sourceConfigurations.value_or(std::vector<std::pair<std::string, Digest>>{})) {
            if (const auto text = readFile(path); !text || addsArguments(*text)) {
                return uncacheable("ExtraArgs in a clang-tidy configuration", path);
            }
        }
        entry.configurations = std::move(*configurations);
    }
    context.phase("inputs");
    // What already sits where a shadowing header would be did not win this compilation. Without
    // the compiler's search path that cannot be told, and the result is not stored: an entry that
    // cannot be checked against a new header must not exist.
    // A test whose header name a macro supplies, or whose operator is built or renamed, could look
    // anywhere: no set of places to watch covers it, so the result is not stored.
    Reason                obstacle;
    std::vector<fs::path> watched;
    std::set<std::string> tested;  // those of `watched` where a `__has_include` test looks
    bool                  resolved = false;
    const auto            shadows  = presentShadows(context, entry, &obstacle, &watched, &tested, &resolved);
    if (!shadows) {
        return uncacheable(obstacle.category, obstacle.detail);
    }
    // The places are inspected after the compilation: a file that appeared there, changed or left
    // while the compiler ran may not be in the state it saw. A file present is dated; a removal, which
    // matters for a tested header or a precompiled one, is dated by its directory, or, in a directory
    // that receives the outputs, told by the listing made before the compiler ran.
    std::set<fs::path> bases{comparablePath(context.sourceAbsolute.parent_path())};
    for (const auto& list : {std::cref(context.searchPath->quote), std::cref(context.searchPath->angle), std::cref(invocation.includeDirectories)}) {
        for (const auto& directory : list.get()) {
            bases.insert(comparablePath(absoluteNormal(context.cwd, directory)));
        }
    }
    for (const auto& directory : environmentIncludeDirectories()) {
        bases.insert(comparablePath(absoluteNormal(context.cwd, directory)));
    }
    for (const auto& dependency : entry.dependencies) {
        bases.insert(comparablePath(absoluteNormal(context.cwd, dependency.path).parent_path()));
    }
    std::set<fs::path> precompiledPlaces;
    for (const auto& candidate : precompiledHeaderCandidates(context)) {
        precompiledPlaces.insert(comparablePath(candidate));
    }
    std::unordered_set<std::string> checkedDirectories;
    // Whether what the working directory holds now is what it held before the compiler ran and files
    // of Ninja's own: it creates them as the first compilations of a build end, which changes the date
    // of the directory under the others.
    std::optional<bool> onlyNinjaAppeared;
    const auto          ninjaAccountsForTheDate = [&] {
        if (!onlyNinjaAppeared) {
            const std::array own{comparablePath(context.cwd / ".ninja_deps"), comparablePath(context.cwd / ".ninja_log")};
            std::error_code  listing;
            std::size_t      kept     = 0;
            bool             appeared = false;
            bool             other    = false;
            for (fs::directory_iterator item{context.cwd, listing}; !listing && item != fs::directory_iterator{}; item.increment(listing)) {
                const fs::path entry = comparablePath(item->path());
                if (workingEntries->contains(entry)) {
                    ++kept;
                } else if (std::ranges::contains(own, entry)) {
                    appeared = true;
                } else {
                    other = true;
                }
            }
            onlyNinjaAppeared = !listing && !other && appeared && kept == workingEntries->size();
        }
        return *onlyNinjaAppeared;
    };
    Listings listings;
    for (const auto& place : watched) {
        // Where a shadowing header would be and no file is now, none took part in the compilation: one
        // that the compiler read is in the dependency file, and would be missed there; one it did not
        // read changed nothing. Nothing is asked of the directory then: the other jobs of a build write
        // into directories that mirror those of the sources, an archive or a generated file for
        // instance. A tested header or a precompiled one can be used without being named.
        const fs::path comparable = comparablePath(place);
        const bool     probe      = tested.contains(comparable.generic_string());
        const bool     shadowOnly = !probe && !precompiledPlaces.contains(comparable);
        if (shadowOnly && listings.state(place.generic_string()).kind != PathState::Kind::regular) {
            continue;
        }
        // One call tells both whether the place exists and when it last changed.
        const auto modified = fs::last_write_time(place, error);
        if (!error && modified >= started) {
            return uncacheable("input changed during the compilation", place.generic_string());
        }
        // For a tested header, the nearest directory that still exists on the way to the place, and
        // its entry on that way: removing a whole directory of tested headers is dated by the one
        // that held it. The climb stops at the directory the place was formed from (a search,
        // project or includer directory), which is not itself dated: other jobs of a parallel build
        // write into such directories, and a place under one usually never existed at all.
        fs::path entryOnPath = comparable;
        fs::path directory   = entryOnPath.parent_path();
        bool     climbed     = false;
        while (probe && !fs::is_directory(directory, error) && directory.has_relative_path() && !bases.contains(directory)) {
            entryOnPath = directory;
            directory   = directory.parent_path();
            climbed     = true;
        }
        if (climbed && (bases.contains(directory) || !fs::is_directory(directory, error))) {
            continue;
        }
        if (std::ranges::contains(outputDirectories, directory)) {
            if (!fs::exists(entryOnPath, error) && outputEntries.contains(entryOnPath)) {
                return uncacheable("input changed during the compilation", entryOnPath.generic_string());
            }
            continue;
        }
        // What remains is a file present: one moved there with an old date is told by the listing, or
        // else by the date of the directory. A tested header or a precompiled one may have come and
        // gone while the compiler ran, and only the date of the directory says so.
        if (workingEntries && directory == workingDirectory && shadowOnly) {
            if (!workingEntries->contains(entryOnPath)) {
                return uncacheable("input changed during the compilation", entryOnPath.generic_string());
            }
            continue;
        }
        if (workingEntries && directory == workingDirectory && probe && ninjaAccountsForTheDate()) {
            continue;
        }
        if (!checkedDirectories.insert(directory.generic_string()).second) {
            continue;
        }
        if (fs::last_write_time(directory, error) >= started && !error) {
            return uncacheable("input changed during the compilation", directory.generic_string());
        }
    }
    entry.knownShadows = *shadows;
    if (!recordUsedMacros(context, entry)) {
        return uncacheable("unreadable dependency");
    }
    context.phase("shadows");

    // Outputs: the object and the BMIs provided.
    ActionResult result;
    result.exitCode      = exitCode;
    result.stdoutRaw     = standardOutput;
    result.stderrRaw     = standardError;
    const auto addOutput = [&](std::string logical) {
        const auto path    = context.outputPath(logical);
        const auto stamp   = path ? store.fileStamp(*path) : std::nullopt;
        const auto content = path ? readFile(*path) : std::nullopt;
        if (!content) {
            return false;
        }
        const Digest digest = digestOf(*content);
        store.casPut(*content, digest);
        // Every importer will ask for the digest of a BMI: it is memoised now, from the content
        // just read, rather than computed again by each of them.
        if (logical != "obj" && stamp) {
            store.rememberFile(*stamp, *content, infoOf(*content, digest));
        }
        result.outputFiles.push_back({std::move(logical), digest});
        return true;
    };
    if (invocation.moduleOnly && entry.provides.empty()) {
        return uncacheable("-fmodule-only and no module provided");
    }
    if (context.writesObject() && !addOutput("obj")) {
        return uncacheable("object file not found");
    }
    if (!invocation.scanOutput.empty() && !addOutput("ddi")) {
        return uncacheable("report of the dependency scan not found");
    }
    for (const auto& name : entry.provides) {
        if (!addOutput("bmi/" + name)) {
            return uncacheable("produced BMI not found", name);
        }
    }
    if (!invocation.moduleOutput.empty() && !addOutput("bmi")) {
        return uncacheable("produced BMI not found");
    }
    if (invocation.createsMsvcPch && !addOutput("pch")) {
        return uncacheable("produced precompiled header not found", invocation.msvcPch);
    }
    // A `.dwo` or `.gcno` file that the compilation did not write is left out, and not restored.
    for (const auto& logical : sidecarsWritten) {
        if (!addOutput(logical)) {
            return uncacheable(std::format("produced .{} file not readable", logical), context.outputPath(logical)->generic_string());
        }
    }

    const bool precompiled = std::ranges::any_of(entry.dependencies, [](const auto& dependency) {
        return dependency.path.ends_with(".gch") || dependency.path.ends_with(".pch");
    });
    if (context.codeOnly && entry.provides.empty() && !precompiled && !saidSomething(context.kind, standardOutput, standardError)) {
        for (auto& dependency : entry.dependencies) {
            const fs::path file = absoluteNormal(context.cwd, dependency.path);
            const auto     info = store.fileInfo(file);
            if (info && info->digest == dependency.digest && !dependency.recordedByBmi) {
                dependency.code = codeDigest(context, file, *info);
            }
        }
    }

    // Before the manifest changes: the entry last stored for this object is read from it.
    const KeyRecord record = keyRecord(context, entry);
    const Reason    missed = missReason(context, record, entry);

    const auto [action, actionDigest] = context.action(entry);
    store.casPut(context.fullCommand(entry).encode());
    store.casPut(action.encode());
    store.actionPut(actionDigest, result.encode());

    // The compiler was asked for every header, the system's included: the dependency file the
    // command asked for is written now, without them.
    // A build without the dependency file it asked for would not know what to rebuild: the
    // compilation fails, as the compiler's own would have.
    if (invocation.systemHeadersOmitted && !context.writeDepfile(entry)) {
        std::println(std::cerr, "cppmcache: cannot write the dependency file {}", invocation.depfile);
        store.count("failed");
        context.log("failed", std::format("cannot write the dependency file {}", invocation.depfile));
        return 1;
    }
    // Filed now, so that the first hit does not work them out again.
    if (!resolved) {
        rememberPlaces(context, entry, placesKey(context, entry), watched);
    }
    auto entries = decodeManifest(store.manifestGet(context.manifestKey).value_or(""));
    std::erase(entries, entry);
    entries.push_back(std::move(entry));
    if (entries.size() > maxManifestEntries) {
        entries.erase(entries.begin(), entries.end() - static_cast<std::ptrdiff_t>(maxManifestEntries));
    }
    store.manifestPut(context.manifestKey, encodeManifest(entries));
    store.lastPut(recordName(context), encodeRecord(record));
    if (const std::string here = recordName(context, true); here != recordName(context)) {
        store.lastPut(here, encodeRecord(record));
    }
    store.lastPut(elsewhereName(context, record), context.cwd.generic_string());
    context.phase("store");
    if (context.remote != nullptr && !context.config.remoteReadOnly) {
        upload(context, entries, actionDigest, result);
        context.phase("upload");
    }

    store.count("miss");
    store.countReason("miss", missed);
    context.log("miss", actionDigest.hash, missed.text());
    return exitCode;
}

}  // namespace cppmcache

export namespace cppmcache {

// What a compiler whose name says nothing, a copy of one under another name, prints when asked
// for its version, standard output and error together. It is asked at every call, so that the key
// follows the compiler even where its file says nothing of it.
std::string compilerVersionText(Store& store, const fs::path& compiler) {
    const fs::path capturedOutput = store.temporaryFile(".out");
    const fs::path capturedError  = store.temporaryFile(".err");
    executeCaptured({compiler.string(), "--version"}, capturedOutput, capturedError);
    std::string     text = readFile(capturedOutput).value_or("") + readFile(capturedError).value_or("");
    std::error_code error;
    fs::remove(capturedOutput, error);
    fs::remove(capturedError, error);
    return text;
}

// Whether running `program` would run cppmcache again: a link to one, or a copy of one under another
// name, of this version or not. Reading a compiler's executable to find out takes longer than a hit,
// so the answer is memoised in `store` by the path, size and date of the file.
bool runsCppmcache(Store& store, const fs::path& program) {
    std::error_code error;
    const fs::path  target = fs::canonical(program, error);
    if (error) {
        return false;
    }
    if (namesCppmcache(target)) {
        return true;
    }
    const auto size     = fs::file_size(target, error);
    const auto modified = error ? fs::file_time_type{} : fs::last_write_time(target, error);
    if (error) {
        return false;
    }
    const auto nanoseconds = std::chrono::duration_cast<std::chrono::nanoseconds>(modified.time_since_epoch()).count();
    const auto key =
        KeyHasher{}.field("cppmcache-executable").field(target.generic_string()).field(std::to_string(size)).field(std::to_string(nanoseconds)).finishHex();
    if (const auto known = store.searchPathGet(key)) {
        return *known == "yes";
    }
    const bool marked = holdsCppmcacheMarker(target);
    store.searchPathPut(key, marked ? "yes" : "no");
    return marked;
}

// Keeps the cache within its limit, and says in the log what that evicted.
void keepWithinLimit(Context& context) {
    const auto eviction = context.store.enforceLimit(context.config.maxSize);
    if (eviction && eviction->entries > 0) {
        context.log("evicted",
                    std::format("{} results, {} bytes, {} of the current build{}",
                                eviction->entries,
                                eviction->before - eviction->after,
                                eviction->current,
                                eviction->current > 0 ? ": this build needs more than CPPMCACHE_MAXSIZE" : ""));
    }
}

// The digests of clang-tidy and of the libraries of LLVM that it loads, as one text. An error names what
// cannot be read or found: a change of it would not be seen.
std::expected<std::string, Reason> tidyIdentity(Store& store, const fs::path& program) {
    std::error_code error;
    const fs::path  real = fs::canonical(program, error);
    const auto      info = error ? std::nullopt : store.fileInfo(real);
    if (!info) {
        return std::unexpected{
            Reason{"unreadable compiler", program.generic_string()}
        };
    }
    // What is loaded into the program before its own libraries can change whatever it does.
    for (const char* name : {"LD_PRELOAD", "DYLD_INSERT_LIBRARIES"}) {
        if (environment(name)) {
            return std::unexpected{
                Reason{"clang-tidy with preloaded libraries", name}
            };
        }
    }
    // A wrapper, as the one of Python's package, can run any clang-tidy.
    if (!nativeExecutable(real)) {
        return std::unexpected{
            Reason{"clang-tidy is a script", program.generic_string()}
        };
    }
    const std::string key   = KeyHasher{}.field("cppmcache-tidy-libraries").field(info->digest.hash).finishHex();
    auto              names = store.searchPathGet(key);
    if (!names) {
        const auto content = readFile(real);
        if (!content) {
            return std::unexpected{
                Reason{"unreadable compiler", program.generic_string()}
            };
        }
        names.emplace();
        for (const auto& name : llvmLibraries(*content)) {
            *names += name + '\n';
        }
        store.searchPathPut(key, *names);
    }
    // Where the loader could find them: every file of the name counts, since the order is the system's.
    const fs::path        parent = real.parent_path();
    std::vector<fs::path> directories{parent, parent / "../lib", parent / "../lib64", parent / "../.."};
    KeyHasher             identity;
    // The place too: Clang looks for its own headers beside the program.
    identity.field(info->digest.hash).field(real.generic_string());
    for (const char* name : {"LD_LIBRARY_PATH", "DYLD_LIBRARY_PATH"}) {
        const std::string value = environment(name).value_or("");
        identity.field(value);
        for (const auto part : std::views::split(std::string_view{value}, ':')) {
            if (!part.empty()) {
                directories.emplace_back(std::string{part.begin(), part.end()});
            }
        }
    }
    std::map<std::string, std::string> traced;
#ifdef __linux__
    // The loader itself says which files it takes, those that a library brings included. It is asked each
    // time, which costs two milliseconds: a library that appears in a directory it searches earlier changes
    // nothing that a memo could be filed under.
    if (!names->empty()) {
        const fs::path captured = store.temporaryFile(".out");
        const fs::path errors   = store.temporaryFile(".err");
        executeCaptured({"env", "LD_TRACE_LOADED_OBJECTS=1", real.string()}, captured, errors);
        traced = tracedLibraries(readFile(captured).value_or(""));
        fs::remove(captured, error);
        fs::remove(errors, error);
    }
    for (const auto& [name, file] : traced) {
        const auto library = store.fileInfo(file);
        if (!library) {
            return std::unexpected{
                Reason{"a library of clang-tidy was not found", name}
            };
        }
        identity.field(name).field(file).field(library->digest.hash);
    }
#endif
    for (const auto line : std::views::split(std::string_view{*names}, '\n')) {
        const std::string name{line.begin(), line.end()};
        if (name.empty()) {
            continue;
        }
        bool found = traced.contains(name);
        for (const auto& directory : directories) {
            const fs::path file = fs::canonical(directory / name, error);
            if (const auto library = error ? std::nullopt : store.fileInfo(file)) {
                identity.field(name).field(library->digest.hash);
                found = true;
            }
        }
        if (!found) {
            return std::unexpected{
                Reason{"a library of clang-tidy was not found", name}
            };
        }
    }
    return identity.finishHex();
}

// Opens the remote cache that the settings name, if they name one that can be used; returns why it
// cannot otherwise. No message repeats the URL as it was given, nor a credential.
std::string openRemote(const Config& config, std::optional<RemoteCache>& remote) {
    if (config.remoteUrl.empty()) {
        return {};
    }
    const auto url           = parseHttpUrl(config.remoteUrl);
    const auto authorization = remoteAuthorization([](const char* name) {
        return environment(name);
    });
    if (!url) {
        return describeRejectedUrl(config.remoteUrl);
    }
    if (!RemoteCache::available()) {
        return "this cppmcache was built without remote cache support";
    }
    if (url->secure && !RemoteCache::secureAvailable()) {
        return std::format("this cppmcache was built without TLS and cannot reach {}", url->text());
    }
    if (!authorization) {
        return authorization.error();
    }
    remote.emplace(*url, config.remoteTimeoutMillis, *authorization, config.remoteAuthorities, config.remoteCompression);
    return {};
}

// Entry point of the "launcher" mode. `commandLine` = [key=value…] compiler arguments…
int runCompiler(const Config& environmentConfig, const std::vector<std::string>& commandLine) {
    std::size_t                        first = 0;
    std::vector<std::string>           extraFiles;
    std::map<std::string, std::string> overrides;
    while (first < commandLine.size()) {
        // cppmcache named again, as when both CMAKE_CXX_COMPILER_LAUNCHER and RULE_LAUNCH_COMPILE
        // name it: the second one is skipped rather than taken for an unknown compiler.
        if (fs::path{commandLine[first]}.stem() == "cppmcache") {
            ++first;
            continue;
        }
        const auto setting = parseSetting(commandLine[first]);
        if (!setting) {
            break;
        }
        if (setting->first == "extra_files_to_hash") {
#ifdef _WIN32
            const char separator = ';';
#else
            const char separator = ':';
#endif
            for (const auto part : std::views::split(std::string_view{setting->second}, separator)) {
                if (!part.empty()) {
                    extraFiles.emplace_back(part.begin(), part.end());
                }
            }
        } else if (std::ranges::contains(commandSettings, setting->first)) {
            overrides.insert_or_assign(setting->first, setting->second);
        } else {
            // A setting that would be dropped in silence is believed to be in effect.
            std::string known{"extra_files_to_hash"};
            for (const std::string_view key : commandSettings) {
                known += std::format(", {}", key);
            }
            std::println(std::cerr, "cppmcache: unknown setting {} (the settings of a command are {})", setting->first, known);
            return 2;
        }
        ++first;
    }
    if (first >= commandLine.size()) {
        std::println(std::cerr, "{}", executableMarker);
        return 1;
    }
    std::vector<std::string> original{commandLine.begin() + static_cast<std::ptrdiff_t>(first), commandLine.end()};
    // The command wins over the environment.
    const Config config = overrides.empty() ? environmentConfig : loadConfig(overrides);
    // A link to cppmcache named as the compiler, as `cppmcache /links/g++` finds it: the compiler is
    // the one behind it. Compiled through the link, the key would identify cppmcache.
    Store store{config.directory};
    // Also with the cache disabled: reading a compiler's executable at every call would slow the
    // build that the switch is meant to leave alone.
    const auto another = [&](const fs::path& program) {
        return runsCppmcache(store, program);
    };
    if (const auto named = findProgram(original.front()); named && !namesCppmcache(*named) && another(*named)) {
        const std::string name     = named->filename().string();
        const auto        compiler = findProgram(name, another);
        if (!compiler) {
            std::println(std::cerr, "cppmcache: {} is a link to cppmcache, and the PATH holds no other {}", original.front(), name);
            return 1;
        }
        original.front() = compiler->string();
    }
    useBinaryStandardStreams();
    if (config.disable) {
        return execute(original);
    }

    store.replaceBlobs(config.recache);
    store.compressBlobs(config.blobCompression);
    Context context{.store = store, .config = config, .cwd = fs::current_path()};
    // A setting that cannot be read is ignored, and said in the log: a warning on every compilation
    // would flood a build. `cppmcache -s` and `--show-config` say it too.
    for (const auto& setting : config.settings) {
        if (!setting.problem.empty()) {
            context.log("config warning", std::format("{}: {}", setting.name, setting.problem));
        }
    }
    // With a log, the compiler's own time is part of the duration logged, so that a slow build can
    // be told apart from a slow cache even when nothing is cached. Without one, the compiler replaces
    // this process.
    const auto bypass = [&](std::string category, std::string detail = {}) {
        const Reason reason{std::move(category), std::move(detail)};
        store.count("passthrough");
        store.countReason("passthrough", reason);
        // The digests memoised so far count towards the size of the cache.
        keepWithinLimit(context);
        if (config.log.empty()) {
            return execute(original);
        }
        context.phase("key");
        const int exitCode = executeAndWait(original);
        context.phase("compile");
        context.log("passthrough", reason.text());
        return exitCode;
    };

    // A cache directory that cannot be used must not cost the build what the compiler alone would
    // give. The message names the directory and the error, and is said once per call; a directory
    // that merely holds no new file, such as a cache mounted read-only on purpose, is only logged.
    const CacheCheck cacheCheck = store.check();
    if (cacheCheck.state == CacheState::unusable) {
        std::println(std::cerr,
                     "cppmcache: the cache directory {} cannot be used ({}): compiling without the cache",
                     config.directory.string(),
                     cacheCheck.problem);
        return bypass("the cache directory cannot be used", cacheCheck.problem);
    }

    // `clang-scan-deps -format=p1689 -- clang++ …`: the command after `--` is the compilation that
    // the scan stands before.
    const bool               scanner         = fs::path{original.front()}.filename().string().starts_with("clang-scan-deps");
    std::vector<std::string> compilerCommand = original;
    if (scanner) {
        if (original.size() < 4 || original[1] != "-format=p1689" || original[2] != "--") {
            return bypass("unsupported clang-scan-deps command");
        }
        context.launchPrefix.assign(original.begin(), original.begin() + 3);
        compilerCommand.assign(original.begin() + 3, original.end());
    }
    // `clang-tidy … source.cpp -- clang++ …`: the analysis of a compilation, whose inputs are its own.
    const bool  tidy = namesClangTidy(original.front());
    std::string tidyDigest;
    std::string tidySource;
    if (tidy) {
        auto command = parseTidy(std::span{original}.subspan(1));
        if (command.passthrough) {
            return bypass(command.passthrough->category, command.passthrough->detail);
        }
        const auto program  = findProgram(original.front());
        auto       identity = program ? tidyIdentity(store, *program)
                                      : std::unexpected{
                                      Reason{"unreadable compiler", original.front()}
        };
        if (!identity) {
            return bypass(identity.error().category, identity.error().detail);
        }
        tidyDigest          = std::move(*identity);
        tidySource          = std::move(command.source);
        compilerCommand     = std::move(command.compilation);
        context.tidyCommand = original;
        context.tidyFiles   = std::move(command.files);
    }

    const auto                 compiler = findProgram(compilerCommand.front());
    std::optional<std::string> versionText;  // what a compiler recognised by its output printed
    if (compiler) {
        // The invocation name first, then the target of the symbolic link (c++ → g++, for example).
        context.kind = detectCompiler(*compiler);
        if (context.kind == CompilerKind::unknown) {
            std::error_code error;
            const fs::path  resolved = fs::canonical(*compiler, error);
            context.kind             = error ? CompilerKind::unknown : detectCompiler(resolved);
        }
        if (context.kind == CompilerKind::unknown && conventionalName(*compiler) && nativeExecutable(*compiler)) {
            versionText  = compilerVersionText(store, *compiler);
            context.kind = compilerFromVersion(*versionText);
        }
    }
    if (context.kind == CompilerKind::unknown || (scanner && context.kind != CompilerKind::clang)) {
        return bypass("unsupported compiler", compilerCommand.front());
    }
    if (tidy) {
        if (msvcSyntax(context.kind)) {
            return bypass("clang-tidy in front of a compiler with MSVC's options", compilerCommand.front());
        }
        // Whatever the compiler is, Clang reads its options.
        context.kind = CompilerKind::clang;
    }
    const bool               msvc      = msvcSyntax(context.kind);
    std::vector<std::string> arguments = expandResponseFiles({compilerCommand.begin() + 1, compilerCommand.end()},
                                                             context.cwd,
                                                             msvc ? ResponseStyle::windows : ResponseStyle::gnu);
    // Relocation: the compiler is then run with the rewritten command, so that its outputs do not
    // record the absolute location of the project either.
    context.baseDirectory  = config.baseDirectory;
    context.compileCommand = compilerCommand;
    bool relocated         = false;
    // A scan reports the paths it is given, and the preprocessed text holds others: nothing of it is
    // relocated, and its key holds the working directory.
    // Neither is the analysis, whose findings name the files.
    if (scanner || tidy || std::ranges::any_of(arguments, [](const std::string& argument) {
            return argument == "-E" || argument == "-scanDependencies" || argument == "/scanDependencies";
        })) {
        context.baseDirectory.clear();
    }
    // llvm-cov names the sources as the command spelt them: a command that writes a coverage mapping is run
    // as it is. Its key still leaves the working directory out where nothing records it.
    const bool namesSources = context.kind == CompilerKind::clang && writesCoverageMapping(arguments);
    if (!context.baseDirectory.empty() && !namesSources) {
        arguments = relocateArguments(context.kind, arguments, context.cwd, context.baseDirectory, relocated);
    }
    context.invocation           = msvc ? parseMsvc(arguments, context.kind == CompilerKind::clangCl) : parseCommand(context.kind, arguments);
    const Invocation& invocation = context.invocation;
    if (scanner) {
        context.invocation.scan = Scan::clang;
        if (!invocation.passthrough && (invocation.depfile.empty() || invocation.precompile || !invocation.moduleOutput.empty())) {
            return bypass("unsupported clang-scan-deps command");
        }
    }
    if (invocation.passthrough) {
        return bypass(invocation.passthrough->category, invocation.passthrough->detail);
    }
    if (tidy) {
        if (invocation.sourceIsBmi || invocation.writesPrecompiledHeader || invocation.headerUnit
            || absoluteNormal(context.cwd, invocation.source) != absoluteNormal(context.cwd, tidySource)) {
            return bypass("clang-tidy of something else than the source of the compilation", tidySource);
        }
        // `-Wp,` splits its value at commas.
        if (store.temporaryFile(".d").string().contains(',')) {
            return bypass("comma in the path of the cache directory");
        }
        // What the compilation writes, the analysis does not.
        context.invocation.scan                 = Scan::tidy;
        context.invocation.systemHeadersOmitted = false;
        context.invocation.splitDwarf           = false;
        context.invocation.splitDwarfSingle     = false;
        context.invocation.coverageNotes        = false;
        context.invocation.coverageData         = false;
        context.invocation.depfile.clear();
        context.invocation.moduleOutput.clear();
    }
    // A /sourceDependencies naming a directory makes MSVC write a report named after the source in it.
    if (msvc && !invocation.depfile.empty()) {
        std::error_code error;
        if (fs::is_directory(context.cwd / invocation.depfile, error)) {
            return bypass("/sourceDependencies naming a directory", invocation.depfile);
        }
    }
    // MSVC prepends the content of CL and appends that of _CL_ to every command line.
    if (msvc && (environment("CL") || environment("_CL_"))) {
        return bypass("CL or _CL_ is set");
    }
    if (environment("DEPENDENCIES_OUTPUT") || environment("SUNPRO_DEPENDENCIES")) {
        return bypass("DEPENDENCIES_OUTPUT is set");
    }

    context.sourceAbsolute = absoluteNormal(context.cwd, invocation.source);
    const auto sourceInfo  = store.fileInfo(context.sourceAbsolute);
    if (!sourceInfo) {
        return bypass("unreadable source");
    }
    if (sourceInfo->timeMacros) {
        return bypass("date or time macro in the source");
    }
    if (sourceInfo->assemblerReads) {
        return bypass(".inc"
                      "bin or .inc"
                      "lude in the source");
    }
    // What a configuration file of Clang's brings is followed like what the command says.
    std::string configurationDigest;
    if ((context.kind == CompilerKind::clang || context.kind == CompilerKind::clangCl) && !environment("CLANG_NO_DEFAULT_CONFIG")
        && !std::ranges::contains(invocation.keyArguments, "--no-default-config")) {
        std::error_code identityError;
        const fs::path  real     = fs::canonical(*compiler, identityError);
        const auto      size     = identityError ? 0 : fs::file_size(real, identityError);
        const auto      modified = identityError
                                       ? 0
                                       : std::chrono::duration_cast<std::chrono::nanoseconds>(fs::last_write_time(real, identityError).time_since_epoch()).count();
        if (identityError) {
            return bypass("unreadable compiler");
        }
        auto configuration = clangConfiguration(context, real, std::format("{}|{}|{}", size, modified, tidyDigest));
        if (!configuration) {
            return bypass(configuration.error().category, configuration.error().detail);
        }
        configurationDigest = std::move(configuration->digest);
        std::ranges::copy(configuration->macroDefinitions, std::back_inserter(context.invocation.macroDefinitions));
        std::ranges::copy(configuration->includeDirectories, std::back_inserter(context.invocation.includeDirectories));
        std::ranges::copy(configuration->userIncludeDirectories, std::back_inserter(context.invocation.userIncludeDirectories));
    }
    // A macro defined on the command line is read like a `#define` line of a file.
    for (const auto& definition : invocation.macroDefinitions) {
        if (const auto equals = definition.find_first_of(msvc ? "=#" : "="); equals != std::string::npos) {
            const auto probes = scanHeaderProbes(std::format("#define X {}\n", definition.substr(equals + 1)));
            if (probes.timeMacros) {
                return bypass("date or time macro in a macro definition", definition);
            }
            if (probes.assemblerReads) {
                return bypass(".inc"
                              "bin or .inc"
                              "lude in a macro definition",
                              definition);
            }
        }
    }
    context.sourceDigest = sourceInfo->digest;

    context.modules.files = invocation.moduleFiles;
    if (!invocation.moduleMap.empty()) {
        const auto text = readFile(context.cwd / invocation.moduleMap);
        if (!text) {
            return bypass("unreadable module table");
        }
        context.modules = parseGccModuleMap(*text);
    }

    // The rewritten command replaces the response files of the original one. A Windows command line
    // is limited to 32 767 characters, so MSVC gets the arguments in a response file of our own.
    fs::path ownResponseFile;
    if (relocated) {
        context.compileCommand.assign(1, compilerCommand.front());
        if (msvc) {
            ownResponseFile = store.temporaryFile(".rsp");
            // cl requires an option and its separate value (/ifcOutput path) on the same line, so a
            // line is only broken before an argument that starts an option.
            std::string content;
            std::size_t lineLength = 0;
            for (const auto& argument : arguments) {
                const std::string quoted       = quoteResponseWindows(argument);
                const bool        startsOption = !argument.empty() && (argument.front() == '/' || argument.front() == '-');
                if (lineLength > 0) {
                    const bool breakLine = startsOption && lineLength + quoted.size() > 1000;
                    content.push_back(breakLine ? '\n' : ' ');
                    lineLength = breakLine ? 0 : lineLength + 1;
                }
                content    += quoted;
                lineLength += quoted.size();
            }
            content.push_back('\n');
            // cl reads a response file without a byte order mark in its own code page, not in
            // UTF-8: one that names a path outside ASCII is written in UTF-16.
            const bool ascii = std::ranges::all_of(content, [](char c) {
                return static_cast<unsigned char>(c) < 0x80;
            });
            const auto wide  = ascii ? std::nullopt : utf8ToUtf16Le(content);
            writeText(ownResponseFile, wide.value_or(content));
            context.compileCommand.push_back("@" + ownResponseFile.string());
        } else {
            std::ranges::copy(arguments, std::back_inserter(context.compileCommand));
        }
    }
    // -MMD leaves out the system headers, which an entry must record: the compiler is asked for all
    // of them with -MD, and cppmcache writes the dependency file the command asked for.
    if (invocation.systemHeadersOmitted) {
        if (!relocated) {
            context.compileCommand.assign(1, compilerCommand.front());
            std::ranges::copy(arguments, std::back_inserter(context.compileCommand));
        }
        std::ranges::replace(context.compileCommand, std::string{"-MMD"}, std::string{"-MD"});
    }
    const auto removeOwnResponseFile = [&] {
        if (!ownResponseFile.empty()) {
            std::error_code ignored;
            fs::remove(ownResponseFile, ignored);
        }
    };

    // Identity of the compiler: real path, size and date of the executable, or the digest of its
    // content, which is the same on every machine that has the same compiler.
    std::error_code error;
    const fs::path  compilerReal = fs::canonical(*compiler, error);
    const auto      compilerSize = error ? 0 : fs::file_size(compilerReal, error);
    const auto      compilerTime = error ? 0
                                         : std::chrono::duration_cast<std::chrono::nanoseconds>(fs::last_write_time(compilerReal, error).time_since_epoch()).count();
    if (error) {
        removeOwnResponseFile();
        return bypass("unreadable compiler");
    }
    std::string compilerIdentity = std::format("{}|{}|{}", compilerReal.generic_string(), compilerSize, compilerTime);
    if (config.compilerCheckContent) {
        const auto compilerInfo = store.fileInfo(compilerReal);
        if (!compilerInfo) {
            removeOwnResponseFile();
            return bypass("unreadable compiler");
        }
        compilerIdentity = "content:" + compilerInfo->digest.hash;
    }
    // A compiler recognised by its version output may run another one, whose version is then the
    // only sign of it in the key.
    if (versionText) {
        compilerIdentity += "|version:" + digestOf(*versionText).hash;
    }
    context.platform = {
        {"cppmcache.compiler",           compilerIdentity},
        {  "cppmcache.format", std::string{formatVersion}},
    };
    if (!configurationDigest.empty()) {
        context.platform.emplace_back("cppmcache.configuration", configurationDigest);
    }
    if (invocation.scan != Scan::none) {
        context.platform.emplace_back("cppmcache.scan", "1");
    }
    if (tidy) {
        context.platform.emplace_back("cppmcache.tidy", tidyDigest);
    }
    if (scanner) {
        const auto      program = findProgram(original.front());
        std::error_code unreadable;
        const auto      info = program ? store.fileInfo(fs::canonical(*program, unreadable)) : std::nullopt;
        if (!info) {
            removeOwnResponseFile();
            return bypass("unreadable compiler", original.front());
        }
        context.platform.emplace_back("cppmcache.scanner", info->digest.hash);
    }
    // The processor that a native option stands for is part of the key.
    if (std::ranges::any_of(invocation.keyArguments, namesNativeProcessor)) {
        if (msvc) {
            return bypass("native processor option with clang-cl", "-march=native");
        }
        const auto processor = nativeProcessor(context);
        if (!processor) {
            return bypass("the compiler does not say what a native processor option stands for");
        }
        context.platform.emplace_back("cppmcache.processor", *processor);
    }
    // Entries made before the sources of imported BMIs were recorded must not match a command that
    // needs them: such a command gets keys of its own.
    if (context.kind == CompilerKind::clang && !invocation.moduleFiles.empty() && requestsDebugInformation(invocation.keyArguments)) {
        context.platform.emplace_back("cppmcache.bmi-sources", "1");
    }
    // The working directory stays out of a relocatable key unless the outputs record it.
    if (context.baseDirectory.empty() || recordsSourcePaths(context) || embedsWorkingDirectory(context.kind, invocation.keyArguments, context.cwd)) {
        context.platform.emplace_back("cppmcache.cwd", context.cwd.generic_string());
    }
    if (!context.baseDirectory.empty()) {
        context.invocation.keyArguments = relocatePrefixMaps(invocation.keyArguments, context.cwd, context.baseDirectory, &context.mappedDirectories);
    }
    std::ranges::sort(extraFiles);
    for (const auto& file : extraFiles) {
        const auto info = store.fileInfo(absoluteNormal(context.cwd, file));
        if (!info) {
            removeOwnResponseFile();
            return bypass("unreadable extra_files_to_hash", file);
        }
        context.platform.emplace_back("cppmcache.extra." + context.storedPath(absoluteNormal(context.cwd, file).generic_string()), info->digest.hash);
    }

    // Those macros leave the command: an entry holds those its unit uses (usedMacros). The names
    // that left it stay in the key.
    context.ignorable = ignorableMacros(context);
    context.codeOnly  = config.ignoreComments && commentsLeaveNoTrace(context);
    std::vector<std::string> ignored;
    std::string              ignoredNames;
    for (const auto& [name, definition] : context.ignorable) {
        ignored.push_back(name);
        // One that nobody named is sought more strictly: an entry made with the list does not say what it needs.
        ignoredNames += name + (std::ranges::contains(context.config.ignoreMacros, name) ? "," : "?,");
    }
    if (!ignored.empty()) {
        context.platform.emplace_back("cppmcache.ignorable", ignoredNames);
    }
    context.command.arguments.push_back(compilerReal.filename().string());
    std::ranges::copy(withoutDefinitions(invocation.keyArguments, ignored, msvc), std::back_inserter(context.command.arguments));
    if (tidy) {
        context.command.arguments.emplace_back("<clang-tidy>");
        std::ranges::copy(context.tidyCommand | std::views::drop(1), std::back_inserter(context.command.arguments));
    }
    // The reports of clang-scan-deps and of MSVC name the object they are for.
    if (scanner || invocation.scan == Scan::msvc) {
        context.command.arguments.push_back("<scanned object>=" + invocation.object);
    }
    // The object records the name of its `.dwo` file, which follows the object's path, and with
    // coverage the absolute path of its `.gcda` file, while the `.gcno` file records the working
    // directory: those paths are part of the key.
    // So do the CodeView records of /Z7, and of clang-cl's /Zi, which name the object.
    const bool codeView = msvcSyntax(context.kind)
                          && (std::ranges::any_of(invocation.keyArguments,
                                                  [](const std::string& argument) {
                                                      return argument == "/Z7" || argument == "-Z7" || argument == "/Zi";
                                                  })
                              || (context.kind == CompilerKind::clangCl && requestsDebugInformation(invocation.keyArguments)));
    if (invocation.splitDwarf || invocation.splitDwarfSingle || codeView) {
        context.command.arguments.push_back("<object>=" + invocation.object);
    }
    if (invocation.coverageData || invocation.coverageNotes) {
        context.command.arguments.push_back("<absolute object>=" + absoluteNormal(context.cwd, invocation.object).generic_string());
        context.command.arguments.push_back("<working directory>=" + context.cwd.generic_string());
    }
    for (const char* name : hashedEnvironment) {
        if (const auto value = environment(name)) {
            context.command.environment.emplace_back(name, *value);
        }
    }
    context.commandDigest = digestOf(context.command.encode());

    KeyHasher key;
    key.field("cppmcache-manifest").field(context.commandDigest.hash).field(context.sourceDigest.hash);
    for (const auto& [name, value] : context.platform) {
        key.field(name).field(value);
    }
    context.manifestKey = key.finishHex();
    context.phase("key");

    // The remote cache, if one is configured. A wrong URL or an unreachable server never fails a
    // compilation: the local cache alone is used.
    std::optional<RemoteCache> remote;
    if (const std::string problem = openRemote(config, remote); !problem.empty()) {
        store.count("remote_error");
        context.log("remote error", problem);
    } else if (remote) {
        context.remote = &*remote;
    }
    // Every failed request is counted and logged, not only the last one.
    const auto reportRemote = [&] {
        if (remote) {
            for (const auto& message : remote->errors()) {
                store.count("remote_error");
                context.log("remote error", message);
            }
        }
    };

    if (!config.recache) {
        if (const auto exitCode = lookup(context)) {
            reportRemote();
            removeOwnResponseFile();
            keepWithinLimit(context);
            return *exitCode;
        }
    }
    const int exitCode = compileAndStore(context);
    if (!context.abandoned.empty()) {
        std::println(std::cerr,
                     "cppmcache: the cache directory {} could not hold the output of the compiler ({}): compiling again without the cache",
                     config.directory.string(),
                     context.abandoned);
        removeOwnResponseFile();
        return bypass("the cache directory could not hold the output of the compiler", context.abandoned);
    }
    reportRemote();
    removeOwnResponseFile();
    keepWithinLimit(context);
    return exitCode;
}

}  // namespace cppmcache
