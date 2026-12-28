# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Ambroise Leclerc

cmake_minimum_required(VERSION 4.0.3)

# `import std;` is still behind an experimental CMake gate, whose UUID depends on the CMake version
# and which must be set before the first project() call. A stand-alone build sets it here; a project
# that imports cppmcache (add_subdirectory, FetchContent, CPM) owns that setting and must have done
# the same before its own project() call.
if(NOT DEFINED PROJECT_NAME)
    if(CMAKE_VERSION VERSION_GREATER_EQUAL "4.4")
        set(CMAKE_EXPERIMENTAL_CXX_IMPORT_STD "f35a9ac6-8463-4d38-8eec-5d6008153e7d")
    elseif(CMAKE_VERSION VERSION_GREATER_EQUAL "4.3")
        set(CMAKE_EXPERIMENTAL_CXX_IMPORT_STD "451f2fe2-a8a2-47c3-bc32-94786d8fc91b")
    else()
        set(CMAKE_EXPERIMENTAL_CXX_IMPORT_STD "d0edc3af-4c50-42ea-a356-e2862fe7a444")
    endif()
    # Also before project(): CMake builds the `std` module with the dialect in force at that point.
    set(CMAKE_CXX_EXTENSIONS OFF)
endif()

project(cppmcache VERSION 1.0.0
    DESCRIPTION "C++ compiler cache that understands named modules"
    HOMEPAGE_URL "https://github.com/ambroise-leclerc/cppmcache"
    LANGUAGES CXX)
# "rc.1" in the release candidate 1.0.0-rc.1, empty in a release: project() takes numbers only.
set(cppmcache_prerelease "rc.1")
set(cppmcache_version "${PROJECT_VERSION}")
if(cppmcache_prerelease)
    string(APPEND cppmcache_version "-${cppmcache_prerelease}")
endif()

# From CMake 4.5 `import std;` needs no gate, and CMake no longer lists the standards it is there for.
if(CMAKE_VERSION VERSION_LESS "4.5" AND NOT 23 IN_LIST CMAKE_CXX_COMPILER_IMPORT_STD)
    message(FATAL_ERROR
        "cppmcache is written with `import std;`, which this configuration does not provide for C++23 "
        "(compiler ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}, CMake ${CMAKE_VERSION}, generator "
        "${CMAKE_GENERATOR}). It needs GCC 16.1+, Clang 20+ with libc++ or MSVC 19.40+, a Ninja generator, and "
        "CMAKE_EXPERIMENTAL_CXX_IMPORT_STD set before the top-level project() call.")
endif()

# Settings that belong to whoever owns the build tree are only touched in a stand-alone build.
if(PROJECT_IS_TOP_LEVEL)
    if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
        set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
    endif()
    set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
endif()

option(CPPMCACHE_BUILD_TESTS "Build the cppmcache test suite" ${PROJECT_IS_TOP_LEVEL})
option(CPPMCACHE_INSTALL "Generate the install rules of cppmcache" ${PROJECT_IS_TOP_LEVEL})
option(CPPMCACHE_REMOTE "Build the remote cache client (fetches stdnet)" ON)
set(CPPMCACHE_TLS "AUTO" CACHE STRING "TLS of the remote cache: AUTO, openssl, schannel (Windows) or OFF")
set_property(CACHE CPPMCACHE_TLS PROPERTY STRINGS AUTO openssl schannel OFF)
set(CPPMCACHE_SANITIZE "" CACHE STRING "Sanitizers to build and link cppmcache with, a list such as address;undefined (GCC and Clang)")
option(CPPMCACHE_FUZZ "Build the libFuzzer targets of fuzz/ (Clang)" OFF)
option(CPPMCACHE_GLIBC_COMPAT "Linux: let a binary linked with a static libstdc++ run with glibc 2.35 (src/GlibcCompat.cpp)" OFF)

include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/CPM.cmake)

# The options of the sanitizers, for every target that is compiled, C included. An undefined
# behaviour stops the program, so that a test cannot pass over it.
if(CPPMCACHE_SANITIZE)
    if(MSVC)
        message(FATAL_ERROR "CPPMCACHE_SANITIZE is for GCC and Clang")
    endif()
    string(REPLACE ";" "," cppmcache_sanitizers "${CPPMCACHE_SANITIZE}")
    set(cppmcache_sanitize_options "-fsanitize=${cppmcache_sanitizers}" -fno-omit-frame-pointer)
    if("undefined" IN_LIST CPPMCACHE_SANITIZE)
        list(APPEND cppmcache_sanitize_options -fno-sanitize-recover=undefined)
    endif()
endif()

