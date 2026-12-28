// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ambroise Leclerc
/**
 * @file Store.cppm
 * @brief Local storage on the REAPI model: CAS, ActionCache, manifests, counters.
 *
 * Layout under the cache root:
 * - `cas/ab/<sha256>`: blobs (objects, BMIs, Action and Command messages), as they are;
 * - `cas/ab/<sha256>.zst`: the same, compressed, under the digest of the content;
 * - `ac/ab/<sha256>`: ActionResult, indexed by the digest of the Action;
 * - `manifest/ab/<sha256>`: manifests, indexed by the manifest key;
 * - `stat/ab/<sha256>`: digests memoised by (path, size, modification time);
 * - `inputs/ab/<sha256>`: what a hit found about all the dependencies of an entry, by their state;
 * - `last/ab/<sha256>`: what the key of the last entry stored for an object held, by object path;
 * - `stats/<counter>`: one byte appended per event;
 * - `stats/zeroed`: when the counters were last reset, in seconds since 1970;
 * - `search/ab/<sha256>`: include search paths memoised per compiler and options;
 * - `stats/<outcome>.reasons/<reason>`: the same, per reason a compilation was not cached;
 * - `size/measured`: the size of the cache when it was last measured, in bytes;
 * - `size/added`: one byte appended per KiB stored since then;
 * - `size/mark`: its date is when the build in progress began, as `--cleanup` last marked it;
 * - `stats/evictions`: one line per eviction, what it removed;
 * - `tmp/`: temporary files.
 */
module;

#include "Compression.hpp"

// The reason a file could not be created is the system's, which only errno holds.
#include <errno.h>
#ifndef _WIN32
    #include <sys/statvfs.h>
#endif

export module cppmcache.store;

import std;
import cppmcache.bmi;
import cppmcache.files;
import cppmcache.hash;
import cppmcache.macros;
import cppmcache.proto;
import cppmcache.reapi;

namespace fs = std::filesystem;

export namespace cppmcache {

// One setting as the environment gave it, for `--show-config` and for the warnings.
struct SettingReport {
    std::string name;
    std::string value;    // the value in effect, credentials masked
    std::string source;   // "environment", "command", "default", or the variable a default derives from
    std::string problem;  // not empty: the value cannot be read, and is ignored
};

// Whether the blobs of the local cache are stored zstd-compressed. `automatic`: unless the file
// system of the cache can clone.
enum class BlobCompression { automatic, zstd, none };

struct Config {
    // Every setting that cppmcache reads, in the order `--show-config` shows them.
    std::vector<SettingReport> settings;
    fs::path                   directory;
    fs::path                   log;
    bool                       disable = false;
    bool                       recache = false;
    // The digest of a blob is checked every time it is served, not only its size.
    bool verifyBlobs = false;
    // Relocation: absolute paths under this directory are made relative. Empty: no relocation.
    fs::path baseDirectory;
    // The compiler is identified by the digest of its executable instead of its path, size and date.
    bool compilerCheckContent = false;
    // Remote cache: an http:// or https:// URL, empty when there is none.
    std::string remoteUrl;
    // A PEM file of the only roots trusted over https, empty for the system's.
    std::string remoteAuthorities;
    // How the local cache stores its blobs (CPPMCACHE_COMPRESSION).
    BlobCompression blobCompression = BlobCompression::automatic;
    // Content blobs are uploaded zstd-compressed (CPPMCACHE_REMOTE_COMPRESSION=zstd).
    bool remoteCompression   = false;
    bool remoteReadOnly      = false;
    int  remoteTimeoutMillis = 10'000;
    // Size beyond which the least recently used entries are evicted, in bytes. Zero: no limit.
    std::uintmax_t maxSize = std::uintmax_t{5} << 30;
    // Macros of the command line that are left out of the key of a unit that does not use them.
    std::vector<std::string> ignoreMacros;
    // A header of which only comments changed, without moving a line, is the one an entry was made with.
    bool ignoreComments = false;
};

// A size as CPPMCACHE_MAXSIZE takes it: a whole number of bytes, or followed by K, M, G or T, powers
// of 1024, optionally written Ki, KiB or KB and so on. Nothing for any other text.
std::optional<std::uintmax_t> parseSize(std::string_view text) {
    std::uintmax_t value    = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || end == text.data()) {
        return std::nullopt;
    }
    std::string unit{text.substr(static_cast<std::size_t>(end - text.data()))};
    for (char& c : unit) {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    constexpr std::array<std::string_view, 5> prefixes{"", "K", "M", "G", "T"};
    for (std::size_t power = 0; power < prefixes.size(); ++power) {
        const std::string prefix{prefixes[power]};
        const bool        matches = power == 0 ? (unit.empty() || unit == "B")
                                               : (unit == prefix || unit == prefix + "I" || unit == prefix + "IB" || unit == prefix + "B");
        if (matches) {
            if (value > (std::numeric_limits<std::uintmax_t>::max() >> (10 * power))) {
                return std::nullopt;
            }
            return value << (10 * power);
        }
    }
    return std::nullopt;
}

// Why a compilation was not cached. `category` is what the statistics count: a short phrase that
// does not depend on the files of the project, such as "unsupported option /Zi". `detail` adds what
// only the log needs, such as the path of a file.
struct Reason {
    std::string category;
    std::string detail{};

