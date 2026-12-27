// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ambroise Leclerc
/**
 * @file Macros.cppm
 * @brief Macros of the command line that are left out of the key of a unit that does not use them.
 *
 * Those CPPMCACHE_IGNORE_MACROS names: that list is the user's statement that no file builds one of them
 * out of pieces. A name is taken to be used wherever it, or what looks like a way to build it, is written
 * in a file the compilation read. And those that hold a path of the project, which nobody stated anything
 * of: such a name is also taken to be used where the words of those files could spell it.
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

// `content` with its lines spliced, in `buffer` where there is something to splice. Compilers also splice
// where blanks follow the backslash.
std::string_view splicedLines(std::string_view content, std::string& buffer) {
    std::size_t copied = 0;
    for (std::size_t at = content.find('\\'); at != std::string_view::npos; at = content.find('\\', at + 1)) {
        const std::size_t next = content.find_first_not_of(" \t\r", at + 1);
        if (next != std::string_view::npos && content[next] == '\n') {
            buffer += content.substr(copied, at - copied);
            copied  = next + 1;
            at      = next;
        }
    }
    if (copied == 0) {
        return content;
    }
    buffer += content.substr(copied);
    return buffer;
}

// Whether a file could use the macro `name`: it writes the name, in a comment too; it writes a part of
// it beside `##`; or it writes, as an identifier of its own, a beginning of it that ends with `_` or an
// end of it that begins with `_`, as a macro that pastes would be given. A name built in another way is
// not seen.
bool mentionsMacro(std::string_view content, std::string_view name) {
    std::string buffer;
    content = splicedLines(content, buffer);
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

// Whether a definition holds an absolute path at or under `base`, as `ROOT="/src/app/data"` does for
// `/src/app`, wherever it is in the value. Windows takes either separator, a backslash is escaped in a
// string, and letters are compared without their case.
bool holdsPathUnder(std::string_view definition, std::string_view base, bool windows) {
    const auto start = definition.find_first_of("=#");
    if (base.empty() || start == std::string_view::npos) {
        return false;
    }
    const auto comparable = [&](std::string_view text) {
        std::string result;
        for (const char c : text) {
            const char folded = !windows ? c : c == '\\' ? '/' : c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
            if (folded != '/' || result.empty() || result.back() != '/') {
                result.push_back(folded);
            }
        }
        return result;
    };
    const std::string value  = comparable(definition.substr(start + 1));
    std::string       prefix = comparable(base);
    if (prefix.size() > 1 && prefix.ends_with('/')) {
        prefix.pop_back();
    }
    // Every absolute path is under a base that is the root: that says nothing of the project.
    if (prefix == "/") {
        return false;
    }
    const auto inName = [](char c) {
        return identifierCharacter(c) || c == '.' || c == '-' || static_cast<unsigned char>(c) >= 0x80;
    };
    for (std::size_t at = value.find(prefix); at != std::string::npos; at = value.find(prefix, at + 1)) {
        const std::size_t end = at + prefix.size();
        if ((at == 0 || !inName(value[at - 1])) && (end == value.size() || !inName(value[end]))) {
            return true;
        }
    }
    return false;
}

// The words that files write and that are a part of a name: pasting joins whole tokens, so it can build the
// name only from these, `_` and digits, which `__COUNTER__` and `__LINE__` give. Words of three characters
// count wherever they are. Shorter ones are everywhere, `T` and `U` above all, and would spell any name:
// they count where a paste can take them from, which is the body of a macro or the arguments of one call.
struct NamePieces {
    std::set<std::string, std::less<>>           anywhere;
    std::set<std::string, std::less<>>           defined{"L", "UL"};  // what the compiler's own macros paste to a number
    std::set<std::set<std::string, std::less<>>> calls;               // those of each call that has some
};

void collectPieces(std::string_view content, std::string_view name, NamePieces& pieces) {
    std::string buffer;
    content = splicedLines(content, buffer);
    // A byte order mark would hide a directive on the first line.
    if (content.starts_with("\xef\xbb\xbf")) {
        content.remove_prefix(3);
    }
    const auto wordEnd = [&](std::size_t at) {
        while (at < content.size() && identifierCharacter(content[at])) {
            ++at;
        }
        return at;
    };
    // Past blanks and comments, which the preprocessor takes for one.
    const auto pastBlanks = [&](std::size_t at, std::string_view blanks) {
        while (at < content.size()) {
            if (blanks.contains(content[at])) {
                ++at;
            } else if (content.substr(at).starts_with("/*") && content.find("*/", at + 2) != std::string_view::npos) {
                at = content.find("*/", at + 2) + 2;
            } else {
                break;
            }
        }
        return std::min(at, content.size());
    };
    constexpr std::string_view onLine = " \t\r\f\v";
    const auto                 isPart = [&](std::string_view word) {
        return word.size() < name.size() && name.contains(word);
    };
    // Comments and literals included, so that nothing depends on telling them apart.
    for (std::size_t begin = 0; begin < content.size();) {
        const std::size_t end = wordEnd(begin);
        if (const auto word = content.substr(begin, end - begin); word.size() > 2 && isPart(word) && !pieces.anywhere.contains(word)) {
            pieces.anywhere.emplace(word);
        }
        begin = std::max(end, begin + 1);
    }
    std::set<std::string, std::less<>> call;
    std::size_t                        depth  = 0;
    const auto                         finish = [&] {
        if (!call.empty()) {
            pieces.calls.insert(std::exchange(call, {}));
        }
    };
    bool                          definition = false;  // in the body of a macro
    std::vector<std::string_view> parameters;
    for (std::size_t i = 0; i < content.size();) {
        const char             c    = content[i];
        const std::string_view rest = content.substr(i);
        if (c == '\n') {
            definition = false;
            ++i;
        } else if (c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v') {
            ++i;
        } else if (rest.starts_with("//")) {
            i = std::min(content.find('\n', i), content.size());
        } else if (rest.starts_with("/*")) {
            const std::size_t end = content.find("*/", i + 2);
            i                     = end == std::string_view::npos ? i + 2 : end + 2;
        } else if (c == '#' || rest.starts_with("%:")) {
            // Wherever it is on its line: compilers need not agree on where a line begins after a comment.
            std::size_t at = pastBlanks(i + (c == '#' ? 1 : 2), onLine);
            if (content.substr(at, wordEnd(at) - at) != "define") {
                i += 1;
                continue;
            }
            // The name of the macro, and its parameters: what they stand for is in the calls.
            at = pastBlanks(at + 6, onLine);
            i  = wordEnd(at);
            parameters.clear();
            if (i < content.size() && content[i] == '(') {
                while (i < content.size() && content[i] != ')' && content[i] != '\n') {
                    if (const std::size_t next = pastBlanks(i, onLine); next > i) {
                        i = next;
                        continue;
                    }
                    const std::size_t end = wordEnd(i);
                    if (end > i) {
                        parameters.push_back(content.substr(i, end - i));
                    }
                    i = std::max(end, i + 1);
                }
            }
            definition = true;
        } else if (identifierCharacter(c)) {
            std::size_t end = wordEnd(i);
            // A number goes on past its separators: `0xA'B` opens no literal.
            while (c >= '0' && c <= '9' && end + 1 < content.size() && (content[end] == '\'' || content[end] == '.') && identifierCharacter(content[end + 1])) {
                end = wordEnd(end + 1);
            }
            const std::string_view word = content.substr(i, end - i);
            i                           = end;
            // A raw string ends where its own delimiter says, whatever quotes it holds.
            if (constexpr std::array<std::string_view, 5> raw{"R", "LR", "uR", "UR", "u8R"};
                std::ranges::contains(raw, word) && end < content.size() && content[end] == '"') {
                if (const std::size_t open = content.find_first_of("(\n\" ", end + 1); open != std::string_view::npos && content[open] == '(') {
                    const std::string closing = ")" + std::string{content.substr(end + 1, open - end - 1)} + "\"";
                    if (const std::size_t close = content.find(closing, open); close != std::string_view::npos) {
                        i = close + closing.size();
                        continue;
                    }
                }
            }
            if (word.size() > 2 || !isPart(word)) {
                continue;
            }
            if (definition) {
                if (!std::ranges::contains(parameters, word)) {
                    pieces.defined.emplace(word);
                }
            } else if (depth > 0) {
                call.emplace(word);
            }
        } else if (c == '"' || c == '\'') {
            // To the end of the literal, or not at all where the line has none.
            std::size_t end = i + 1;
            while (end < content.size() && content[end] != c && content[end] != '\n') {
                end += content[end] == '\\' ? 2 : 1;
            }
            i = end < content.size() && content[end] == c ? end + 1 : i + 1;
        } else {
            if (c == '(' && !definition) {
                ++depth;
            } else if (c == ')' && !definition && depth > 0) {
                --depth;
                // `F(a)(b)` may be one call that ends in another.
                std::size_t next = pastBlanks(i + 1, " \t\r\f\v\n");
                while (content.substr(next).starts_with("//")) {
                    next = pastBlanks(std::min(content.find('\n', next), content.size()), " \t\r\f\v\n");
                }
                if (depth == 0 && (next == content.size() || content[next] != '(')) {
                    finish();
                }
            }
            ++i;
        }
    }
    finish();
}

