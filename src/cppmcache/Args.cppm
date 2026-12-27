// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ambroise Leclerc
/**
 * @file Args.cppm
 * @brief Command line: response files and ccache-style key=value options.
 */
export module cppmcache.args;

import std;
import cppmcache.store;

namespace fs = std::filesystem;

export namespace cppmcache {

// Splits the content of a response file according to the rules of GCC and Clang: separation on
// whitespace, single and double quotes, the backslash escapes the following character.
std::vector<std::string> splitResponse(std::string_view text) {
    std::vector<std::string> arguments;
    std::string              current;
    bool                     inArgument = false;
    char                     quote      = '\0';
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '\\' && i + 1 < text.size()) {
            current.push_back(text[++i]);
            inArgument = true;
        } else if (quote != '\0') {
            if (c == quote) {
                quote = '\0';
            } else {
                current.push_back(c);
            }
        } else if (c == '\'' || c == '"') {
            quote      = c;
            inArgument = true;
        } else if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v') {
            if (inArgument) {
                arguments.push_back(std::move(current));
                current.clear();
                inArgument = false;
            }
        } else {
            current.push_back(c);
            inArgument = true;
        }
    }
    if (inArgument) {
        arguments.push_back(std::move(current));
    }
    return arguments;
}

// Splits the content of a response file according to the rules of MSVC, which are those of a
// Windows command line: separation on whitespace, double quotes group, and a backslash is an
// ordinary character unless it precedes a double quote (2n backslashes and a quote give n
// backslashes and toggle quoting; 2n+1 give n backslashes and a literal quote).
std::vector<std::string> splitResponseWindows(std::string_view text) {
    // A UTF-8 byte order mark is not part of the first argument.
    if (text.starts_with("\xEF\xBB\xBF")) {
        text.remove_prefix(3);
    }
    std::vector<std::string> arguments;
    std::string              current;
    bool                     inArgument = false;
    bool                     quoted     = false;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '\\') {
            std::size_t backslashes = 0;
            while (i < text.size() && text[i] == '\\') {
                ++backslashes;
                ++i;
            }
            const bool beforeQuote = i < text.size() && text[i] == '"';
            current.append(beforeQuote ? backslashes / 2 : backslashes, '\\');
            inArgument = true;
            if (beforeQuote && backslashes % 2 == 1) {
                current.push_back('"');
            } else {
                --i;  // the character after the backslashes is handled by the next iteration
            }
        } else if (c == '"') {
            quoted     = !quoted;
            inArgument = true;
        } else if (!quoted && (c == ' ' || c == '\t' || c == '\n' || c == '\r')) {
            if (inArgument) {
                arguments.push_back(std::move(current));
                current.clear();
                inArgument = false;
            }
        } else {
            current.push_back(c);
            inArgument = true;
        }
    }
    if (inArgument) {
        arguments.push_back(std::move(current));
    }
    return arguments;
}

// Writes one argument so that splitResponseWindows reads it back unchanged.
std::string quoteResponseWindows(std::string_view argument) {
    if (!argument.empty() && argument.find_first_of(" \t\r\n\"") == std::string_view::npos) {
        return std::string{argument};
    }
    std::string quoted{'"'};
    for (std::size_t i = 0; i < argument.size(); ++i) {
        std::size_t backslashes = 0;
        while (i < argument.size() && argument[i] == '\\') {
            ++backslashes;
            ++i;
        }
        if (i == argument.size()) {
            // Backslashes before the closing quote are doubled, so that the quote stays a quote.
            quoted.append(backslashes * 2, '\\');
            break;
        }
        quoted.append(argument[i] == '"' ? backslashes * 2 + 1 : backslashes, '\\');
        quoted.push_back(argument[i]);
    }
    quoted.push_back('"');
    return quoted;
}

