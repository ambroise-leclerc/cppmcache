# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Ambroise Leclerc

# Integration test of the files read by the assembler's .incbin and .include directives, which no
# compiler names in its dependency file: a change of one never gives the old object.
#
#   cmake -DCPPMCACHE=<exe> -DCOMPILER=<compiler> -DFAMILY=gcc|clang -DWORK_DIR=<directory>
#         -P AssemblerInput.cmake

foreach(required CPPMCACHE COMPILER FAMILY WORK_DIR)
    if(NOT DEFINED ${required})
        message(FATAL_ERROR "${required} must be defined")
    endif()
endforeach()
set(VARIANT plain)

include("${CMAKE_CURRENT_LIST_DIR}/Helpers.cmake")

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")
set(ENVIRONMENT ${CMAKE_COMMAND} -E env "CPPMCACHE_DIR=${WORK_DIR}/cache" --unset=CPPMCACHE_DISABLE --unset=CPPMCACHE_RECACHE
    --unset=CPPMCACHE_LOG --unset=CPPMCACHE_REMOTE --unset=CPPMCACHE_BASEDIR --unset=CPPMCACHE_COMPILERCHECK)

set(incbin "\\n.incbin \\\"blob\\\"\\n.text\\n")
file(WRITE "${WORK_DIR}/source.cpp" "asm(\".section .rodata${incbin}\");\nint q;\n")
file(WRITE "${WORK_DIR}/embed.h" "asm(\".section .rodata${incbin}\");\n")
file(WRITE "${WORK_DIR}/header.cpp" "#include \"embed.h\"\nint q;\n")
file(WRITE "${WORK_DIR}/bare.s" ".section .rodata\n.incbin \"blob\"\n")
file(WRITE "${WORK_DIR}/macro.cpp" "asm(DIRECTIVE);\nint q;\n")
file(WRITE "${WORK_DIR}/include.cpp" "asm(\".include \\\"part.s\\\"\\n.text\\n\");\nint q;\n")

# Compiles with `arguments` after having written `marker` to the file read by the assembler, and
# requires an object that holds it.
function(build marker)
    file(WRITE "${WORK_DIR}/blob" "${marker}")
    file(WRITE "${WORK_DIR}/part.s" ".section .rodata\n.ascii \"${marker}\"\n")
    file(REMOVE "${WORK_DIR}/out.o")
    execute_process(COMMAND ${ENVIRONMENT} "${CPPMCACHE}" "${COMPILER}" ${ARGN} -c -o out.o
        WORKING_DIRECTORY "${WORK_DIR}" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE output)
    if(NOT status EQUAL 0 OR NOT EXISTS "${WORK_DIR}/out.o")
        message(FATAL_ERROR "compilation with ${ARGN} failed:\n${output}")
    endif()
    file(READ "${WORK_DIR}/out.o" object HEX)
    string(HEX "${marker}" expected)
    string(FIND "${object}" "${expected}" at)
    if(at EQUAL -1)
        message(FATAL_ERROR "${ARGN}: the object does not hold ${marker}")
    endif()
endfunction()

set(sources "source.cpp" "header.cpp" "include.cpp")
foreach(source IN LISTS sources)
    message(STATUS "${source}")
    build(marker-first ${source})
    build(marker-second ${source})
endforeach()

message(STATUS "an assembly source given with -x")
build(marker-first -x assembler-with-cpp bare.s)
build(marker-second -x assembler-with-cpp bare.s)

message(STATUS "a directive from a macro of the command line")
set(definition "-DDIRECTIVE=\".section .rodata\\n.incbin \\\"blob\\\"\\n.text\\n\"")
build(marker-first ${definition} macro.cpp)
build(marker-second ${definition} macro.cpp)

read_counter(hit hits)
read_counter(miss misses)
if(NOT hits EQUAL 0 OR NOT misses EQUAL 0)
    message(FATAL_ERROR "nothing was to be stored, got ${hits} hit(s) and ${misses} miss(es)")
endif()

message(STATUS "assembler input integration test (${FAMILY}) passed")
