// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ambroise Leclerc
/**
 * @file Compression.cpp
 * @brief zstd (https://github.com/facebook/zstd) for the remote cache.
 */
#include "Compression.hpp"

#include <zstd.h>

namespace cppmcache::compression {

bool available() noexcept {
    return true;
}

unsigned long long bound(unsigned long long size) noexcept {
    return ZSTD_compressBound(static_cast<size_t>(size));
}

long long compress(const char* input, unsigned long long size, char* output, unsigned long long capacity, int level) noexcept {
    const size_t written = ZSTD_compress(output, static_cast<size_t>(capacity), input, static_cast<size_t>(size), level);
    return ZSTD_isError(written) != 0U ? -1 : static_cast<long long>(written);
}

long long decompress(const char* input, unsigned long long size, char* output, unsigned long long capacity) noexcept {
    // Frames that do not record their content size are decoded too, within the capacity.
    const size_t written = ZSTD_decompress(output, static_cast<size_t>(capacity), input, static_cast<size_t>(size));
    return ZSTD_isError(written) != 0U ? -1 : static_cast<long long>(written);
}

}  // namespace cppmcache::compression
