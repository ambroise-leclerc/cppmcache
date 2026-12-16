# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Ambroise Leclerc

# Integration test of the native processor options: two processors never share an entry for
# -march=native, -mtune=native and -mcpu=native. The processor is simulated by a wrapper that runs the
# real compiler and changes what `-###` says the processor is, as another machine would.
#
#   cmake -DCPPMCACHE=<exe> -DCOMPILER=<compiler> -DFAMILY=gcc|clang -DWORK_DIR=<directory>
#         -P Native.cmake

foreach(required CPPMCACHE COMPILER FAMILY WORK_DIR)
    if(NOT DEFINED ${required})
        message(FATAL_ERROR "${required} must be defined")
    endif()
endforeach()
set(VARIANT plain)

include("${CMAKE_CURRENT_LIST_DIR}/Helpers.cmake")

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}/bin")
file(WRITE "${WORK_DIR}/good.cpp" "int main() { return 0; }\n")

# The wrapper has the name of the real compiler, which cppmcache goes by to know the family. Asked
# for `-###`, it runs the compiler and writes the report with the processor named by FAKE_PROCESSOR:
# "silent" for a compiler that reports nothing.
get_filename_component(compiler_name "${COMPILER}" NAME)
file(WRITE "${WORK_DIR}/bin/${compiler_name}" "#!/bin/sh
for argument in \"$@\"; do
    if [ \"$argument\" = \"-###\" ]; then
        [ \"$FAKE_PROCESSOR\" = silent ] && exit 0
        \"${COMPILER}\" \"$@\" 2>&1 >/dev/null | sed -E \\
            -e \"s/-march=[^\\\" ]+/-march=$FAKE_PROCESSOR/g\" -e \"s/-mtune=[^\\\" ]+/-mtune=$FAKE_PROCESSOR/g\" \\
            -e \"s/(\\\"-target-cpu\\\" )\\\"[^\\\"]*\\\"/\\\\1\\\"$FAKE_PROCESSOR\\\"/\" >&2
        exit 0
    fi
done
exec \"${COMPILER}\" \"$@\"
")
file(CHMOD "${WORK_DIR}/bin/${compiler_name}" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE)
set(WRAPPER "${WORK_DIR}/bin/${compiler_name}")

# Compiles good.cpp with `options` on the processor `processor`, and requires that only the
# `expected` counter (hit, miss or passthrough) advances.
function(build processor expected)
    set(ENVIRONMENT ${CMAKE_COMMAND} -E env "CPPMCACHE_DIR=${WORK_DIR}/cache" "FAKE_PROCESSOR=${processor}" --unset=CPPMCACHE_DISABLE
        --unset=CPPMCACHE_RECACHE --unset=CPPMCACHE_LOG --unset=CPPMCACHE_REMOTE --unset=CPPMCACHE_BASEDIR --unset=CPPMCACHE_COMPILERCHECK)
    read_counter(hit hits_before)
    read_counter(miss misses_before)
    read_counter(passthrough passed_before)
    file(REMOVE "${WORK_DIR}/good.o")
    execute_process(COMMAND ${ENVIRONMENT} "${CPPMCACHE}" "${WRAPPER}" ${ARGN} -c good.cpp -o good.o
        WORKING_DIRECTORY "${WORK_DIR}" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE output)
    if(NOT status EQUAL 0 OR NOT EXISTS "${WORK_DIR}/good.o")
        message(FATAL_ERROR "compilation with ${ARGN} failed:\n${output}")
    endif()
    read_counter(hit hits_after)
    read_counter(miss misses_after)
    read_counter(passthrough passed_after)
    math(EXPR hits "${hits_after} - ${hits_before}")
    math(EXPR misses "${misses_after} - ${misses_before}")
    math(EXPR passed "${passed_after} - ${passed_before}")
    set(actual "${hits} hit(s), ${misses} miss(es), ${passed} passed through")
    if(expected STREQUAL "hit" AND NOT (hits EQUAL 1 AND misses EQUAL 0 AND passed EQUAL 0))
        message(FATAL_ERROR "${ARGN} on ${processor}: a hit was expected, got ${actual}")
    elseif(expected STREQUAL "miss" AND NOT (hits EQUAL 0 AND misses EQUAL 1 AND passed EQUAL 0))
        message(FATAL_ERROR "${ARGN} on ${processor}: a miss was expected, got ${actual}")
    elseif(expected STREQUAL "passthrough" AND NOT (hits EQUAL 0 AND misses EQUAL 0 AND passed EQUAL 1))
        message(FATAL_ERROR "${ARGN} on ${processor}: a passthrough was expected, got ${actual}")
    endif()
endfunction()

set(first fake-processor-a)
set(second fake-processor-b)
set(native_options -march=native -mtune=native)
if(FAMILY STREQUAL "gcc" AND CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
    set(native_options -mcpu=native)
endif()

foreach(option IN LISTS native_options)
    message(STATUS "1. ${option}: the same processor shares its entry")
    build(${first} miss -O1 ${option})
    build(${first} hit -O1 ${option})

    message(STATUS "2. ${option}: another processor shares nothing with it")
    build(${second} miss -O1 ${option})
    build(${second} hit -O1 ${option})
    build(${first} hit -O1 ${option})
endforeach()

message(STATUS "3. without a native option, the processor does not matter")
build(${first} miss -O1 -DPLAIN)
build(${second} hit -O1 -DPLAIN)

message(STATUS "4. a compiler that does not say what native stands for is not cached")
build(silent passthrough -O1 -march=native -DSILENT)

message(STATUS "native processor integration test (${FAMILY}) passed")