# Everything the targets need is set on the targets, so that nothing leaks into an importing project.
# CXX_EXTENSIONS is deliberately left to the tree: it must match the dialect the `std` module was
# built with, and Clang refuses a BMI of `std` compiled as gnu++23 in a c++23 compilation.
function(cppmcache_configure_target target)
    set_target_properties(${target} PROPERTIES
        CXX_STANDARD 23
        CXX_STANDARD_REQUIRED ON
        CXX_SCAN_FOR_MODULES ON
        CXX_MODULE_STD ON)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /utf-8)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra)
    endif()
    # The coverage that libFuzzer steers by: the decoders are in the library, so every target is
    # instrumented, and only the fuzz targets link the engine (fuzz/CMakeLists.txt).
    if(CPPMCACHE_FUZZ)
        target_compile_options(${target} PRIVATE -fsanitize=fuzzer-no-link)
        target_link_options(${target} PRIVATE -fsanitize=fuzzer-no-link)
    endif()
    # Sanitizers: the `std` module, which CMake builds for each target, is built with them too.
    if(CPPMCACHE_SANITIZE)
        target_compile_options(${target} PRIVATE ${cppmcache_sanitize_options})
        target_link_options(${target} PRIVATE ${cppmcache_sanitize_options})
    endif()
endfunction()

add_library(cppmcache_core STATIC)
target_sources(cppmcache_core PUBLIC FILE_SET CXX_MODULES BASE_DIRS src FILES
    src/cppmcache/Hash.cppm
    src/cppmcache/Bmi.cppm
    src/cppmcache/Files.cppm
    src/cppmcache/Proto.cppm
    src/cppmcache/Explain.cppm
    src/cppmcache/Macros.cppm
    src/cppmcache/Comments.cppm
    src/cppmcache/Json.cppm
    src/cppmcache/Reapi.cppm
    src/cppmcache/Store.cppm
    src/cppmcache/Args.cppm
    src/cppmcache/Driver.cppm
    src/cppmcache/Tidy.cppm
    src/cppmcache/Process.cppm
    src/cppmcache/Http.cppm
    src/cppmcache/Hpack.cppm
    src/cppmcache/Grpc.cppm
    src/cppmcache/Remote.cppm
    src/cppmcache/Cache.cppm
    src/cppmcache/Run.cppm)
cppmcache_configure_target(cppmcache_core)

# The transport of the remote cache is built on stdnet (https://github.com/ambroise-leclerc/stdnet),
# a header-based library. It is confined to one classic translation unit, because the modules use
# `import std;` and must not also include the standard library. Pinned by commit, not by branch.
if(CPPMCACHE_REMOTE)
    # `https://` URLs need a TLS engine of stdnet. AUTO takes Schannel on Windows, which ships with
    # the system, and OpenSSL 3 elsewhere when it is installed; without it the client speaks
    # `http://` only, so that a project importing cppmcache does not fail for want of OpenSSL.
    set(cppmcache_tls_engine "${CPPMCACHE_TLS}")
    if(cppmcache_tls_engine STREQUAL "AUTO")
        if(WIN32)
            set(cppmcache_tls_engine schannel)
        else()
            find_package(OpenSSL 3.0 QUIET)
            if(OpenSSL_FOUND)
                set(cppmcache_tls_engine openssl)
            else()
                set(cppmcache_tls_engine OFF)
                message(STATUS "cppmcache: OpenSSL 3 not found, the remote cache will accept http:// URLs only")
            endif()
        endif()
    endif()
    if(NOT cppmcache_tls_engine MATCHES "^(openssl|schannel|OFF)$")
        message(FATAL_ERROR "CPPMCACHE_TLS must be AUTO, openssl, schannel or OFF, not '${CPPMCACHE_TLS}'")
    endif()
    if(cppmcache_tls_engine STREQUAL "OFF")
        set(cppmcache_stdnet_engine none)
    else()
        set(cppmcache_stdnet_engine ${cppmcache_tls_engine})
    endif()
    CPMAddPackage(
        NAME stdnet
        GITHUB_REPOSITORY ambroise-leclerc/stdnet
        # v0.5
        GIT_TAG 433fd33b47b79b80d75b26e9d7edbe319c6cafb8
        # Its headers are not held to this project's warning level.
        SYSTEM YES
        OPTIONS
            "STDNET_BUILD_TESTS OFF"
            "STDNET_BUILD_EXAMPLES OFF"
            "STDNET_TLS_ENGINE ${cppmcache_stdnet_engine}"
    )
    # A project that added stdnet before cppmcache chose its engine, and CPM reuses that stdnet:
    # follow its choice, unless CPPMCACHE_TLS asked for another one.
    if(NOT stdnet_ADDED)
        # The value stdnet's own directory saw: CPM passes options as variables, which the cache
        # does not reflect.
        get_directory_property(cppmcache_existing_engine DIRECTORY "${stdnet_SOURCE_DIR}" DEFINITION STDNET_TLS_ENGINE)
        set(cppmcache_existing_label "${cppmcache_existing_engine}")
        if(NOT cppmcache_existing_engine MATCHES "^(openssl|schannel)$")
            # The built-in and mbedTLS engines have no system roots to authenticate a server with.
            set(cppmcache_existing_engine OFF)
        endif()
        if(NOT CPPMCACHE_TLS STREQUAL "AUTO" AND NOT CPPMCACHE_TLS STREQUAL cppmcache_existing_engine)
            message(FATAL_ERROR "CPPMCACHE_TLS is ${CPPMCACHE_TLS}, but stdnet was already added with STDNET_TLS_ENGINE "
                "'${cppmcache_existing_label}': set CPPMCACHE_TLS to AUTO, or add stdnet with the same engine")
        endif()
        set(cppmcache_tls_engine ${cppmcache_existing_engine})
    endif()
    set(cppmcache_transport src/cppmcache/RemoteTransport.cpp)