    std::string text() const {
        return detail.empty() ? category : std::format("{}: {}", category, detail);
    }
};

std::optional<std::string> environment(const char* name) {
    const char* value = std::getenv(name);
    if (value == nullptr || *value == '\0') {
        return std::nullopt;
    }
    return std::string{value};
}

// How a switch such as CPPMCACHE_DISABLE reads: `0`, `false`, `no` and `off` (in any case) are false,
// and any other value is true, as every value was before they were read.
bool isSwitchOn(std::string_view text) {
    std::string lower{text};
    for (char& c : lower) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return !(lower == "0" || lower == "false" || lower == "no" || lower == "off");
}

// The URL of a remote cache without what could be a credential in it: `user:password@`.
std::string maskedUrl(std::string_view url) {
    // The user information is what precedes the last `@` of the authority, which ends at the first
    // `/`: looked for first, because a password may hold a `?` or a `#` that a rejected URL would
    // otherwise split at. Without a scheme the value is no URL that cppmcache accepts, but it may
    // still hold a password, which a message must not repeat.
    const auto  scheme    = url.find("://");
    const auto  authority = scheme == std::string_view::npos ? 0 : scheme + 3;
    const auto  end       = url.find('/', authority);
    const auto  at        = url.substr(authority, end == std::string_view::npos ? end : end - authority).rfind('@');
    std::string masked{url.substr(0, authority)};
    if (at != std::string_view::npos) {
        masked += "***";
    }
    std::string_view rest = url.substr(at == std::string_view::npos ? authority : authority + at);
    // A query or a fragment may carry a token: it is not repeated either.
    if (const auto query = rest.find_first_of("?#"); query != std::string_view::npos) {
        return masked + std::string{rest.substr(0, query + 1)} + "***";
    }
    return masked + std::string{rest};
}

// The settings that a command may give in front of the compiler, `basedir=<directory>` for
// CPPMCACHE_BASEDIR: those that make sense for one compilation. `extra_files_to_hash`, which has no
// variable, is read where the command is.
inline constexpr std::array<std::string_view, 7> commandSettings{"basedir", "compilercheck", "disable", "ignore_comments", "ignore_macros", "log", "recache"};

// The variable that a setting of a command stands for: its name in capitals, after `CPPMCACHE_`.
std::string settingVariable(std::string_view key) {
    std::string name{"CPPMCACHE_"};
    for (const char c : key) {
        name.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
    }
    return name;
}

// `overrides` holds the settings of the command, by their key: each replaces its variable, and an
// empty one leaves the variable unset.
Config loadConfig(const std::map<std::string, std::string>& overrides = {}) {
    Config     config;
    const auto given = [&](std::string_view name) -> const std::string* {
        for (const auto& [key, value] : overrides) {
            if (settingVariable(key) == name) {
                return &value;
            }
        }
        return nullptr;
    };
    const auto setting = [&](const char* name) -> std::optional<std::string> {
        if (const std::string* value = given(name)) {
            return value->empty() ? std::nullopt : std::optional{*value};
        }
        return environment(name);
    };
    // Records a setting. `problem` is the reason its value is ignored, and what is done instead.
    const auto note = [&](std::string name, std::string value, bool set, std::string problem = {}) {
        std::string source = given(name) ? "command" : set ? "environment" : "default";
        config.settings.push_back({std::move(name), std::move(value), std::move(source), std::move(problem)});
    };
    const auto toggle = [&](const char* name) {
        const auto value = setting(name);
        const bool on    = value && isSwitchOn(*value);
        note(name, value ? std::format("{}{}", on ? "on" : "off", on ? "" : std::format(" ({})", *value)) : "off", value.has_value());
        return on;
    };

    if (const auto directory = environment("CPPMCACHE_DIR")) {
        config.directory = *directory;
    } else if (const auto xdg = environment("XDG_CACHE_HOME")) {
        config.directory = fs::path{*xdg} / "cppmcache";
    } else if (const auto local = environment("LOCALAPPDATA")) {
        config.directory = fs::path{*local} / "cppmcache";
    } else if (const auto home = environment("HOME")) {
#ifdef __APPLE__
        config.directory = fs::path{*home} / "Library" / "Caches" / "cppmcache";
#else
        config.directory = fs::path{*home} / ".cache" / "cppmcache";
#endif
    } else {
        config.directory = fs::temp_directory_path() / "cppmcache";
    }
    note("CPPMCACHE_DIR", config.directory.string(), environment("CPPMCACHE_DIR").has_value());
    // Where the directory comes from when CPPMCACHE_DIR does not give it: the variable that does.
    if (!environment("CPPMCACHE_DIR")) {
        for (const char* name : {"XDG_CACHE_HOME", "LOCALAPPDATA", "HOME"}) {
            if (environment(name)) {
                config.settings.back().source = std::format("default, from {}", name);
                break;
            }
        }
    }

    if (const auto maxSize = environment("CPPMCACHE_MAXSIZE")) {
        if (const auto value = parseSize(*maxSize)) {
            config.maxSize = *value;
            note("CPPMCACHE_MAXSIZE", std::format("{} bytes", *value), true);
        } else {
            note("CPPMCACHE_MAXSIZE",
                 std::format("{} bytes", config.maxSize),
                 true,
                 std::format("'{}' is not a size (a number of bytes, or with K, M, G or T): the limit stays {} bytes", *maxSize, config.maxSize));
        }
    } else {
        note("CPPMCACHE_MAXSIZE", std::format("{} bytes", config.maxSize), false);
    }

    if (const auto log = setting("CPPMCACHE_LOG")) {
        config.log = *log;
    }
    note("CPPMCACHE_LOG", config.log.string(), !config.log.empty());
    config.disable     = toggle("CPPMCACHE_DISABLE");
    config.recache     = toggle("CPPMCACHE_RECACHE");
    config.verifyBlobs = toggle("CPPMCACHE_VERIFY");

    if (const auto base = setting("CPPMCACHE_BASEDIR")) {
        // Only an absolute path can be a base: a relative one would depend on the working directory.
        if (const fs::path path{*base}; path.is_absolute()) {
            config.baseDirectory = path.lexically_normal();
            note("CPPMCACHE_BASEDIR", config.baseDirectory.string(), true);
        } else {
            note("CPPMCACHE_BASEDIR", "", true, std::format("'{}' is not an absolute path: paths are not made relative", *base));
        }
    } else {
        note("CPPMCACHE_BASEDIR", "", false);
    }
    if (const auto check = setting("CPPMCACHE_COMPILERCHECK")) {
        config.compilerCheckContent = *check == "content";
        note("CPPMCACHE_COMPILERCHECK",
             config.compilerCheckContent ? "content" : "mtime",
             true,
             config.compilerCheckContent ? std::string{}
                                         : std::format("'{}' is not known (only 'content' is): the compiler is identified by its path, size and date", *check));
    } else {
        note("CPPMCACHE_COMPILERCHECK", "mtime", false);
    }

    if (const auto remote = environment("CPPMCACHE_REMOTE")) {
        config.remoteUrl = *remote;
    }
    note("CPPMCACHE_REMOTE", maskedUrl(config.remoteUrl), !config.remoteUrl.empty());
    config.remoteReadOnly = toggle("CPPMCACHE_REMOTE_READ_ONLY");
    if (const auto timeout = environment("CPPMCACHE_REMOTE_TIMEOUT_MS")) {
        int value = 0;
        if (const auto result = std::from_chars(timeout->data(), timeout->data() + timeout->size(), value);
            result.ec == std::errc{} && result.ptr == timeout->data() + timeout->size() && value > 0) {
            config.remoteTimeoutMillis = value;
            note("CPPMCACHE_REMOTE_TIMEOUT_MS", std::to_string(value), true);
        } else {
            note("CPPMCACHE_REMOTE_TIMEOUT_MS",
                 std::to_string(config.remoteTimeoutMillis),
                 true,
                 std::format("'{}' is not a positive whole number of milliseconds: {} is used", *timeout, config.remoteTimeoutMillis));
        }
    } else {
        note("CPPMCACHE_REMOTE_TIMEOUT_MS", std::to_string(config.remoteTimeoutMillis), false);
    }
    if (const auto compression = environment("CPPMCACHE_COMPRESSION")) {
        config.blobCompression = *compression == "zstd" ? BlobCompression::zstd : *compression == "none" ? BlobCompression::none : BlobCompression::automatic;
        const bool understood  = *compression == "none" || *compression == "zstd" || *compression == "auto";
        note("CPPMCACHE_COMPRESSION",
             config.blobCompression == BlobCompression::zstd   ? "zstd"
             : config.blobCompression == BlobCompression::none ? "none"
                                                               : "auto",
             true,
             understood ? std::string{} : std::format("'{}' is not known ('zstd', 'none' and 'auto' are): the file system decides", *compression));
    } else {
        note("CPPMCACHE_COMPRESSION", "auto", false);
    }
    config.remoteAuthorities = environment("CPPMCACHE_REMOTE_CA_CERT").value_or("");
    note("CPPMCACHE_REMOTE_CA_CERT", config.remoteAuthorities, !config.remoteAuthorities.empty());
    if (const auto compression = environment("CPPMCACHE_REMOTE_COMPRESSION")) {
        config.remoteCompression = *compression == "zstd";
        note("CPPMCACHE_REMOTE_COMPRESSION",
             config.remoteCompression ? "zstd" : "none",
             true,
             config.remoteCompression ? std::string{} : std::format("'{}' is not known (only 'zstd' is): uploads are not compressed", *compression));
    } else {
        note("CPPMCACHE_REMOTE_COMPRESSION", "none", false);
    }
    {
        std::string list = setting("CPPMCACHE_IGNORE_MACROS").value_or("");
        std::string refused;
        std::ranges::replace(list, ';', ',');
        std::ranges::replace(list, ' ', ',');
        std::string kept;
        for (const auto part : std::views::split(std::string_view{list}, ',')) {
            const std::string_view name{part.begin(), part.end()};
            if (name.empty()) {
                continue;
            }
            if (!ignorableName(name)) {
                refused += std::format("{}'{}'", refused.empty() ? "" : ", ", name);
            } else if (!std::ranges::contains(config.ignoreMacros, name)) {
                config.ignoreMacros.emplace_back(name);
                kept += std::format("{}{}", kept.empty() ? "" : ",", name);
            }
        }
        note("CPPMCACHE_IGNORE_MACROS",
             kept,
             !list.empty(),
             refused.empty() ? std::string{} : std::format("{}: not the name of a macro that can be left out, and ignored", refused));
    }
    config.ignoreComments = toggle("CPPMCACHE_IGNORE_COMMENTS");
    // Credentials are validated where they are used; here they are only said to be set.
    for (const char* name : {"CPPMCACHE_REMOTE_TOKEN", "CPPMCACHE_REMOTE_PASSWORD"}) {
        note(name, "", environment(name).has_value());
        config.settings.back().value = environment(name) ? "********" : "";
    }
    for (const char* name : {"CPPMCACHE_REMOTE_TOKEN_FILE", "CPPMCACHE_REMOTE_USER", "CPPMCACHE_REMOTE_PASSWORD_FILE"}) {
        note(name, environment(name).value_or(""), environment(name).has_value());
    }
    return config;
}

std::optional<std::string> readFile(const fs::path& path) {
    std::ifstream input{path, std::ios::binary};
    if (!input) {
        return std::nullopt;
    }
    std::error_code error;
    const auto      size = fs::file_size(path, error);
    std::string     content;
    if (!error) {
        // Not filled with zeros first, which a BMI of 30 MB would notice.
        content.resize_and_overwrite(static_cast<std::size_t>(size), [&](char* data, std::size_t capacity) {
            input.read(data, static_cast<std::streamsize>(capacity));
            return static_cast<std::size_t>(input.gcount());
        });
        return content;
    }
    content.assign(std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{});
    return content;
}

// Digest of a file's content, read in blocks so that a large BMI is not held in memory.
std::optional<Digest> fileDigest(const fs::path& path) {
    std::ifstream input{path, std::ios::binary};
    if (!input) {
        return std::nullopt;
    }
    Sha256       hasher;
    std::string  block(std::size_t{1} << 20, '\0');
    std::int64_t size = 0;
    while (input) {
        input.read(block.data(), static_cast<std::streamsize>(block.size()));
        const auto count = input.gcount();
        hasher.update(std::string_view{block.data(), static_cast<std::size_t>(count)});
        size += count;
    }
    if (!input.eof()) {
        return std::nullopt;
    }
    return Digest{hasher.finishHex(), size};
}

// For a GCC BMI, `digest` is an interface digest: it ignores the informative section that carries
// the compilation date. Two BMIs with the same digest are interchangeable for an importer.
struct FileInfo {
    Digest digest;
    // The content uses one of the preprocessor's date and time macros, outside comments and literals,
    // or writes a part of one where token pasting could complete it.
    bool timeMacros = false;
    // The header names the content tests with `__has_include` or `__has_include_next`, spelt as
    // written between the quotes or angle brackets. A header that is absent leaves no trace among
    // the files a compilation read, so these names are what tells the cache where one could appear.
    std::vector<std::string> probedHeaders;
    // Those of them tested in quotes: such a test looks first beside the file where it is expanded,
    // which a macro can make another file than this one.
    std::vector<std::string> quotedProbes;
    // One of those tests names its header through a macro, so where it looks cannot be known.
    bool computedProbe = false;
    // Token pasting can build the operator's name out of tokens that may come from different files.
    // `pasteJoin` says the content pastes a macro argument where the result could be the operator;
    // `pastePieces` are the parts of the operator's name it writes where a paste could use them.
    std::vector<std::string> pastePieces;
    bool                     pasteJoin = false;
    bool                     binary    = false;  // the content holds a NUL byte, as a BMI does and a textual header does not
    // The names of its `#embed` directives, each written with its quotes or angle brackets. The data
    // they name is not preprocessed: it may hold anything.
    std::vector<std::string> embeds;
    // It holds a trigraph, which the scan reads as written and a compiler may replace.
    bool trigraphs = false;
    // It calls `__has_embed`, or embeds a name that a macro gives: what it looks for, and where, is
    // not known.
    bool untrackedEmbed = false;
    // The macros it defines as another name of the operator, `#define HAS __has_include`. Their calls
    // test headers, in this file or in another one.
    std::vector<std::string> aliases;
    // The content has the assembler read another file (`.incbin`, `.include`), which no compiler
    // names in its dependency report.
    bool assemblerReads = false;
};

// What `scanHeaderProbes` finds in a file.
struct HeaderProbes {
    std::vector<std::string> names;
    std::vector<std::string> quoted;  // those of `names` tested in quotes, which look beside a file first
    bool                     computed = false;
    bool                     joins    = false;
    std::vector<std::string> pieces;
    std::vector<std::string> embeds;                  // see FileInfo::embeds
    bool                     untrackedEmbed = false;  // see FileInfo::untrackedEmbed
    std::vector<std::string> aliases;                 // see FileInfo::aliases
    bool                     timeMacros     = false;  // see FileInfo::timeMacros
    bool                     assemblerReads = false;  // see FileInfo::assemblerReads
};

// The macros whose value changes from one compilation to the next: an output that uses one is never
// the same twice, and is not stored.
constexpr std::array<std::string_view, 3> timeMacroNames{"__DATE__", "__TIME__", "__TIMESTAMP__"};

// The header names of `__has_include` and `__has_include_next` tests in `content`, found on the
// preprocessing tokens rather than on the text: lines are spliced, comments are spaces, literals and
// header names are single tokens. A mention that only asks whether the operator exists (`#ifdef`,
// `#ifndef`, `defined`) or defines a fallback for it tests nothing. Any other use that is not a call
// with a literal header name, such as a macro operand or an alias, is reported as computed.
//
// The same tokens tell whether the content uses a date or time macro: as an identifier, not inside
// a comment, a string literal or a longer identifier.
// Whether an identifier is a date or time macro, or a part of one that a paste could complete: at
// least four characters long, beginning or ending with the double underscore. Any two pieces that
// spell such a macro include one of those. Shorter parts, such as `__T` (a macro of Windows'
// <tchar.h>) or `D`, are too common to count; a macro spelt from three or more pieces of a
// macro's arguments is therefore missed, as it was by the textual search this replaces.
bool timeMacroPiece(std::string_view identifier) {
    if (identifier.size() < 4 || !(identifier.starts_with("__") || identifier.ends_with("__"))) {
        return false;
    }
    return std::ranges::any_of(timeMacroNames, [&](std::string_view name) {
        return name.contains(identifier);
    });
}

// The characters a literal stands for: what is between its quotes, escape sequences decoded, since
// `"\x2eincbin"` is the directive too. A raw string literal is what it says. Only ASCII matters here:
// another character becomes `?`.
std::string literalContent(std::string_view literal) {
    if (literal.size() < 2 || (literal.front() != '"' && literal.front() != '\'')) {
        return std::string{literal};
    }
    literal = literal.substr(1, literal.size() - (literal.back() == literal.front() ? 2 : 1));
    std::string content;
    for (std::size_t i = 0; i < literal.size(); ++i) {
        if (literal[i] != '\\' || i + 1 == literal.size()) {
            content.push_back(literal[i]);
            continue;
        }
        const char  escape = literal[++i];
        std::size_t at     = i + 1;
        // \x, \u, \U and \o take digits, between braces or not; an octal escape is up to three.
        int         base   = 0;
        std::size_t digits = 0;
        if (escape >= '0' && escape <= '7') {
            base   = 8;
            digits = 3;
            at     = i;
        } else if (escape == 'x' || escape == 'u' || escape == 'U' || escape == 'o') {
            base   = escape == 'o' ? 8 : 16;
            digits = escape == 'u' ? 4 : escape == 'U' ? 8 : literal.size();
        }
        if (base == 0) {
            constexpr std::string_view names  = "ntrfv";
            constexpr std::string_view spaces = "\n\t\r\f\v";
            const auto                 named  = names.find(escape);
            content.push_back(named == std::string_view::npos ? escape : spaces[named]);
            continue;
        }
        const bool braced = at < literal.size() && literal[at] == '{';
        if (braced) {
            ++at;
            digits = literal.size();
        }
        std::uint32_t value = 0;
        const char*   first = literal.data() + at;
        const auto    end   = std::from_chars(first, first + std::min(digits, literal.size() - at), value, base).ptr;
        content.push_back(value > 0 && value < 128 ? static_cast<char>(value) : '?');
        i = static_cast<std::size_t>(end - literal.data()) - 1;
        if (braced && i + 1 < literal.size() && literal[i + 1] == '}') {
            ++i;
        }
    }
    return content;
}

// Whether `text` holds the assembler's directive `name`, written in any case. `.include` counts only
// when an argument follows, after blank space or a quote: `"x.include"` names a file.
bool holdsDirective(std::string_view text, std::string_view name, bool needsArgument) {
    const auto same = [](char a, char b) {
        return (a >= 'A' && a <= 'Z' ? static_cast<char>(a - 'A' + 'a') : a) == b;
    };
    for (std::string_view rest = text; !rest.empty();) {
        const auto found = std::ranges::search(rest, name, same);
        if (found.empty()) {
            return false;
        }
        rest.remove_prefix(static_cast<std::size_t>(found.end() - rest.begin()));
        if (!needsArgument || (!rest.empty() && std::string_view{" \t\n\r\f\v\""}.contains(rest.front()))) {
            return true;
        }
    }
    return false;
}

// `aliases` are the other names of the operator that the files of the compilation define: a call of
// one is read as a call of the operator.
HeaderProbes scanHeaderProbes(std::string_view raw, std::span<const std::string> aliases = {}) {
    // Split in two so that scanning this file finds nothing.
    constexpr std::string_view operatorName = "__has_"
                                              "include";
    constexpr std::string_view nextName     = "__has_"
                                              "include_next";

    // Line splicing comes before tokenisation: a backslash ending a line can fall inside the
    // operator's name or its operand. GCC and Clang also splice when spaces follow the backslash.
    // Where a splice was removed is kept: inside a raw string literal the compiler undoes it.
    std::string              content;
    std::vector<std::size_t> splices;
    content.reserve(raw.size());
    for (std::size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] == '\\') {
            std::size_t next = i + 1;
            while (next < raw.size() && (raw[next] == ' ' || raw[next] == '\t')) {
                ++next;
            }
            if (next < raw.size() && raw[next] == '\r') {
                ++next;
            }
            if (next < raw.size() && raw[next] == '\n') {
                splices.push_back(content.size());
                i = next;
                continue;
            }
        }
        content.push_back(raw[i]);
    }

    enum class Kind { identifier, number, literal, headerName, punctuator, newline };
    struct Token {
        Kind             kind;
        std::string_view text;
        bool             spaceBefore;
    };
    const auto identifierStart = [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '$' || static_cast<unsigned char>(c) >= 0x80;
    };
    const auto identifierChar = [&](char c) {
        return identifierStart(c) || (c >= '0' && c <= '9');
    };
    const auto is = [](const Token& token, std::string_view text) {
        return token.text == text && token.kind != Kind::literal && token.kind != Kind::headerName;
    };

    HeaderProbes       probes;
    std::vector<Token> tokens;
    std::size_t        lineStart = 0;  // index in `tokens` of the current line's first token
    bool               space     = false;
    const auto         push      = [&](Kind kind, std::size_t begin, std::size_t end) {
        tokens.push_back({kind, std::string_view{content}.substr(begin, end - begin), space});
        space = false;
    };
    const auto isOperator = [&](std::string_view word) {
        return word == operatorName || word == nextName || std::ranges::contains(aliases, word);
    };
    // Whether a `<` or `"` at this point opens a header name: after `#include` and its kin, after
    // `import`, and as the operand of `__has_include(`. Elsewhere, `//` inside `<a//b>` is a comment.
    const auto headerNameContext = [&] {
        const std::span<const Token> line{tokens.begin() + static_cast<std::ptrdiff_t>(lineStart), tokens.end()};
        if (line.size() == 2 && is(line[0], "#") && line[1].kind == Kind::identifier
            && (line[1].text == "include" || line[1].text == "include_next" || line[1].text == "import" || line[1].text == "embed")) {
            return true;
        }
        if ((line.size() == 1 && is(line[0], "import")) || (line.size() == 2 && is(line[0], "export") && is(line[1], "import"))) {
            return true;
        }
        return line.size() >= 2 && is(line.back(), "(") && line[line.size() - 2].kind == Kind::identifier
               && (isOperator(line[line.size() - 2].text) || line[line.size() - 2].text == "__has_embed");
    };

    for (std::size_t i = 0; i < content.size();) {
        const char             c    = content[i];
        const std::string_view rest = std::string_view{content}.substr(i);
        if (c == '\n') {
            push(Kind::newline, i, i + 1);
            lineStart = tokens.size();
            ++i;
        } else if (c == ' ' || c == '\t' || c == '\v' || c == '\f' || c == '\r') {
            space = true;
            ++i;
        } else if (rest.starts_with("//")) {
            space = true;
            i     = std::min(content.find('\n', i), content.size());
        } else if (rest.starts_with("/*")) {
            const std::size_t end = content.find("*/", i + 2);
            if (end == std::string::npos) {
                // What follows cannot be read as the compiler reads it.
                probes.computed = true;
                break;
            }
            space = true;
            i     = end + 2;
        } else if ((c == '<' || c == '"') && headerNameContext()) {
            const std::size_t end = content.find_first_of(std::string{c == '<' ? '>' : '"', '\n'}, i + 1);
            if (end != std::string::npos && content[end] != '\n') {
                push(Kind::headerName, i, end + 1);
                i = end + 1;
            } else {
                push(Kind::punctuator, i, i + 1);
                ++i;
            }
        } else if (identifierStart(c)) {
            std::size_t end = i + 1;
            while (end < content.size() && identifierChar(content[end])) {
                ++end;
            }
            const std::string_view word   = std::string_view{content}.substr(i, end - i);
            const bool             prefix = word == "u8" || word == "u" || word == "U" || word == "L";
            const bool             raw    = word == "R" || word == "u8R" || word == "uR" || word == "UR" || word == "LR";
            if (end < content.size() && raw && content[end] == '"') {
                const std::size_t open  = content.find('(', end + 1);
                const std::size_t close = open == std::string::npos ? std::string::npos
                                                                    : content.find(")" + content.substr(end + 1, open - end - 1) + "\"", open + 1);
                if (close == std::string::npos) {
                    probes.computed = true;
                    break;
                }
                const std::size_t last = close + (open - end - 1) + 2;
                // A splice inside a raw string is not one: where the literal ends, and what follows
                // it, are then unknown. Such a file is taken to test anything and use the macros.
                if (const auto splice = std::ranges::upper_bound(splices, i); splice != splices.end() && *splice < last) {
                    probes.computed       = true;
                    probes.timeMacros     = true;
                    probes.assemblerReads = true;
                    break;
                }
                push(Kind::literal, i, last);
                i = last;
            } else if (end < content.size() && prefix && (content[end] == '"' || content[end] == '\'')) {
                // An encoding prefix: the literal that follows is the token.
                i = end;
            } else {
                push(Kind::identifier, i, end);
                i = end;
            }
        } else if ((c >= '0' && c <= '9') || (c == '.' && i + 1 < content.size() && content[i + 1] >= '0' && content[i + 1] <= '9')) {
            std::size_t end = i + 1;
            while (end < content.size()) {
                const char d = content[end];
                // A sign belongs to the number after an exponent: `1e+5`, `0x1p-3`.
                const bool exponentSign = (d == '+' || d == '-')
                                          && (content[end - 1] == 'e' || content[end - 1] == 'E' || content[end - 1] == 'p' || content[end - 1] == 'P');
                if (identifierChar(d) || d == '.' || exponentSign) {
                    ++end;
                } else if (d == '\'' && end + 1 < content.size() && identifierChar(content[end + 1])) {
                    end += 2;
                } else {
                    break;
                }
            }
            push(Kind::number, i, end);
            i = end;
        } else if (c == '"' || c == '\'') {
            std::size_t end = i + 1;
            while (end < content.size() && content[end] != c && content[end] != '\n') {
                end += content[end] == '\\' ? 2 : 1;
            }
            end = std::min(end + 1, content.size());
            push(Kind::literal, i, end);
            i = end;
        } else if (rest.starts_with("##") || rest.starts_with("%:%:")) {
            tokens.push_back({Kind::punctuator, "##", space});
            space = false;
            i    += rest.starts_with("##") ? 2 : 4;
        } else if (rest.starts_with("%:")) {
            tokens.push_back({Kind::punctuator, "#", space});
            space = false;
            i    += 2;
        } else {
            push(Kind::punctuator, i, i + 1);
            ++i;
        }
    }

    // Whether a sequence of pasted operands, each a known spelling or a macro parameter (nothing),
    // can spell `target`; a parameter stands for any text, the empty one included.
    // The positions of `target` that the operands read so far can reach are carried from one operand
    // to the next: trying each split in turn would take a time exponential in the number of
    // parameters.
    using Operands    = std::vector<std::optional<std::string_view>>;
    const auto spells = [](std::span<const std::optional<std::string_view>> operands, std::string_view target) -> bool {
        std::vector<bool> reached(target.size() + 1, false);
        reached[0] = true;
        for (const auto& operand : operands) {
            std::vector<bool> next(target.size() + 1, false);
            bool              open = false;  // a parameter can end here or anywhere further on
            for (std::size_t at = 0; at <= target.size(); ++at) {
                if (!operand) {
                    open     = open || reached[at];
                    next[at] = open;
                } else if (reached[at] && target.substr(at).starts_with(*operand)) {
                    next[at + operand->size()] = true;
                }
            }
            reached = std::move(next);
        }
        return reached[target.size()];
    };
    // A part of the operator's name, other than the operator itself: what a paste could join to
    // others to spell it. Pasting joins whole tokens, so only tokens that are such parts matter.
    // `__has_embed`, split so that scanning this file finds nothing. A paste can build it too.
    constexpr std::string_view embedName = "__has_"
                                           "embed";
    // The parts of the operators' names, and of the other names of `__has_include`, which a paste
    // can build too.
    const auto piece = [&](std::string_view name) {
        const bool part = (name != operatorName && name != nextName && nextName.contains(name)) || (name != embedName && embedName.contains(name))
                          || std::ranges::any_of(aliases, [&](const std::string& alias) {
                                 return name != alias && alias.contains(name);
                             });
        if (!name.empty() && part && !std::ranges::contains(probes.pieces, name)) {
            probes.pieces.emplace_back(name);
        }
    };

    // The assembler's directives are written in a string literal, as `asm()` takes it, or bare in an
    // assembly source and in a macro that makes a string of its argument.
    for (std::size_t k = 0; k < tokens.size() && !probes.assemblerReads; ++k) {
        const Token& token = tokens[k];
        if (token.kind == Kind::literal) {
            const std::string content = literalContent(token.text);
            probes.assemblerReads     = holdsDirective(content,
                                                   ".inc"
                                                       "bin",
                                                   false)
                                    || holdsDirective(content,
                                                      ".inc"
                                                      "lude",
                                                      true);
        } else if (is(token, ".") && k + 1 < tokens.size() && tokens[k + 1].kind == Kind::identifier) {
            const std::string_view word = tokens[k + 1].text;
            // `x.include(…)` calls a member: the directive is followed by the name of a file.
            // The name may be a macro, in an assembly source that is preprocessed.
            const bool named      = k + 2 < tokens.size() && tokens[k + 2].kind != Kind::punctuator && tokens[k + 2].kind != Kind::newline;
            probes.assemblerReads = (word.size() == 6 && holdsDirective(word, "incbin", false))
                                    || (word.size() == 7 && named && holdsDirective(word, "include", false));
        }
    }

    // Each logical line, examined once tokenised.
    std::size_t begin = 0;
    while (begin < tokens.size()) {
        std::size_t end = begin;
        while (end < tokens.size() && tokens[end].kind != Kind::newline) {
            ++end;
        }
        const std::span<const Token> line{tokens.begin() + static_cast<std::ptrdiff_t>(begin), tokens.begin() + static_cast<std::ptrdiff_t>(end)};
        begin = end + 1;

        const bool             directive = !line.empty() && is(line[0], "#");
        const std::string_view name      = directive && line.size() > 1 && line[1].kind == Kind::identifier ? line[1].text : std::string_view{};

        // `#embed "name"` or `#embed <name>`. A name given by a macro is not followed: the data it
        // brings is then a binary file that no directive accounts for.
        if (name == "embed") {
            if (line.size() <= 2 || line[2].kind != Kind::headerName) {
                probes.untrackedEmbed = true;
            } else if (!std::ranges::contains(probes.embeds, line[2].text)) {
                probes.embeds.emplace_back(line[2].text);
            }
        }

        for (std::size_t k = 0; k < line.size(); ++k) {
            // `#ifdef __has_embed` only asks whether the operator exists.
            if (line[k].kind == Kind::identifier && line[k].text == "__has_embed") {
                const bool asked = (k == 2
                                    && (name == "ifdef" || name == "ifndef" || name == "elifdef" || name == "elifndef" || name == "define" || name == "undef"))
                                   || (k >= 1 && is(line[k - 1], "defined")) || (k >= 2 && is(line[k - 1], "(") && is(line[k - 2], "defined"));
                probes.untrackedEmbed = probes.untrackedEmbed || !asked;
            }
        }

        for (std::size_t k = 0; k < line.size(); ++k) {
            if (line[k].kind == Kind::identifier && timeMacroPiece(line[k].text)) {
                probes.timeMacros = true;
            }
            if (line[k].kind != Kind::identifier || !isOperator(line[k].text)) {
                continue;
            }
            // `#define __has_include(x) 0` supplies a fallback, `#undef` removes one.
            if (k == 2 && (name == "define" || name == "undef")) {
                continue;
            }
            // `#define HAS __has_include`, the whole body: another name, whose calls are followed.
            if (k == 3 && line.size() == 4 && name == "define" && line[2].kind == Kind::identifier) {
                if (!std::ranges::contains(probes.aliases, line[2].text)) {
                    probes.aliases.emplace_back(line[2].text);
                }
                continue;
            }
            if (k + 1 < line.size() && is(line[k + 1], "(")) {
                const bool literal = k + 2 < line.size() && line[k + 2].kind == Kind::headerName && line[k + 2].text.size() > 2;
                if (!literal) {
                    probes.computed = true;
                    continue;
                }
                const std::string header{line[k + 2].text.substr(1, line[k + 2].text.size() - 2)};
                if (!std::ranges::contains(probes.names, header)) {
                    probes.names.push_back(header);
                }
                if (line[k + 2].text.front() == '"' && !std::ranges::contains(probes.quoted, header)) {
                    probes.quoted.push_back(header);
                }
                continue;
            }
            const bool existence = (k == 2 && (name == "ifdef" || name == "ifndef" || name == "elifdef" || name == "elifndef"))
                                   || (k >= 1 && is(line[k - 1], "defined")) || (k >= 2 && is(line[k - 1], "(") && is(line[k - 2], "defined"));
            if (!existence) {
                probes.computed = true;
            }
        }

        // Where a name can still be pasted or handed to a macro that pastes: the body of a macro,
        // and the condition of an `#if` or `#elif`, the only place the operator is evaluated.
        std::size_t                   body = line.size();
        std::vector<std::string_view> parameters;
        if (name == "define" && line.size() > 2 && line[2].kind == Kind::identifier) {
            body = 3;
            if (line.size() > 3 && is(line[3], "(") && !line[3].spaceBefore) {
                for (body = 4; body < line.size() && !is(line[body], ")"); ++body) {
                    if (line[body].kind == Kind::identifier) {
                        parameters.push_back(line[body].text);
                    } else if (is(line[body], ".")) {
                        parameters.emplace_back("__VA_ARGS__");
                    }
                }
                ++body;
            }
        } else if (name == "if" || name == "elif") {
            body = 2;
        }
        for (std::size_t k = body; k < line.size(); ++k) {
            const bool pasted = (k + 1 < line.size() && is(line[k + 1], "##")) || (k > body && is(line[k - 1], "##"));
            if (!pasted) {
                if (line[k].kind == Kind::identifier && !std::ranges::contains(parameters, line[k].text)) {
                    piece(line[k].text);
                }
                continue;
            }
            // A chain `a ## b ## c`, read from its first operand.
            if (k > body && is(line[k - 1], "##")) {
                continue;
            }
            Operands operands;
            for (std::size_t j = k; j < line.size(); j += 2) {
                const bool parameter = line[j].kind == Kind::identifier && std::ranges::contains(parameters, line[j].text);
                operands.push_back(parameter ? std::nullopt : std::optional{line[j].text});
                if (j + 1 >= line.size() || !is(line[j + 1], "##")) {
                    break;
                }
            }
            // With no parameter, the chain spells one name, which is either the operator, a piece
            // of it, or unrelated. With one, it spells the operator only if the arguments bring
            // pieces from elsewhere.
            const bool literal = std::ranges::all_of(operands, [](const auto& operand) {
                return operand.has_value();
            });
            if (!literal) {
                if (spells(operands, operatorName) || spells(operands, nextName) || spells(operands, embedName)
                    || std::ranges::any_of(aliases, [&](const std::string& alias) {
                           return spells(operands, alias);
                       })) {
                    probes.joins = true;
                    for (const auto& operand : operands) {
                        if (operand) {
                            piece(*operand);
                        }
                    }
                }
                continue;
            }
            std::string spelt;
            for (const auto& operand : operands) {
                spelt += *operand;
            }
            if (std::ranges::contains(timeMacroNames, spelt)) {
                probes.timeMacros = true;
            }
            if (spelt == embedName) {
                probes.untrackedEmbed = true;
            } else if (isOperator(spelt)) {
                probes.computed = true;
            } else {
                piece(spelt);
            }
        }
    }
    return probes;
}

