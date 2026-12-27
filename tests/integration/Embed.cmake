# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Ambroise Leclerc

# Integration test of `#embed`: a unit that reads a binary file through the directive is cached, a
# textual header that holds a NUL byte is not, and a file that would be embedded instead of another
# is seen.
#
#   cmake -DCPPMCACHE=<exe> -DCOMPILER=<compiler> -DFAMILY=gcc|clang -DWORK_DIR=<directory> -P Embed.cmake
#
# Skipped (77) with a compiler that does not know the directive.

foreach(required CPPMCACHE COMPILER FAMILY WORK_DIR)
    if(NOT DEFINED ${required})
        message(FATAL_ERROR "${required} must be defined")
    endif()
endforeach()
set(VARIANT plain)
include("${CMAKE_CURRENT_LIST_DIR}/Helpers.cmake")

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}/src" "${WORK_DIR}/first" "${WORK_DIR}/second")
set(ENVIRONMENT ${CMAKE_COMMAND} -E env "CPPMCACHE_DIR=${WORK_DIR}/cache" --unset=CPPMCACHE_DISABLE
    --unset=CPPMCACHE_RECACHE --unset=CPPMCACHE_LOG --unset=CPPMCACHE_REMOTE --unset=CPPMCACHE_BASEDIR)

# CMake cannot write a NUL byte: the binary files are made by the compiler, as objects.
file(WRITE "${WORK_DIR}/data.cpp" "int data = 1;\n")
execute_process(COMMAND "${COMPILER}" -c data.cpp -o one.bin WORKING_DIRECTORY "${WORK_DIR}" RESULT_VARIABLE status)
file(WRITE "${WORK_DIR}/data.cpp" "int data = 2;\nint more = 3;\n")
execute_process(COMMAND "${COMPILER}" -c data.cpp -o two.bin WORKING_DIRECTORY "${WORK_DIR}" RESULT_VARIABLE status_two)
if(NOT status EQUAL 0 OR NOT status_two EQUAL 0)
    message(FATAL_ERROR "the compiler cannot make the binary files")
endif()

file(WRITE "${WORK_DIR}/src/probe.cpp" "const unsigned char probe[] = {\n#embed \"probe.cpp\"\n};\n")
execute_process(COMMAND "${COMPILER}" -std=c++23 -c src/probe.cpp -o probe.o WORKING_DIRECTORY "${WORK_DIR}"
    RESULT_VARIABLE status OUTPUT_QUIET ERROR_QUIET)
if(NOT status EQUAL 0)
    message(STATUS "the compiler does not know #embed: skipped")
    cmake_language(EXIT 77)
endif()

# Compiles src/unit.cpp with the given options through the cache, and requires the outcome.
function(build expected)
    read_counter(hit hits_before)
    read_counter(miss misses_before)
    execute_process(COMMAND ${ENVIRONMENT} "${CPPMCACHE}" "${COMPILER}" -std=c++23 ${ARGN} -MD -MF unit.d -c src/unit.cpp -o unit.o
        WORKING_DIRECTORY "${WORK_DIR}" RESULT_VARIABLE status OUTPUT_VARIABLE log ERROR_VARIABLE log)
    if(NOT status EQUAL 0)
        message(FATAL_ERROR "compilation failed:\n${log}")
    endif()
    read_counter(hit hits_after)
    read_counter(miss misses_after)
    math(EXPR hits "${hits_after} - ${hits_before}")
    math(EXPR misses "${misses_after} - ${misses_before}")
    if(expected STREQUAL "hit" AND (NOT hits EQUAL 1 OR NOT misses EQUAL 0))
        message(FATAL_ERROR "hit expected, got ${hits} hit(s) and ${misses} miss(es)")
    elseif(expected STREQUAL "miss" AND (NOT hits EQUAL 0 OR NOT misses EQUAL 1))
        message(FATAL_ERROR "miss expected, got ${hits} hit(s) and ${misses} miss(es): a stale object was served")
    elseif(expected STREQUAL "uncached" AND (NOT hits EQUAL 0 OR NOT misses EQUAL 0))
        message(FATAL_ERROR "neither a hit nor a stored miss expected, got ${hits} hit(s) and ${misses} miss(es)")
    endif()
endfunction()

function(unit text)
    file(WRITE "${WORK_DIR}/src/unit.cpp" "extern const unsigned char data[];\nconst unsigned char data[] = {\n${text}\n};\n")
endfunction()

message(STATUS "1. a binary file read by #embed: a miss, a hit, and a miss again once it changes")
configure_file("${WORK_DIR}/one.bin" "${WORK_DIR}/src/b.bin" COPYONLY)
unit("#embed \"b.bin\"")
build(miss)
build(hit)
configure_file("${WORK_DIR}/two.bin" "${WORK_DIR}/src/b.bin" COPYONLY)
build(miss)
build(hit)

message(STATUS "2. a header with a NUL byte that is included, and a name given by a macro, are not cached")
file(COPY "${CMAKE_CURRENT_LIST_DIR}/NulHeader.h" DESTINATION "${WORK_DIR}/src")
file(WRITE "${WORK_DIR}/src/unit.cpp" "#include \"NulHeader.h\"\nint unit() { return fromNulHeader(); }\n")
build(uncached)
file(WRITE "${WORK_DIR}/src/unit.cpp" "#define NAME \"b.bin\"\nextern const unsigned char data[];\nconst unsigned char data[] = {\n#embed NAME\n};\n")
build(uncached)

# The same when the data holds no NUL byte: where the name would be looked for is not known.
file(WRITE "${WORK_DIR}/src/text.txt" "1,2,3\n")
file(WRITE "${WORK_DIR}/src/unit.cpp" "#define NAME \"text.txt\"\nextern const unsigned char data[];\nconst unsigned char data[] = {\n#embed NAME\n};\n")
build(uncached)

# A header that an inactive directive also names is still read as a header: what it tests is seen.
file(WRITE "${WORK_DIR}/src/unit.cpp" "#include \"Probing.h\"\n#if 0\n#embed \"Probing.h\"\n#endif\nint unit() { return probed(); }\n")
file(COPY "${CMAKE_CURRENT_LIST_DIR}/Probing.h" DESTINATION "${WORK_DIR}/src")
build(miss)
build(hit)
file(WRITE "${WORK_DIR}/src/appears.h" "\n")
build(miss)

# Whether a file can be embedded depends on files that no dependency file names.
file(WRITE "${WORK_DIR}/src/unit.cpp" "#if __has_embed(\"optional.bin\")\nint unit() { return 1; }\n#else\nint unit() { return 0; }\n#endif\n")
build(uncached)

message(STATUS "3. a quoted name found through --embed-dir: a file beside the source would be embedded instead")
configure_file("${WORK_DIR}/one.bin" "${WORK_DIR}/second/d.bin" COPYONLY)
unit("#embed \"d.bin\"")
build(miss --embed-dir=first --embed-dir=second)
build(hit --embed-dir=first --embed-dir=second)
configure_file("${WORK_DIR}/two.bin" "${WORK_DIR}/src/d.bin" COPYONLY)
build(miss --embed-dir=first --embed-dir=second)

message(STATUS "4. a name in angle brackets: a file in an earlier directory would be embedded instead")
unit("#embed <d.bin>")
build(miss --embed-dir=first --embed-dir=second)
build(hit --embed-dir=first --embed-dir=second)
file(WRITE "${WORK_DIR}/first/d.bin" "text\n")
build(miss --embed-dir=first --embed-dir=second)

message(STATUS "embed integration test passed")
