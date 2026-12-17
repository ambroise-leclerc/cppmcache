// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ambroise Leclerc
/**
 * @file Compression.cpp
 * @brief zstd (https://github.com/facebook/zstd) for the local and remote caches.
 */
#include "Compression.hpp"

#include <algorithm>
#include <atomic>
#include <memory>
#include <new>
#include <thread>
#include <vector>

#include <zstd.h>

namespace cppmcache::compression {
namespace {

// The content of one frame of a local blob.
constexpr unsigned long long blockSize = 4ULL << 20;

// More threads than this gain nothing on the largest BMIs, and a build keeps the processors busy.
constexpr unsigned mostThreads = 8;

struct Frame {
    const char* input;
    size_t      size;
    size_t      at;  // where its content goes
    size_t      content;
};

// Gives every frame of `input` to `visit`: the size of their content, or -1 if `input` is anything
// but whole frames that record it, or `visit` refuses one.
template <class Visit>
long long forEachFrame(const char* input, unsigned long long size, Visit visit) {
    size_t             left  = static_cast<size_t>(size);
    unsigned long long total = 0;
    while (left > 0) {
        const size_t frame = ZSTD_findFrameCompressedSize(input, left);
        if (ZSTD_isError(frame) != 0U) {
            return -1;
        }
        const unsigned long long content = ZSTD_getFrameContentSize(input, left);
        if (content == ZSTD_CONTENTSIZE_UNKNOWN || content == ZSTD_CONTENTSIZE_ERROR || content > (1ULL << 62) - total
            || !visit(Frame{input, frame, static_cast<size_t>(total), static_cast<size_t>(content)})) {
            return -1;
        }
        total += content;
        input += frame;
        left  -= frame;
    }
    return size == 0 ? -1 : static_cast<long long>(total);
}

}  // namespace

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

unsigned long long packBound(unsigned long long size) noexcept {
    const unsigned long long rest = size % blockSize;
    return size / blockSize * ZSTD_compressBound(blockSize) + (rest != 0 || size == 0 ? ZSTD_compressBound(static_cast<size_t>(rest)) : 0);
}

long long pack(const char* input, unsigned long long size, char* output, unsigned long long capacity, int level) noexcept {
    ZSTD_CCtx* context = ZSTD_createCCtx();
    if (context == nullptr) {
        return -1;
    }
    ZSTD_CCtx_setParameter(context, ZSTD_c_compressionLevel, level);
    ZSTD_CCtx_setParameter(context, ZSTD_c_checksumFlag, 1);
    unsigned long long read    = 0;
    unsigned long long written = 0;
    bool               failed  = false;
    do {
        const auto   block = static_cast<size_t>(std::min(blockSize, size - read));
        const size_t frame = ZSTD_compress2(context, output + written, static_cast<size_t>(capacity - written), input + read, block);
        failed             = ZSTD_isError(frame) != 0U;
        read              += block;
        written           += failed ? 0 : frame;
    } while (!failed && read < size);
    ZSTD_freeCCtx(context);
    return failed ? -1 : static_cast<long long>(written);
}

long long frameContentSize(const char* input, unsigned long long size) noexcept {
    return forEachFrame(input, size, [](const Frame&) {
        return true;
    });
}

namespace {

// Runs `work(frame)` for each frame of `input`, several at a time, and returns the size of the content, -1 if
// the frames are damaged or hold more than `capacity` bytes, or the first answer of `work` that is not 0.
template <typename Work>
long long inParallel(const char* input, unsigned long long size, unsigned long long capacity, const Work& work) noexcept {
    try {
        std::vector<Frame> frames;
        const long long    total = forEachFrame(input, size, [&](const Frame& frame) {
            if (frame.at + frame.content > capacity) {
                return false;
            }
            frames.push_back(frame);
            return true;
        });
        if (total < 0) {
            return -1;
        }
        std::atomic<size_t>    next{0};
        std::atomic<long long> problem{0};
        const auto             some = [&]() noexcept {
            auto local = work();
            for (size_t i = next++; i < frames.size() && problem == 0; i = next++) {
                if (const long long answer = local(frames[i]); answer != 0) {
                    problem = answer;
                }
            }
        };
        {
            const size_t              threads = std::min<size_t>(frames.size(), std::clamp(std::thread::hardware_concurrency(), 1U, mostThreads));
            std::vector<std::jthread> helpers;
            for (bool more = true; more && helpers.size() + 1 < threads;) {
                try {
                    helpers.emplace_back(some);
                } catch (...) {
                    // No thread to be had: this one decompresses what the others do not take.
                    more = false;
                }
            }
            some();
        }
        return problem != 0 ? problem.load() : total;
    } catch (...) {
        return -1;
    }
}

}  // namespace

long long unpack(const char* input, unsigned long long size, char* output, unsigned long long capacity) noexcept {
    return inParallel(input, size, capacity, [&]() noexcept {
        return [&](const Frame& frame) noexcept -> long long {
            return ZSTD_decompress(output + frame.at, frame.content, frame.input, frame.size) == frame.content ? 0 : -1;
        };
    });
}

long long unpackTo(const char* input, unsigned long long size, unsigned long long capacity, Write write, void* owner) noexcept {
    return inParallel(input, size, capacity, [&]() noexcept {
        // One buffer for each thread, which every frame it takes goes through.
        return [&, buffer = std::unique_ptr<char[]>{}, room = 0ULL](const Frame& frame) mutable noexcept -> long long {
            if (!buffer || room < frame.content) {
                // A frame may be empty, and is checked like any other.
                buffer.reset(new (std::nothrow) char[frame.content + 1]);
                room = buffer ? frame.content : 0;
                if (!buffer) {
                    return -2;
                }
            }
            if (ZSTD_decompress(buffer.get(), frame.content, frame.input, frame.size) != frame.content) {
                return -1;
            }
            return write(owner, frame.at, buffer.get(), frame.content) ? 0 : -2;
        };
    });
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
