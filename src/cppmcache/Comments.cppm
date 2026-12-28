// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ambroise Leclerc
/**
 * @file Comments.cppm
 * @brief What a header says to the compiler, comments left out, for CPPMCACHE_IGNORE_COMMENTS.
 *
 * Only a comment that nothing follows on its last line is left out, and the lines it takes are kept: no
 * token changes its line or its column, which debug information, `__LINE__` and std::source_location
 * record. Where the text could be read in another way than the compiler does, there is no answer, and any
 * change of the file counts.
 */
export module cppmcache.comments;

import std;

namespace cppmcache {

bool blank(char c) {
    return c == ' ' || c == '\t' || c == '\v' || c == '\f' || c == '\r';
}

bool wordCharacter(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '$' || static_cast<unsigned char>(c) >= 0x80;
}

// Whether the compiler may say something about a comment, or listen to it: `// fall through` silences a
// warning, `/*` inside one causes another, and so do characters beyond ASCII that are malformed or change
// the direction of the text.
bool commentMatters(std::string_view comment) {
    if (comment.substr(2).contains("/*") || std::ranges::any_of(comment, [](char c) {
            return static_cast<unsigned char>(c) >= 0x7f || (static_cast<unsigned char>(c) < 0x20 && c != '\n' && !blank(c));
        })) {
        return true;
    }
    constexpr std::string_view word = "fall";
    return !std::ranges::search(comment, word, [](char a, char b) {
                return (a >= 'A' && a <= 'Z' ? static_cast<char>(a - 'A' + 'a') : a) == b;
            }).empty();
}

// Whether a backslash splices a line of `text` with the next one.
bool splices(std::string_view text) {
    for (std::size_t at = text.find('\\'); at != std::string_view::npos; at = text.find('\\', at + 1)) {
        const std::size_t next = text.find_first_not_of(" \t\v\f\r", at + 1);
        if (next == std::string_view::npos || text[next] == '\n') {
            return true;
        }
    }
    return false;
}

}  // namespace cppmcache

