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
# still a hit for it after the other has used the directory. How many entries of the first the
# second finds is reported, not required: the format and the keys are not stable interfaces, and a
# change of them only costs misses, for all the units or for some.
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
# if there is one), after the outputs were deleted. `expected` is hit, miss or any. `group` names
# the cache that the build belongs to: the outputs of every unit that is compiled are recorded
# for the group, and a unit that is a hit must give bytes that were recorded, since a hit gives the
# very bytes that were stored by one version or the other. The result is the number of units that were hits.
function(build binary directory group expected hits_variable)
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
    set(total 0)
    foreach(unit IN ITEMS "api.cppm|api.${OBJ} ${bmi}" "api_impl.cpp|api_impl.${OBJ}" "main.cpp|main.${OBJ}")
        string(REPLACE "|" ";" parts "${unit}")
        list(GET parts 0 source)
        list(GET parts 1 produced_by_unit)
        string(REPLACE " " ";" produced_by_unit "${produced_by_unit}")
        list(GET produced_by_unit 0 object)
        read_counter(hit before)
        compile(${source} out/${object} ${expected})
        read_counter(hit after)
        math(EXPR was_hit "${after} - ${before}")
        math(EXPR total "${total} + ${was_hit}")
        foreach(output IN LISTS produced_by_unit)
            # The BMI is written into out/ as well as the object.
            set(path "${WORK_DIR}/out/${output}")
            file(SHA256 "${path}" produced)
            get_property(stored GLOBAL PROPERTY stored_${group}_${output})
            if(was_hit)
                if(NOT produced IN_LIST stored)
                    message(FATAL_ERROR "${output} restored by ${binary} is none of the bytes that were stored")
                endif()
            else()
                set_property(GLOBAL APPEND PROPERTY stored_${group}_${output} "${produced}")
            endif()
        endforeach()
    endforeach()
    expect_output("4 42")
    read_counter(remote_store remote_stores)
    read_counter(remote_hit remote_hits)
    read_counter(remote_error remote_errors)
    set(remote_stores ${remote_stores} PARENT_SCOPE)
    set(remote_hits ${remote_hits} PARENT_SCOPE)
    set(remote_errors ${remote_errors} PARENT_SCOPE)
    set(${hits_variable} ${total} PARENT_SCOPE)
endfunction()

# `first` writes a directory, then `second` uses it, then `first` again: its own entries must still
# be there.
function(share_directory first second label)
    message(STATUS "${label}: ${first} writes, ${second} reads the same directory")
    set(directory cache-${label})
    build("${first}" ${directory} ${label} miss unused)
    build("${second}" ${directory} ${label} any shared)
    message(STATUS "  ${shared} unit(s) of 3 were hits for ${second}: the entries of a key that did not change are used, the others rewritten")
    build("${second}" ${directory} ${label} hit unused)
    build("${first}" ${directory} ${label} hit unused)
endfunction()

share_directory("${PREVIOUS}" "${CPPMCACHE}" previous-first)
share_directory("${CPPMCACHE}" "${PREVIOUS}" current-first)

if(REMOTE)
    # Two machines with a cache directory each, one server: a hit from the server, or a compilation
    # that is published, and in both cases a build that works.
    function(share_server first second label)
        message(STATUS "${label}: ${first} publishes, ${second} fetches")
        # Each machine has a directory of its own, empty: what the second one hits comes from the
        # server, so the server is exercised in both directions, even when the keys differ and the
        # second version has to compile.
        build("${first}" remote-${label}-a remote-${label} miss unused REMOTE)
        if(NOT remote_stores EQUAL 3 OR NOT remote_errors EQUAL 0)
            message(FATAL_ERROR "${first} published ${remote_stores} of 3 units, with ${remote_errors} remote error(s)")
        endif()
        build("${second}" remote-${label}-b remote-${label} any shared REMOTE)
        if(NOT remote_hits EQUAL shared OR NOT remote_errors EQUAL 0)
            message(FATAL_ERROR "${second}: ${shared} hit(s), of which ${remote_hits} from the server, with ${remote_errors} remote error(s)")
        endif()
        message(STATUS "  ${shared} unit(s) of 3 were hits")
        build("${second}" remote-${label}-b remote-${label} hit unused)
        # A third machine, empty, of the version that published: what it published is still on the
        # server, whatever the other version did with it.
        build("${first}" remote-${label}-c remote-${label} hit unused REMOTE)
        if(NOT remote_hits EQUAL 3 OR NOT remote_errors EQUAL 0)
            message(FATAL_ERROR "${first}: ${remote_hits} of 3 units come from the server again, with ${remote_errors} remote error(s)")
        endif()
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
