// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ambroise Leclerc
/**
 * @file Sha256Blocks.hpp
 * @brief SHA-256 compression with the processor's SHA instructions, behind a boundary free of library headers.
 *
 * The instructions are reached through the compiler's intrinsics headers, which include parts of
 * the C and C++ standard libraries. The modules of cppmcache use `import std;` and must not also
 * include those, so the code lives in one classic translation unit (Sha256Blocks.cpp) and is
 * reached through this header, which includes nothing and uses built-in types only.
 */
#pragma once

namespace cppmcache::sha256 {

// Whether this processor has SHA-256 instructions that this build of cppmcache can use.
bool accelerated() noexcept;

// Compresses `blocks` consecutive 64-byte blocks of `data` into `state`, the eight words of the
// hash in the order of FIPS 180-4. Only to be called when accelerated() is true.
void compressBlocks(unsigned int* state, const unsigned char* data, unsigned long long blocks) noexcept;

}  // namespace cppmcache::sha256