export namespace cppmcache {

// `text`, the C++14 or later source of a header, without the comments that end a line and without the empty
// lines at its end. Two texts with the same result give the compiler the same tokens at the same places.
// Nothing if that cannot be told: a trigraph, a line spliced inside a token or a comment, a literal or a
// comment that does not end.
std::optional<std::string> withoutTrailingComments(std::string_view text) {
    if (text.contains('\0') || text.contains("?\?/") || text.contains("?\?'")) {
        return std::nullopt;
    }
    // A carriage return alone ends a line for Clang, and not for GCC.
    for (std::size_t at = text.find('\r'); at != std::string_view::npos; at = text.find('\r', at + 1)) {
        if (at + 1 == text.size() || text[at + 1] != '\n') {
            return std::nullopt;
        }
    }
    std::string code;
    code.reserve(text.size());
    bool       fresh   = true;  // nothing but blanks and comments since the line began
    const auto lineEnd = [&](std::size_t from) {
        return std::min(text.find('\n', from), text.size());
    };
    for (std::size_t i = 0; i < text.size();) {
        const char             c    = text[i];
        const std::string_view rest = text.substr(i);
        if (c == '\n') {
            fresh = true;
            code.push_back(c);
            ++i;
            continue;
        }
        if (blank(c)) {
            code.push_back(c);
            ++i;
            continue;
        }
        if (rest.starts_with("//") || rest.starts_with("/*")) {
            const bool  line = rest[1] == '/';
            std::size_t end  = line ? lineEnd(i) : text.find("*/", i + 2);
            if (end == std::string_view::npos) {
                return std::nullopt;
            }
            end                           += line ? 0 : 2;
            const std::string_view comment = text.substr(i, end - i);
            if (splices(comment)) {
                return std::nullopt;
            }
            std::size_t next = end;
            while (next < text.size() && blank(text[next])) {
                ++next;
            }
            if (commentMatters(comment) || (next < text.size() && text[next] != '\n')) {
                code += comment;
                i     = end;
                // Compilers need not agree on whether a directive may follow on that line.
                fresh = fresh || comment.contains('\n');
                continue;
            }
            while (!code.empty() && blank(code.back())) {
                code.pop_back();
            }
            // What is left would splice the line with the next one.
            if (code.ends_with('\\')) {
                return std::nullopt;
            }
            for (std::size_t at = comment.find('\n'); at != std::string_view::npos; at = comment.find('\n', at + 1)) {
                code += comment[at - 1] == '\r' ? "\r\n" : "\n";
            }
            if (next > i && text[next - 1] == '\r') {
                code.push_back('\r');
            }
            i = next;
            continue;
        }
        const bool first = std::exchange(fresh, false);
        if (first && rest.starts_with("%:")) {
            return std::nullopt;
        }
        // The lines whose text is not read as tokens, or where `<a//b>` names a header, are kept whole.
        std::size_t wordAt = i;
        if (first && c == '#') {
            do {
                ++wordAt;
            } while (wordAt < text.size() && blank(text[wordAt]));
        }
        std::size_t wordEnd = wordAt;
        while (wordEnd < text.size() && wordCharacter(text[wordEnd])) {
            ++wordEnd;
        }
        const std::string_view word = text.substr(wordAt, wordEnd - wordAt);
        const bool whole = first && c == '#' ? word != "define" && word != "undef" && word != "if" && word != "elif" && word != "ifdef" && word != "ifndef"
                                                   && word != "elifdef" && word != "elifndef" && word != "else" && word != "endif"
                                             : word.starts_with("__has_") || (first && (word == "import" || word == "export"));
        if (whole) {
            const std::size_t      end  = lineEnd(i);
            const std::string_view line = text.substr(i, end - i);
            const std::size_t      open = line.rfind("/*");
            if (splices(line) || (open != std::string_view::npos && !line.substr(open + 2).contains("*/"))) {
                return std::nullopt;
            }
            code += line;
            i     = end;
            continue;
        }
        if (c == '\\') {
            const std::size_t next = text.find_first_not_of(" \t\v\f\r", i + 1);
            if (next == std::string_view::npos) {
                return std::nullopt;
            }
            if (text[next] == '\n') {
                // Between two characters that are not blank, it could be inside a token.
                if (i > 0 && !blank(text[i - 1]) && text[i - 1] != '\n' && next + 1 < text.size() && !blank(text[next + 1]) && text[next + 1] != '\n') {
                    return std::nullopt;
                }
                code += text.substr(i, next + 1 - i);
                i     = next + 1;
                continue;
            }
        }
        if ((c >= '0' && c <= '9') || (c == '.' && rest.size() > 1 && rest[1] >= '0' && rest[1] <= '9')) {
            std::size_t end = i + 1;
            while (end < text.size()
                   && (wordCharacter(text[end]) || text[end] == '.' || (text[end] == '\'' && end + 1 < text.size() && wordCharacter(text[end + 1])))) {
                ++end;
            }
            code += text.substr(i, end - i);
            i     = end;
            continue;
        }
        if (wordCharacter(c)) {
            if (wordEnd < text.size() && text[wordEnd] == '"' && (word == "R" || word == "u8R" || word == "uR" || word == "UR" || word == "LR")) {
                const std::size_t open = text.find('(', wordEnd + 1);
                if (open == std::string_view::npos || open - wordEnd > 17) {
                    return std::nullopt;
                }
                const std::string closing = ")" + std::string{text.substr(wordEnd + 1, open - wordEnd - 1)} + "\"";
                const std::size_t close   = text.find(closing, open + 1);
                if (close == std::string_view::npos) {
                    return std::nullopt;
                }
                wordEnd = close + closing.size();
            }
            code += text.substr(i, wordEnd - i);
            i     = wordEnd;
            continue;
        }
        if (c == '"' || c == '\'') {
            std::size_t end = i + 1;
            while (end < text.size() && text[end] != c && text[end] != '\n') {
                end += text[end] == '\\' ? 2 : 1;
            }
            if (end >= text.size() || text[end] == '\n' || splices(text.substr(i, end - i))) {
                return std::nullopt;
            }
            code += text.substr(i, end + 1 - i);
            i     = end + 1;
            continue;
        }
        code.push_back(c);
        ++i;
    }
    // Whether the last line ends, which a compiler may warn about, and nothing of how many empty ones follow.
    const std::size_t last = code.find_last_not_of(" \t\v\f\r\n");
    code.resize(last == std::string::npos ? 0 : last + 1);
    code += text.ends_with('\n') ? "\n" : "";
    return code;
}

}  // namespace cppmcache
