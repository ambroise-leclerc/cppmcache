# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Ambroise Leclerc

# Integration test of the cached dependency scans, through CMake and cmake/CppmcacheScan.cmake: a
# rebuild from a clean directory hits, a changed header or import is scanned again, and the restored
# reports are those of the scanner.
#
#   cmake -DCPPMCACHE=<exe> -DCOMPILER=<compiler> -DMODULE=<CppmcacheScan.cmake> -DGENERATOR=<name>
#         -DWORK_DIR=<directory> -P Scan.cmake

foreach(required CPPMCACHE COMPILER MODULE GENERATOR WORK_DIR)
    if(NOT DEFINED ${required})
        message(FATAL_ERROR "${required} must be defined")
    endif()
endforeach()

file(REMOVE_RECURSE "${WORK_DIR}")
set(source "${WORK_DIR}/source")
set(build "${WORK_DIR}/build")
file(WRITE "${source}/CMakeLists.txt" "cmake_minimum_required(VERSION 3.28)
project(scanned LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
add_library(scanned)
target_sources(scanned PUBLIC FILE_SET CXX_MODULES FILES api.cppm other.cppm)
")
file(WRITE "${source}/value.h" "inline int value() { return 1; }\n")
file(WRITE "${source}/api.cppm" "module;\n#include \"value.h\"\nexport module api;\nexport int api() { return value(); }\n")
file(WRITE "${source}/other.cppm" "export module other;\nexport int other() { return 2; }\n")

set(ENVIRONMENT ${CMAKE_COMMAND} -E env "CPPMCACHE_DIR=${WORK_DIR}/cache" "CPPMCACHE_LOG=${WORK_DIR}/log" --unset=CPPMCACHE_BASEDIR
    --unset=CPPMCACHE_REMOTE --unset=CPPMCACHE_RECACHE --unset=CPPMCACHE_DISABLE --unset=CPPMCACHE_MAXSIZE)

# Builds from an empty directory and returns the outcome of each scan.
function(build result)
    file(REMOVE_RECURSE "${build}")
    file(REMOVE "${WORK_DIR}/log")
    execute_process(COMMAND ${ENVIRONMENT} ${CMAKE_COMMAND} -S "${source}" -B "${build}" -G "${GENERATOR}"
        "-DCMAKE_CXX_COMPILER=${COMPILER}" "-DCMAKE_PROJECT_INCLUDE=${MODULE}" "-DCPPMCACHE_EXECUTABLE=${CPPMCACHE}"
        RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE output)
    if(NOT status EQUAL 0)
        message(FATAL_ERROR "configuration failed:\n${output}")
    endif()
    # CMake's own probes are not the scans of the project.
    file(REMOVE "${WORK_DIR}/log")
    execute_process(COMMAND ${ENVIRONMENT} ${CMAKE_COMMAND} --build "${build}" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE output)
    if(NOT status EQUAL 0)
        message(FATAL_ERROR "build failed:\n${output}")
    endif()
    file(STRINGS "${WORK_DIR}/log" lines)
    set(outcomes "")
    foreach(line IN LISTS lines)
        if(line MATCHES "^[^\t]+\t([^\t]+)\t")
            list(APPEND outcomes "${CMAKE_MATCH_1}")
        endif()
    endforeach()
    list(SORT outcomes)
    file(READ "${WORK_DIR}/log" log)
    message(STATUS "${log}")
    set(${result} "${outcomes}" PARENT_SCOPE)
endfunction()

function(reports result)
    file(GLOB_RECURSE files "${build}/*.ddi")
    list(SORT files)
    set(content "")
    foreach(file IN LISTS files)
        file(READ "${file}" report)
        string(APPEND content "${report}")
    endforeach()
    if(content STREQUAL "")
        message(FATAL_ERROR "no report of a scan in ${build}")
    endif()
    set(${result} "${content}" PARENT_SCOPE)
endfunction()

message(STATUS "1. the scans are stored")
build(outcomes)
if(NOT outcomes STREQUAL "miss;miss")
    message(FATAL_ERROR "two scans to store expected: ${outcomes}")
endif()
reports(first)

message(STATUS "2. a clean build restores them, byte for byte")
build(outcomes)
if(NOT outcomes STREQUAL "hit;hit")
    message(FATAL_ERROR "two scans restored expected: ${outcomes}")
endif()
reports(second)
if(NOT first STREQUAL second)
    message(FATAL_ERROR "the restored reports differ")
endif()

message(STATUS "3. a header and an import are seen")
file(WRITE "${source}/value.h" "inline int value() { return 3; }\n")
build(outcomes)
if(NOT outcomes STREQUAL "hit;miss")
    message(FATAL_ERROR "the unit that includes the header scanned again expected: ${outcomes}")
endif()
file(WRITE "${source}/other.cppm" "export module other;\nimport api;\nexport int other() { return api(); }\n")
build(outcomes)
if(NOT outcomes STREQUAL "hit;miss")
    message(FATAL_ERROR "the changed unit scanned again expected: ${outcomes}")
endif()
reports(third)
string(FIND "${third}" "\"requires\"" imports)
if(imports EQUAL -1 OR third STREQUAL first)
    message(FATAL_ERROR "the report does not show the import:\n${third}")
endif()

message(STATUS "scan integration test passed")
