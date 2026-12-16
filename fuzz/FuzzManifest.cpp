// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ambroise Leclerc
/**
 * @file FuzzManifest.cpp
 * @brief libFuzzer target: the manifest of a key, which the disk and the server hand back, and the
 * record of the key of an object, which the disk does.
 */
import std;
import cppmcache.cache;
import cppmcache.explain;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const std::string_view input{reinterpret_cast<const char*>(data), size};
    (void)cppmcache::decodeManifest(input);
    (void)cppmcache::decodeRecord(input);
    return 0;
}
