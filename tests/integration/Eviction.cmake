# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Ambroise Leclerc

# Integration test of a cache a little smaller than what a build needs: building the same units again,
# in the same order, gives hits for the part that fits, and the statistics say that the cache is too
# small. Evicting the least recently used entry would evict each one just before it is asked for.
#
#   cmake -DCPPMCACHE=<exe> -DCOMPILER=<compiler> -DFAMILY=gcc|clang|msvc -DWORK_DIR=<directory>
#         -P Eviction.cmake

foreach(required CPPMCACHE COMPILER FAMILY WORK_DIR)
    if(NOT DEFINED ${required})
        message(FATAL_ERROR "${required} must be defined")
    endif()
endforeach()

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")

set(units 12)
foreach(index RANGE 1 ${units})
    # Initialised data, which the object holds: the objects are of one size, far larger than the rest
    # of an entry.
    file(WRITE "${WORK_DIR}/unit${index}.cpp" "extern const char data${index}[200000];\nconst char data${index}[200000] = {${index}};\n")
endforeach()

set(ENVIRONMENT ${CMAKE_COMMAND} -E env "CPPMCACHE_DIR=${WORK_DIR}/cache" --unset=CPPMCACHE_BASEDIR --unset=CPPMCACHE_REMOTE
    --unset=CPPMCACHE_RECACHE --unset=CPPMCACHE_DISABLE)

function(build limit)
    foreach(index RANGE 1 ${units})
        if(FAMILY STREQUAL "msvc")
            set(arguments /nologo /c unit${index}.cpp /Founit${index}.obj)
        else()
            set(arguments -c unit${index}.cpp -o unit${index}.o)
        endif()
        execute_process(COMMAND ${ENVIRONMENT} "CPPMCACHE_MAXSIZE=${limit}" "${CPPMCACHE}" "${COMPILER}" ${arguments}
            WORKING_DIRECTORY "${WORK_DIR}" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE output)
        if(NOT status EQUAL 0)
            message(FATAL_ERROR "compilation of unit${index}.cpp failed:\n${output}")
        endif()
    endforeach()
endfunction()

function(counter name result)
    execute_process(COMMAND ${ENVIRONMENT} "${CPPMCACHE}" --print-stats OUTPUT_VARIABLE stats RESULT_VARIABLE status)
    if(NOT status EQUAL 0 OR NOT stats MATCHES "(^|\n)${name}\t([0-9]+)")
        message(FATAL_ERROR "unreadable statistics: ${stats}")
    endif()
    set(${result} "${CMAKE_MATCH_2}" PARENT_SCOPE)
endfunction()

function(run)
    execute_process(COMMAND ${ENVIRONMENT} "${CPPMCACHE}" ${ARGN} RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE output)
    if(NOT status EQUAL 0)
        message(FATAL_ERROR "cppmcache ${ARGN} failed:\n${output}")
    endif()
    set(output "${output}" PARENT_SCOPE)
endfunction()

message(STATUS "1. what the build needs, without a limit")
build(0)
counter(cache_size needed)
counter(miss misses)
counter(evicted evicted)
if(NOT misses EQUAL units OR NOT evicted EQUAL 0)
    message(FATAL_ERROR "${misses} miss(es) and ${evicted} eviction(s), ${units} and 0 expected")
endif()

# The memos under inputs/ only spare a hit some work and are the first to go: they are left out of
# what the build needs, so that the limit cannot be met by removing them alone.
file(GLOB_RECURSE memos "${WORK_DIR}/cache/inputs/*")
foreach(memo IN LISTS memos)
    file(SIZE "${memo}" size)
    math(EXPR needed "${needed} - ${size}")
endforeach()

# A limit of 85 % of that: the eviction goes down to nine tenths of it, about three quarters of the
# build, 9 units of 12.
math(EXPR limit "${needed} * 85 / 100")
message(STATUS "2. ${needed} bytes are needed: two builds under a limit of ${limit}, then a third")
run(-C)
run(-z)
build(${limit})
foreach(round 2 3)
    run(-z)
    build(${limit})
    counter(hit hits)
    message(STATUS "   build ${round}: ${hits} hit(s) of ${units}")
    if(hits LESS 7)
        message(FATAL_ERROR "build ${round}: ${hits} hit(s) of ${units}, at least 7 expected with a limit of 85 % of what is needed")
    endif()
endforeach()

message(STATUS "3. the statistics say that the limit is too low")
counter(evicted evicted)
counter(evicted_bytes bytes)
counter(evicted_current_build current)
if(evicted EQUAL 0 OR bytes EQUAL 0 OR current EQUAL 0)
    message(FATAL_ERROR "evicted=${evicted} evicted_bytes=${bytes} evicted_current_build=${current}")
endif()
run(-s)
if(NOT output MATCHES "This build needs more than CPPMCACHE_MAXSIZE")
    message(FATAL_ERROR "-s does not say that the limit is too low:\n${output}")
endif()

message(STATUS "4. --cleanup marks the start of a build, and -z resets the evictions")
run(-c)
if(NOT EXISTS "${WORK_DIR}/cache/size/mark")
    message(FATAL_ERROR "--cleanup did not mark the start of a build")
endif()
run(-z)
counter(evicted evicted)
if(NOT evicted EQUAL 0)
    message(FATAL_ERROR "-z kept ${evicted} eviction(s)")
endif()

message(STATUS "eviction integration test (${FAMILY}) passed")
