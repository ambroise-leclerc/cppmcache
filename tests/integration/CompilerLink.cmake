# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Ambroise Leclerc

# Integration test of cppmcache installed under the name of the compiler: it compiles with the
# compiler of that name found behind it, and its own options never act on the cache.
#
#   cmake -DCPPMCACHE=<exe> -DCOMPILER=<compiler> -DFAMILY=gcc|clang|msvc -DWORK_DIR=<directory>
#         -P CompilerLink.cmake

foreach(required CPPMCACHE COMPILER FAMILY WORK_DIR)
    if(NOT DEFINED ${required})
        message(FATAL_ERROR "${required} must be defined")
    endif()
endforeach()
set(VARIANT plain)

include("${CMAKE_CURRENT_LIST_DIR}/Helpers.cmake")

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}/links")
file(WRITE "${WORK_DIR}/a.cpp" "int main() { return 0; }\n")
get_filename_component(name "${COMPILER}" NAME)
get_filename_component(compiler_directory "${COMPILER}" DIRECTORY)
set(link "${WORK_DIR}/links/${name}")
# A copy where links are not permitted, as on Windows without the privilege.
file(CREATE_LINK "${CPPMCACHE}" "${link}" SYMBOLIC COPY_ON_ERROR)

if(WIN32)
    set(separator ";")
    set(object a.obj)
    set(flags /nologo /c a.cpp)
else()
    set(separator ":")
    set(object a.o)
    set(flags -c a.cpp -o a.o)
endif()
set(path "${WORK_DIR}/links${separator}${compiler_directory}${separator}$ENV{PATH}")
string(REPLACE ";" "\\;" path "${path}")
string(REPLACE ";" "\\;" links_only "${WORK_DIR}/links")
set(clean --unset=CPPMCACHE_DISABLE --unset=CPPMCACHE_RECACHE --unset=CPPMCACHE_LOG --unset=CPPMCACHE_REMOTE --unset=CPPMCACHE_BASEDIR
    --unset=CPPMCACHE_COMPILERCHECK --unset=CPPMCACHE_LINK)
set(ENVIRONMENT ${CMAKE_COMMAND} -E env "CPPMCACHE_DIR=${WORK_DIR}/cache" ${clean})

# Runs a command with the links first in the PATH.
function(run_linked status_variable output_variable)
    execute_process(COMMAND ${CMAKE_COMMAND} -E env "PATH=${path}" "CPPMCACHE_DIR=${WORK_DIR}/cache" ${clean} ${ARGN}
        WORKING_DIRECTORY "${WORK_DIR}" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE output)
    set(${status_variable} "${status}" PARENT_SCOPE)
    set(${output_variable} "${output}" PARENT_SCOPE)
endfunction()

function(compile_through expected)
    read_counter(hit hits_before)
    read_counter(miss misses_before)
    file(REMOVE "${WORK_DIR}/${object}")
    run_linked(status output ${ARGN} ${flags})
    if(NOT status EQUAL 0 OR NOT EXISTS "${WORK_DIR}/${object}")
        message(FATAL_ERROR "${ARGN}: no object, exit code ${status}:\n${output}")
    endif()
    read_counter(hit hits_after)
    read_counter(miss misses_after)
    math(EXPR hits "${hits_after} - ${hits_before}")
    math(EXPR misses "${misses_after} - ${misses_before}")
    if((expected STREQUAL "hit" AND NOT "${hits}${misses}" STREQUAL "10") OR (expected STREQUAL "miss" AND NOT "${hits}${misses}" STREQUAL "01"))
        message(FATAL_ERROR "${ARGN}: a ${expected} was expected, got ${hits} hit(s) and ${misses} miss(es)")
    endif()
endfunction()

message(STATUS "1. a compilation through the link")
compile_through(miss "${link}")
compile_through(hit "${link}")

message(STATUS "2. the link and the compiler it stands for share their entries, also when cppmcache is given the link")
compile_through(hit "${CPPMCACHE}" "${link}")
compile_through(hit "${CPPMCACHE}" "${COMPILER}")

message(STATUS "3. the options of cppmcache, given to the link, are the compiler's")
foreach(option -c -C -s -z --clear)
    run_linked(status output "${link}" ${option})
    if(output MATCHES "Cache size|Cache directory")
        message(FATAL_ERROR "${option} given to the link acted on the cache:\n${output}")
    endif()
endforeach()
compile_through(hit "${link}")

# Another build of cppmcache under the compiler's name, neither named cppmcache nor identical: it is
# passed over too. Windows and macOS would refuse to run an executable with a byte more.
message(STATUS "4. copies of cppmcache under the compiler's name, further in the PATH, are passed over")
file(MAKE_DIRECTORY "${WORK_DIR}/other")
file(COPY_FILE "${CPPMCACHE}" "${WORK_DIR}/other/${name}")
if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux")
    file(APPEND "${WORK_DIR}/other/${name}" "another version")
endif()
set(with_one "${path}")
set(path "${WORK_DIR}/links${separator}${WORK_DIR}/other${separator}${compiler_directory}${separator}$ENV{PATH}")
string(REPLACE ";" "\\;" path "${path}")
compile_through(hit "${link}")
set(path "${with_one}")

message(STATUS "5. without a compiler behind the link, an error")
execute_process(COMMAND ${CMAKE_COMMAND} -E env "PATH=${links_only}" "CPPMCACHE_DIR=${WORK_DIR}/cache" ${clean} "${link}" ${flags}
    WORKING_DIRECTORY "${WORK_DIR}" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE output)
if(status EQUAL 0 OR NOT output MATCHES "no compiler of that name")
    message(FATAL_ERROR "an error was expected, got exit code ${status}:\n${output}")
endif()

if(NOT WIN32)
    message(STATUS "6. wrappers that run the links again, under two names, end in an error")
    file(MAKE_DIRECTORY "${WORK_DIR}/wrappers" "${WORK_DIR}/two")
    foreach(pair "g++;gcc" "gcc;g++")
        list(GET pair 0 own)
        list(GET pair 1 other_name)
        file(WRITE "${WORK_DIR}/wrappers/${own}" "#!/bin/sh\nexec \"${WORK_DIR}/two/${other_name}\" \"$@\"\n")
        file(CHMOD "${WORK_DIR}/wrappers/${own}" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE)
        file(CREATE_LINK "${CPPMCACHE}" "${WORK_DIR}/two/${own}" SYMBOLIC)
    endforeach()
    execute_process(COMMAND ${CMAKE_COMMAND} -E env "PATH=${WORK_DIR}/two:${WORK_DIR}/wrappers:$ENV{PATH}" "CPPMCACHE_DIR=${WORK_DIR}/cache" ${clean}
        "${WORK_DIR}/two/g++" -c a.cpp WORKING_DIRECTORY "${WORK_DIR}" TIMEOUT 60 RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE output)
    if(NOT output MATCHES "keeps starting itself")
        message(FATAL_ERROR "an error was expected, got ${status}:\n${output}")
    endif()
endif()

message(STATUS "compiler link integration test (${FAMILY}) passed")
