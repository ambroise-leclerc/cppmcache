# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Ambroise Leclerc

# Integration test of a damaged cache: a blob that is cut, emptied or altered is never served as a
# hit when its size is wrong, nor when its content is wrong and CPPMCACHE_VERIFY asks for the digest
# to be checked. The entry is compiled again, stored anew, and CPPMCACHE_RECACHE repairs one that
# the size cannot reveal.
#
# COMPRESSION is how the cache stores its blobs (CPPMCACHE_COMPRESSION). A compressed blob that is
# altered is always caught, by the checksum of its frame.
#
#   cmake -DCPPMCACHE=<exe> -DCOMPILER=<compiler> -DFAMILY=gcc|clang|msvc -DCOMPRESSION=zstd|none
#         -DWORK_DIR=<directory> -P Damage.cmake

foreach(required CPPMCACHE COMPILER FAMILY COMPRESSION WORK_DIR)
    if(NOT DEFINED ${required})
        message(FATAL_ERROR "${required} must be defined")
    endif()
endforeach()
set(VARIANT plain)

include("${CMAKE_CURRENT_LIST_DIR}/Helpers.cmake")
set(bmi "api.${BMI_EXTENSION}")

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}/out")
write_api("int a;")
write_implementation(2)
write_consumer()

# The environment of the calls that follow; `extra` adds settings to it.
function(use_environment)
    set(ENVIRONMENT ${CMAKE_COMMAND} -E env "CPPMCACHE_DIR=${WORK_DIR}/cache" --unset=CPPMCACHE_DISABLE
        --unset=CPPMCACHE_RECACHE --unset=CPPMCACHE_VERIFY --unset=CPPMCACHE_LOG --unset=CPPMCACHE_REMOTE
        --unset=CPPMCACHE_BASEDIR --unset=CPPMCACHE_COMPILERCHECK "CPPMCACHE_COMPRESSION=${COMPRESSION}" ${ARGN} PARENT_SCOPE)
endfunction()

# Where the cache keeps an output, found by the digest of the file the build has.
function(blob_of output result)
    file(SHA256 "${WORK_DIR}/out/${output}" hash)
    string(SUBSTRING "${hash}" 0 2 shard)
    set(blob "${WORK_DIR}/cache/cas/${shard}/${hash}")
    if(COMPRESSION STREQUAL "zstd")
        string(APPEND blob ".zst")
    endif()
    if(NOT EXISTS "${blob}")
        message(FATAL_ERROR "${output} is not stored as ${blob}")
    endif()
    set(${result} "${blob}" PARENT_SCOPE)
endfunction()

# Damages a blob: `truncated` keeps a few bytes, `empty` nothing, `altered` changes the content but
# not the size.
function(damage blob how)
    file(SIZE "${blob}" size)
    if(how STREQUAL "truncated")
        file(WRITE "${blob}" "cut")
    elseif(how STREQUAL "empty")
        file(WRITE "${blob}" "")
    else()
        string(REPEAT "x" ${size} content)
        file(WRITE "${blob}" "${content}")
    endif()
endfunction()

function(expect_counter name expected)
    read_counter(${name} value)
    if(NOT value EQUAL expected)
        message(FATAL_ERROR "${name}: ${expected} expected, ${value} found")
    endif()
endfunction()

use_environment()
message(STATUS "1. an entry is stored")
compile_all(miss miss miss)
expect_output("4 42")
file(SHA256 "${WORK_DIR}/out/api.${OBJ}" reference_api.${OBJ})
compile_all(hit hit hit)

# A compiled again BMI need not be identical to the first one (GCC records the date), nor an MSVC
# object (it records one too), so those are checked by what they are for: not empty, and the program
# that links them runs.
function(expect_same_output output)
    if(output STREQUAL bmi OR FAMILY STREQUAL "msvc")
        file(SIZE "${WORK_DIR}/out/${output}" size)
        if(size EQUAL 0)
            message(FATAL_ERROR "${output} is empty")
        endif()
    else()
        file(SHA256 "${WORK_DIR}/out/${output}" produced)
        if(NOT produced STREQUAL reference_${output})
            message(FATAL_ERROR "${output} differs from the original after a damaged blob was met")
        endif()
    endif()
endfunction()

# The object and the interface: both kinds of output are checked.
set(damaged_total 0)
foreach(how truncated empty)
    foreach(output api.${OBJ} ${bmi})
        message(STATUS "2. the blob of ${output} is ${how}: compiled again, never served")
        blob_of(${output} blob)
        damage("${blob}" ${how})
        file(REMOVE "${WORK_DIR}/out/${output}")
        compile(api.cppm out/api.${OBJ} miss)
        expect_same_output(${output})
        math(EXPR damaged_total "${damaged_total} + 1")
        expect_counter(damaged_blob ${damaged_total})
        message(STATUS "   the entry healed: the next call is a hit")
        compile(api.cppm out/api.${OBJ} hit)
    endforeach()
endforeach()
compile(api_impl.cpp out/api_impl.${OBJ} hit)
compile(main.cpp out/main.${OBJ} hit)
expect_output("4 42")

# A BMI cut after the interface was stored must not reach its importer either.
message(STATUS "3. the BMI is truncated: its importers do not fail on it")
blob_of(${bmi} blob)
damage("${blob}" truncated)
compile(api.cppm out/api.${OBJ} miss)
compile(main.cpp out/main.${OBJ} hit)
expect_output("4 42")
math(EXPR damaged_total "${damaged_total} + 1")

# The size is right, the content is not: only a check of the digest sees it.
message(STATUS "4. an altered blob is served when only the size is checked, and caught when the digest is")
use_environment(CPPMCACHE_VERIFY=1)
foreach(output api.${OBJ} ${bmi})
    blob_of(${output} blob)
    damage("${blob}" altered)
    file(REMOVE "${WORK_DIR}/out/${output}")
    compile(api.cppm out/api.${OBJ} miss)
    expect_same_output(${output})
    math(EXPR damaged_total "${damaged_total} + 1")
    expect_counter(damaged_blob ${damaged_total})
    compile(api.cppm out/api.${OBJ} hit)
endforeach()

message(STATUS "5. CPPMCACHE_RECACHE repairs an entry that the size does not reveal")
use_environment()
blob_of(api.${OBJ} blob)
damage("${blob}" altered)
if(COMPRESSION STREQUAL "zstd")
    compile(api.cppm out/api.${OBJ} miss)
    math(EXPR damaged_total "${damaged_total} + 1")
else()
    compile(api.cppm out/api.${OBJ} hit)
endif()
use_environment(CPPMCACHE_RECACHE=1)
read_counter(miss misses_before)
compile_arguments(api.cppm out/api.${OBJ} out arguments)
execute_process(COMMAND ${ENVIRONMENT} "${CPPMCACHE}" "${COMPILER}" ${arguments}
    WORKING_DIRECTORY "${WORK_DIR}" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE output)
if(NOT status EQUAL 0)
    message(FATAL_ERROR "recaching failed:\n${output}")
endif()
use_environment(CPPMCACHE_VERIFY=1)
compile(api.cppm out/api.${OBJ} hit)
expect_same_output(api.${OBJ})
expect_counter(damaged_blob ${damaged_total})

message(STATUS "damaged cache integration test (${FAMILY}) passed")
