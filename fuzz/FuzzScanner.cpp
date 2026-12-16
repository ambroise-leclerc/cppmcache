// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ambroise Leclerc
/**
 * @file FuzzScanner.cpp
 * @brief libFuzzer target: the scanner of headers for __has_include and the time macros.
 */
import std;
import cppmcache.store;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const auto probes = cppmcache::scanHeaderProbes({reinterpret_cast<const char*>(data), size});
    (void)probes.names.size();
    return 0;
}