// Whether `text` is well-formed UTF-8: no overlong form, no surrogate, nothing above U+10FFFF.
bool validUtf8(std::string_view text) {
    for (std::size_t i = 0; i < text.size();) {
        const auto  byte   = static_cast<unsigned char>(text[i]);
        std::size_t length = 0;
        char32_t    code   = 0;
        if (byte < 0x80) {
            ++i;
            continue;
        }
        if (byte >= 0xC2 && byte <= 0xDF) {
            length = 2;
            code   = byte & 0x1Fu;
        } else if (byte >= 0xE0 && byte <= 0xEF) {
            length = 3;
            code   = byte & 0x0Fu;
        } else if (byte >= 0xF0 && byte <= 0xF4) {
            length = 4;
            code   = byte & 0x07u;
        } else {
            return false;
        }
        if (i + length > text.size()) {
            return false;
        }
        for (std::size_t k = 1; k < length; ++k) {
            const auto next = static_cast<unsigned char>(text[i + k]);
            if ((next & 0xC0u) != 0x80u) {
                return false;
            }
            code = (code << 6) | (next & 0x3Fu);
        }
        const char32_t smallest = length == 2 ? 0x80 : length == 3 ? 0x800 : 0x10000;
        if (code < smallest || code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF)) {
            return false;
        }
        i += length;
    }
    return true;
}

void appendUtf8(std::string& text, char32_t code) {
    if (code < 0x80) {
        text.push_back(static_cast<char>(code));
    } else if (code < 0x800) {
        text.push_back(static_cast<char>(0xC0 | (code >> 6)));
        text.push_back(static_cast<char>(0x80 | (code & 0x3F)));
    } else if (code < 0x10000) {
        text.push_back(static_cast<char>(0xE0 | (code >> 12)));
        text.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
        text.push_back(static_cast<char>(0x80 | (code & 0x3F)));
    } else {
        text.push_back(static_cast<char>(0xF0 | (code >> 18)));
        text.push_back(static_cast<char>(0x80 | ((code >> 12) & 0x3F)));
        text.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
        text.push_back(static_cast<char>(0x80 | (code & 0x3F)));
    }
}

// UTF-16 bytes, without their byte order mark, as UTF-8. Nothing for an odd number of bytes or a
// lone surrogate.
std::optional<std::string> utf16ToUtf8(std::string_view bytes, bool bigEndian) {
    if (bytes.size() % 2 != 0) {
        return std::nullopt;
    }
    const auto unit = [&](std::size_t index) {
        const auto first  = static_cast<unsigned char>(bytes[2 * index]);
        const auto second = static_cast<unsigned char>(bytes[2 * index + 1]);
        return static_cast<char32_t>(bigEndian ? (first << 8) | second : (second << 8) | first);
    };
    std::string text;
    text.reserve(bytes.size() / 2);
    const std::size_t units = bytes.size() / 2;
    for (std::size_t i = 0; i < units; ++i) {
        char32_t code = unit(i);
        if (code >= 0xD800 && code <= 0xDBFF) {
            if (i + 1 >= units || unit(i + 1) < 0xDC00 || unit(i + 1) > 0xDFFF) {
                return std::nullopt;
            }
            code = 0x10000 + ((code - 0xD800) << 10) + (unit(i + 1) - 0xDC00);
            ++i;
        } else if (code >= 0xDC00 && code <= 0xDFFF) {
            return std::nullopt;
        }
        appendUtf8(text, code);
    }
    return text;
}

// UTF-8 text as UTF-16LE with a byte order mark, the form of a response file that MSVC reads
// whatever the code page of the machine. Nothing if the text is not well-formed UTF-8.
std::optional<std::string> utf8ToUtf16Le(std::string_view text) {
    if (!validUtf8(text)) {
        return std::nullopt;
    }
    std::string bytes{"\xFF\xFE"};
    const auto  push = [&](char32_t unit) {
        bytes.push_back(static_cast<char>(unit & 0xFF));
        bytes.push_back(static_cast<char>(unit >> 8));
    };
    for (std::size_t i = 0; i < text.size();) {
        const auto byte   = static_cast<unsigned char>(text[i]);
        const int  length = byte < 0x80 ? 1 : byte < 0xE0 ? 2 : byte < 0xF0 ? 3 : 4;
        char32_t   code   = length == 1 ? byte : length == 2 ? (byte & 0x1Fu) : length == 3 ? (byte & 0x0Fu) : (byte & 0x07u);
        for (int k = 1; k < length; ++k) {
            code = (code << 6) | (static_cast<unsigned char>(text[i + static_cast<std::size_t>(k)]) & 0x3Fu);
        }
        if (code >= 0x10000) {
            code -= 0x10000;
            push(0xD800 + (code >> 10));
            push(0xDC00 + (code & 0x3FF));
        } else {
            push(code);
        }
        i += static_cast<std::size_t>(length);
    }
    return bytes;
}

