// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ambroise Leclerc
/**
 * @file Compression.hpp
 * @brief zstd compression of the local and remote caches' blobs, behind a boundary free of library
 * headers.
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

// What a local blob is stored as: one zstd frame for every 4 MiB of content, each with a checksum,
// so that the frames of a large BMI can be decompressed side by side. Concatenated frames are a
// valid zstd stream.

// The largest size that pack() can produce from `size` bytes.
unsigned long long packBound(unsigned long long size) noexcept;

// Compresses into `output`, which holds `capacity` bytes. Returns the size written, or -1 on
// failure.
long long pack(const char* input, unsigned long long size, char* output, unsigned long long capacity, int level) noexcept;

// The size of the content of `input` if it is whole frames that record theirs, and nothing else, or
// -1: a file cut inside a frame, or followed by anything, is not. One cut between two frames gives
// a smaller size than the content had. Nothing is decompressed.
long long frameContentSize(const char* input, unsigned long long size) noexcept;

// Decompresses into `output`, whose `capacity` is the size the frames record, several frames at a
// time: the size of the output, or -1 for a damaged frame or one whose checksum does not match.
long long unpack(const char* input, unsigned long long size, char* output, unsigned long long capacity) noexcept;

// Writes `size` bytes at `offset` of a file; false if it cannot. Called by several threads at once.
using Write = bool (*)(void* owner, unsigned long long offset, const char* data, unsigned long long size) noexcept;

// As unpack(), into a file: each frame is written as soon as it is decompressed, by the thread that did it,
// so that the content is never whole in memory. -2 if a write failed, or for want of memory.
long long unpackTo(const char* input, unsigned long long size, unsigned long long capacity, Write write, void* owner) noexcept;

// Asks the caller for a buffer of `size` bytes that keeps what the previous one held; null if
// there is none.
using Grow = char* (*)(void* owner, unsigned long long size) noexcept;

// Decompresses zstd frames into a buffer that `grow` enlarges as the output grows, never beyond
// `limit` bytes, so that the memory follows what the input really holds. Returns the size written,
// or -1 if the input is not valid zstd, decompresses to more than `limit` bytes, or no buffer was
// given.
long long decompress(const char* input, unsigned long long size, unsigned long long limit, Grow grow, void* owner) noexcept;

}  // namespace cppmcache::compression