// Whether those pieces spell `name` end to end, each used any number of times.
bool spelledByPieces(std::string_view name, const NamePieces& pieces) {
    const auto spelled = [&](const std::set<std::string, std::less<>>& call) {
        std::vector<bool> reached(name.size() + 1, false);
        reached[0] = true;
        for (std::size_t at = 0; at < name.size(); ++at) {
            if (!reached[at]) {
                continue;
            }
            if (name[at] == '_' || (name[at] >= '0' && name[at] <= '9')) {
                reached[at + 1] = true;
            }
            for (const auto& words : {std::cref(pieces.anywhere), std::cref(pieces.defined), std::cref(call)}) {
                for (const auto& word : words.get()) {
                    if (name.substr(at).starts_with(word)) {
                        reached[at + word.size()] = true;
                    }
                }
            }
        }
        return static_cast<bool>(reached[name.size()]);
    };
    return spelled({}) || std::ranges::any_of(pieces.calls, spelled);
}

// What the files of a compilation say of one macro.
struct MacroUse {
    bool       mentioned = false;
    NamePieces pieces;
};

// What one file says of each macro of `pasted`, whose pieces count, and of `listed`, as text that can be filed: the
// files of a toolchain are read again by every unit, and say the same.
std::string describeMacroUses(std::string_view content, std::span<const std::string> pasted, std::span<const std::string> listed) {
    std::string text;
    for (const auto& name : listed) {
        if (mentionsMacro(content, name)) {
            text += "m" + name + "\n";
        }
    }
    for (const auto& name : pasted) {
        if (mentionsMacro(content, name)) {
            text += "m" + name + "\n";
            continue;
        }
        NamePieces pieces;
        collectPieces(content, name, pieces);
        text += "n" + name + "\n";
        for (const auto& word : pieces.anywhere) {
            text += "a" + word + "\n";
        }
        for (const auto& word : pieces.defined) {
            text += "d" + word + "\n";
        }
        for (const auto& call : pieces.calls) {
            text += "c\n";
            for (const auto& word : call) {
                text += "w" + word + "\n";
            }
        }
    }
    return text + "end\n";
}

