# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Ambroise Leclerc

# Integration test of CPPMCACHE_IGNORE_COMMENTS: an edit to the comments of a header that moves no line
# is a hit, and the compiler alone would have written the same object; any other edit is a miss.
#
#   cmake -DCPPMCACHE=<exe> -DCOMPILER=<compiler> -DFAMILY=gcc|clang|msvc -DWORK_DIR=<directory>
#         -P IgnoreComments.cmake

foreach(required CPPMCACHE COMPILER FAMILY WORK_DIR)
    if(NOT DEFINED ${required})
        message(FATAL_ERROR "${required} must be defined")
    endif()
endforeach()

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")
set(unit "#include \"header.h\"\nint unit() { return line() + 1; }\n")
file(WRITE "${WORK_DIR}/unit.cpp" "${unit}")

set(ENVIRONMENT ${CMAKE_COMMAND} -E env "CPPMCACHE_DIR=${WORK_DIR}/cache" CPPMCACHE_IGNORE_COMMENTS=1 --unset=CPPMCACHE_BASEDIR
    --unset=CPPMCACHE_REMOTE --unset=CPPMCACHE_RECACHE --unset=CPPMCACHE_DISABLE --unset=CPPMCACHE_MAXSIZE --unset=CPPMCACHE_IGNORE_MACROS)

function(counter name result)
    execute_process(COMMAND ${ENVIRONMENT} "${CPPMCACHE}" --print-stats OUTPUT_VARIABLE stats RESULT_VARIABLE status)
    if(NOT status EQUAL 0 OR NOT stats MATCHES "(^|\n)${name}\t([0-9]+)")
        message(FATAL_ERROR "unreadable statistics: ${stats}")
    endif()
    set(${result} "${CMAKE_MATCH_2}" PARENT_SCOPE)
endfunction()

if(FAMILY STREQUAL "msvc")
    set(base /nologo /c /std:c++20 /showIncludes)
    set(object /Fo)
else()
    set(base -c -std=c++20)
    set(object -o)
endif()

# Writes the header, compiles, and requires a hit or a miss. After a hit, GCC and Clang alone must write the
# object that was restored; an object of MSVC holds its date.
function(edit expected header)
    file(WRITE "${WORK_DIR}/header.h" "${header}")
    counter(hit before)
    execute_process(COMMAND ${ENVIRONMENT} "${CPPMCACHE}" "${COMPILER}" ${base} ${ARGN} unit.cpp ${object}unit.o
        WORKING_DIRECTORY "${WORK_DIR}" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE output)
    if(NOT status EQUAL 0)
        message(FATAL_ERROR "the compilation failed:\n${output}")
    endif()
    counter(hit after)
    math(EXPR hits "${after} - ${before}")
    if((expected STREQUAL "hit" AND NOT hits EQUAL 1) OR (expected STREQUAL "miss" AND NOT hits EQUAL 0))
        message(FATAL_ERROR "${expected} expected with ${ARGN} for:\n${header}")
    endif()
    if(expected STREQUAL "hit" AND NOT FAMILY STREQUAL "msvc")
        file(SHA256 "${WORK_DIR}/unit.o" restored)
        execute_process(COMMAND "${COMPILER}" ${base} ${ARGN} unit.cpp -ounit.o WORKING_DIRECTORY "${WORK_DIR}" COMMAND_ERROR_IS_FATAL ANY)
        file(SHA256 "${WORK_DIR}/unit.o" compiled)
        if(NOT restored STREQUAL compiled)
            message(FATAL_ERROR "the compiler alone writes another object with ${ARGN} for:\n${header}")
        endif()
    endif()
endfunction()

set(code "#ifndef LINE_H\n#define LINE_H\ninline int line() { return __LINE__; }\n#endif")
message(STATUS "1. comments change, and no line moves")
edit(miss "// one\n${code}\n")
edit(hit "// another, longer\n${code}\n")
edit(hit "// one\n${code}  // what it does\n")
edit(hit "/* one */\n${code}\n// more\n\n// at the end\n")
edit(hit "\n${code}\n")

message(STATUS "2. any other edit is a miss")
edit(miss "// one\n// a line more\n${code}\n")
edit(miss "// one\ninline int line() { return __LINE__ + 1; }\n")
edit(miss "// one\n /* moved */ ${code}\n")
edit(miss "// one\n${code}  // falls through\n")
edit(hit "// one\n${code}\n")
file(WRITE "${WORK_DIR}/unit.cpp" "${unit}// a comment of the source\n")
edit(miss "// one\n${code}\n")

message(STATUS "3. debug information that holds a digest of the header, C++11 and a warning keep every edit")
if(FAMILY STREQUAL "msvc")
    edit(miss "// one\n${code}\n" /Z7)
    edit(miss "// two\n${code}\n" /Z7)
    set(warning /W4)
else()
    edit(miss "// one\n${code}\n" -g)
    if(FAMILY STREQUAL "gcc")
        edit(hit "// two\n${code}\n" -g)
    else()
        edit(miss "// two\n${code}\n" -g)
    endif()
    edit(miss "// one\n${code}\n" -include header.h)
    edit(miss "// two\n${code}\n" -include header.h)
    edit(miss "// one\n${code}\n" -std=c++11)
    edit(miss "// two\n${code}\n" -std=c++11)
    set(warning -Wall -Wextra)
endif()
set(unused "inline int line() { int unused; return __LINE__; }")
edit(miss "// one\n${unused}\n" ${warning})
edit(miss "// two\n${unused}\n" ${warning})

message(STATUS "4. without the setting, the entries it made are held to the whole content")
edit(hit "// three\n${code}\n")
list(REMOVE_ITEM ENVIRONMENT CPPMCACHE_IGNORE_COMMENTS=1)
edit(miss "// four\n${code}\n")
edit(hit "// four\n${code}\n")

message(STATUS "ignored comments integration test (${FAMILY}) passed")
