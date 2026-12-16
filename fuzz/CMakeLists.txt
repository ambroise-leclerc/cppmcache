# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Ambroise Leclerc

# libFuzzer targets: one per decoder of data that cppmcache did not write. Clang only.
#
#   cmake -S . -B build-fuzz -G Ninja --toolchain cmake/toolchains/linux-clang-libcxx.cmake \
#         -DCPPMCACHE_FUZZ=ON -DCPPMCACHE_SANITIZE="address;undefined"
#   cmake --build build-fuzz
#   build-fuzz/fuzz/fuzz_hpack fuzz/corpus/hpack -max_total_time=60
#
# Each target takes a directory of inputs (the corpus), which it grows. `ctest -L fuzz` runs every
# target over its corpus once, without mutating, for the regression of a crash that was fixed.

if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR "CPPMCACHE_FUZZ needs Clang: libFuzzer is part of its runtime")
endif()
# libFuzzer, as the distributions build it, is written against libstdc++, not libc++: both are
# linked, and their symbols do not meet (libc++ lives in std::__1). `-lstdc++` is not enough, since
# the driver of a libc++ build does not put it where the engine's archive can use it: the file is
# named in full.
execute_process(COMMAND "${CMAKE_CXX_COMPILER}" -stdlib=libstdc++ -print-file-name=libstdc++.so
    OUTPUT_VARIABLE cppmcache_libstdcxx OUTPUT_STRIP_TRAILING_WHITESPACE)
if(NOT IS_ABSOLUTE "${cppmcache_libstdcxx}" AND NOT cppmcache_libstdcxx STREQUAL "")
    message(FATAL_ERROR "libstdc++.so not found: libFuzzer needs it (install libstdc++-<N>-dev)")
endif()

function(cppmcache_fuzz_target name source)
    add_executable(fuzz_${name} ${source})
    target_link_libraries(fuzz_${name} PRIVATE cppmcache_core)
    cppmcache_configure_target(fuzz_${name})
    # The engine and its main(). The coverage instrumentation of the library is set by
    # cppmcache_configure_target() (-fsanitize=fuzzer-no-link).
    target_link_options(fuzz_${name} PRIVATE -fsanitize=fuzzer)
    target_link_libraries(fuzz_${name} PRIVATE "${cppmcache_libstdcxx}")
    target_include_directories(fuzz_${name} PRIVATE "${PROJECT_SOURCE_DIR}/src/cppmcache")
    set_source_files_properties(${source} PROPERTIES SKIP_LINTING ON)
    # Without libFuzzer's arguments but a directory, the target replays its files and exits.
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/corpus/${name}")
        add_test(NAME fuzz.${name} COMMAND fuzz_${name} -runs=0 "${CMAKE_CURRENT_SOURCE_DIR}/corpus/${name}")
        set_tests_properties(fuzz.${name} PROPERTIES LABELS "fuzz")
    endif()
endfunction()

cppmcache_fuzz_target(hpack FuzzHpack.cpp)
cppmcache_fuzz_target(http1 FuzzHttp1.cpp)
cppmcache_fuzz_target(http2 FuzzHttp2.cpp)
cppmcache_fuzz_target(proto FuzzProto.cpp)
cppmcache_fuzz_target(json FuzzJson.cpp)
cppmcache_fuzz_target(bmi FuzzBmi.cpp)
cppmcache_fuzz_target(manifest FuzzManifest.cpp)
cppmcache_fuzz_target(scanner FuzzScanner.cpp)
cppmcache_fuzz_target(driver FuzzDriver.cpp)
# zstd is part of the remote cache client.
if(CPPMCACHE_REMOTE)
    cppmcache_fuzz_target(zstd FuzzZstd.cpp)
    set_source_files_properties(FuzzZstd.cpp PROPERTIES CXX_SCAN_FOR_MODULES OFF)
endif()
