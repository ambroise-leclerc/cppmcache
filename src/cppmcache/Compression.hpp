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

// Decompresses zstd frames into `output`, which holds `capacity` bytes. Returns the size written,
// or -1 if the input is not valid zstd or does not fit.
long long decompress(const char* input, unsigned long long size, char* output, unsigned long long capacity) noexcept;

}  // namespace cppmcache::compression
