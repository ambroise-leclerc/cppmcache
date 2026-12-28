// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ambroise Leclerc
/**
 * @file Files.cppm
 * @brief File operations that the standard library cannot express: cloning, atomic appends, locks, and
 * what a file is in one call.
 */
module;

#ifdef _WIN32
    #define WIN32_LEAN_AND_MEAN
    #define NOMINMAX
    #include <windows.h>
#else
    #include <errno.h>
    #include <fcntl.h>
    #include <sys/file.h>
    #include <sys/stat.h>
    #include <unistd.h>
    #if defined(__linux__)
        #include <linux/fs.h>
        #include <sys/ioctl.h>
    #elif defined(__APPLE__)
        #include <sys/attr.h>
        #include <sys/clonefile.h>
    #endif
#endif

export module cppmcache.files;

import std;

namespace fs = std::filesystem;

export namespace cppmcache {

// What a path leads to, symbolic links followed, asked of the system once: a hit asks it of thousands
// of paths, and std::filesystem makes one call for each answer.
struct PathState {
    enum class Kind { absent, regular, directory, other, unknown };  // unknown: it could not be inspected
    Kind          kind     = Kind::unknown;
    std::uint64_t size     = 0;
    std::int64_t  modified = 0;  // in nanoseconds, on the scale of currentFileTime()
};

// The present time, as a file written now would be dated.
std::int64_t currentFileTime() {
#ifdef _WIN32
    const auto now = fs::file_time_type::clock::now().time_since_epoch();
#else
    const auto now = std::chrono::system_clock::now().time_since_epoch();
#endif
    return std::chrono::duration_cast<std::chrono::nanoseconds>(now).count();
}

PathState pathState(const std::string& path) {
    PathState state;
#ifdef _WIN32
    // One query answers for a plain file or directory, without opening it: std::filesystem makes one
    // for each of the three answers, and opens the file for some. Links, long paths and errors other
    // than "not there" are left to it.
    if (path.size() < MAX_PATH - 12) {
        WIN32_FILE_ATTRIBUTE_DATA data{};
        if (::GetFileAttributesExW(fs::path{path}.c_str(), GetFileExInfoStandard, &data) != 0) {
            if ((data.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE)) == 0) {
                if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
                    state.kind = PathState::Kind::directory;
                    return state;
                }
                // The date on the scale of fs::file_time_type, which counts the same ticks of 100 ns.
                const std::uint64_t ticks = (std::uint64_t{data.ftLastWriteTime.dwHighDateTime} << 32U) | data.ftLastWriteTime.dwLowDateTime;
                state.kind                = PathState::Kind::regular;
                state.size                = (std::uint64_t{data.nFileSizeHigh} << 32U) | data.nFileSizeLow;
                state.modified            = static_cast<std::int64_t>(ticks * 100U);
                return state;
            }
        } else if (const auto problem = ::GetLastError(); problem == ERROR_FILE_NOT_FOUND || problem == ERROR_PATH_NOT_FOUND) {
            state.kind = PathState::Kind::absent;
            return state;
        }
    }
    std::error_code error;
    const auto      status = fs::status(path, error);
    if (status.type() == fs::file_type::not_found) {
        state.kind = PathState::Kind::absent;
    } else if (error) {
        state.kind = PathState::Kind::unknown;
    } else if (status.type() == fs::file_type::regular) {
        state.size     = fs::file_size(path, error);
        state.modified = std::chrono::duration_cast<std::chrono::nanoseconds>(fs::last_write_time(path, error).time_since_epoch()).count();
        state.kind     = error ? PathState::Kind::unknown : PathState::Kind::regular;
    } else {
        state.kind = status.type() == fs::file_type::directory ? PathState::Kind::directory : PathState::Kind::other;
    }
