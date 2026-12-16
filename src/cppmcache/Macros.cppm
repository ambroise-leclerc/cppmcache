// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ambroise Leclerc
/**
 * @file Macros.cppm
 * @brief Macros of the command line that are left out of the key of a unit that does not use them.
 *
 * Only those CPPMCACHE_IGNORE_MACROS names: that list is the user's statement that no file builds one
 * of them out of pieces. A name is taken to be used wherever it, or what looks like a way to build it,
 * is written in a file the compilation read.
 */
export module cppmcache.macros;

import std;

export namespace cppmcache {

bool identifierCharacter(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

// Whether a name may be listed: an identifier that is not reserved to the implementation, whose
// compiler and library read such names, at times through a BMI that no scan sees.
bool ignorableName(std::string_view name) {
    if (name.empty() || (name.front() >= '0' && name.front() <= '9') || !std::ranges::all_of(name, identifierCharacter)) {
        return false;
    }
    const bool reserved = name.contains("__") || (name.size() > 1 && name[0] == '_' && name[1] >= 'A' && name[1] <= 'Z');
    return !reserved && name != "NDEBUG";
}

// The name a definition of the command line defines: `NAME`, `NAME=value`, `NAME(x)=value`, and for
// MSVC `NAME#value`.
std::string_view definedName(std::string_view definition) {
    return definition.substr(0, definition.find_first_of("=#("));
}

// The arguments without those that define one of `names`.
std::vector<std::string> withoutDefinitions(std::span<const std::string> arguments, std::span<const std::string> names, bool msvc) {
    const auto listed = [&](std::string_view definition) {
        return std::ranges::contains(names, definedName(definition));
    };
    std::vector<std::string> kept;
    for (std::size_t i = 0; i < arguments.size(); ++i) {
        const std::string_view argument = arguments[i];
        if ((argument == "-D" || argument == "--define-macro" || (msvc && argument == "/D")) && i + 1 < arguments.size()) {
            if (listed(arguments[i + 1])) {
                ++i;
                continue;
            }
            kept.emplace_back(argument);
            kept.push_back(arguments[++i]);
            continue;
        }
        const std::string_view joined = argument.starts_with("--define-macro=") ? argument.substr(15)
                                        : argument.starts_with("-D")            ? argument.substr(2)
                                        : msvc && argument.starts_with("/D")    ? argument.substr(2)
                                                                                : std::string_view{};
        if (joined.empty() || !listed(joined)) {
            kept.emplace_back(argument);
        }
    }
    return kept;
}

// Whether a file could use the macro `name`: it writes the name, in a comment too; it writes a part of
// it beside `##`; or it writes, as an identifier of its own, a beginning of it that ends with `_` or an
// end of it that begins with `_`, as a macro that pastes would be given. A name built in another way is
// not seen.
bool mentionsMacro(std::string_view content, std::string_view name) {
    std::string spliced;
    if (content.contains("\\\n") || content.contains("\\\r\n")) {
        spliced.reserve(content.size());
        for (std::size_t i = 0; i < content.size(); ++i) {
            if (content[i] == '\\' && i + 1 < content.size() && content[i + 1] == '\n') {
                i += 1;
            } else if (content[i] == '\\' && i + 2 < content.size() && content[i + 1] == '\r' && content[i + 2] == '\n') {
                i += 2;
            } else {
                spliced.push_back(content[i]);
            }
        }
        content = spliced;
    }
    if (content.contains(name)) {
        for (std::size_t at = content.find(name); at != std::string_view::npos; at = content.find(name, at + 1)) {
            const bool begins = at == 0 || !identifierCharacter(content[at - 1]);
            const bool ends   = at + name.size() == content.size() || !identifierCharacter(content[at + name.size()]);
            if (begins && ends) {
                return true;
            }
        }
    }
    constexpr std::size_t shortest = 4;
    const auto            partOf   = [&](std::string_view piece) {
        return piece.size() < name.size() && (name.starts_with(piece) || name.ends_with(piece));
    };
    // The identifiers, each looked at once.
    for (std::size_t begin = 0; begin < content.size();) {
        if (!identifierCharacter(content[begin])) {
            ++begin;
            continue;
        }
        std::size_t end = begin + 1;
        while (end < content.size() && identifierCharacter(content[end])) {
            ++end;
        }
        const std::string_view word = content.substr(begin, end - begin);
        if (word.size() >= shortest && partOf(word) && (word.back() == '_' || word.front() == '_')) {
            return true;
        }
        begin = end;
    }
    for (std::size_t at = content.find("##"); at != std::string_view::npos; at = content.find("##", at + 2)) {
        std::size_t left = at;
        while (left > 0 && (content[left - 1] == ' ' || content[left - 1] == '\t')) {
            --left;
        }
        std::size_t first = left;
        while (first > 0 && identifierCharacter(content[first - 1])) {
            --first;
        }
        std::size_t right = at + 2;
        while (right < content.size() && (content[right] == ' ' || content[right] == '\t')) {
            ++right;
        }
        std::size_t last = right;
        while (last < content.size() && identifierCharacter(content[last])) {
            ++last;
        }
        for (const std::string_view operand : {content.substr(first, left - first), content.substr(right, last - right)}) {
            if (operand.size() >= shortest && partOf(operand)) {
                return true;
            }
        }
    }
    return false;
}

}  // namespace cppmcache
