// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ambroise Leclerc
/**
 * @file FuzzZstd.cpp
 * @brief libFuzzer target: the decompression of the blobs a server sends compressed, and of the
 * compressed blobs of the local cache.
 */
#include "Compression.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdlib>

namespace {

struct Buffer {
    char*              data     = nullptr;
    unsigned long long capacity = 0;
};

char* grow(void* owner, unsigned long long size) noexcept {
    auto* buffer = static_cast<Buffer*>(owner);
    char* bigger = static_cast<char*>(std::realloc(buffer->data, size));
    if (bigger != nullptr) {
        buffer->data     = bigger;
        buffer->capacity = size;
    }
    return bigger;
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    Buffer buffer;
    // The limit of a blob as the client sets it, at most: a frame that claims more is refused.
    (void)cppmcache::compression::decompress(reinterpret_cast<const char*>(data), size, 1ULL << 24, grow, &buffer);
    // A local blob: the size its frames record is checked before anything is decompressed.
    const char*     input   = reinterpret_cast<const char*>(data);
    const long long content = cppmcache::compression::frameContentSize(input, size);
    if (content >= 0 && content <= (1LL << 24) && grow(&buffer, static_cast<unsigned long long>(content) + 1) != nullptr) {
        (void)cppmcache::compression::unpack(input, size, buffer.data, static_cast<unsigned long long>(content));
    }
    std::free(buffer.data);
    return 0;
}
