# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Ambroise Leclerc

# Integration test of outputs whose path is close to what the system takes: whatever the compiler can
# write, a hit restores. Windows holds a path to 259 characters, and other systems a name to 255 bytes; the
# temporary file of a restoration is beside the output and must fit too.
#
#   cmake -DCPPMCACHE=<exe> -DCOMPILER=<compiler> -DFAMILY=gcc|clang|msvc -DWORK_DIR=<directory>
#         -P LongPath.cmake

foreach(required CPPMCACHE COMPILER FAMILY WORK_DIR)
    if(NOT DEFINED ${required})
        message(FATAL_ERROR "${required} must be defined")
    endif()
endforeach()

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")
file(WRITE "${WORK_DIR}/unit.cpp" "int unit() { return 1; }\n")

set(ENVIRONMENT ${CMAKE_COMMAND} -E env "CPPMCACHE_DIR=${WORK_DIR}/cache" "CPPMCACHE_LOG=${WORK_DIR}/log" --unset=CPPMCACHE_BASEDIR
    --unset=CPPMCACHE_REMOTE --unset=CPPMCACHE_RECACHE --unset=CPPMCACHE_DISABLE --unset=CPPMCACHE_MAXSIZE)

# Compiles unit.cpp into `object`, requires `expected` in the log, and the object to be there.
function(compile object expected)
    if(FAMILY STREQUAL "msvc")
        set(arguments /nologo /c unit.cpp "/Fo${object}")
    else()
        set(arguments -c unit.cpp -o "${object}")
    endif()
    file(REMOVE "${WORK_DIR}/log")
    execute_process(COMMAND ${ENVIRONMENT} "${CPPMCACHE}" "${COMPILER}" ${arguments}
        WORKING_DIRECTORY "${WORK_DIR}" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE output)
    if(NOT status EQUAL 0)
        message(FATAL_ERROR "compilation failed:\n${output}")
    endif()
    file(READ "${WORK_DIR}/log" log)
    string(FIND "${log}" "\t${expected}" found)
    if(found EQUAL -1)
        message(FATAL_ERROR "'${expected}' expected for ${object}: ${log}")
    endif()
    if(NOT EXISTS "${object}")
        message(FATAL_ERROR "no object at ${object}")
    endif()
endfunction()

# A path under WORK_DIR of `length` characters, made long by a directory or by the name of the file.
function(path_of length by result)
    string(LENGTH "${WORK_DIR}/${by}" used)
    # The rest is one separator, the directory or the name, and `/u.obj` or `.obj`.
    math(EXPR fill "${length} - ${used} - 1 - 6")
    if(by STREQUAL "name")
        math(EXPR fill "${fill} + 2")
    endif()
    if(fill LESS 1 OR fill GREATER 250)
        message(FATAL_ERROR "the test is run from a directory too long, or too short, for a path of ${length} characters: ${WORK_DIR}")
    endif()
    string(REPEAT "d" ${fill} filler)
    if(by STREQUAL "name")
        set(path "${WORK_DIR}/${by}/${filler}.obj")
    else()
        set(path "${WORK_DIR}/${by}/${filler}/u.obj")
    endif()
    set(${result} "${path}" PARENT_SCOPE)
endfunction()

set(objects "")
if(CMAKE_HOST_WIN32)
    # 226 was the longest path restored, when the temporary name added 33 characters to it.
    foreach(length 226 227 240 250)
        foreach(by directory name)
            path_of(${length} ${by} object)
            list(APPEND objects "${object}")
        endforeach()
    endforeach()
else()
    # The compiler itself needs no room beyond the 255 bytes of a name.
    foreach(length 222 223 240 250)
        string(REPEAT "n" ${length} name)
        list(APPEND objects "${WORK_DIR}/${name}.o")
    endforeach()
endif()

foreach(object IN LISTS objects)
    get_filename_component(directory "${object}" DIRECTORY)
    get_filename_component(name "${object}" NAME)
    string(LENGTH "${object}" length)
    string(LENGTH "${name}" name_length)
    message(STATUS "an object whose path has ${length} characters, and whose name has ${name_length}")
    file(MAKE_DIRECTORY "${directory}")
    file(REMOVE_RECURSE "${WORK_DIR}/cache")
    compile("${object}" "miss\t")
    file(SHA256 "${object}" compiled)
    file(REMOVE "${object}")
    compile("${object}" "hit\t")
    file(SHA256 "${object}" restored)
    if(NOT restored STREQUAL compiled)
        message(FATAL_ERROR "the object restored is not the one compiled: ${object}")
    endif()
    # Over a file that is there, and with nothing left beside it.
    compile("${object}" "hit\t")
    file(GLOB left "${directory}/*.tmp.*")
    if(left)
        message(FATAL_ERROR "a temporary file is left: ${left}")
    endif()
endforeach()

# A directory where the compiler can rewrite the object that is there, but where no file can be created:
# the reason of the miss is the restoration, not an eviction.
set(permissions_apply FALSE)
if(NOT CMAKE_HOST_WIN32)
    execute_process(COMMAND id -u OUTPUT_VARIABLE user OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    if(NOT user STREQUAL "0")
        set(permissions_apply TRUE)
    endif()
endif()
if(permissions_apply)
    message(STATUS "an output that cannot be restored")
    file(MAKE_DIRECTORY "${WORK_DIR}/closed")
    file(REMOVE_RECURSE "${WORK_DIR}/cache")
    compile("${WORK_DIR}/closed/unit.o" "miss\t")
    file(CHMOD "${WORK_DIR}/closed" PERMISSIONS OWNER_READ OWNER_EXECUTE)
    compile("${WORK_DIR}/closed/unit.o" "miss\t")
    file(CHMOD "${WORK_DIR}/closed" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE)
    file(READ "${WORK_DIR}/log" log)
    if(NOT log MATCHES "\tan output could not be restored: [^\n]*/closed/unit\\.o\n")
        message(FATAL_ERROR "the reason must be the restoration: ${log}")
    endif()
else()
    message(STATUS "an output that cannot be restored: skipped, file permissions do not keep this user out")
endif()

message(STATUS "long path integration test (${FAMILY}) passed")
