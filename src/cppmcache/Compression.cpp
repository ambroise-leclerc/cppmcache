// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ambroise Leclerc
/**
 * @file Compression.cpp
 * @brief zstd (https://github.com/facebook/zstd) for the local and remote caches.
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

long long pack(const char* input, unsigned long long size, char* output, unsigned long long capacity, int level) noexcept {
    ZSTD_CCtx* context = ZSTD_createCCtx();
    if (context == nullptr) {
        return -1;
    }
    ZSTD_CCtx_setParameter(context, ZSTD_c_compressionLevel, level);
    ZSTD_CCtx_setParameter(context, ZSTD_c_checksumFlag, 1);
    const size_t written = ZSTD_compress2(context, output, static_cast<size_t>(capacity), input, static_cast<size_t>(size));
    ZSTD_freeCCtx(context);
    return ZSTD_isError(written) != 0U ? -1 : static_cast<long long>(written);
}

long long frameContentSize(const char* input, unsigned long long size) noexcept {
    const size_t frame = ZSTD_findFrameCompressedSize(input, static_cast<size_t>(size));
    if (ZSTD_isError(frame) != 0U || frame != static_cast<size_t>(size)) {
        return -1;
    }
    const unsigned long long content = ZSTD_getFrameContentSize(input, static_cast<size_t>(size));
    if (content == ZSTD_CONTENTSIZE_UNKNOWN || content == ZSTD_CONTENTSIZE_ERROR) {
        return -1;
    }
    return static_cast<long long>(content);
}

long long unpack(const char* input, unsigned long long size, char* output, unsigned long long capacity) noexcept {
    const size_t written = ZSTD_decompress(output, static_cast<size_t>(capacity), input, static_cast<size_t>(size));
    return ZSTD_isError(written) != 0U ? -1 : static_cast<long long>(written);
}

long long decompress(const char* input, unsigned long long size, unsigned long long limit, Grow grow, void* owner) noexcept {
    ZSTD_DCtx* context = ZSTD_createDCtx();
    if (context == nullptr) {
        return -1;
    }
    // One byte beyond the limit tells an output that exceeds it.
    const unsigned long long ceiling  = limit + 1;
    unsigned long long       capacity = ceiling < 65536 ? ceiling : 65536;
    char*                    output   = grow(owner, capacity);
    ZSTD_inBuffer            in{input, static_cast<size_t>(size), 0};
    ZSTD_outBuffer           out{output, static_cast<size_t>(capacity), 0};
    long long                result = -1;
    while (output != nullptr) {
        const size_t left = ZSTD_decompressStream(context, &out, &in);
        if (ZSTD_isError(left) != 0U) {
            break;
        }
        if (left == 0 && in.pos == in.size) {
            // Every frame is complete and the input is consumed.
            result = out.pos <= limit ? static_cast<long long>(out.pos) : -1;
            break;
        }
        if (out.pos < out.size) {
            if (in.pos == in.size) {
                break;  // a frame is truncated
            }
            continue;
        }
        if (capacity == ceiling) {
            break;  // more than the limit
        }
        capacity = capacity > ceiling / 2 ? ceiling : capacity * 2;
        output   = grow(owner, capacity);
        out.dst  = output;
        out.size = static_cast<size_t>(capacity);
    }
    ZSTD_freeDCtx(context);
    return result;
}

}  // namespace cppmcache::compression
