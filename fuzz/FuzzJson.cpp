// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ambroise Leclerc
/**
 * @file FuzzJson.cpp
 * @brief libFuzzer target: the JSON parser, and the readers of the reports that are JSON.
 */
import std;
import cppmcache.json;
import cppmcache.driver;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    using namespace cppmcache;
    const std::string_view input{reinterpret_cast<const char*>(data), size};
    (void)parseJson(input);
    (void)parseSourceDependencies(input);
    return 0;
}
