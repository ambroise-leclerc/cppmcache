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
    std::string              compiler;   // identity of the compiler
    std::string              format;     // version of the format of the keys
    std::vector<NamedDigest> platform;   // what else the key holds, environment variables included
    std::vector<NamedDigest> options;    // in the order of the command
    std::string              source;     // digest of the source
    std::string              manifestKey;
    std::string              entry;      // digest of the manifest entry that was stored
    std::string              directory;  // working directory of the compilation
};

std::string shortDigest(std::string_view value) {
    return digestOf(value).hash.substr(0, 16);
}

// The options of a command as name and value, the value as a digest. A macro is named with its
// option, `-DNAME`; an option written `name=value` or followed by its value has the name alone.
// Arguments that are not options, such as the source, are left out: they have their own place.
std::vector<NamedDigest> namedOptions(std::span<const std::string> arguments, bool msvc) {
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
    std::vector<NamedDigest>                         options;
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
        options.emplace_back(std::move(name), shortDigest(value));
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

// Whether two commands give the same options, whatever their values: the paths that a command names
// can differ from one directory to another, an option that one command has and the other has not is
// another difference.
bool sameOptionNames(std::span<const NamedDigest> left, std::span<const NamedDigest> right) {
    const auto names = [](std::span<const NamedDigest> options) {
        std::vector<std::string_view> result;
        for (const auto& option : options) {
            result.emplace_back(option.first);
        }
        std::ranges::sort(result);
        return result;
    };
    return names(left) == names(right);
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
    writer.bytes(8, record.directory);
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
        } else if (field->number == 8) {
            record.directory = field->data;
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
