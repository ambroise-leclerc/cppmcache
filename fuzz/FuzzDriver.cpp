// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ambroise Leclerc
/**
 * @file FuzzDriver.cpp
 * @brief libFuzzer target: what the driver reads from the compiler and the build system: dependency files, module maps and module reports.
 */
import std;
import cppmcache.driver;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    using namespace cppmcache;
    const std::string_view input{reinterpret_cast<const char*>(data), size};
    (void)parseDepfile(input);
    (void)parseGccModuleMap(input);
    (void)parseModuleFileInputs(input);
    (void)parseModuleFileImports(input);
    (void)parseSearchPath(input);
    (void)nativeProcessorOf(input);
    return 0;
}
