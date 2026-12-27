# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Ambroise Leclerc

# Integration test of the reasons of misses: what changed since the last entry of the same object is
# named in the log and counted in the statistics, and no value of a macro is shown.
#
#   cmake -DCPPMCACHE=<exe> -DCOMPILER=<compiler> -DFAMILY=gcc|clang|msvc -DWORK_DIR=<directory>
#         -P Explain.cmake

foreach(required CPPMCACHE COMPILER FAMILY WORK_DIR)
    if(NOT DEFINED ${required})
        message(FATAL_ERROR "${required} must be defined")
    endif()
endforeach()

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")
file(WRITE "${WORK_DIR}/value.h" "inline int value() { return 1; }\n")
file(WRITE "${WORK_DIR}/unit.cpp" "#include \"value.h\"\nint unit() { return value(); }\n")

set(ENVIRONMENT ${CMAKE_COMMAND} -E env "CPPMCACHE_DIR=${WORK_DIR}/cache" "CPPMCACHE_LOG=${WORK_DIR}/log" --unset=CPPMCACHE_BASEDIR
    --unset=CPPMCACHE_REMOTE --unset=CPPMCACHE_RECACHE --unset=CPPMCACHE_DISABLE --unset=CPPMCACHE_MAXSIZE)

# How the reasons name a macro: as the compiler's command line spells the option.
set(D "-D")
if(FAMILY STREQUAL "msvc")
    set(D "/D")
endif()

set(DIRECTORY "${WORK_DIR}")

# Compiles unit.cpp with the given options, and requires the log to end its line with `reason`.
function(compile reason)
    if(FAMILY STREQUAL "msvc")
        set(arguments /nologo /c unit.cpp /Founit.obj ${ARGN})
    else()
        set(arguments -c unit.cpp -o unit.o ${ARGN})
    endif()
    file(REMOVE "${WORK_DIR}/log")
    execute_process(COMMAND ${ENVIRONMENT} "${CPPMCACHE}" "${COMPILER}" ${arguments}
        WORKING_DIRECTORY "${DIRECTORY}" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE output)
    if(NOT status EQUAL 0)
        message(FATAL_ERROR "compilation failed:\n${output}")
    endif()
    file(READ "${WORK_DIR}/log" log)
    if(reason STREQUAL "hit")
        if(NOT log MATCHES "\thit\t")
            message(FATAL_ERROR "a hit expected: ${log}")
        endif()
        return()
    endif()
    string(FIND "${log}" "\t${reason}" found)
    if(found EQUAL -1 OR NOT log MATCHES "\tmiss\t")
        message(FATAL_ERROR "a miss expected, with the reason '${reason}': ${log}")
    endif()
    string(FIND "${log}" "s3cr3t" secret)
    if(NOT secret EQUAL -1)
        message(FATAL_ERROR "the log shows the value of a macro: ${log}")
    endif()
endfunction()

message(STATUS "1. a first compilation, then an option added, changed and removed")
compile("no earlier entry for this object\n")
compile("option ${D}TOKEN: added\n" -DTOKEN=s3cr3t1)
compile("option ${D}TOKEN: value changed\n" -DTOKEN=s3cr3t2)
compile("option ${D}OTHER: added\n" -DTOKEN=s3cr3t2 -DOTHER)
compile("option ${D}TOKEN: removed\n" -DOTHER)
# The first command again: its entry is still there. A hit does not change what was last stored.
compile(hit)

message(STATUS "2. the source and a header")
file(APPEND "${WORK_DIR}/unit.cpp" "int other() { return 2; }\n")
compile("the source changed\n" -DOTHER)
file(WRITE "${WORK_DIR}/value.h" "inline int value() { return 3; }\n")
# MSVC reports the headers by their full path.
if(FAMILY STREQUAL "msvc")
    compile("a header changed: " -DOTHER)
else()
    compile("a header changed: value.h\n" -DOTHER)
endif()

message(STATUS "3. an entry that is gone")
file(REMOVE_RECURSE "${WORK_DIR}/cache/ac")
compile("the entry was evicted\n" -DOTHER)

message(STATUS "4. the statistics count the reasons")
execute_process(COMMAND ${ENVIRONMENT} "${CPPMCACHE}" --print-stats OUTPUT_VARIABLE stats)
foreach(line "miss:no earlier entry for this object\t1" "miss:option ${D}TOKEN: value changed\t1" "miss:a header changed\t1")
    string(FIND "${stats}" "${line}\n" found)
    if(found EQUAL -1)
        message(FATAL_ERROR "no '${line}' in:\n${stats}")
    endif()
