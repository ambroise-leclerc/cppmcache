// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ambroise Leclerc
/**
 * @file Compression.hpp
 * @brief zstd compression of the remote cache's blobs, behind a boundary free of library headers.
 *
 * Like RemoteTransport.hpp: zstd's header lives in one classic translation unit (Compression.cpp),
 * reached through declarations that use built-in types only.
 */
#pragma once

namespace cppmcache::compression {

// Whether this build can compress at all.
bool available() noexcept;

// The largest size that compressing `size` bytes can produce.
unsigned long long bound(unsigned long long size) noexcept;

// Compresses into `output`, which holds `capacity` bytes, as one zstd frame. Returns the size
// written, or -1 on failure.
long long compress(const char* input, unsigned long long size, char* output, unsigned long long capacity, int level) noexcept;

// Asks the caller for a buffer of `size` bytes that keeps what the previous one held; null if
// there is none.
using Grow = char* (*)(void* owner, unsigned long long size) noexcept;

// Decompresses zstd frames into a buffer that `grow` enlarges as the output grows, never beyond
// `limit` bytes, so that the memory follows what the input really holds. Returns the size written,
// or -1 if the input is not valid zstd, decompresses to more than `limit` bytes, or no buffer was
// given.
long long decompress(const char* input, unsigned long long size, unsigned long long limit, Grow grow, void* owner) noexcept;

}  // namespace cppmcache::compression
