// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ambroise Leclerc
/**
 * @file Sha256Blocks.cpp
 * @brief SHA-256 compression with the SHA extensions of x86-64 and the SHA2 instructions of ARMv8.
 *
 * Both follow the structure of the processor vendors' published examples: four rounds per step,
 * the message schedule computed four words at a time. The portable implementation in Hash.cppm
 * remains the reference; the unit tests compare the two.
 */
#include "Sha256Blocks.hpp"

#if defined(__x86_64__) || defined(_M_X64)
    #define CPPMCACHE_SHA_X86 1
    #include <immintrin.h>
    #if defined(_MSC_VER) && !defined(__clang__)
        #include <intrin.h>
    #else
        #include <cpuid.h>
    #endif
#elif (defined(__aarch64__) || defined(_M_ARM64)) && defined(__ARM_FEATURE_SHA2)
    #define CPPMCACHE_SHA_ARM 1
    #include <arm_neon.h>
#endif

namespace cppmcache::sha256 {

namespace {

alignas(16) constexpr unsigned int roundConstants[64]{
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74,
    0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d,
    0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e,
    0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5,
    0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

#if defined(CPPMCACHE_SHA_X86)

    #if defined(_MSC_VER) && !defined(__clang__)
        #define CPPMCACHE_SHA_TARGET
    #else
        #define CPPMCACHE_SHA_TARGET __attribute__((target("sha,ssse3,sse4.1")))
    #endif

// SHA, SSSE3 (byte shuffle) and SSE4.1 (blend), from CPUID leaves 1 and 7.
bool detect() noexcept {
    unsigned int leaf1[4]{};
    unsigned int leaf7[4]{};
    #if defined(_MSC_VER) && !defined(__clang__)
    int registers[4]{};
    __cpuid(registers, 0);
    if (registers[0] < 7) {
        return false;
    }
    __cpuidex(registers, 1, 0);
    for (int i = 0; i < 4; ++i) {
        leaf1[i] = static_cast<unsigned int>(registers[i]);
    }
    __cpuidex(registers, 7, 0);
    for (int i = 0; i < 4; ++i) {
        leaf7[i] = static_cast<unsigned int>(registers[i]);
    }
    #else
    if (__get_cpuid_max(0, nullptr) < 7) {
        return false;
    }
    __cpuid_count(1, 0, leaf1[0], leaf1[1], leaf1[2], leaf1[3]);
    __cpuid_count(7, 0, leaf7[0], leaf7[1], leaf7[2], leaf7[3]);
    #endif
    const bool ssse3 = (leaf1[2] & (1u << 9)) != 0;
    const bool sse41 = (leaf1[2] & (1u << 19)) != 0;
    const bool sha   = (leaf7[1] & (1u << 29)) != 0;
    return ssse3 && sse41 && sha;
}

CPPMCACHE_SHA_TARGET void compress(unsigned int* state, const unsigned char* data, unsigned long long blocks) noexcept {
    // Big-endian words of the message, from the bytes of a block.
    const __m128i byteSwap = _mm_set_epi64x(0x0c0d0e0f08090a0bLL, 0x0405060700010203LL);

    // The instructions work on the state as two halves, ABEF and CDGH.
    __m128i shuffled = _mm_shuffle_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(state)), 0xB1);      // CDAB
    __m128i cdgh     = _mm_shuffle_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(state + 4)), 0x1B);  // EFGH
    __m128i abef     = _mm_alignr_epi8(shuffled, cdgh, 8);
    cdgh             = _mm_blend_epi16(cdgh, shuffled, 0xF0);

    for (; blocks > 0; --blocks, data += 64) {
        const __m128i abefSaved = abef;
        const __m128i cdghSaved = cdgh;
        __m128i       words[4];  // the last sixteen words of the schedule, four per vector
        for (unsigned long long step = 0; step < 16; ++step) {
            __m128i& current = words[step % 4];
            if (step < 4) {
                current = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(data + 16 * step)), byteSwap);
            } else {
                // w[t] = σ1(w[t-2]) + w[t-7] + σ0(w[t-15]) + w[t-16], for four values of t.
                const __m128i& minus4  = words[(step + 3) % 4];
                const __m128i& minus8  = words[(step + 2) % 4];
                const __m128i  partial = _mm_add_epi32(_mm_sha256msg1_epu32(current, words[(step + 1) % 4]), _mm_alignr_epi8(minus4, minus8, 4));
                current                = _mm_sha256msg2_epu32(partial, minus4);
            }
            __m128i message = _mm_add_epi32(current, _mm_load_si128(reinterpret_cast<const __m128i*>(roundConstants + 4 * step)));
            cdgh            = _mm_sha256rnds2_epu32(cdgh, abef, message);
            message         = _mm_shuffle_epi32(message, 0x0E);
            abef            = _mm_sha256rnds2_epu32(abef, cdgh, message);
        }
        abef = _mm_add_epi32(abef, abefSaved);
        cdgh = _mm_add_epi32(cdgh, cdghSaved);
    }

    shuffled = _mm_shuffle_epi32(abef, 0x1B);                                                     // FEBA
    cdgh     = _mm_shuffle_epi32(cdgh, 0xB1);                                                     // DCHG
    _mm_storeu_si128(reinterpret_cast<__m128i*>(state), _mm_blend_epi16(shuffled, cdgh, 0xF0));   // DCBA
    _mm_storeu_si128(reinterpret_cast<__m128i*>(state + 4), _mm_alignr_epi8(cdgh, shuffled, 8));  // HGFE
}

#elif defined(CPPMCACHE_SHA_ARM)

// Every ARMv8 processor this build targets has the instructions: the compiler was told so.
bool detect() noexcept {
    return true;
}

void compress(unsigned int* state, const unsigned char* data, unsigned long long blocks) noexcept {
    uint32x4_t abcd = vld1q_u32(state);
    uint32x4_t efgh = vld1q_u32(state + 4);
    for (; blocks > 0; --blocks, data += 64) {
        const uint32x4_t abcdSaved = abcd;
        const uint32x4_t efghSaved = efgh;
        uint32x4_t       words[4];  // the last sixteen words of the schedule, four per vector
        for (unsigned long long step = 0; step < 16; ++step) {
            uint32x4_t& current = words[step % 4];
            if (step < 4) {
                current = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(data + 16 * step)));
            } else {
                current = vsha256su1q_u32(vsha256su0q_u32(current, words[(step + 1) % 4]), words[(step + 2) % 4], words[(step + 3) % 4]);
            }
            const uint32x4_t message = vaddq_u32(current, vld1q_u32(roundConstants + 4 * step));
            const uint32x4_t before  = abcd;
            abcd                     = vsha256hq_u32(abcd, efgh, message);
            efgh                     = vsha256h2q_u32(efgh, before, message);
        }
        abcd = vaddq_u32(abcd, abcdSaved);
        efgh = vaddq_u32(efgh, efghSaved);
    }
    vst1q_u32(state, abcd);
    vst1q_u32(state + 4, efgh);
}

#else

bool detect() noexcept {
    return false;
}

void compress(unsigned int*, const unsigned char*, unsigned long long) noexcept {}

#endif

}  // namespace

bool accelerated() noexcept {
    static const bool available = detect();
    return available;
}

void compressBlocks(unsigned int* state, const unsigned char* data, unsigned long long blocks) noexcept {
    compress(state, data, blocks);
}

}  // namespace cppmcache::sha256