endforeach()
execute_process(COMMAND ${ENVIRONMENT} "${CPPMCACHE}" -s OUTPUT_VARIABLE shown)
if(NOT shown MATCHES "Misses, by reason:" OR shown MATCHES "s3cr3t")
    message(FATAL_ERROR "-s:\n${shown}")
endif()

message(STATUS "5. the same sources from a second directory, without CPPMCACHE_BASEDIR")
foreach(directory second third)
    file(MAKE_DIRECTORY "${WORK_DIR}/${directory}")
    file(COPY "${WORK_DIR}/unit.cpp" "${WORK_DIR}/value.h" DESTINATION "${WORK_DIR}/${directory}")
endforeach()
set(DIRECTORY "${WORK_DIR}/second")
compile("compiled from another directory: " -DOTHER)
execute_process(COMMAND ${ENVIRONMENT} "${CPPMCACHE}" -s OUTPUT_VARIABLE shown)
if(NOT shown MATCHES "compiled from another directory +1\n" OR NOT shown MATCHES "CPPMCACHE_BASEDIR is not set")
    message(FATAL_ERROR "-s:\n${shown}")
endif()
execute_process(COMMAND ${ENVIRONMENT} "CPPMCACHE_BASEDIR=${WORK_DIR}" "${CPPMCACHE}" -s OUTPUT_VARIABLE shown)
if(shown MATCHES "CPPMCACHE_BASEDIR is not set")
    message(FATAL_ERROR "-s with a base directory:\n${shown}")
endif()
# The same names of options with another value is another command, and each command keeps its
# directory: the second one stored does not hide the first.
set(DIRECTORY "${WORK_DIR}")
compile("option ${D}MODE: added\n" -DMODE=1 -DOTHER)
compile("option ${D}MODE: value changed\n" -DMODE=2 -DOTHER)
set(DIRECTORY "${WORK_DIR}/third")
compile("compiled from another directory: " -DMODE=1 -DOTHER)
file(REMOVE_RECURSE "${WORK_DIR}/fifth")
file(COPY "${WORK_DIR}/unit.cpp" "${WORK_DIR}/value.h" DESTINATION "${WORK_DIR}/fifth")
set(DIRECTORY "${WORK_DIR}/fifth")
compile("no earlier entry for this object\n" -DMODE=3 -DOTHER)
# A value with a slash is not a path, and the environment is part of the command: neither is served by
# another directory.
set(DIRECTORY "${WORK_DIR}")
compile("option ${D}MODE: value changed\n" -DMODE=1/2 -DOTHER)
file(REMOVE_RECURSE "${WORK_DIR}/seventh")
file(COPY "${WORK_DIR}/unit.cpp" "${WORK_DIR}/value.h" DESTINATION "${WORK_DIR}/seventh")
set(DIRECTORY "${WORK_DIR}/seventh")
compile("no earlier entry for this object\n" -DMODE=1/3 -DOTHER)
# With MSVC the variable, INCLUDE, is a list that `cmake -E env` cannot be handed.
if(NOT FAMILY STREQUAL "msvc")
    file(REMOVE_RECURSE "${WORK_DIR}/eighth")
    file(COPY "${WORK_DIR}/unit.cpp" "${WORK_DIR}/value.h" DESTINATION "${WORK_DIR}/eighth")
    set(DIRECTORY "${WORK_DIR}/eighth")
    set(plain_environment ${ENVIRONMENT})
    list(APPEND ENVIRONMENT "CPATH=${WORK_DIR}/second")
    compile("no earlier entry for this object\n" -DMODE=1 -DOTHER)
    set(ENVIRONMENT ${plain_environment})
endif()
# Another source under the same names was never compiled, and neither were other options.
set(DIRECTORY "${WORK_DIR}/third")
file(REMOVE_RECURSE "${WORK_DIR}/sixth")
file(COPY "${WORK_DIR}/unit.cpp" "${WORK_DIR}/value.h" DESTINATION "${WORK_DIR}/sixth")
set(DIRECTORY "${WORK_DIR}/sixth")
compile("no earlier entry for this object\n" -DOTHER -DMORE)
file(REMOVE_RECURSE "${WORK_DIR}/fourth")
file(COPY "${WORK_DIR}/value.h" DESTINATION "${WORK_DIR}/fourth")
file(WRITE "${WORK_DIR}/fourth/unit.cpp" "int unrelated() { return 4; }\n")
set(DIRECTORY "${WORK_DIR}/fourth")
compile("no earlier entry for this object\n" -DOTHER)

message(STATUS "explain integration test (${FAMILY}) passed")
