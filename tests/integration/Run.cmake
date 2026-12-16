# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Ambroise Leclerc

# Integration test of `cppmcache run`: the command is a CMake script that appends a line to a journal
# each time it really runs, which tells a hit from a run.
#
#   cmake -DCPPMCACHE=<exe> -DWORK_DIR=<directory> -P Run.cmake

foreach(required CPPMCACHE WORK_DIR)
    if(NOT DEFINED ${required})
        message(FATAL_ERROR "${required} must be defined")
    endif()
endforeach()

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")
file(WRITE "${WORK_DIR}/input.txt" "one\n")
file(WRITE "${WORK_DIR}/listed.txt" "two\n")
file(WRITE "${WORK_DIR}/list.txt" "listed.txt\n\n")
file(WRITE "${WORK_DIR}/tool.cmake" "
file(APPEND journal \"ran\\n\")
file(READ input.txt first)
file(READ listed.txt second)
if(NOT DEFINED ENV{FORGET})
    file(WRITE out/result.txt \"\${first}\${second}\$ENV{FLAVOUR}\$ENV{UNDECLARED}\")
endif()
message(STATUS \"generated\")
if(DEFINED ENV{FAIL})
    message(FATAL_ERROR \"asked to fail\")
endif()
")

set(ENVIRONMENT ${CMAKE_COMMAND} -E env "CPPMCACHE_DIR=${WORK_DIR}/cache" --unset=CPPMCACHE_BASEDIR --unset=CPPMCACHE_REMOTE
    --unset=CPPMCACHE_RECACHE --unset=CPPMCACHE_DISABLE --unset=CPPMCACHE_MAXSIZE --unset=CPPMCACHE_LOG --unset=FLAVOUR --unset=FAIL
    --unset=FORGET --unset=UNDECLARED)

# Runs the tool through cppmcache with the given variables, and requires a run of the tool or a hit,
# the given exit status and content of the output.
function(run expected status content)
    file(REMOVE "${WORK_DIR}/journal")
    execute_process(COMMAND ${ENVIRONMENT} ${ARGN} "${CPPMCACHE}" run ${OPTIONS} --input input.txt --input-list list.txt
            --output out/result.txt --env FLAVOUR -- "${CMAKE_COMMAND}" -P tool.cmake
        WORKING_DIRECTORY "${WORK_DIR}" RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE errors)
    set(ran hit)
    if(EXISTS "${WORK_DIR}/journal")
        set(ran run)
    endif()
    if(NOT ran STREQUAL expected OR NOT result STREQUAL status)
        message(FATAL_ERROR "${ARGN}: ${expected} with status ${status} expected, got ${ran} with ${result}:\n${output}${errors}")
    endif()
    file(READ "${WORK_DIR}/out/result.txt" written)
    if(NOT written STREQUAL content)
        message(FATAL_ERROR "${ARGN}: output '${written}', '${content}' expected")
    endif()
    if(status EQUAL 0 AND NOT output MATCHES "generated")
        message(FATAL_ERROR "the standard output is missing: ${output}")
    endif()
endfunction()

message(STATUS "1. stored, then restored into a directory that was removed")
run(run 0 "one\ntwo\n")
file(REMOVE_RECURSE "${WORK_DIR}/out")
run(hit 0 "one\ntwo\n")

message(STATUS "2. inputs, listed inputs and declared variables are in the key")
file(WRITE "${WORK_DIR}/input.txt" "1\n")
run(run 0 "1\ntwo\n")
file(WRITE "${WORK_DIR}/listed.txt" "2\n")
run(run 0 "1\n2\n")
# The list itself, which the command may read, not only the names it holds.
file(WRITE "${WORK_DIR}/list.txt" "listed.txt\n")
run(run 0 "1\n2\n")
run(run 0 "1\n2\nsweet" FLAVOUR=sweet)
run(hit 0 "1\n2\n")
run(hit 0 "1\n2\n" UNDECLARED=ignored)

message(STATUS "3. a failure and a missing output are not stored, and the old output stays")
file(WRITE "${WORK_DIR}/input.txt" "new\n")
run(run 0 "1\n2\n" FORGET=1)
run(run 1 "new\n2\n" FAIL=1)
run(run 0 "new\n2\n")
run(hit 0 "new\n2\n")

message(STATUS "4. --check runs the command, and tells a result that differs")
set(OPTIONS --check)
run(run 0 "new\n2\n")
run(run 1 "new\n2\nsalt" UNDECLARED=salt)
set(OPTIONS "")
run(hit 0 "new\n2\n")

if(UNIX)
    message(STATUS "5. the same program at another path has a result of its own")
    foreach(copy first second)
        file(WRITE "${WORK_DIR}/${copy}/where" "#!/bin/sh\necho \"$0\" > out/where.txt\n")
        file(CHMOD "${WORK_DIR}/${copy}/where" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE)
    endforeach()
    foreach(copy first second)
        execute_process(COMMAND ${ENVIRONMENT} "${CPPMCACHE}" run --output out/where.txt -- "${WORK_DIR}/${copy}/where"
            WORKING_DIRECTORY "${WORK_DIR}" RESULT_VARIABLE result)
        file(READ "${WORK_DIR}/out/where.txt" written)
        if(NOT result EQUAL 0 OR NOT written MATCHES "/${copy}/where")
            message(FATAL_ERROR "the copy '${copy}' was served the result of another: ${written}")
        endif()
    endforeach()
endif()

if(UNIX)
    message(STATUS "6. an output that is an input under another name, and the permissions of an output")
    file(CREATE_LINK "${WORK_DIR}/input.txt" "${WORK_DIR}/alias.txt" SYMBOLIC)
    file(CREATE_LINK "${WORK_DIR}/input.txt" "${WORK_DIR}/hard.txt")
    foreach(alias alias.txt hard.txt)
        execute_process(COMMAND ${ENVIRONMENT} "CPPMCACHE_LOG=${WORK_DIR}/log" "${CPPMCACHE}" run --input ${alias} --output input.txt
                -- "${CMAKE_COMMAND}" -E true WORKING_DIRECTORY "${WORK_DIR}" RESULT_VARIABLE result)
        file(READ "${WORK_DIR}/log" log)
        if(NOT result EQUAL 0 OR NOT log MATCHES "an output is also an input")
            message(FATAL_ERROR "${alias}: the alias is not seen: ${log}")
        endif()
        file(REMOVE "${WORK_DIR}/log")
    endforeach()
    file(WRITE "${WORK_DIR}/script" "#!/bin/sh\necho x > out/tool && chmod 744 out/tool\n")
    file(CHMOD "${WORK_DIR}/script" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE)
    foreach(round stored restored)
        file(REMOVE "${WORK_DIR}/out/tool")
        execute_process(COMMAND ${ENVIRONMENT} "${CPPMCACHE}" run --output out/tool -- "${WORK_DIR}/script"
            WORKING_DIRECTORY "${WORK_DIR}" RESULT_VARIABLE result)
        execute_process(COMMAND ls -l "${WORK_DIR}/out/tool" OUTPUT_VARIABLE listing)
        if(NOT result EQUAL 0 OR NOT listing MATCHES "^-rwxr--r--")
            message(FATAL_ERROR "${round}: permissions 744 expected: ${listing}")
        endif()
    endforeach()
    file(WRITE "${WORK_DIR}/script" "#!/bin/sh\necho x > out/tool && chmod $(cat mode) out/tool\n")
    file(WRITE "${WORK_DIR}/mode" "755")
    foreach(expected 0 1)
        execute_process(COMMAND ${ENVIRONMENT} "${CPPMCACHE}" run --check --output out/tool -- "${WORK_DIR}/script"
            WORKING_DIRECTORY "${WORK_DIR}" RESULT_VARIABLE result ERROR_QUIET)
        if(NOT result EQUAL expected)
            message(FATAL_ERROR "--check of permissions: status ${expected} expected, got ${result}")
        endif()
        # Not declared: the same command now gives other permissions.
        file(WRITE "${WORK_DIR}/mode" "700")
    endforeach()
    # A link written as an output is not stored: it would come back as a plain file.
    file(WRITE "${WORK_DIR}/script" "#!/bin/sh\necho ran >> journal && ln -sf ../input.txt out/link\n")
    foreach(round first second)
        file(REMOVE "${WORK_DIR}/journal")
        execute_process(COMMAND ${ENVIRONMENT} "${CPPMCACHE}" run --output out/link -- "${WORK_DIR}/script"
            WORKING_DIRECTORY "${WORK_DIR}" RESULT_VARIABLE result)
        if(NOT result EQUAL 0 OR NOT EXISTS "${WORK_DIR}/journal" OR NOT IS_SYMLINK "${WORK_DIR}/out/link")
            message(FATAL_ERROR "${round}: a command that writes a link must run")
        endif()
    endforeach()
    # One output under two names, and a link to nothing written where a file was.
    file(CREATE_LINK "${WORK_DIR}/out" "${WORK_DIR}/linked" SYMBOLIC)
    file(REMOVE "${WORK_DIR}/log")
    execute_process(COMMAND ${ENVIRONMENT} "CPPMCACHE_LOG=${WORK_DIR}/log" "${CPPMCACHE}" run --output out/twice --output linked/twice
            -- "${CMAKE_COMMAND}" -E touch out/twice WORKING_DIRECTORY "${WORK_DIR}" RESULT_VARIABLE result)
    file(READ "${WORK_DIR}/log" log)
    if(NOT result EQUAL 0 OR NOT log MATCHES "two outputs are the same file")
        message(FATAL_ERROR "the two names of one output are not seen: ${log}")
    endif()
    # The program itself, declared as an output: it must still be there to be started.
    file(WRITE "${WORK_DIR}/out/self" "#!/bin/sh\necho ran >> journal\n")
    file(CHMOD "${WORK_DIR}/out/self" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE)
    file(REMOVE "${WORK_DIR}/journal")
    execute_process(COMMAND ${ENVIRONMENT} "${CPPMCACHE}" run --output out/self -- "${WORK_DIR}/out/self"
        WORKING_DIRECTORY "${WORK_DIR}" RESULT_VARIABLE result ERROR_QUIET)
    if(NOT result EQUAL 0 OR NOT EXISTS "${WORK_DIR}/journal")
        message(FATAL_ERROR "a program that is its own output was not run: ${result}")
    endif()
    file(WRITE "${WORK_DIR}/out/dangling" "former\n")
    file(WRITE "${WORK_DIR}/script" "#!/bin/sh\nln -s nowhere out/dangling\n")
    execute_process(COMMAND ${ENVIRONMENT} "${CPPMCACHE}" run --output out/dangling -- "${WORK_DIR}/script"
        WORKING_DIRECTORY "${WORK_DIR}" RESULT_VARIABLE result)
    if(NOT result EQUAL 0 OR NOT IS_SYMLINK "${WORK_DIR}/out/dangling")
        message(FATAL_ERROR "the link that the command wrote was replaced by the former file")
    endif()
endif()

message(STATUS "7. a command that cannot be cached is run")
file(REMOVE "${WORK_DIR}/list.txt")
file(REMOVE "${WORK_DIR}/journal")
execute_process(COMMAND ${ENVIRONMENT} "${CPPMCACHE}" run --input absent.txt --output out/result.txt -- "${CMAKE_COMMAND}" -P tool.cmake
    WORKING_DIRECTORY "${WORK_DIR}" RESULT_VARIABLE result OUTPUT_QUIET ERROR_QUIET)
if(NOT result EQUAL 0 OR NOT EXISTS "${WORK_DIR}/journal")
    message(FATAL_ERROR "a missing input must not prevent the command: ${result}")
endif()
execute_process(COMMAND ${ENVIRONMENT} "${CPPMCACHE}" run --nonsense -- "${CMAKE_COMMAND}" -E true RESULT_VARIABLE result ERROR_QUIET)
if(NOT result EQUAL 2)
    message(FATAL_ERROR "an unknown option: status 2 expected, got ${result}")
endif()

message(STATUS "run integration test passed")
