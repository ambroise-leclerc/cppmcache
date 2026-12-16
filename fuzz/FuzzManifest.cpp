// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ambroise Leclerc
/**
 * @file FuzzManifest.cpp
 * @brief libFuzzer target: the manifest of a key, which the disk and the server hand back.
 */
import std;
import cppmcache.cache;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    (void)cppmcache::decodeManifest({reinterpret_cast<const char*>(data), size});
    return 0;
}