// What fileInfo() reports for a file with this content. `raw`, if given, is the digest of the
// content, already computed by the caller.
FileInfo infoOf(std::string_view content, const std::optional<Digest>& raw = std::nullopt) {
    FileInfo info;
    if (const auto interface = gccInterfaceDigest(content)) {
        info.digest = *interface;
    } else {
        info.digest = raw ? *raw : digestOf(content);
    }
    info.binary = content.contains('\0');
    for (std::size_t at = content.find("??"); at != std::string_view::npos && !info.trigraphs; at = content.find("??", at + 1)) {
        info.trigraphs = at + 2 < content.size() && std::string_view{"=(/)'<!>-"}.contains(content[at + 2]);
    }
    if (info.binary) {
        // A BMI, or data for `#embed`, is not preprocessed, and tokenising megabytes of it would cost
        // more than the compilation it saves. A textual file with a stray NUL byte would be, and a
        // line splice or a paste can hide the operator in it: what it tests is unknown. Whether it
        // uses a date macro does not matter: a BMI holds what its interface expanded them to, and a
        // compilation that reads any other binary file is not stored.
        info.computedProbe = true;
        return info;
    }
    auto probes         = scanHeaderProbes(content);
    info.probedHeaders  = std::move(probes.names);
    info.computedProbe  = probes.computed;
    info.quotedProbes   = std::move(probes.quoted);
    info.pasteJoin      = probes.joins;
    info.pastePieces    = std::move(probes.pieces);
    info.embeds         = std::move(probes.embeds);
    info.untrackedEmbed = probes.untrackedEmbed;
    info.aliases        = std::move(probes.aliases);
    info.timeMacros     = probes.timeMacros;
    info.assemblerReads = probes.assemblerReads;
    return info;
}

