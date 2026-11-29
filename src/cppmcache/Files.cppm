// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ambroise Leclerc
/**
 * @file Files.cppm
 * @brief File operations that the standard library cannot express: cloning, and atomic appends.
 */
module;

#ifdef _WIN32
    #define WIN32_LEAN_AND_MEAN
    #define NOMINMAX
    #include <windows.h>
#else
    #include <fcntl.h>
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

}  // namespace cppmcache
