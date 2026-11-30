// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ambroise Leclerc
/**
 * @file GlibcCompat.cpp
 * @brief Definitions that let the released Linux binary run with glibc 2.35.
 *
 * The binary is built with GCC 16.1 in a Debian image whose glibc is 2.41, and links libstdc++
 * statically. That libstdc++ was compiled against glibc 2.38 or later, so it calls the C23 variants
 * of the `strto*` functions, which glibc 2.38 introduced, and `arc4random`, which glibc 2.36 did.
 * Defined in the executable, these symbols are resolved here instead of in the C library, and the
 * binary no longer requires those versions: it runs on Ubuntu 22.04 (glibc 2.35).
 *
 * Built only with CPPMCACHE_GLIBC_COMPAT, which the release workflow sets.
 */
#include <cerrno>
#include <cstddef>
#include <cstdint>

#include <sys/random.h>

// The functions glibc has always exported under these names for its own macros: they are what
// `strtol` and the others were before 2.38, with no `0b` prefix. Declared here, because the headers
// no longer do.
// The names are glibc's, reserved and not in this project's style: that is the point.
// NOLINTBEGIN(bugprone-reserved-identifier,readability-identifier-naming)
extern "C" {
long               __strtol_internal(const char* text, char** end, int base, int group);
unsigned long      __strtoul_internal(const char* text, char** end, int base, int group);
long long          __strtoll_internal(const char* text, char** end, int base, int group);
unsigned long long __strtoull_internal(const char* text, char** end, int base, int group);

// The C23 functions accept a `0b` prefix in base 0 or 2. Nothing in cppmcache parses such a number
// through them, so the former behaviour is enough.
long __isoc23_strtol(const char* text, char** end, int base) {
    return __strtol_internal(text, end, base, 0);
}
unsigned long __isoc23_strtoul(const char* text, char** end, int base) {
    return __strtoul_internal(text, end, base, 0);
}
long long __isoc23_strtoll(const char* text, char** end, int base) {
    return __strtoll_internal(text, end, base, 0);
}
unsigned long long __isoc23_strtoull(const char* text, char** end, int base) {
    return __strtoull_internal(text, end, base, 0);
}

// std::random_device uses it. getrandom() is in glibc since 2.25.
std::uint32_t arc4random() {
    std::uint32_t value  = 0;
    auto*         bytes  = reinterpret_cast<unsigned char*>(&value);
    std::size_t   filled = 0;
    while (filled < sizeof(value)) {
        const auto count = ::getrandom(bytes + filled, sizeof(value) - filled, 0);
        if (count > 0) {
            filled += static_cast<std::size_t>(count);
        } else if (errno != EINTR) {
            break;
        }
    }
    return value;
}
}
// NOLINTEND(bugprone-reserved-identifier,readability-identifier-naming)