#else
    struct stat found{};
    if (::stat(path.c_str(), &found) != 0) {
        state.kind = errno == ENOENT || errno == ENOTDIR ? PathState::Kind::absent : PathState::Kind::unknown;
        return state;
    }
    #ifdef __APPLE__
    const auto& modified = found.st_mtimespec;
    #else
    const auto& modified = found.st_mtim;
    #endif
    state.kind     = S_ISREG(found.st_mode) ? PathState::Kind::regular : S_ISDIR(found.st_mode) ? PathState::Kind::directory : PathState::Kind::other;
    state.size     = static_cast<std::uint64_t>(found.st_size);
    state.modified = static_cast<std::int64_t>(modified.tv_sec) * 1'000'000'000 + modified.tv_nsec;
#endif
    return state;
}

// The path as Windows takes it at any length. Without that form, a name of 260 characters or more is
// refused unless both the machine and the program opt in to long ones. A shorter one, and any on another
// system, is returned as it is.
fs::path extendedPath(const fs::path& path) {
#ifdef _WIN32
    std::error_code error;
    const fs::path  absolute = fs::absolute(path, error).lexically_normal().make_preferred();
    // The room that a directory must leave for a short name.
    if (error || (absolute.native().size() < MAX_PATH - 12 && path.native().size() < MAX_PATH - 12)) {
        return path;
    }
    const std::wstring_view text{absolute.native()};
    if (text.starts_with(LR"(\\?\)") || text.starts_with(LR"(\\.\)")) {
        return path;
    }
    return text.starts_with(LR"(\\)") ? fs::path{LR"(\\?\UNC\)"}.concat(text.substr(2)) : fs::path{LR"(\\?\)"}.concat(text);
#else
    return path;
#endif
}

// A name beside `file`, on the same volume, for a file that will replace it or be put back in its place:
// its own name with `suffix`, or a short one where that would be longer than a file system takes.
fs::path siblingPath(const fs::path& file, std::string_view suffix) {
    constexpr std::size_t longestName = 200;  // of the 255 that most file systems allow
    fs::path              name        = file.filename();
    if (name.native().size() > longestName) {
        name = "cppmcache";
    }
    name += suffix;
    return extendedPath(file.parent_path() / name);
}

// pathState() for a series of questions about many names in few directories, which the places where a
// header could shadow another are. On Windows, where each question is dear and dearer with a virus
// scanner, a directory asked about often is listed once, and the names it does not hold are absent
// without a further question. A name it does hold is still asked about. Elsewhere, pathState() itself.
class Listings {
public:
    PathState state(const std::string& path) {
#ifdef _WIN32
        const auto separator = path.find_last_of("/\\");
        // What a listing does not answer: a name that another spelling reaches (a short name, a trailing
        // dot or space), and one whose case is folded by the table of the volume.
        if (separator != std::string::npos && separator > 0 && separator + 1 < path.size()) {
            const std::string_view name = std::string_view{path}.substr(separator + 1);
            if (std::ranges::all_of(name,
                                    [](char c) {
                                        return c > 0x20 && c < 0x7f && c != '~';
                                    })
                && name.back() != '.') {
                Directory& directory = directories_[path.substr(0, separator)];
                if (!directory.names && !directory.unlisted && ++directory.asked > questionsBeforeListing) {
                    list(path.substr(0, separator), directory);
                }
                if (directory.names && !directory.names->contains(folded(name))) {
                    return PathState{.kind = PathState::Kind::absent};
                }
            }
        }
#endif
        return pathState(path);
    }

#ifdef _WIN32
private:
    static constexpr int questionsBeforeListing = 3;
    struct Directory {
        int                                            asked    = 0;
        bool                                           unlisted = false;  // it could not be listed
        std::optional<std::unordered_set<std::string>> names;             // folded
    };

    static std::string folded(std::string_view name) {
        std::string lower{name};
        for (char& c : lower) {
            c = c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
        }
        return lower;
    }