// How long after its last modification a file's digest may be memoised. Within that delay, a
// rewrite of the same size could keep the same modification time, for want of timestamp
// resolution; after it, any rewrite gets a later time.
//
// The resolution is inferred from the time itself. One that falls off the 10 ms grid comes from a
// file system that records fine times (ext4, XFS, Btrfs, APFS, NTFS), whose clock ticks every
// 16 ms at worst: 10 ms for a Linux kernel at 100 Hz, 15.6 ms for Windows. A time on that grid may
// come from exFAT (10 ms), HFS+ or ext3 (1 s) or FAT (2 s), and gets the delay of the coarsest;
// a file system with fine times lands on it once in a hundred million files.
std::chrono::nanoseconds settleDelay(std::int64_t stampNanoseconds) {
    if (stampNanoseconds % 10'000'000 != 0) {
        return std::chrono::milliseconds{50};
    }
    return std::chrono::seconds{2};
}

// Bytes a process may still write on the file system that holds `path`. std::filesystem::space()
// is not used where it can be avoided: libc++ answers "unknown" (the largest number) for a file
// system with no free block, which is the very case that matters here.
std::optional<std::uintmax_t> freeSpace(const fs::path& path) {
#ifdef _WIN32
    std::error_code error;
    const auto      space = fs::space(path, error);
    return error ? std::nullopt : std::optional{space.available};
#else
    struct statvfs state{};
    if (::statvfs(path.c_str(), &state) != 0) {
        return std::nullopt;
    }
    return static_cast<std::uintmax_t>(state.f_bavail) * static_cast<std::uintmax_t>(state.f_frsize);
#endif
}

