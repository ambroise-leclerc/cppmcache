// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ambroise Leclerc
/**
 * @file Process.cppm
 * @brief Launching the compiler, on POSIX systems and on Windows.
 */
module;

#ifdef _WIN32
    #define WIN32_LEAN_AND_MEAN
    #define NOMINMAX
    #include <fcntl.h>
    #include <io.h>
    #include <stdio.h>
    #include <stdlib.h>
    #include <windows.h>
#else
    #include <errno.h>
    #include <fcntl.h>
    #include <spawn.h>
    #include <stdlib.h>
    #include <sys/wait.h>
    #include <unistd.h>
    #ifdef __APPLE__
        #include <crt_externs.h>
    #endif
#endif

export module cppmcache.process;

import std;

namespace fs = std::filesystem;

namespace cppmcache {

#ifdef _WIN32

// Quotes one argument so that the C runtime of the child process reads it back unchanged: the
// inverse of the rules CommandLineToArgvW applies.
std::string quoteArgument(std::string_view argument) {
    if (!argument.empty() && argument.find_first_of(" \t\n\v\"") == std::string_view::npos) {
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
        if (argument[i] == '"') {
            quoted.append(backslashes * 2 + 1, '\\');
        } else {
            quoted.append(backslashes, '\\');
        }
        quoted.push_back(argument[i]);
    }
    quoted.push_back('"');
    return quoted;
}

// A handle the child process can inherit, opened for writing on a new file.
HANDLE createInheritableFile(const fs::path& path) {
    SECURITY_ATTRIBUTES attributes{};
    attributes.nLength        = sizeof(attributes);
    attributes.bInheritHandle = TRUE;
    return ::CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &attributes, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
}

// Runs the command with the given standard output and error handles and waits for it.
int spawnAndWait(const std::vector<std::string>& arguments, HANDLE standardOutput, HANDLE standardError) {
    std::string commandLine;
    for (const auto& argument : arguments) {
        if (!commandLine.empty()) {
            commandLine.push_back(' ');
        }
        commandLine += quoteArgument(argument);
    }
    STARTUPINFOA startup{};
    startup.cb         = sizeof(startup);
    startup.dwFlags    = STARTF_USESTDHANDLES;
    startup.hStdInput  = ::GetStdHandle(STD_INPUT_HANDLE);
    startup.hStdOutput = standardOutput;
    startup.hStdError  = standardError;
    PROCESS_INFORMATION process{};
    // The program is found by CreateProcess itself, which searches the PATH and appends ".exe".
    if (!::CreateProcessA(nullptr, commandLine.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &startup, &process)) {
        std::println(std::cerr, "cppmcache: cannot launch {}: Windows error {}", arguments.front(), ::GetLastError());
        return 127;
    }
    ::WaitForSingleObject(process.hProcess, INFINITE);
    DWORD exitCode = 127;
    ::GetExitCodeProcess(process.hProcess, &exitCode);
    ::CloseHandle(process.hThread);
    ::CloseHandle(process.hProcess);
    return static_cast<int>(exitCode);
}

#else

std::vector<char*> toArgv(const std::vector<std::string>& arguments) {
    std::vector<char*> argv;
    argv.reserve(arguments.size() + 1);
    for (const auto& argument : arguments) {
        argv.push_back(const_cast<char*>(argument.c_str()));
    }
    argv.push_back(nullptr);
    return argv;
}

#endif

}  // namespace cppmcache