    static void list(const std::string& path, Directory& directory) {
        const fs::path   pattern = fs::path{path + "/"} / "*";
        WIN32_FIND_DATAW found{};
        const HANDLE     search = ::FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &found, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
        if (search == INVALID_HANDLE_VALUE) {
            // A directory that is not there holds no name.
            if (const auto problem = ::GetLastError(); problem == ERROR_PATH_NOT_FOUND) {
                directory.names.emplace();
            } else {
                directory.unlisted = true;
            }
            return;
        }
        std::unordered_set<std::string> names;
        bool                            beyondAscii = false;
        do {
            // The volume may take a name beyond ASCII for one in ASCII (the long s for s): such a
            // directory is not answered from its listing.
            const std::wstring_view wide{found.cFileName};
            if (std::ranges::any_of(wide, [](wchar_t c) {
                    return c >= 0x80;
                })) {
                beyondAscii = true;
                break;
            }
            std::string narrow;
            std::ranges::transform(wide, std::back_inserter(narrow), [](wchar_t c) {
                return static_cast<char>(c);
            });
            names.insert(folded(narrow));
        } while (::FindNextFileW(search, &found) != 0);
        if (!beyondAscii && ::GetLastError() == ERROR_NO_MORE_FILES) {
            directory.names = std::move(names);
        } else {
            directory.unlisted = true;
        }
        ::FindClose(search);
    }

    std::unordered_map<std::string, Directory> directories_;
#endif
};

// Creates `destination`, which must not exist, as a clone of `source`: a copy that shares the
// source's data until either file is written, so that nothing is copied now. A hard link would
// cost as little, but a compiler that later rewrote the output in place would then rewrite the
// cached blob too. Returns false where the file system cannot clone (ext4, tmpfs, NTFS, or two
// different file systems); the caller then copies. Like a copy, a clone may keep the source's
// modification time (clonefile does): the caller sets the time it wants, as Store::casRestore does.
bool cloneFile(const fs::path& source, const fs::path& destination) {
#if defined(__linux__)
    const int input = ::open(source.c_str(), O_RDONLY | O_CLOEXEC);
    if (input < 0) {
        return false;
    }
    const int output = ::open(destination.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0666);
    if (output < 0) {
        ::close(input);
        return false;
    }
    const bool cloned = ::ioctl(output, FICLONE, input) == 0;
    ::close(input);
    ::close(output);
    std::error_code error;
    if (cloned) {
        // As a copy would: the clone gets the blob's permissions, not those of the umask.
        fs::permissions(destination, fs::status(source, error).permissions(), error);
    }
    if (!cloned || error) {
        fs::remove(destination, error);
        return false;
    }
    return true;
#elif defined(__APPLE__)
    return ::clonefile(source.c_str(), destination.c_str(), 0) == 0;
#else
    static_cast<void>(source);
    static_cast<void>(destination);
    return false;
#endif
}

// Appends `text` to a file in one write, creating the file if need be, so that concurrent appends
// from several processes all land whole. A stream opened in append mode does not ensure that on
// Windows: the C runtime moves to the end and then writes, and two processes can write at the same
// offset.
bool appendText(const fs::path& path, std::string_view text) {
#ifdef _WIN32
    // With FILE_APPEND_DATA and no FILE_WRITE_DATA, the system itself writes at the end of the file.
    const HANDLE file = ::CreateFileW(path.c_str(),
                                      FILE_APPEND_DATA,
                                      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                      nullptr,
                                      OPEN_ALWAYS,
                                      FILE_ATTRIBUTE_NORMAL,
                                      nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return false;
    }
    DWORD      written = 0;
    const auto size    = static_cast<DWORD>(text.size());
    const bool ok      = ::WriteFile(file, text.data(), size, &written, nullptr) != 0 && written == size;
    ::CloseHandle(file);
    return ok;
#else
    const int file = ::open(path.c_str(), O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0666);
    if (file < 0) {
        return false;
    }
    const bool ok = ::write(file, text.data(), text.size()) == static_cast<::ssize_t>(text.size());
    ::close(file);
    return ok;
#endif
}

