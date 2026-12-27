# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Ambroise Leclerc

# Makes cppmcache-release.cmake, the CMake file of a release, from the archives of that release.
#
#   cmake -DVERSION=<version> -DDIST=<directory of the archives> [-DURL=<where they are published>]
#         -DOUTPUT=<file> [-DPARTIAL=ON] -P tools/release_cmake.cmake
#
# Every platform must have its archive, unless PARTIAL is set, as the tests do with the one they built.

cmake_minimum_required(VERSION 4.0)

foreach(required VERSION DIST OUTPUT)
    if(NOT DEFINED ${required})
        message(FATAL_ERROR "${required} must be defined")
    endif()
endforeach()
if(NOT DEFINED URL)
    set(URL "https://github.com/ambroise-leclerc/cppmcache/releases/download/v${VERSION}")
endif()

foreach(platform linux-x86_64 linux-aarch64 macos-arm64 windows-x86_64)
    set(extension tar.gz)
    if(platform STREQUAL "windows-x86_64")
        set(extension zip)
    endif()
    set(archive "${DIST}/cppmcache-${VERSION}-${platform}.${extension}")
    if(EXISTS "${archive}")
        file(SHA256 "${archive}" SHA256_${platform})
    elseif(PARTIAL)
        set(SHA256_${platform} "")
    else()
        message(FATAL_ERROR "no archive ${archive}")
    endif()
endforeach()

configure_file("${CMAKE_CURRENT_LIST_DIR}/../cmake/cppmcache-release.cmake.in" "${OUTPUT}" @ONLY NEWLINE_STYLE LF)
file(SHA256 "${OUTPUT}" digest)
message(STATUS "${OUTPUT} SHA-256 ${digest}")