enum class ResponseStyle { gnu, windows };

// The text of a response file, as the compiler reads it. MSVC and clang-cl accept UTF-16 with a
// byte order mark, which becomes UTF-8 here, the encoding of every argument inside cppmcache. A file
// in their style without a mark is read in the code page of the compiler, which cppmcache cannot
// know: unless it is ASCII, which every code page reads alike, nothing is returned. GCC and Clang
// read bytes, and a file with a UTF-16 mark is not expanded for them either.
std::optional<std::string> responseFileText(std::string_view content, ResponseStyle style) {
    const bool littleEndian = content.starts_with("\xFF\xFE");
    const bool bigEndian    = content.starts_with("\xFE\xFF");
    if (littleEndian || bigEndian) {
        if (style != ResponseStyle::windows) {
            return std::nullopt;
        }
        return utf16ToUtf8(content.substr(2), bigEndian);
    }
    if (style == ResponseStyle::windows) {
        // A UTF-8 mark is skipped by splitResponseWindows; what follows must still be ASCII, since
        // whether cl honours the mark is not documented.
        const std::string_view text = content.starts_with("\xEF\xBB\xBF") ? content.substr(3) : content;
        if (!std::ranges::all_of(text, [](char c) {
                return static_cast<unsigned char>(c) < 0x80;
            })) {
            return std::nullopt;
        }
    }
    return std::string{content};
}


// Replaces each readable `@file` with its content, recursively. An unreadable file leaves the
// argument as it is, as the compiler does.
std::vector<std::string>
expandResponseFiles(const std::vector<std::string>& arguments, const fs::path& cwd, ResponseStyle style = ResponseStyle::gnu, int depth = 0) {
    std::vector<std::string> expanded;
    for (const auto& argument : arguments) {
        if (argument.size() > 1 && argument.front() == '@' && depth < 16) {
            if (const auto file = readFile(cwd / argument.substr(1))) {
                // A file whose text cannot be known is left alone: the command is then not cached.
                const auto content = responseFileText(*file, style);
                if (!content) {
                    expanded.push_back(argument);
                    continue;
                }
                auto nested =
                    expandResponseFiles(style == ResponseStyle::windows ? splitResponseWindows(*content) : splitResponse(*content), cwd, style, depth + 1);
                std::ranges::move(nested, std::back_inserter(expanded));
                continue;
            }
        }
        expanded.push_back(argument);
    }
    return expanded;
}

// `key=value` placed before the compiler, as ccache accepts (e.g. extra_files_to_hash=a:b). Any word
// of that shape is one, so that a misspelt key, `BASEDIR=` or `ignore-macros=`, is said to be unknown
// rather than launched as a compiler: a compiler is not named that way, and a path holds a separator.
std::optional<std::pair<std::string, std::string>> parseSetting(std::string_view argument) {
    const auto equals = argument.find('=');
    if (equals == std::string_view::npos || equals == 0 || argument.front() == '-') {
        return std::nullopt;
    }
    const std::string_view key        = argument.substr(0, equals);
    const bool             identifier = std::ranges::all_of(key, [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
    });
    if (!identifier) {
        return std::nullopt;
    }
    return std::pair{std::string{key}, std::string{argument.substr(equals + 1)}};
}

}  // namespace cppmcache