else()
    set(cppmcache_transport src/cppmcache/RemoteTransportDisabled.cpp)
endif()
# zstd compresses the blobs of the local cache and those exchanged with a remote one. Only its sources are fetched: they
# are compiled here into a static library of cppmcache's own, so that zstd's install rules and
# package files never reach the tree, or the installation, of a project that imports cppmcache.
# Confined like stdnet to a classic translation unit (Compression.cpp).
CPMAddPackage(
    NAME zstd
    GITHUB_REPOSITORY facebook/zstd
    # v1.5.7
    GIT_TAG f8745da6ff1ad1e7bab384bd1f9d742439278e99
    DOWNLOAD_ONLY YES
)
enable_language(C)
file(GLOB cppmcache_zstd_sources CONFIGURE_DEPENDS
    "${zstd_SOURCE_DIR}/lib/common/*.c"
    "${zstd_SOURCE_DIR}/lib/compress/*.c"
    "${zstd_SOURCE_DIR}/lib/decompress/*.c")
add_library(cppmcache_zstd STATIC ${cppmcache_zstd_sources})
# The decoder's assembly needs no assembler set up when it is left out; one thread is enough.
target_compile_definitions(cppmcache_zstd PRIVATE ZSTD_DISABLE_ASM ZSTD_MULTITHREAD=0)
target_include_directories(cppmcache_zstd SYSTEM PUBLIC "${zstd_SOURCE_DIR}/lib")
set_target_properties(cppmcache_zstd PROPERTIES POSITION_INDEPENDENT_CODE ON)
# The decoder of what a server sends compressed is fuzzed and run under the sanitizers like the rest.
if(CPPMCACHE_SANITIZE)
    target_compile_options(cppmcache_zstd PRIVATE ${cppmcache_sanitize_options})
endif()
if(CPPMCACHE_FUZZ)
    target_compile_options(cppmcache_zstd PRIVATE -fsanitize=fuzzer-no-link)
endif()
set(cppmcache_compression src/cppmcache/Compression.cpp)
# SHA-256 with the processor's instructions needs the compiler's intrinsics headers, which include
# the standard library: classic translation unit too, for the same reason.
target_sources(cppmcache_core PRIVATE ${cppmcache_transport} ${cppmcache_compression} src/cppmcache/Sha256Blocks.cpp)
set_source_files_properties(${cppmcache_transport} ${cppmcache_compression} src/cppmcache/Sha256Blocks.cpp PROPERTIES CXX_SCAN_FOR_MODULES OFF)
if(CPPMCACHE_REMOTE)
    # zstd first: a static OpenSSL brings `-lzstd` among its own dependencies, which would otherwise
    # resolve cppmcache's zstd calls to the system's shared library.
    target_link_libraries(cppmcache_core PRIVATE cppmcache_zstd stdnet::stdnet)
    if(NOT cppmcache_tls_engine STREQUAL "OFF")
        set_property(SOURCE ${cppmcache_transport} APPEND PROPERTY COMPILE_DEFINITIONS CPPMCACHE_TLS=1)
    endif()
    message(STATUS "cppmcache: TLS of the remote cache: ${cppmcache_tls_engine}")
else()
    target_link_libraries(cppmcache_core PRIVATE cppmcache_zstd)
endif()

add_executable(cppmcache src/Main.cpp)
add_executable(cppmcache::cppmcache ALIAS cppmcache)
target_link_libraries(cppmcache PRIVATE cppmcache_core)
target_compile_definitions(cppmcache PRIVATE CPPMCACHE_VERSION="${cppmcache_version}")
cppmcache_configure_target(cppmcache)
if(WIN32)
    # Embedded by the linker: the process works in UTF-8 (src/cppmcache.manifest).
    target_sources(cppmcache PRIVATE src/cppmcache.manifest)
endif()
if(CPPMCACHE_GLIBC_COMPAT)
    # A classic translation unit: it includes C headers.
    target_sources(cppmcache PRIVATE src/GlibcCompat.cpp)
    set_source_files_properties(src/GlibcCompat.cpp PROPERTIES CXX_SCAN_FOR_MODULES OFF)
endif()

# cppmcache_enable(), for projects that import cppmcache.
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/CppmcacheLauncher.cmake)

if(CPPMCACHE_INSTALL)
    include(GNUInstallDirs)
    install(TARGETS cppmcache RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()

if(CPPMCACHE_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

if(CPPMCACHE_FUZZ)
    enable_testing()
    add_subdirectory(fuzz)
endif()