// What the cache directory allows.
enum class CacheState {
    usable,    // files can be created in it
    readOnly,  // it exists but holds no new file: hits are served, nothing is stored
    unusable,  // it cannot be created, is not a directory, or the disk is full
};

struct CacheCheck {
    CacheState  state = CacheState::usable;
    std::string problem;  // the system's own words, when the state is not usable
};

// What an eviction found and did. `before` and `after` are sizes in bytes.
struct Eviction {
    std::uintmax_t before  = 0;
    std::uintmax_t after   = 0;
    std::uintmax_t removed = 0;  // files
    std::uintmax_t entries = 0;  // of those, results (ActionCache entries)
    std::uintmax_t current = 0;  // of those results, stored or used by the build in progress
};

// What evictions removed since the counters were last reset.
struct EvictionTotals {
    std::uintmax_t entries = 0;
    std::uintmax_t bytes   = 0;
    std::uintmax_t current = 0;  // results of the build that was in progress: the cache is too small for it
};

class Store {
public:
    explicit Store(fs::path root) : root_(std::move(root)) {}

    const fs::path& root() const {
        return root_;
    }

    // --- CAS ---------------------------------------------------------------------------------

    // Where a blob is when it is stored as it is, and when it is stored compressed. Both may be
    // there; the first is preferred, since a file system that can clone restores it without a copy.
    fs::path casPath(const Digest& digest) const {
        return shard("cas", digest.hash);
    }
    fs::path compressedPath(const Digest& digest) const {
        return shard("cas", digest.hash).concat(".zst");
    }

    // Whether later blobs are stored compressed, when that gains enough. What is already there is
    // read in either form. `automatic` compresses unless the file system of the cache can clone:
    // there, a file restored from a blob stored as it is shares its data, which a compressed blob
    // does not allow.
    void compressBlobs(BlobCompression compression) {
        compression_ = compression;
    }

    bool casHas(const Digest& digest) const {
        std::error_code error;
        return fs::is_regular_file(casPath(digest), error) || fs::is_regular_file(compressedPath(digest), error);
    }

    void casRemove(const Digest& digest) {
        std::error_code error;
        fs::remove(casPath(digest), error);
        fs::remove(compressedPath(digest), error);
        checked_.erase(digest.hash);
    }

    // The content of a blob, nothing if it is absent or cannot be decompressed. It is not compared
    // with its digest.
    std::optional<std::string> casRead(const Digest& digest) const {
        if (auto content = readFile(casPath(digest))) {
            return content;
        }
        const auto compressed = readFile(compressedPath(digest));
        if (!compressed) {
            return std::nullopt;
        }
        return unpack(*compressed, digest.size);
    }

    // Whether the blob is there and whole: it has the size its digest records and, if asked, the
    // content too. Of a compressed blob, the size is the one its frame records, and the frame must
    // fill the file. A blob that fails the check is removed, so that it is fetched or compiled again
    // instead of being served: `damaged` tells the caller that it was one.
    bool casUsable(const Digest& digest, bool checkContent, bool* damaged = nullptr) {
        std::error_code error;
        const auto      size  = fs::file_size(casPath(digest), error);
        bool            whole = false;
        if (!error) {
            whole = std::cmp_equal(size, digest.size);
            if (whole && checkContent) {
                const auto actual = fileDigest(casPath(digest));
                whole             = actual && *actual == digest;
            }
        } else {
            auto compressed = readFile(compressedPath(digest));
            if (!compressed) {
                return false;
            }
            whole = compression::frameContentSize(compressed->data(), compressed->size()) == digest.size;
            if (whole && checkContent) {
                const auto content = unpack(*compressed, digest.size);
                whole              = content && digestOf(*content) == digest;
            }
            // The restoration that follows does not read the file again.
            if (whole) {
                checked_.insert_or_assign(digest.hash, std::move(*compressed));
            }
        }
        if (!whole) {
            casRemove(digest);
            if (damaged != nullptr) {
                *damaged = true;
            }
        }
        return whole;
    }

    Digest casPut(std::string_view content) {
        const Digest digest = digestOf(content);
        casPut(content, digest);
        return digest;
    }

    // Makes every later casPut() write the blob again, even when a file of that name exists
    // (CPPMCACHE_RECACHE): the file may be the damaged copy that made the caller recache.
    void replaceBlobs(bool replace) {
        replaceBlobs_ = replace;
    }

    // Stores a blob whose digest the caller has already computed. A blob already there gets the
    // current time: an eviction in progress then knows that a new entry may be about to use it. One
    // of the wrong size is replaced.
    void casPut(std::string_view content, const Digest& digest) {
        std::error_code error;
        if (!replaceBlobs_) {
            fs::path present;
            if (fs::file_size(casPath(digest), error) == content.size() && !error) {
                present = casPath(digest);
            } else if (const auto compressed = readFile(compressedPath(digest));
                       compressed && std::cmp_equal(compression::frameContentSize(compressed->data(), compressed->size()), content.size())) {
                present = compressedPath(digest);
            }
            if (!present.empty()) {
                fs::last_write_time(present, fs::file_time_type::clock::now(), error);
                if (!error) {
                    return;
                }
            }
        }
        const auto compressed = compresses() ? pack(content) : std::nullopt;
        const bool written    = compressed ? writeAtomic(compressedPath(digest), *compressed) : writeAtomic(casPath(digest), content);
        if (written) {
            refreshOtherForm(content, digest, compressed.has_value());
        }
    }

    // Copies a blob from the CAS to `destination`, replacing the file atomically. Where the file
    // system can, the copy of a blob stored as it is is a clone, which shares its data instead of
    // copying it; a compressed one is decompressed into the file. The copy is checked before it is
    // put in place: a blob that is not whole is removed and refused.
    bool casRestore(const Digest& digest, const fs::path& destination, bool checkContent = false) {
        std::error_code error;
        if (destination.has_parent_path()) {
            fs::create_directories(destination.parent_path(), error);
        }
        // Not longer than the compiler could write, but the temporary name beside it may be.
        const fs::path target    = extendedPath(destination);
        const fs::path temporary = siblingTemporary(destination);
        const bool     plain     = fs::is_regular_file(casPath(digest), error);
        if (plain) {
            if (!cloneFile(casPath(digest), temporary) && !fs::copy_file(casPath(digest), temporary, fs::copy_options::overwrite_existing, error)) {
                fs::remove(temporary, error);
                return false;
            }
        } else {
            auto       checked    = checked_.extract(digest.hash);
            const auto compressed = checked ? std::optional{std::move(checked.mapped())} : readFile(compressedPath(digest));
            if (!compressed) {
                return false;
            }
            ParallelOutput output{temporary};
            const bool     recorded = digest.size >= 0 && compression::frameContentSize(compressed->data(), compressed->size()) == digest.size;
            const auto     written  = !recorded ? -1
                                      : !output.isOpen()
                                          ? -2
                                          : compression::unpackTo(
                                           compressed->data(),
                                           compressed->size(),
                                           static_cast<unsigned long long>(digest.size),
                                           [](void* owner, unsigned long long offset, const char* data, unsigned long long size) noexcept {
                                               return static_cast<const ParallelOutput*>(owner)->write(offset, {data, static_cast<std::size_t>(size)});
                                           },
                                           &output);
            if (!output.close() || written != digest.size) {
                fs::remove(temporary, error);
                if (written == -1) {
                    casRemove(digest);
                }
                return false;
            }
        }
        const auto size  = fs::file_size(temporary, error);
        bool       whole = !error && std::cmp_equal(size, digest.size);
        if (whole && checkContent) {
            const auto actual = fileDigest(temporary);
            whole             = actual && *actual == digest;
        }
        if (!whole) {
            fs::remove(temporary, error);
            casRemove(digest);
            return false;
        }
        // The copy keeps the blob's date: the restored file must look freshly produced.
        fs::last_write_time(temporary, fs::file_time_type::clock::now(), error);
        fs::rename(temporary, target, error);
        if (error) {
            fs::remove(temporary, error);
            return false;
        }
        return true;
    }

    // --- ActionCache and manifests -----------------------------------------------------------

    std::optional<std::string> actionGet(const Digest& action) const {
        return readFile(shard("ac", action.hash));
    }
    void actionPut(const Digest& action, std::string_view result) {
        writeAtomic(shard("ac", action.hash), result);
    }

    // The include search path of a compiler for a set of options, memoised: asking for it costs a run
    // of the compiler.
    std::optional<std::string> searchPathGet(std::string_view key) const {
        return readFile(shard("search", key));
    }
    void searchPathPut(std::string_view key, std::string_view searchPath) {
        writeAtomic(shard("search", key), searchPath);
    }

    std::optional<std::string> manifestGet(std::string_view key) const {
        return readFile(shard("manifest", key));
    }
    void manifestPut(std::string_view key, std::string_view manifest) {
        writeAtomic(shard("manifest", key), manifest);
    }

    // What the key of the last entry stored for an object held, to explain a later miss of it.
    std::optional<std::string> lastGet(std::string_view object) const {
        return readFile(shard("last", object));
    }
    void lastPut(std::string_view object, std::string_view record) {
        writeAtomic(shard("last", object), record);
    }

    // --- File digests ------------------------------------------------------------------------

    // What identifies a version of a file for its memo, and where that memo is.
    struct FileStamp {
        fs::path       absolute;
        std::uintmax_t size    = 0;
        bool           settled = false;  // older than its settle delay
        fs::path       memo;
    };

    std::optional<FileStamp> fileStamp(const fs::path& path) const {
        std::error_code error;
        FileStamp       stamp;
        stamp.absolute        = (path.is_absolute() ? path : fs::absolute(path, error)).lexically_normal();
        const PathState state = pathState(stamp.absolute.string());
        if (state.kind != PathState::Kind::regular) {
            return std::nullopt;
        }
        stamp.size    = state.size;
        stamp.settled = currentFileTime() - state.modified > settleDelay(state.modified).count();
        const std::string key =
            KeyHasher{}.field("11").field(stamp.absolute.generic_string()).field(std::to_string(state.size)).field(std::to_string(state.modified)).finishHex();
        stamp.memo = shard("stat", key);
        return stamp;
    }