// Adds what such a text says to `uses`. False if it is not whole.
bool addMacroUses(std::string_view text, std::map<std::string, MacroUse, std::less<>>& uses) {
    if (!text.ends_with("end\n")) {
        return false;
    }
    text.remove_suffix(4);
    NamePieces*                        pieces = nullptr;
    std::set<std::string, std::less<>> call;
    bool                               open   = false;
    const auto                         finish = [&] {
        if (open) {
            pieces->calls.insert(std::exchange(call, {}));
            open = false;
        }
    };
    while (!text.empty()) {
        const std::string_view line = text.substr(0, text.find('\n'));
        if (line.empty() || line.size() == text.size()) {
            return false;
        }
        text.remove_prefix(line.size() + 1);
        std::string word{line.substr(1)};
        if (line.front() != 'w') {
            finish();
        }
        if (line.front() == 'm') {
            uses[std::move(word)].mentioned = true;
        } else if (line.front() == 'n') {
            pieces = &uses[std::move(word)].pieces;
        } else if (pieces != nullptr && line.front() == 'a') {
            pieces->anywhere.insert(std::move(word));
        } else if (pieces != nullptr && line.front() == 'd') {
            pieces->defined.insert(std::move(word));
        } else if (pieces != nullptr && line.front() == 'c') {
            open = true;
        } else if (line.front() == 'w' && open) {
            call.insert(std::move(word));
        } else {
            return false;
        }
    }
    finish();
    return true;
}

}  // namespace cppmcache
