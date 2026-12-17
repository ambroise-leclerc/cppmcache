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
#include <cstring>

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

struct Expected {
    const char*        data = nullptr;
    unsigned long long size = 0;
};

bool sameAsExpected(void* owner, unsigned long long offset, const char* data, unsigned long long size) noexcept {
    const auto* expected = static_cast<const Expected*>(owner);
    if (expected == nullptr) {
        return true;
    }
    return offset <= expected->size && size <= expected->size - offset && std::memcmp(expected->data + offset, data, size) == 0;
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
        const auto capacity = static_cast<unsigned long long>(content);
        const auto whole    = cppmcache::compression::unpack(input, size, buffer.data, capacity);
        // Written frame by frame, the content is the same, and nothing is written outside it.
        Expected   expected{buffer.data, capacity};
        const auto written = cppmcache::compression::unpackTo(input, size, capacity, sameAsExpected, whole >= 0 ? &expected : nullptr);
        if (whole >= 0 && written != whole) {
            std::abort();
        }
    }
    std::free(buffer.data);
    return 0;
}