    // Whether the digest of a file in its present state is memoised: no later content can then have the
    // same size and date (see fileInfo()).
    bool memoised(const fs::path& path) const {
        const auto      stamp = fileStamp(path);
        std::error_code error;
        return stamp && fs::is_regular_file(stamp->memo, error);
    }

    // What a lookup found about a set of files, under a key that holds the state of each. It is mostly
    // paths, which take a tenth of their size once compressed.
    std::optional<std::string> inputsGet(std::string_view key) const {
        auto found = readFile(shard("inputs", key));
        if (!found || !found->starts_with("\x28\xb5\x2f\xfd")) {
            return found;
        }
        const auto size = compression::frameContentSize(found->data(), found->size());
        return size < 0 || size > largestInputs ? std::nullopt : unpack(*found, size);
    }
    void inputsPut(std::string_view key, std::string_view found) {
        if (std::cmp_less_equal(found.size(), largestInputs)) {
            writeAtomic(shard("inputs", key), pack(found).value_or(std::string{found}));
        }
    }

    // Digest of a file's content, memoised by (path, size, modification time).
    //
    // A memo is only written for content read between two identical stamps of a file that was older
    // than its settle delay before the read began: no rewrite of that file can keep its size and
    // modification time any more. A memo is therefore valid as soon as it exists.
    std::optional<FileInfo> fileInfo(const fs::path& path) {
        if (!holding_) {
            return readInfo(path);
        }
        const auto [held, fresh] = held_.try_emplace(path.string());
        if (fresh) {
            held->second = readInfo(path);
        }
        return held->second;
    }

    // While the object this returns lives, fileInfo() asks about a file once and gives the same answer from
    // then on: for a series of questions about files that are meant to be in one state.
    class Holding {
    public:
        explicit Holding(Store& store) : store_(store) {
            store_.holding_ = true;
        }
        Holding(const Holding&)            = delete;
        Holding& operator=(const Holding&) = delete;
        ~Holding() {
            store_.holding_ = false;
            store_.held_.clear();
        }

    private:
        Store& store_;
    };
    Holding holdInfos() {
        return Holding{*this};
    }

    // See fileInfo().
    std::optional<FileInfo> readInfo(const fs::path& path) {
        const auto before = fileStamp(path);
        if (!before) {
            return std::nullopt;
        }
        if (auto cached = readMemo(before->memo)) {
            return cached;
        }

        const auto content = readFile(before->absolute);
        if (!content) {
            return std::nullopt;
        }
        const FileInfo info = infoOf(*content);
        rememberFile(*before, *content, info);
        return info;
    }

    // Memoises the digest of content read from a file, given the file's stamp taken before reading
    // it. Nothing is memoised if the file had not settled then, or has changed since. Used for the
    // BMIs a compilation produces, which cppmcache reads anyway to store them: their importers then
    // find the digest instead of hashing them again.
    void rememberFile(const FileStamp& before, std::string_view content, const FileInfo& info) {
        const auto after = fileStamp(before.absolute);
        if (before.settled && after && after->memo == before.memo && content.size() == after->size) {
            writeMemo(after->memo, info);
        }
    }

    // --- Counters and log --------------------------------------------------------------------

    // A counter is the size of a file that each event appends one byte to: incrementing requires
    // no lock, as long as the append is atomic.
    void count(std::string_view counter) {
        std::error_code error;
        fs::create_directories(root_ / "stats", error);
        appendText(root_ / "stats" / counter, ".");
    }

    // Counts one compilation with `outcome` (passthrough, uncacheable) for `reason`.
    void countReason(std::string_view outcome, const Reason& reason) {
        const fs::path  directory = root_ / "stats" / std::format("{}.reasons", outcome);
        std::error_code error;
        fs::create_directories(directory, error);
        appendText(directory / encodeName(reason.category), ".");
    }

    // The reasons counted for `outcome`, the most frequent first.
    std::vector<std::pair<std::string, std::uintmax_t>> reasons(std::string_view outcome) const {
        std::vector<std::pair<std::string, std::uintmax_t>> counts;
        std::error_code                                     error;
        for (fs::directory_iterator item{root_ / "stats" / std::format("{}.reasons", outcome), error}; !error && item != fs::directory_iterator{};
             item.increment(error)) {
            std::error_code sizeError;
            const auto      size = item->file_size(sizeError);
            if (!sizeError && size > 0) {
                counts.emplace_back(decodeName(item->path().filename().string()), size);
            }
        }
        std::ranges::sort(counts, [](const auto& left, const auto& right) {
            return left.second != right.second ? left.second > right.second : left.first < right.first;
        });
        return counts;
    }

    std::uintmax_t counter(std::string_view name) const {
        const auto size = [&](std::string_view file) -> std::uintmax_t {
            std::error_code error;
            const auto      bytes = fs::file_size(root_ / "stats" / file, error);
            return error ? 0 : bytes;
        };
        // Before version 0.3, `passthrough` was counted as `bypass`: a cache kept across the
        // upgrade still counts those.
        return size(name) + (name == "passthrough" ? size("bypass") : 0);
    }

    // Resets the counters, and records when: the statistics say since when they count.
    void zeroCounters() {
        std::error_code error;
        fs::remove_all(root_ / "stats", error);
        fs::create_directories(root_ / "stats", error);
        const auto now = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
        writeFileAtomic(root_ / "stats" / "zeroed", std::to_string(now.time_since_epoch().count()));
    }

    // When the counters were last reset, in seconds since 1970. Nothing if they never were, as in a
    // cache that an older version filled.
    std::optional<std::int64_t> countersZeroed() const {
        const auto   text    = readFile(root_ / "stats" / "zeroed");
        std::int64_t seconds = 0;
        if (!text || std::from_chars(text->data(), text->data() + text->size(), seconds).ec != std::errc{} || seconds <= 0) {
            return std::nullopt;
        }
        return seconds;
    }

    void clear() {
        std::error_code error;
        for (const char* directory : {"cas", "ac", "manifest", "stat", "inputs", "search", "last", "tmp"}) {
            fs::remove_all(root_ / directory, error);
        }
        // The lock file stays: removing a file that a process has locked would let another one
        // lock a new file of the same name, and evict at the same time.
        fs::remove(root_ / "size" / "added", error);
        fs::remove(root_ / "size" / "measured", error);
    }

    // Total size and number of files of the cache, counters and temporary files left out.
    std::pair<std::uintmax_t, std::uintmax_t> usage() const {
        std::uintmax_t bytes = 0;
        std::uintmax_t files = 0;
        for (const char* kind : {"cas", "ac", "manifest", "stat", "inputs", "search", "last"}) {
            std::error_code error;
            for (fs::recursive_directory_iterator it{root_ / kind, error}, end; !error && it != end; it.increment(error)) {
                std::error_code itemError;
                if (it->is_regular_file(itemError) && !it->path().filename().string().contains(".tmp.")) {
                    bytes += it->file_size(itemError);
                    ++files;
                }
            }
        }
        return {bytes, files};
    }

    // --- Eviction ----------------------------------------------------------------------------

    // Records that an entry was used, for the eviction of the least recently used ones: its file
    // gets the current time.
    void actionUsed(const Digest& action) {
        std::error_code error;
        fs::last_write_time(shard("ac", action.hash), fs::file_time_type::clock::now(), error);
    }
    void manifestUsed(std::string_view key) {
        std::error_code error;
        fs::last_write_time(shard("manifest", key), fs::file_time_type::clock::now(), error);
    }

    // Counts what this process stored, and evicts if the cache may now exceed `limit`. The size is
    // measured by walking the cache, which only happens when the size last measured plus what was
    // stored since passes the limit, or when it was never measured. That is checked even when this
    // process stored nothing, so that a limit lowered since applies on hits too.
    //
    // What is stored without a limit is counted all the same, so that a limit set later starts from
    // the right size.
    std::optional<Eviction> enforceLimit(std::uintmax_t limit) {
        std::error_code error;
        flushWritten();
        if (limit == 0) {
            return std::nullopt;
        }
        auto added = fs::file_size(root_ / "size" / "added", error);
        if (error) {
            added = 0;
        }
        const auto     measured = readFile(root_ / "size" / "measured");
        std::uintmax_t size     = 0;
        if (measured && std::from_chars(measured->data(), measured->data() + measured->size(), size).ec == std::errc{} && size + added * 1024 <= limit) {
            return std::nullopt;
        }
        return cleanup(limit, buildStart());
    }

    // Evicts entries until the cache holds at most nine tenths of `limit`, if it holds more than
    // `limit`: the least recently used ones, and, of those stored or used since `current`, the most
    // recent ones first (see evictLocked). Nothing if another process is already doing it.
    std::optional<Eviction> cleanup(std::uintmax_t limit, std::optional<std::filesystem::file_time_type> current = std::nullopt) {
        // A lock of the system, which it releases when the process ends: one that was killed
        // during an eviction leaves no lock behind.
        std::error_code error;
        fs::create_directories(root_ / "size", error);
        const auto lock = FileLock::tryAcquire(root_ / "size" / "lock");
        if (!lock) {
            return std::nullopt;
        }
        const auto result = evictLocked(limit, current);
        if (result.removed > 0) {
            fs::create_directories(root_ / "stats", error);
            appendText(root_ / "stats" / "evictions", std::format("{} {} {}\n", result.entries, result.before - result.after, result.current));
        }
        return result;
    }

    // Marks the start of a build, as `--cleanup` does before one: what is stored or used from now on
    // is that build's.
    void markBuild() {
        std::error_code error;
        fs::create_directories(root_ / "size", error);
        writeFileAtomic(root_ / "size" / "mark", "");
    }

    // Since when entries count as those of the build in progress: the last mark, while a build could
    // still be running since then, and otherwise the last hour.
    std::filesystem::file_time_type buildStart() const {
        const auto      now = fs::file_time_type::clock::now();
        std::error_code error;
        const auto      mark = fs::last_write_time(root_ / "size" / "mark", error);
        if (!error && mark <= now && now - mark < longestBuild) {
            return mark;
        }
        return now - unmarkedBuild;
    }

    EvictionTotals evictions() const {
        EvictionTotals totals;
        const auto     text = readFile(root_ / "stats" / "evictions");
        if (!text) {
            return totals;
        }
        for (const auto line : std::views::split(std::string_view{*text}, '\n')) {
            std::array<std::uintmax_t, 3> values{};
            const char*                   at    = line.data();
            const char*                   end   = line.data() + line.size();
            bool                          whole = true;
            for (auto& value : values) {
                const auto result = std::from_chars(at, end, value);
                whole             = whole && result.ec == std::errc{};
                at                = result.ptr == end ? end : result.ptr + 1;
            }
            if (whole) {
                totals.entries += values[0];
                totals.bytes   += values[1];
                totals.current += values[2];
            }
        }
        return totals;
    }

    // A free name for a file that lives for one call: where the compiler's output is captured, a
    // dependency report, an empty source. It is in the cache directory, or in the system's
    // temporary one when the cache directory is read-only (see check()).
    fs::path temporaryFile(std::string_view suffix) const {
        if (!captureDirectory_.empty()) {
            return captureDirectory_ / ("cppmcache-" + uniqueName() + std::string{suffix});
        }
        std::error_code error;
        fs::create_directories(root_ / "tmp", error);
        return root_ / "tmp" / (uniqueName() + std::string{suffix});
    }

