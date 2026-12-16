# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Ambroise Leclerc

# Integration test of two versions of cppmcache that share a cache: the build under test and a
# previous release, each in turn the first to write.
#
#   cmake -DCPPMCACHE=<exe> -DPREVIOUS=<exe> -DCOMPILER=<compiler> -DFAMILY=gcc|clang|msvc
#         -DWORK_DIR=<directory> -P Versions.cmake
#
# What the test requires is what docs/usage.md promises (the stable interfaces): the other version's
# entries are either used or left alone, never served wrong, and an entry that one version wrote is
# still a hit for it after the other has used the directory. Whether the second version finds the
# entries of the first (the format of the cache is the same) is reported, not required: the format
# is not a stable interface, and a new one only costs misses.
#
# With CPPMCACHE_TEST_REMOTE set (CacheServer.py does it), the same is done through a server that is
# shared by "machines" of the two versions.

foreach(required CPPMCACHE PREVIOUS COMPILER FAMILY WORK_DIR)
    if(NOT DEFINED ${required})
        message(FATAL_ERROR "${required} must be defined")
    endif()
endforeach()
set(VARIANT plain)
set(REMOTE "$ENV{CPPMCACHE_TEST_REMOTE}")

include("${CMAKE_CURRENT_LIST_DIR}/Helpers.cmake")

string(RANDOM LENGTH 16 ALPHABET 0123456789abcdef run_id)
if(FAMILY STREQUAL "msvc")
    list(APPEND BASE_FLAGS "/DCPPMCACHE_TEST_RUN=0x${run_id}")
else()
    list(APPEND BASE_FLAGS "-DCPPMCACHE_TEST_RUN=0x${run_id}")
endif()

file(REMOVE_RECURSE "${WORK_DIR}")
write_consumer()
write_api("int a;")
write_implementation(2)
set(bmi "api.${BMI_EXTENSION}")
set(outputs api.${OBJ} ${bmi} api_impl.${OBJ} main.${OBJ})

execute_process(COMMAND "${PREVIOUS}" --version OUTPUT_VARIABLE previous_version OUTPUT_STRIP_TRAILING_WHITESPACE)
execute_process(COMMAND "${CPPMCACHE}" --version OUTPUT_VARIABLE current_version OUTPUT_STRIP_TRAILING_WHITESPACE)
message(STATUS "previous: ${previous_version}; under test: ${current_version}")

# Compiles the three units with `binary` against the cache directory `directory` (and the server,
# if there is one), after the outputs were deleted. `expected` is hit, miss or any. The result is
# the number of units that were hits. The restored outputs are compared with the reference ones, as
# a hit must give the very bytes that were stored.
function(build binary directory expected hits_variable)
    file(REMOVE_RECURSE "${WORK_DIR}/out")
    file(MAKE_DIRECTORY "${WORK_DIR}/out")
    set(remote --unset=CPPMCACHE_REMOTE)
    if(REMOTE AND ARGN STREQUAL "REMOTE")
        set(remote "CPPMCACHE_REMOTE=${REMOTE}")
    endif()
    set(ENVIRONMENT ${CMAKE_COMMAND} -E env "CPPMCACHE_DIR=${WORK_DIR}/${directory}" ${remote}
        --unset=CPPMCACHE_DISABLE --unset=CPPMCACHE_RECACHE --unset=CPPMCACHE_VERIFY --unset=CPPMCACHE_LOG
        --unset=CPPMCACHE_REMOTE_READ_ONLY --unset=CPPMCACHE_BASEDIR --unset=CPPMCACHE_COMPILERCHECK)
    set(CPPMCACHE "${binary}")
    read_counter(hit before)
    compile_all(${expected} ${expected} ${expected})
    read_counter(hit after)
    math(EXPR hits "${after} - ${before}")
    expect_output("4 42")
    foreach(output IN LISTS outputs)
        file(SHA256 "${WORK_DIR}/out/${output}" produced)
        get_property(reference GLOBAL PROPERTY reference_${directory}_${output})
        if(reference AND hits GREATER 0 AND NOT produced STREQUAL reference)
            message(FATAL_ERROR "${output} restored by ${binary} differs from the one that was stored")
        endif()
        if(NOT reference)
            set_property(GLOBAL PROPERTY reference_${directory}_${output} "${produced}")
        endif()
    endforeach()
    set(${hits_variable} ${hits} PARENT_SCOPE)
endfunction()

# `first` writes a directory, then `second` uses it, then `first` again: its own entries must still
# be there.
function(share_directory first second label)
    message(STATUS "${label}: ${first} writes, ${second} reads the same directory")
    set(directory cache-${label})
    build("${first}" ${directory} miss unused)
    build("${second}" ${directory} any shared)
    if(shared EQUAL 3)
        message(STATUS "  ${second} reuses what ${first} stored: the format of the cache is the same")
    elseif(shared EQUAL 0)
        message(STATUS "  ${second} stores its own entries: the format of the cache differs")
    else()
        message(FATAL_ERROR "${shared} hit(s) of 3: a cache is either shared or not")
    endif()
    build("${second}" ${directory} hit unused)
    build("${first}" ${directory} hit unused)
endfunction()

share_directory("${PREVIOUS}" "${CPPMCACHE}" previous-first)
share_directory("${CPPMCACHE}" "${PREVIOUS}" current-first)

if(REMOTE)
    # Two machines with a cache directory each, one server: a hit from the server, or a compilation
    # that is published, and in both cases a build that works.
    function(share_server first second label)
        message(STATUS "${label}: ${first} publishes, ${second} fetches")
        build("${first}" remote-${label}-a miss unused REMOTE)
        build("${second}" remote-${label}-b any shared REMOTE)
        message(STATUS "  ${shared} unit(s) of 3 were hits")
        build("${second}" remote-${label}-b hit unused)
    endfunction()
    share_server("${PREVIOUS}" "${CPPMCACHE}" previous-first)
    # The second pair needs keys of its own: the server is shared and keeps what it is given.
    string(RANDOM LENGTH 16 ALPHABET 0123456789abcdef second_id)
    if(FAMILY STREQUAL "msvc")
        list(APPEND BASE_FLAGS "/DCPPMCACHE_TEST_PAIR=0x${second_id}")
    else()
        list(APPEND BASE_FLAGS "-DCPPMCACHE_TEST_PAIR=0x${second_id}")
    endif()
    share_server("${CPPMCACHE}" "${PREVIOUS}" current-first)
endif()

message(STATUS "versions integration test (${FAMILY}) passed")