// A new file that several threads write at once, each at its own place.
class ParallelOutput {
public:
    explicit ParallelOutput(const fs::path& path) {
#ifdef _WIN32
        handle_ = ::CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
#else
        handle_ = ::open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0666);
#endif
    }
    ParallelOutput(const ParallelOutput&)            = delete;
    ParallelOutput& operator=(const ParallelOutput&) = delete;
    ~ParallelOutput() {
        close();
    }

    bool isOpen() const {
        return handle_ != invalid;
    }

    bool write(std::uint64_t offset, std::string_view data) const noexcept {
        while (!data.empty()) {
            // A system may write less than it is asked to, and macOS refuses 2 GiB at once.
            const std::size_t piece = std::min(data.size(), std::size_t{1} << 30);
#ifdef _WIN32
            OVERLAPPED place{};
            place.Offset     = static_cast<DWORD>(offset);
            place.OffsetHigh = static_cast<DWORD>(offset >> 32);
            DWORD written    = 0;
            if (!::WriteFile(handle_, data.data(), static_cast<DWORD>(piece), &written, &place) || written == 0) {
                return false;
            }
#else
            const ::ssize_t written = ::pwrite(handle_, data.data(), piece, static_cast<::off_t>(offset));
            if (written < 0 && errno == EINTR) {
                continue;
            }
            if (written <= 0) {
                return false;
            }
#endif
            offset += static_cast<std::uint64_t>(written);
            data.remove_prefix(static_cast<std::size_t>(written));
        }
        return true;
    }

    // False if what was written may not be in the file, as some network file systems only say here.
    bool close() {
        if (handle_ == invalid) {
            return true;
        }
#ifdef _WIN32
        const bool closed = ::CloseHandle(handle_) != 0;
#else
        const bool closed = ::close(handle_) == 0;
#endif
        handle_ = invalid;
        return closed;
    }

private:
#ifdef _WIN32
    using Handle                       = HANDLE;
    static inline const Handle invalid = INVALID_HANDLE_VALUE;
#else
    using Handle                    = int;
    static constexpr Handle invalid = -1;
#endif
    Handle handle_ = invalid;
};

// An exclusive lock on a file, held until the object is destroyed. The system releases it when the
// process ends, however it ends, so a lock is never left behind by a process that was killed.
class FileLock {
public:
    // Locks `path`, creating the file if need be. Nothing if another process holds the lock.
    static std::optional<FileLock> tryAcquire(const fs::path& path) {
#ifdef _WIN32
        const HANDLE file = ::CreateFileW(path.c_str(),
                                          GENERIC_READ | GENERIC_WRITE,
                                          FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                          nullptr,
                                          OPEN_ALWAYS,
                                          FILE_ATTRIBUTE_NORMAL,
                                          nullptr);
        if (file == INVALID_HANDLE_VALUE) {
            return std::nullopt;
        }
        OVERLAPPED whole{};
        if (!::LockFileEx(file, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, MAXDWORD, MAXDWORD, &whole)) {
            ::CloseHandle(file);
            return std::nullopt;
        }
        return FileLock{file};
#else
        const int file = ::open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0666);
        if (file < 0) {
            return std::nullopt;
        }
        if (::flock(file, LOCK_EX | LOCK_NB) != 0) {
            ::close(file);
            return std::nullopt;
        }
        return FileLock{file};
#endif
    }

    FileLock(FileLock&& other) noexcept : handle_(std::exchange(other.handle_, invalid)) {}
    FileLock& operator=(FileLock&& other) noexcept {
        if (this != &other) {
            release();
            handle_ = std::exchange(other.handle_, invalid);
        }
        return *this;
    }
    FileLock(const FileLock&)            = delete;
    FileLock& operator=(const FileLock&) = delete;
    ~FileLock() {
        release();
    }

private:
#ifdef _WIN32
    using Handle                       = HANDLE;
    static inline const Handle invalid = INVALID_HANDLE_VALUE;
#else
    using Handle                    = int;
    static constexpr Handle invalid = -1;
#endif

    explicit FileLock(Handle handle) : handle_(handle) {}

    // Closing the file releases the lock.
    void release() {
        if (handle_ != invalid) {
#ifdef _WIN32
            ::CloseHandle(handle_);
#else
            ::close(handle_);
#endif
            handle_ = invalid;
        }
    }

    Handle handle_;
};

}  // namespace cppmcache
