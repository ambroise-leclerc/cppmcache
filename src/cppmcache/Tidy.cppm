// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ambroise Leclerc
/**
 * @file Tidy.cppm
 * @brief The command line of clang-tidy, and where its configuration and its libraries are.
 *
 * CMake runs `<CMAKE_CXX_CLANG_TIDY> <source> [--extra-arg-before=…] -- <compilation>`. An analysis reads
 * what that compilation reads, and writes its findings on its standard output.
 */
export module cppmcache.tidy;

import std;
import cppmcache.store;

namespace fs = std::filesystem;

export namespace cppmcache {

// Whether a program goes by the name of clang-tidy, with or without a version: clang-tidy-20,
// clang-tidy.exe. `clang-tidy-diff.py` is not one.
bool namesClangTidy(const fs::path& program) {
    std::string name = program.filename().string();
    std::ranges::transform(name, name.begin(), [](char c) {
        return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    });
    if (name.ends_with(".exe")) {
        name.resize(name.size() - 4);
    }
    constexpr std::string_view tool = "clang-tidy";
    if (!name.starts_with(tool)) {
        return false;
    }
    const std::string_view version = std::string_view{name}.substr(tool.size());
    return version.empty() || (version.size() > 1 && version.front() == '-' && std::ranges::all_of(version.substr(1), [](char c) {
                                   return (c >= '0' && c <= '9') || c == '.';
                               }));
}

struct TidyCommand {
    std::vector<std::string> options;      // those of clang-tidy, as written
    std::string              source;       // the file to analyse
    std::vector<std::string> compilation;  // what follows `--`, with the arguments that the options add to it
    std::vector<std::string> files;        // files that the options name: a configuration, plugins
    std::optional<Reason>    passthrough;  // why the command is passed on uncached, if it is
};

// Whether a configuration adds arguments to the compilation, which nothing here would follow.
bool addsArguments(std::string_view configuration) {
    return configuration.contains("ExtraArgs");
}

// Reads a clang-tidy command, without the program. An option that is not known to change only what is
// printed passes the command through: it could write a file, as --fix does, or read one.
TidyCommand parseTidy(std::span<const std::string> arguments) {
    static const std::set<std::string_view> valued{"checks",
                                                   "config",
                                                   "config-file",
                                                   "exclude-header-filter",
                                                   "extra-arg",
                                                   "extra-arg-before",
                                                   "header-filter",
                                                   "line-filter",
                                                   "load",
                                                   "warnings-as-errors"};
    static const std::set<std::string_view> switches{"allow-no-checks", "quiet", "system-headers", "use-color"};

    TidyCommand command;
    const auto  bypass = [&](std::string category, std::string detail = {}) {
        if (!command.passthrough) {
            command.passthrough = Reason{std::move(category), std::move(detail)};
        }
    };
    std::vector<std::string> sources;
    std::vector<std::string> before;
    std::vector<std::string> after;
    std::size_t              i = 0;
    for (; i < arguments.size() && arguments[i] != "--"; ++i) {
        const std::string& argument = arguments[i];
        if (argument.starts_with('@')) {
            bypass("response file of clang-tidy", argument);
            continue;
        }
        if (!argument.starts_with('-')) {
            sources.push_back(argument);
            continue;
        }
        command.options.push_back(argument);
        const std::string_view option = std::string_view{argument}.substr(argument.starts_with("--") ? 2 : 1);
        const auto             equals = option.find('=');
        const std::string_view name   = option.substr(0, equals);
        if (switches.contains(name)) {
            continue;
        }
        if (!valued.contains(name)) {
            bypass(std::format("unsupported clang-tidy option --{}", name), argument);
            continue;
        }
        std::string value;
        if (equals != std::string_view::npos) {
            value = option.substr(equals + 1);
        } else if (i + 1 < arguments.size()) {
            value = arguments[++i];
            command.options.push_back(value);
        }
        if (name == "extra-arg") {
            after.push_back(value);
        } else if (name == "extra-arg-before") {
            before.push_back(value);
        } else if (name == "config-file" || name == "load") {
            command.files.push_back(value);
        } else if (name == "config" && addsArguments(value)) {
            bypass("ExtraArgs in a clang-tidy configuration", argument);
        }
    }
    // Without `--`, the compilation comes from a database, or from nowhere.
    if (i + 1 >= arguments.size()) {
        bypass("clang-tidy without a compilation after --");
        return command;
    }
    if (sources.size() != 1) {
        bypass(sources.empty() ? "no source file" : "several source files", std::format("{} source files", sources.size()));
        return command;
    }
    command.source = sources.front();
    command.compilation.push_back(arguments[i + 1]);
    command.compilation.insert(command.compilation.end(), before.begin(), before.end());
    command.compilation.insert(command.compilation.end(), arguments.begin() + static_cast<std::ptrdiff_t>(i) + 2, arguments.end());
    command.compilation.insert(command.compilation.end(), after.begin(), after.end());
    return command;
}

// Where clang-tidy looks for the configuration of `files`: a `.clang-tidy` in the directory of each one
// and in those above it. A file in a nearer directory takes precedence over the others, or adds to
// them. The options of a check can be those of the header it looks at. A path is climbed as it is
// written too: `build/../src` leads some versions through `build`.
std::vector<fs::path> tidyConfigurationPlaces(const fs::path& cwd, std::span<const std::string> files) {
    std::set<fs::path>    seen;
    std::vector<fs::path> places;
    for (const auto& file : files) {
        const fs::path written = fs::path{file}.is_absolute() ? fs::path{file} : cwd / file;
        const fs::path normal  = written.lexically_normal();
        for (const fs::path& path : written == normal ? std::vector{normal} : std::vector{normal, written}) {
            for (fs::path directory = path.parent_path(); seen.insert(directory).second; directory = directory.parent_path()) {
                places.push_back((directory / ".clang-tidy").lexically_normal());
            }
        }
    }
    std::ranges::sort(places);
    places.erase(std::ranges::unique(places).begin(), places.end());
    return places;
}

// The shared libraries of LLVM that an executable names: distributions build clang-tidy as a small program
// in front of them. Such a name stands alone in the tables of the executable, after a directory on macOS.
std::vector<std::string> llvmLibraries(std::string_view executable) {
    std::vector<std::string> names;
    for (const std::string_view prefix : {"libclang", "libLLVM"}) {
        for (auto at = executable.find(prefix); at != std::string_view::npos; at = executable.find(prefix, at + prefix.size())) {
            if (at > 0 && executable[at - 1] != '\0' && executable[at - 1] != '/') {
                continue;
            }
            const auto end = executable.find('\0', at);
            if (end == std::string_view::npos || end - at > 64) {
                continue;
            }
            const std::string_view name = executable.substr(at, end - at);
            const bool             word = std::ranges::all_of(name, [](char c) {
                return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_' || c == '+';
            });
            if (word && (name.contains(".so") || name.ends_with(".dylib") || name.ends_with(".dll")) && !std::ranges::contains(names, name)) {
                names.emplace_back(name);
            }
        }
    }
    std::ranges::sort(names);
    return names;
}

// The files that the loader of Linux says it would load for a program, when LD_TRACE_LOADED_OBJECTS is set:
// `libLLVM.so.20.1 => /usr/lib/libLLVM.so.20.1 (0x…)`, one per line.
std::map<std::string, std::string> tracedLibraries(std::string_view report) {
    constexpr std::string_view         arrow = " => ";
    std::map<std::string, std::string> libraries;
    for (const auto part : std::views::split(report, '\n')) {
        const std::string_view line{part.begin(), part.end()};
        const auto             first = line.find_first_not_of(" \t");
        const auto             at    = line.find(arrow);
        const auto             end   = line.rfind(" (");
        if (first == std::string_view::npos || at == std::string_view::npos || end == std::string_view::npos || end <= at + arrow.size()) {
            continue;
        }
        libraries.emplace(line.substr(first, at - first), line.substr(at + arrow.size(), end - at - arrow.size()));
    }
    return libraries;
}

}  // namespace cppmcache