    // Finds out, once per call, whether the cache directory can hold the files a compilation needs.
    // Where it holds none but exists, hits are still served and the files of the call go to the
    // system's temporary directory. Where even that fails, or the cache directory cannot exist or
    // is full, the state is `unusable` and the caller runs the compiler without the cache.
    CacheCheck check() {
        constexpr std::uintmax_t minimumFree = std::uintmax_t{1} << 20;
        std::error_code          error;
        fs::create_directories(root_ / "tmp", error);
        std::string readOnlyProblem;
        if (error) {
            // A cache that exists and cannot get its disposable `tmp` directory, as one archived
            // without it and mounted read-only, still serves its hits.
            // Only a refusal of the permissions makes the cache read-only: a full disk or one out of
            // inodes is not, and gets the compiler alone.
            std::error_code rootError;
            const bool      refused = error == std::errc::permission_denied || error == std::errc::read_only_file_system
                                 || error == std::errc::operation_not_permitted;
            if (!refused || !fs::is_directory(root_, rootError)) {
                return {CacheState::unusable, error.message()};
            }
            readOnlyProblem = error.message();
        } else {
            if (!fs::is_directory(root_ / "tmp", error)) {
                return {CacheState::unusable, std::make_error_code(std::errc::not_a_directory).message()};
            }
            if (const auto space = freeSpace(root_ / "tmp"); space && *space < minimumFree) {
                return {CacheState::unusable, std::make_error_code(std::errc::no_space_on_device).message()};
            }
            if (probeDirectory(root_ / "tmp")) {
                return {};
            }
            // Only a refusal of the permissions makes it read-only; a disk out of inodes or a quota
            // that is reached is not.
            if (!lastProbeRefused_) {
                return {CacheState::unusable, lastProbeError_};
            }
            readOnlyProblem = lastProbeError_;
        }
        const fs::path system = fs::temp_directory_path(error);
        if (!error && probeDirectory(system)) {
            captureDirectory_ = system;
            readOnly_         = true;
            return {CacheState::readOnly, readOnlyProblem};
        }
        return {CacheState::unusable, std::format("{}; the temporary directory: {}", readOnlyProblem, lastProbeError_)};
    }

    // True after check() found the directory read-only: nothing is worth storing.
    bool readOnly() const {
        return readOnly_;
    }

    // Whether the disk that holds this call's captured output is so full that the output may be
    // incomplete. The compilation is then run again without the cache, instead of keeping the
    // diagnostics that were lost, or storing them.
    bool captureSpaceLow() const {
        const auto space = freeSpace(captureDirectory_.empty() ? root_ / "tmp" : captureDirectory_);
        return space && *space < (std::uintmax_t{1} << 20);
    }

private:
    // Asked of the file system once, by cloning a file of the cache, and only when a blob is
    // about to be written.
    bool compresses() {
        if (compression_ != BlobCompression::automatic) {
            return compression_ == BlobCompression::zstd;
        }
        if (!canClone_) {
            std::error_code error;
            fs::create_directories(root_ / "cas", error);
            const fs::path source = siblingTemporary(root_ / "cas" / "probe");
            const fs::path clone  = siblingTemporary(root_ / "cas" / "probe");
            writeAtomic(source, "probe of a file system that clones");
            canClone_ = cloneFile(source, clone);
            fs::remove(source, error);
            fs::remove(clone, error);
        }
        return !*canClone_;
    }

    // Whether a file can be created in `directory`.
    bool probeDirectory(const fs::path& directory) {
        const fs::path probe = directory / (uniqueName() + ".probe");
        errno                = 0;
        {
            std::ofstream output{probe, std::ios::binary};
            if (!output) {
                const int code    = errno != 0 ? errno : EACCES;
                lastProbeError_   = std::generic_category().message(code);
                lastProbeRefused_ = code == EACCES || code == EROFS || code == EPERM;
                return false;
            }
        }
        std::error_code error;
        fs::remove(probe, error);
        return true;
    }

    // Record: 64 hexadecimal digits, a space, the time-macro flag, a space, the digest's size, a
    // space, then the computed-probe, paste-join, binary and assembler flags and a `1` that dates the
    // record from when `#embed` names were kept; then one line per probed header name, prefixed with
    // "n ", one per name tested in quotes, prefixed with "q ", one per paste piece, prefixed with "p ",
    // one per `#embed` name, prefixed with "e ", and one per other name of the operator, prefixed
    // with "a ".
    void writeMemo(const fs::path& memo, const FileInfo& info) {
        std::string record = std::format("{} {} {} {}{}{}{}1",
                                         info.digest.hash,
                                         info.timeMacros ? '1' : '0',
                                         info.digest.size,
                                         info.computedProbe ? '1' : '0',
                                         info.pasteJoin ? '1' : '0',
                                         info.binary ? '1' : '0',
                                         info.assemblerReads ? '1' : '0');
        for (const auto& name : info.probedHeaders) {
            record += "\nn " + name;
        }
        for (const auto& name : info.quotedProbes) {
            record += "\nq " + name;
        }
        for (const auto& name : info.pastePieces) {
            record += "\np " + name;
        }
        for (const auto& name : info.embeds) {
            record += "\ne " + name;
        }
        if (info.untrackedEmbed) {
            record += "\nt";
        }
        if (info.trigraphs) {
            record += "\ng";
        }
        for (const auto& name : info.aliases) {
            record += "\na " + name;
        }
        writeAtomic(memo, record);
    }

    static std::optional<FileInfo> readMemo(const fs::path& memo) {
        const auto cached = readFile(memo);
        if (!cached || cached->size() <= 67 || (*cached)[64] != ' ' || (*cached)[66] != ' ') {
            return std::nullopt;
        }
        const std::string_view record     = *cached;
        const std::size_t      firstEnd   = std::min(record.find('\n'), record.size());
        const std::string_view first      = record.substr(0, firstEnd);
        std::int64_t           digestSize = 0;
        const std::string_view digits     = first.substr(67);
        const auto [sizeEnd, sizeError]   = std::from_chars(digits.data(), digits.data() + digits.size(), digestSize);
        const std::string_view rest       = digits.substr(static_cast<std::size_t>(sizeEnd - digits.data()));
        if (sizeError != std::errc{} || rest.size() != 6 || rest[0] != ' ' || !std::ranges::all_of(rest.substr(1), [](char flag) {
                return flag == '0' || flag == '1';
            })) {
            return std::nullopt;
        }
        FileInfo info;
        info.digest         = Digest{cached->substr(0, 64), digestSize};
        info.timeMacros     = record[65] == '1';
        info.computedProbe  = rest[1] == '1';
        info.pasteJoin      = rest[2] == '1';
        info.binary         = rest[3] == '1';
        info.assemblerReads = rest[4] == '1';
        if (firstEnd < record.size()) {
            for (const auto line : std::views::split(record.substr(firstEnd + 1), '\n')) {
                const std::string_view text{line.begin(), line.end()};
                if (text.starts_with("n ")) {
                    info.probedHeaders.emplace_back(text.substr(2));
                } else if (text.starts_with("q ")) {
                    info.quotedProbes.emplace_back(text.substr(2));
                } else if (text.starts_with("p ")) {
                    info.pastePieces.emplace_back(text.substr(2));
                } else if (text.starts_with("e ")) {
                    info.embeds.emplace_back(text.substr(2));
                } else if (text == "g") {
                    info.trigraphs = true;
                } else if (text == "t") {
                    info.untrackedEmbed = true;
                } else if (text.starts_with("a ")) {
                    info.aliases.emplace_back(text.substr(2));
                }
            }
        }
        return info;
    }

