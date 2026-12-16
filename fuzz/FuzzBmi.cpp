// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ambroise Leclerc
/**
 * @file FuzzBmi.cpp
 * @brief libFuzzer target: the ELF reader of GCC's BMIs.
 */
import std;
import cppmcache.bmi;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    (void)cppmcache::gccInterfaceDigest({reinterpret_cast<const char*>(data), size});
    return 0;
}