export namespace cppmcache {

// What tells a cppmcache executable from a compiler, whatever its name and version: a message that
// every release prints, and so holds.
constexpr std::string_view executableMarker = "cppmcache: no compiler on the command line";

// The compiler's output is relayed byte for byte. On Windows the standard streams translate line
// endings by default, which would turn the "\r\n" a compiler wrote into "\r\r\n".
void useBinaryStandardStreams() {
#ifdef _WIN32
    ::_setmode(::_fileno(stdout), _O_BINARY);
    ::_setmode(::_fileno(stderr), _O_BINARY);
#endif
}

// Whether a name, without its directory, is one cppmcache goes by: `cppmcache`, with or without a
// suffix such as a version.
bool namesCppmcache(const fs::path& program) {
    std::string name = program.filename().string();
    std::ranges::transform(name, name.begin(), [](char c) {
        return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    });
    return name.starts_with("cppmcache");
}

// Whether the file at `program` is a cppmcache executable, whatever its name, size and version: it
// is read in pieces, each overlapping the next by the length of the marker.
bool holdsCppmcacheMarker(const fs::path& program) {
    std::ifstream                            input{program, std::ios::binary};
    const std::boyer_moore_horspool_searcher searcher{executableMarker.begin(), executableMarker.end()};
    std::string                              window(std::size_t{1} << 20, '\0');
    std::size_t                              kept = 0;
    while (input) {
        input.read(window.data() + kept, static_cast<std::streamsize>(window.size() - kept));
        const std::size_t filled = kept + static_cast<std::size_t>(input.gcount());
        const auto        end    = window.begin() + static_cast<std::ptrdiff_t>(filled);
        if (std::search(window.begin(), end, searcher) != end) {
            return true;
        }
        kept = std::min(filled, executableMarker.size() - 1);
        std::copy(end - static_cast<std::ptrdiff_t>(kept), end, window.begin());
    }
    return false;
}

// Counts the launches of the compiler `name` through a link that one build nests, in an environment
// variable the compiler inherits: false past a few, as when the compiler found is a script that
// runs `name` again and finds the link.
bool enterLink(const std::string& name) {
    constexpr int    limit = 8;
    const char*      set   = std::getenv("CPPMCACHE_LINK");
    std::string_view value = set != nullptr ? set : "";
    int              depth = 0;
    if (value.starts_with(name + ":")) {
        value.remove_prefix(name.size() + 1);
        std::from_chars(value.data(), value.data() + value.size(), depth);
    }
    if (depth >= limit) {
        return false;
    }
    const std::string next = std::format("{}:{}", name, depth + 1);
#ifdef _WIN32
    ::_putenv_s("CPPMCACHE_LINK", next.c_str());
#else
    ::setenv("CPPMCACHE_LINK", next.c_str(), 1);
#endif
    return true;
}

// Looks for an executable as the shell would: as given if it contains a separator, otherwise in
// the directories of PATH. What `passOver` answers true for is not taken.
std::optional<fs::path> findProgram(const std::string& name, const std::function<bool(const fs::path&)>& passOver = {}) {
    std::error_code error;
#ifdef _WIN32
    const char             pathSeparator = ';';
    const std::string_view separators    = "/\\:";
    const auto             candidates    = [](const fs::path& base) {
        std::vector<fs::path> paths{base};
        if (!base.has_extension()) {
            paths.push_back(fs::path{base}.concat(".exe"));
        }
        return paths;
    };
#else
    const char             pathSeparator = ':';
    const std::string_view separators    = "/";
    const auto             candidates    = [](const fs::path& base) {
        return std::vector<fs::path>{base};
    };
#endif
    const auto firstExisting = [&](const fs::path& base) -> std::optional<fs::path> {
        for (const auto& candidate : candidates(base)) {
            if (fs::is_regular_file(candidate, error)) {
#ifndef _WIN32
                if (::access(candidate.c_str(), X_OK) != 0) {
                    continue;
                }
#endif
                if (passOver && passOver(candidate)) {
                    continue;
                }
                return candidate;
            }
        }
        return std::nullopt;
    };
    if (name.find_first_of(separators) != std::string::npos) {
        return firstExisting(name);
    }
    const char* path = std::getenv("PATH");
    if (path == nullptr) {
        return std::nullopt;
    }
    for (const auto directory : std::views::split(std::string_view{path}, pathSeparator)) {
        if (directory.empty()) {
            continue;
        }
        if (auto found = firstExisting(fs::path{
                                           std::string_view{directory.begin(), directory.end()}
        }
                                       / name)) {
            return found;
        }
    }
    return std::nullopt;
}

// Runs the command in place of the current process and returns its exit code. On POSIX systems the
// process is replaced, so the function only returns on failure.
int execute(const std::vector<std::string>& arguments) {
#ifdef _WIN32
    return spawnAndWait(arguments, ::GetStdHandle(STD_OUTPUT_HANDLE), ::GetStdHandle(STD_ERROR_HANDLE));
#else
    auto argv = toArgv(arguments);
    ::execvp(argv.front(), argv.data());
    std::println(std::cerr, "cppmcache: cannot launch {}: {}", arguments.front(), std::generic_category().message(errno));
    return 127;
#endif
}

// Runs the command with the standard streams of this process, waits for it and returns its exit
// code. Unlike execute(), this process is still there afterwards: it can tell how long the command took.
int executeAndWait(const std::vector<std::string>& arguments) {
#ifdef _WIN32
    return execute(arguments);
#else
    // fork() and execvp(), as execute() does, rather than posix_spawnp(): execvp runs an executable
    // script without a `#!` line through the shell, and a compiler wrapper may be one.
    auto        argv  = toArgv(arguments);
    const pid_t child = ::fork();
    if (child == 0) {
        ::execvp(argv.front(), argv.data());
        // This process has a single thread, so the child may still use the standard streams.
        std::println(std::cerr, "cppmcache: cannot launch {}: {}", arguments.front(), std::generic_category().message(errno));
        ::_exit(127);
    }
    if (child < 0) {
        std::println(std::cerr, "cppmcache: cannot launch {}: {}", arguments.front(), std::generic_category().message(errno));
        return 127;
    }
    int status = 0;
    while (::waitpid(child, &status, 0) < 0) {
        if (errno != EINTR) {
            return 127;
        }
    }
    if (WIFEXITED(status)) {
        return WEXITSTATUS(status);
    }
    return WIFSIGNALED(status) ? 128 + WTERMSIG(status) : 127;
#endif
}

// Runs the command with its outputs redirected to two files; returns its exit code. Nothing, and
// the command is not run, if the files cannot be created: `problem` then says why.
std::optional<int>
tryExecuteCaptured(const std::vector<std::string>& arguments, const fs::path& standardOutput, const fs::path& standardError, std::string& problem) {
#ifdef _WIN32
    const HANDLE output = createInheritableFile(standardOutput);
    const HANDLE error  = createInheritableFile(standardError);
    if (output == INVALID_HANDLE_VALUE || error == INVALID_HANDLE_VALUE) {
        problem = std::format("cannot create the capture files: Windows error {}", ::GetLastError());
        if (output != INVALID_HANDLE_VALUE) {
            ::CloseHandle(output);
        }
        if (error != INVALID_HANDLE_VALUE) {
            ::CloseHandle(error);
        }
        return std::nullopt;
    }
    const int exitCode = spawnAndWait(arguments, output, error);
    ::CloseHandle(output);
    ::CloseHandle(error);
    return exitCode;
#else
    // The files are created here and not by file actions of posix_spawnp(), whose error would be
    // reported as that of the launch: the compiler would be accused of what the cache directory did.
    const int output = ::open(standardOutput.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (output < 0) {
        problem = std::format("cannot create {}: {}", standardOutput.string(), std::generic_category().message(errno));
        return std::nullopt;
    }
    const int error = ::open(standardError.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (error < 0) {
        problem = std::format("cannot create {}: {}", standardError.string(), std::generic_category().message(errno));
        ::close(output);
        return std::nullopt;
    }
    // With standard streams closed, the files may have got 0, 1 or 2: moving the first onto 1 would
    // then close the descriptor of the second. Both are moved above the standard ones.
    const auto aboveStandard = [](int descriptor) {
        if (descriptor > 2) {
            return descriptor;
        }
        const int moved = ::fcntl(descriptor, F_DUPFD_CLOEXEC, 3);
        ::close(descriptor);
        return moved;
    };
    const int captureOutput = aboveStandard(output);
    const int captureError  = aboveStandard(error);
    if (captureOutput < 0 || captureError < 0) {
        problem = std::format("cannot move the capture files: {}", std::generic_category().message(errno));
        ::close(captureOutput);
        ::close(captureError);
        return std::nullopt;
    }
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, captureOutput, 1);
    posix_spawn_file_actions_adddup2(&actions, captureError, 2);
    auto  argv  = toArgv(arguments);
    pid_t child = 0;
    #ifdef __APPLE__
    // macOS does not declare `environ` for programs: the accessor is the supported way to reach it.
    char** const environment = *_NSGetEnviron();
    #else
    char** const environment = environ;
    #endif
    const int spawned = ::posix_spawnp(&child, argv.front(), &actions, nullptr, argv.data(), environment);
    posix_spawn_file_actions_destroy(&actions);
    ::close(captureOutput);
    ::close(captureError);
    if (spawned != 0) {
        std::println(std::cerr, "cppmcache: cannot launch {}: {}", arguments.front(), std::generic_category().message(spawned));
        return 127;
    }
    int status = 0;
    while (::waitpid(child, &status, 0) < 0) {
        if (errno != EINTR) {
            return 127;
        }
    }
    if (WIFEXITED(status)) {
        return WEXITSTATUS(status);
    }
    return WIFSIGNALED(status) ? 128 + WTERMSIG(status) : 127;
#endif
}

// As tryExecuteCaptured(), for what only reads the captured text: the files that could not be
// created leave it empty, and the command is not run.
int executeCaptured(const std::vector<std::string>& arguments, const fs::path& standardOutput, const fs::path& standardError) {
    std::string problem;
    if (const auto exitCode = tryExecuteCaptured(arguments, standardOutput, standardError, problem)) {
        return *exitCode;
    }
    std::println(std::cerr, "cppmcache: {}", problem);
    return 127;
}

}  // namespace cppmcache
