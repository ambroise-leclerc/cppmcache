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
        #include <mach-o/dyld.h>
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

// The compiler's output is relayed byte for byte. On Windows the standard streams translate line
// endings by default, which would turn the "\r\n" a compiler wrote into "\r\r\n".
void useBinaryStandardStreams() {
#ifdef _WIN32
    ::_setmode(::_fileno(stdout), _O_BINARY);
    ::_setmode(::_fileno(stderr), _O_BINARY);
#endif
}

// The file this process runs, empty if the system does not say.
fs::path ownExecutable() {
    std::error_code error;
#ifdef _WIN32
    std::wstring path(32768, L'\0');
    path.resize(::GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size())));
    return fs::path{path};
#elif defined(__APPLE__)
    std::uint32_t size = 0;
    ::_NSGetExecutablePath(nullptr, &size);
    std::string path(size, '\0');
    return ::_NSGetExecutablePath(path.data(), &size) == 0 ? fs::canonical(fs::path{path.c_str()}, error) : fs::path{};
#else
    return fs::canonical("/proc/self/exe", error);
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

// Whether running `program` would run cppmcache again: a link to it or to another one, or a copy of
// this executable.
bool isCppmcache(const fs::path& program) {
    std::error_code error;
    const fs::path  target = fs::canonical(program, error);
    if (error) {
        return false;
    }
    if (namesCppmcache(target)) {
        return true;
    }
    const fs::path self = ownExecutable();
    if (self.empty()) {
        return false;
    }
    if (fs::equivalent(target, self, error)) {
        return true;
    }
    const auto size = fs::file_size(target, error);
    if (error || size != fs::file_size(self, error) || error) {
        return false;
    }
    std::ifstream one{target, std::ios::binary};
    std::ifstream other{self, std::ios::binary};
    return one && other
           && std::equal(std::istreambuf_iterator<char>{one},
                         std::istreambuf_iterator<char>{},
                         std::istreambuf_iterator<char>{other},
                         std::istreambuf_iterator<char>{});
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
// the directories of PATH. With `behind`, what would run cppmcache again is passed over.
std::optional<fs::path> findProgram(const std::string& name, bool behind = false) {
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
                if (behind && isCppmcache(candidate)) {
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