    // A reason as a file name that every file system accepts and tells apart: lower-case letters,
    // digits, `-` and `_` are kept, every other byte is written `%XX`. Capitals are escaped too, so
    // that `/Zi` and `/ZI` stay two files where names are not case-sensitive. Tabs and line breaks,
    // which would break the lines of --print-stats, become spaces.
    static std::string encodeName(std::string_view text) {
        std::string name;
        for (const char c : text) {
            const auto byte = static_cast<unsigned char>(c);
            if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_') {
                name.push_back(c);
            } else if (c == '\t' || c == '\n' || c == '\r') {
                name += "%20";
            } else {
                name += std::format("%{:02X}", byte);
            }
        }
        return name.empty() ? std::string{"%20"} : name;
    }

    static std::string decodeName(std::string_view name) {
        std::string text;
        for (std::size_t i = 0; i < name.size(); ++i) {
            unsigned value = 0;
            if (name[i] == '%' && i + 2 < name.size() && std::from_chars(name.data() + i + 1, name.data() + i + 3, value, 16).ec == std::errc{}) {
                text.push_back(static_cast<char>(value));
                i += 2;
            } else {
                text.push_back(name[i]);
            }
        }
        return text;
    }

    fs::path shard(std::string_view kind, std::string_view hash) const {
        return root_ / kind / hash.substr(0, 2) / hash;
    }

    static std::string uniqueName() {
        static std::atomic<unsigned> sequence{0};
        std::random_device           device;
        const auto                   ticks = std::chrono::steady_clock::now().time_since_epoch().count();
        return std::format("{:08x}{:016x}{:04x}", device(), static_cast<std::uint64_t>(ticks), sequence++);
    }

    static fs::path siblingTemporary(const fs::path& destination) {
        return siblingPath(destination, ".tmp." + uniqueName());
    }

    // Writes a file of the store, and counts what it adds to the size of the cache. The count is
    // kept in the process until it reaches 64 KiB: a process killed before enforceLimit() leaves
    // less than that uncounted.
    bool writeAtomic(const fs::path& destination, std::string_view content) {
        if (!writeFileAtomic(destination, content)) {
            return false;
        }
        written_ += content.size();
        if (written_ >= std::uintmax_t{64} * 1024) {
            flushWritten();
        }
        return true;
    }

    // Once a blob is written, a copy of it in the other form stays, unless it is damaged or is to
    // be replaced: it is then written again. Removing it would let two processes whose settings
    // differ remove each other's copy, and leave none.
    void refreshOtherForm(std::string_view content, const Digest& digest, bool wroteCompressed) {
        const fs::path  other = wroteCompressed ? casPath(digest) : compressedPath(digest);
        std::error_code error;
        if (!fs::is_regular_file(other, error)) {
            return;
        }
        if (wroteCompressed) {
            if (replaceBlobs_ || fs::file_size(other, error) != content.size()) {
                writeAtomic(other, content);
            }
            return;
        }
        const auto present = readFile(other);
        if (!replaceBlobs_ && present && std::cmp_equal(compression::frameContentSize(present->data(), present->size()), content.size())) {
            return;
        }
        if (const auto packed = pack(content)) {
            writeAtomic(other, *packed);
        } else {
            // Content that does not shrink is never written compressed.
            fs::remove(other, error);
        }
    }

    // Adds what this process stored to `size/added`, one byte per KiB begun.
    void flushWritten() {
        if (written_ == 0) {
            return;
        }
        std::error_code error;
        fs::create_directories(root_ / "size", error);
        appendText(root_ / "size" / "added", std::string((written_ + 1023) / 1024, '.'));
        written_ = 0;
    }

    static bool writeFileAtomic(const fs::path& destination, std::string_view content) {
        std::error_code error;
        fs::create_directories(destination.parent_path(), error);
        const fs::path temporary = siblingTemporary(destination);
        {
            std::ofstream output{temporary, std::ios::binary | std::ios::trunc};
            output.write(content.data(), static_cast<std::streamsize>(content.size()));
            if (!output) {
                output.close();
                fs::remove(temporary, error);
                return false;
            }
        }
        fs::rename(temporary, destination, error);
        if (error) {
            fs::remove(temporary, error);
            return false;
        }
        return true;
    }

    // A memo of inputs beyond this size is not kept, nor read.
    static constexpr long long largestInputs = 16LL << 20;

    // Below this size, a blob is not worth a frame.
    static constexpr std::size_t smallestCompressed = 512;

    // `content` compressed at the fastest level, or nothing if that gains less than a tenth.
    static std::optional<std::string> pack(std::string_view content) {
        if (content.size() < smallestCompressed) {
            return std::nullopt;
        }
        std::string compressed(static_cast<std::size_t>(compression::packBound(content.size())), '\0');
        const auto  size = compression::pack(content.data(), content.size(), compressed.data(), compressed.size(), 1);
        if (size < 0 || static_cast<std::size_t>(size) >= content.size() / 10 * 9) {
            return std::nullopt;
        }
        compressed.resize(static_cast<std::size_t>(size));
        return compressed;
    }

    // The content of a compressed blob of `size` bytes; nothing if the frame is damaged, which its
    // checksum tells, or holds another size.
    static std::optional<std::string> unpack(std::string_view compressed, std::int64_t size) {
        if (size < 0 || compression::frameContentSize(compressed.data(), compressed.size()) != size) {
            return std::nullopt;
        }
        // The size is known and was checked: one pass into a buffer of that size, which costs a
        // large BMI a third of what growing one does.
        std::string content;
        bool        whole = false;
        content.resize_and_overwrite(static_cast<std::size_t>(size), [&](char* output, std::size_t capacity) {
            const auto written = compression::unpack(compressed.data(), compressed.size(), output, capacity);
            whole              = std::cmp_equal(written, capacity);
            return whole ? capacity : 0;
        });
        if (!whole) {
            return std::nullopt;
        }
        return content;
    }

    // A blob known by its hash alone, as an Action is by the name of its entry.
    std::optional<std::string> readBlob(std::string_view hash) const {
        const fs::path path = shard("cas", hash);
        if (auto content = readFile(path)) {
            return content;
        }
        const auto compressed = readFile(fs::path{path}.concat(".zst"));
        if (!compressed) {
            return std::nullopt;
        }
        // An Action is a few hundred bytes.
        const auto size = compression::frameContentSize(compressed->data(), compressed->size());
        return size < 0 || size > (1 << 20) ? std::nullopt : unpack(*compressed, size);
    }

    // What an ActionCache entry keeps alive in the CAS, each blob once: its Action message, whose
    // digest is its key, the Command that message names, and its outputs.
    std::vector<std::string> referencedBlobs(const fs::path& entry, std::string_view actionHash) const {
        std::vector<std::string> blobs{std::string{actionHash}};
        if (const auto action = readBlob(actionHash)) {
            ProtoReader reader{*action};
            while (const auto field = reader.next()) {
                if (field->number == 1 && field->wire == 2) {
                    if (const auto command = decodeDigest(field->data)) {
                        blobs.push_back(command->hash);
                    }
                }
            }
        }
        if (const auto bytes = readFile(entry)) {
            if (const auto result = ActionResult::decode(*bytes)) {
                for (const auto& file : result->outputFiles) {
                    blobs.push_back(file.digest.hash);
                }
            }
        }
        // One blob can be two outputs, such as a BMI recorded under the module's name and as the
        // BMI the command names: it is counted once.
        std::ranges::sort(blobs);
        const auto duplicates = std::ranges::unique(blobs);
        blobs.erase(duplicates.begin(), duplicates.end());
        return blobs;
    }

    Eviction evictLocked(std::uintmax_t limit, std::optional<fs::file_time_type> current) {
        using Clock     = fs::file_time_type::clock;
        const auto now  = Clock::now();
        const auto aged = [&](fs::file_time_type time, std::chrono::seconds age) {
            return now - time > age;
        };
        std::error_code error;
        // What is stored after this point is counted again from zero. The former measure goes first:
        // an eviction killed before it writes the new one leaves none, and the next call measures.
        fs::remove(root_ / "size" / "measured", error);
        fs::remove(root_ / "size" / "added", error);

        // Temporary files that a process left behind when it was killed.
        for (fs::directory_iterator item{root_ / "tmp", error}; !error && item != fs::directory_iterator{}; item.increment(error)) {
            std::error_code itemError;
            if (aged(item->last_write_time(itemError), temporaryLifetime) && !itemError) {
                fs::remove(item->path(), itemError);
            }
        }

        struct Item {
            fs::path           path;
            std::uintmax_t     size = 0;
            fs::file_time_type time;
            bool               action   = false;
            bool               shortcut = false;
        };
        std::vector<Item> roots;
        // A blob may be there in both its forms.
        std::unordered_multimap<std::string, Item> blobs;
        Eviction                                   result;
        const auto                                 walk = [&](std::string_view kind, const auto& visit) {
            std::error_code walkError;
            for (fs::recursive_directory_iterator it{root_ / kind, walkError}, end; !walkError && it != end; it.increment(walkError)) {
                std::error_code itemError;
                if (!it->is_regular_file(itemError)) {
                    continue;
                }
                Item item{it->path(), it->file_size(itemError), it->last_write_time(itemError)};
                if (itemError) {
                    continue;
                }
                // The temporary sibling of a file being written, or one left behind.
                if (item.path.filename().string().contains(".tmp.")) {
                    if (aged(item.time, temporaryLifetime)) {
                        fs::remove(item.path, itemError);
                    }
                    continue;
                }
                result.before += item.size;
                visit(std::move(item));
            }
        };
        walk("cas", [&](Item item) {
            std::string name = item.path.filename().string();
            if (name.ends_with(".zst")) {
                name.resize(name.size() - 4);
            }
            blobs.emplace(std::move(name), std::move(item));
        });
        for (const char* kind : {"ac", "manifest", "stat", "inputs", "search", "last"}) {
            walk(kind, [&](Item item) {
                item.action   = std::string_view{kind} == "ac";
                item.shortcut = std::string_view{kind} == "inputs";
                roots.push_back(std::move(item));
            });
        }
        result.after = result.before;
        if (limit == 0 || result.before <= limit) {
            writeFileAtomic(root_ / "size" / "measured", std::to_string(result.after));
            return result;
        }

        // Entries are kept, with the blobs they need, until they fill nine tenths of the limit: the
        // next eviction is then not due after the next compilation. An entry that does not fit in
        // the room left is evicted, and later ones that do are still kept, so that one large entry
        // does not flush the cache. The blobs no entry that is kept refers to go too.
        //
        // The entries of the build in progress come first, those stored or used first ahead of the
        // later ones: a build asks for its units in about the same order each time, so evicting the
        // oldest of them would evict each entry just before it is asked for, and a cache a little
        // too small would give no hit at all. Older entries follow, those used last first.
        const auto ofCurrentBuild = [&](const Item& item) {
            return current && item.time >= *current;
        };
        // What only spares a hit some work gets the room that is left.
        std::ranges::sort(roots, [&](const Item& left, const Item& right) {
            if (left.shortcut != right.shortcut) {
                return right.shortcut;
            }
            const bool leftCurrent = ofCurrentBuild(left);
            if (leftCurrent != ofCurrentBuild(right)) {
                return leftCurrent;
            }
            return leftCurrent ? left.time < right.time : left.time > right.time;
        });
        const std::uintmax_t            target = limit / 10 * 9;
        std::unordered_set<std::string> kept;
        std::uintmax_t                  size = 0;
        for (const auto& root : roots) {
            if (size + root.size <= target) {
                const auto     references = root.action ? referencedBlobs(root.path, root.path.filename().string()) : std::vector<std::string>{};
                std::uintmax_t cost       = root.size;
                for (const auto& hash : references) {
                    if (!kept.contains(hash)) {
                        for (auto [blob, last] = blobs.equal_range(hash); blob != last; ++blob) {
                            cost += blob->second.size;
                        }
                    }
                }
                if (size + cost <= target) {
                    size += cost;
                    kept.insert(references.begin(), references.end());
                    continue;
                }
            }
            std::error_code removeError;
            if (fs::remove(root.path, removeError)) {
                result.after -= root.size;
                ++result.removed;
                if (root.action) {
                    ++result.entries;
                    result.current += ofCurrentBuild(root) ? 1 : 0;
                }
            }
        }
        // A compilation running meanwhile may be storing a blob, or using one again, for an entry it
        // has not written yet: such a blob has been written or touched since the eviction began, and
        // is left alone. One that a compilation stored just before is not, and that entry will miss.
        for (const auto& [hash, blob] : blobs) {
            std::error_code timeError;
            if (kept.contains(hash) || fs::last_write_time(blob.path, timeError) >= now || timeError) {
                continue;
            }
            std::error_code removeError;
            if (fs::remove(blob.path, removeError)) {
                result.after -= blob.size;
                ++result.removed;
            }
        }
        writeFileAtomic(root_ / "size" / "measured", std::to_string(result.after));
        return result;
    }

    // How long a temporary file is kept.
    static constexpr std::chrono::seconds temporaryLifetime{24 * 3600};

    // How long a mark is believed: a job of a self-hosted runner can last many hours, while a mark
    // left by a `--cleanup` run by hand must not make everything since it the current build.
    static constexpr std::chrono::seconds longestBuild{24 * 3600};

    // What counts as the current build where none was marked.
    static constexpr std::chrono::seconds unmarkedBuild{3600};

    fs::path        root_;
    bool            replaceBlobs_ = false;
    BlobCompression compression_  = BlobCompression::none;
    bool            holding_      = false;
    // What fileInfo() answered since holdInfos().
    std::unordered_map<std::string, std::optional<FileInfo>> held_;
    std::optional<bool>                                      canClone_;
    // The compressed blobs that casUsable() read, until casRestore() takes them.
    std::unordered_map<std::string, std::string> checked_;
    bool                                         readOnly_ = false;
    fs::path                                     captureDirectory_;          // set by check() when the cache directory holds no file
    std::string                                  lastProbeError_;
    bool                                         lastProbeRefused_ = false;  // the last probe failed for want of permission
    std::uintmax_t                               written_          = 0;      // bytes this process added to the cache, not counted in `size/added` yet
};

}  // namespace cppmcache
