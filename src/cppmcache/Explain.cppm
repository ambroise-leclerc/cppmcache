// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ambroise Leclerc
/**
 * @file Explain.cppm
 * @brief What is recorded of the key of an object, to say why a later compilation of it missed.
 *
 * The record holds no value of an option or of an environment variable, which can be a secret: only
 * digests of them.
 */
export module cppmcache.explain;

import std;
import cppmcache.hash;
import cppmcache.proto;

export namespace cppmcache {

// A name and the digest of its value.
using NamedDigest = std::pair<std::string, std::string>;

struct KeyRecord {
    std::string              compiler;  // identity of the compiler
    std::string              format;    // version of the format of the keys
    std::vector<NamedDigest> platform;  // what else the key holds, environment variables included
    std::vector<NamedDigest> options;   // in the order of the command
    std::string              source;    // digest of the source
    std::string              manifestKey;
    std::string              entry;     // digest of the manifest entry that was stored
    std::string              shape;     // what the command says apart from its paths, not recorded
};

std::string shortDigest(std::string_view value) {
    return digestOf(value).hash.substr(0, 16);
}

// The options of a command as name and value. A macro is named with its option, `-DNAME`; an option
// written `name=value` or followed by its value has the name alone. Arguments that are not options,
// such as the source, are left out: they have their own place.
std::vector<std::pair<std::string, std::string>> splitOptions(std::span<const std::string> arguments, bool msvc);

// The options of a command as name and value, the value as a digest. A macro is named with its
// option, `-DNAME`; an option written `name=value` or followed by its value has the name alone.
// Arguments that are not options, such as the source, are left out: they have their own place.
std::vector<NamedDigest> namedOptions(std::span<const std::string> arguments, bool msvc) {
    std::vector<NamedDigest> options;
    for (auto& [name, value] : splitOptions(arguments, msvc)) {
        options.emplace_back(std::move(name), shortDigest(value));
    }
    return options;
}

// The options whose value names a file or a directory, which differs from one directory to another
// even when it is written relative to the working directory.
bool namesAPath(std::string_view name) {
    static constexpr std::array<std::string_view, 20> options{
        "-I", "-isystem", "-iquote",     "-idirafter", "-include",   "-imacros",    "-isysroot",   "--sysroot",       "-iframework", "-F",
        "-B", "/I",       "/external:I", "/FI",        "/reference", "/headerUnit", "--embed-dir", "-fmodule-mapper", "-fdeps-file", "-fdeps-target"};
    // A prefix map is written `-ffile-prefix-map=<directory>=<name>`.
    return std::ranges::contains(options, name) || name.ends_with("-prefix-map");
}

// Whether a value, such as that of a macro, holds an absolute path: `SRC="/home/a/src"`. A slash
// alone does not make one, as in `RATIO=1/2`.
bool holdsAbsolutePath(std::string_view value) {
    if (const auto equals = value.find('='); equals != std::string_view::npos) {
        value.remove_prefix(equals + 1);
    }
    while (!value.empty() && (value.front() == '"' || value.front() == '\'' || value.front() == '\\')) {
        value.remove_prefix(1);
    }
    return value.starts_with('/') || (value.size() > 2 && value[1] == ':' && (value[2] == '/' || value[2] == '\\'));
}

// What a command says apart from where its files are: its options in order, with their values,
// except the paths.
std::string commandShape(std::span<const std::string> arguments, bool msvc) {
    std::string shape;
    for (const auto& [name, value] : splitOptions(arguments, msvc)) {
        // `-B/usr/lib` keeps the path in its name.
        // `/external:I` is a name, `-B/usr/lib` a name and a path.
        const std::string bare = namesAPath(name) || !name.starts_with("-B") ? name : std::string{"-B"};
        shape                 += bare;
        shape.push_back('\0');
        shape += namesAPath(bare) || holdsAbsolutePath(value) ? std::string{"/"} : value;
        shape.push_back('\0');
    }
    return shortDigest(shape);
}

std::vector<std::pair<std::string, std::string>> splitOptions(std::span<const std::string> arguments, bool msvc) {
    static const std::set<std::string_view> separateValue{"-I",
                                                          "-D",
                                                          "-U",
                                                          "-include",
                                                          "-isystem",
                                                          "-iquote",
                                                          "-idirafter",
                                                          "-imacros",
                                                          "-isysroot",
                                                          "-x",
                                                          "--param",
                                                          "-B",
                                                          "-L",
                                                          "-l",
                                                          "-target",
                                                          "-arch",
                                                          "-isystem-after",
                                                          "-iframework",
                                                          "-F",
                                                          "--sysroot",
                                                          "-gcc-toolchain",
                                                          "-mllvm",
                                                          "-Xclang",
                                                          "-Xassembler",
                                                          "-Xlinker",
                                                          "--define-macro",
                                                          "/I",
                                                          "/D",
                                                          "/U",
                                                          "/FI",
                                                          "/external:I",
                                                          "/reference",
                                                          "/headerUnit",
                                                          "/Tp",
                                                          "/Tc"};
    // Options whose value is commonly joined to them, and is a path or a name that may vary.
    static constexpr std::array<std::string_view, 6> joined{"-isystem", "-iquote", "-idirafter", "-I", "/external:I", "/I"};
    std::vector<std::pair<std::string, std::string>> options;
    for (std::size_t i = 0; i < arguments.size(); ++i) {
        std::string_view argument = arguments[i];
        if (argument.empty() || !(argument.front() == '-' || (msvc && argument.front() == '/'))) {
            continue;
        }
        std::string name{argument};
        std::string value;
        const bool  separate = separateValue.contains(argument) && i + 1 < arguments.size();
        if (separate) {
            value = arguments[++i];
        }
        const bool macro = name.starts_with("-D") || name.starts_with("/D") || name.starts_with("-U") || name.starts_with("/U")
                           || name.starts_with("--define-macro");
        if (macro) {
            // `-DNAME=VALUE` or `-D NAME=VALUE`: the name of the macro, never its value.
            const std::size_t prefix     = name.starts_with("--define-macro") ? std::string_view{"--define-macro"}.size() : 2;
            const std::string definition = separate ? value : name.substr(std::min(name.size(), prefix + (name.starts_with("--") ? 1 : 0)));
            value                        = definition;
            name                         = name.substr(0, 2) == "--" ? std::string{"-D"} : name.substr(0, 2);
            name                        += definition.substr(0, definition.find_first_of("=#("));
        } else if (!separate) {
            if (const auto equals = name.find('='); equals != std::string::npos) {
                value = name.substr(equals + 1);
                name.resize(equals);
            } else {
                for (const auto prefix : joined) {
                    if (name.size() > prefix.size() && name.starts_with(prefix)) {
                        value = name.substr(prefix.size());
                        name.resize(prefix.size());
                        break;
                    }
                }
            }
        }
        options.emplace_back(std::move(name), std::move(value));
    }
    return options;
}

// The name of the first option that differs between two commands and how: "added", "removed" or
// "value changed". Nothing if they give the same options the same values.
std::optional<std::pair<std::string, std::string>> firstDifference(std::span<const NamedDigest> before, std::span<const NamedDigest> after) {
    const auto valuesOf = [](std::span<const NamedDigest> options) {
        std::map<std::string, std::vector<std::string>> values;
        for (const auto& [name, value] : options) {
            values[name].push_back(value);
        }
        return values;
    };
    const auto old     = valuesOf(before);
    const auto current = valuesOf(after);
    for (const auto& [name, value] : after) {
        const auto found = old.find(name);
        if (found == old.end()) {
            return std::pair{name, std::string{"added"}};
        }
        if (found->second != current.at(name)) {
            return std::pair{name, std::string{"value changed"}};
        }
    }
    for (const auto& [name, value] : before) {
        if (!current.contains(name)) {
            return std::pair{name, std::string{"removed"}};
        }
    }
    return std::nullopt;
}

std::string encodeRecord(const KeyRecord& record) {
    const auto item = [](const NamedDigest& named) {
        ProtoWriter writer;
        writer.bytes(1, named.first);
        writer.bytes(2, named.second);
        return writer.take();
    };
    ProtoWriter writer;
    writer.bytes(1, record.compiler);
    writer.bytes(2, record.format);
    for (const auto& named : record.platform) {
        writer.message(3, item(named));
    }
    for (const auto& named : record.options) {
        writer.message(4, item(named));
    }
    writer.bytes(5, record.source);
    writer.bytes(6, record.manifestKey);
    writer.bytes(7, record.entry);
    return writer.take();
}

std::optional<KeyRecord> decodeRecord(std::string_view encoded) {
    KeyRecord   record;
    ProtoReader reader{encoded};
    while (const auto field = reader.next()) {
        if (field->wire != 2) {
            continue;
        }
        if (field->number == 3 || field->number == 4) {
            NamedDigest named;
            ProtoReader item{field->data};
            while (const auto part = item.next()) {
                if (part->wire == 2 && part->number == 1) {
                    named.first = part->data;
                } else if (part->wire == 2 && part->number == 2) {
                    named.second = part->data;
                }
            }
            if (!item.ok()) {
                return std::nullopt;
            }
            (field->number == 3 ? record.platform : record.options).push_back(std::move(named));
        } else if (field->number == 1) {
            record.compiler = field->data;
        } else if (field->number == 2) {
            record.format = field->data;
        } else if (field->number == 5) {
            record.source = field->data;
        } else if (field->number == 6) {
            record.manifestKey = field->data;
        } else if (field->number == 7) {
            record.entry = field->data;
        }
    }
    // The key names a file of the store: anything else than a digest is refused.
    const bool digest = record.manifestKey.size() == 64 && std::ranges::all_of(record.manifestKey, [](char c) {
                            return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
                        });
    if (!reader.ok() || !digest) {
        return std::nullopt;
    }
    return record;
}

}  // namespace cppmcache
