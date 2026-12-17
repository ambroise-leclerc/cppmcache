# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Ambroise Leclerc

# Integration test of Clang's configuration files: a change of one gives the object of the new
# options, whether the command names the file or Clang finds it by itself.
#
#   cmake -DCPPMCACHE=<exe> -DCOMPILER=<clang++> -DWORK_DIR=<directory> -P ClangConfiguration.cmake

foreach(required CPPMCACHE COMPILER WORK_DIR)
    if(NOT DEFINED ${required})
        message(FATAL_ERROR "${required} must be defined")
    endif()
endforeach()
set(FAMILY clang)
set(VARIANT plain)

include("${CMAKE_CURRENT_LIST_DIR}/Helpers.cmake")

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}/bin" "${WORK_DIR}/user")
file(WRITE "${WORK_DIR}/unit.cpp" "const char* v = VALUE;\n")
set(ENVIRONMENT ${CMAKE_COMMAND} -E env "CPPMCACHE_DIR=${WORK_DIR}/cache" --unset=CPPMCACHE_DISABLE --unset=CPPMCACHE_RECACHE
    --unset=CPPMCACHE_LOG --unset=CPPMCACHE_REMOTE --unset=CPPMCACHE_BASEDIR --unset=CPPMCACHE_COMPILERCHECK --unset=CLANG_NO_DEFAULT_CONFIG)

# A Clang whose user directory is ${WORK_DIR}/user: it reads the clang++.cfg there on its own.
set(WRAPPER "${WORK_DIR}/bin/clang++")
file(WRITE "${WRAPPER}" "#!/bin/sh
exec \"${COMPILER}\" \"--config-user-dir=${WORK_DIR}/user\" \"$@\"
")
file(CHMOD "${WRAPPER}" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE)

# Compiles unit.cpp with `compiler` and `arguments`, and requires an object that holds `value`, and
# that only the `expected` counter (hit, miss or passthrough) advances.
function(build compiler value expected)
    read_counter(hit hits_before)
    read_counter(miss misses_before)
    read_counter(passthrough passed_before)
    file(REMOVE "${WORK_DIR}/unit.o")
    execute_process(COMMAND ${ENVIRONMENT} "${CPPMCACHE}" "${compiler}" ${ARGN} -c unit.cpp -o unit.o
        WORKING_DIRECTORY "${WORK_DIR}" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE output)
    if(NOT status EQUAL 0 OR NOT EXISTS "${WORK_DIR}/unit.o")
        message(FATAL_ERROR "compilation with ${ARGN} failed:\n${output}")
    endif()
    file(READ "${WORK_DIR}/unit.o" object HEX)
    string(HEX "${value}" marker)
    string(FIND "${object}" "${marker}" at)
    if(at EQUAL -1)
        message(FATAL_ERROR "${ARGN}: the object does not hold ${value}")
    endif()
    read_counter(hit hits_after)
    read_counter(miss misses_after)
    read_counter(passthrough passed_after)
    math(EXPR hits "${hits_after} - ${hits_before}")
    math(EXPR misses "${misses_after} - ${misses_before}")
    math(EXPR passed "${passed_after} - ${passed_before}")
    set(counts "${hits}${misses}${passed}")
    if((expected STREQUAL "hit" AND NOT counts STREQUAL "100") OR (expected STREQUAL "miss" AND NOT counts STREQUAL "010")
            OR (expected STREQUAL "passthrough" AND NOT counts STREQUAL "001"))
        message(FATAL_ERROR "${ARGN}: a ${expected} was expected, got ${hits} hit(s), ${misses} miss(es), ${passed} passed through")
    endif()
endfunction()

message(STATUS "1. a file the command names is passed through")
file(WRITE "${WORK_DIR}/named.cfg" "-DVALUE=\\\"named-first\\\"\n")
build("${COMPILER}" named-first passthrough --config=./named.cfg)
file(WRITE "${WORK_DIR}/named.cfg" "-DVALUE=\\\"named-second\\\"\n")
build("${COMPILER}" named-second passthrough --config ./named.cfg)

message(STATUS "2. a file Clang finds by itself is part of the key, and so is a file it includes")
file(WRITE "${WORK_DIR}/user/clang++.cfg" "# comment\n-DVALUE=\\\"implicit-first\\\"\n")
build("${WRAPPER}" implicit-first miss)
build("${WRAPPER}" implicit-first hit)
file(WRITE "${WORK_DIR}/user/clang++.cfg" "-DVALUE=\\\"implicit-second\\\"\n")
build("${WRAPPER}" implicit-second miss)
file(WRITE "${WORK_DIR}/user/clang++.cfg" "@<CFGDIR>/more.rsp\n")
file(WRITE "${WORK_DIR}/user/more.rsp" "-DVALUE=\\\"included-first\\\"\n")
build("${WRAPPER}" included-first miss)
file(WRITE "${WORK_DIR}/user/more.rsp" "-DVALUE=\\\"included-second\\\"\n")
build("${WRAPPER}" included-second miss)
build("${WRAPPER}" included-second hit)

message(STATUS "3. a file with options the cache cannot follow passes everything through")
file(WRITE "${WORK_DIR}/user/clang++.cfg" "-DVALUE=\\\"with-output\\\" -gsplit-dwarf\n")
build("${WRAPPER}" with-output passthrough)
file(WRITE "${WORK_DIR}/user/clang++.cfg" "-DVALUE=\\\"dated\\\" -DWHEN=__DA" "TE__\n")
build("${WRAPPER}" dated passthrough)

# The relative directory of the file could be overridden by the command, which would not be seen.
file(WRITE "${WORK_DIR}/user/clang++.cfg" "-DVALUE=\\\"covered\\\" -fprofile-instr-generate -fcoverage-mapping -fcoverage-compilation-dir=.\n")
build("${WRAPPER}" covered passthrough)

# The directory does not exist at first: a header that appears in it later must be seen.
file(WRITE "${WORK_DIR}/user/clang++.cfg" "-I<CFGDIR>/include -I<CFGDIR>/fallback\n")
file(WRITE "${WORK_DIR}/user/fallback/value.h" "#define VALUE \"fallback-header\"\n")
file(WRITE "${WORK_DIR}/unit.cpp" "#include <value.h>\nconst char* v = VALUE;\n")
build("${WRAPPER}" fallback-header miss)
build("${WRAPPER}" fallback-header hit)
file(WRITE "${WORK_DIR}/user/include/value.h" "#define VALUE \"shadowing-header\"\n")
build("${WRAPPER}" shadowing-header miss)
file(WRITE "${WORK_DIR}/unit.cpp" "const char* v = VALUE;\n")
file(WRITE "${WORK_DIR}/user/clang++.cfg" "-DVALUE=\\\"redirected\\\" -o ${WORK_DIR}/elsewhere.o\n")
read_counter(passthrough passed_before)
execute_process(COMMAND ${ENVIRONMENT} "${CPPMCACHE}" "${WRAPPER}" -c unit.cpp WORKING_DIRECTORY "${WORK_DIR}" RESULT_VARIABLE status)
read_counter(passthrough passed_after)
math(EXPR passed "${passed_after} - ${passed_before}")
if(NOT status EQUAL 0 OR NOT passed EQUAL 1 OR NOT EXISTS "${WORK_DIR}/elsewhere.o")
    message(FATAL_ERROR "an object path set by a configuration file must pass the command through (${status}, ${passed})")
endif()

# A test of a header written in a macro of the file: the header that appears later must be seen.
file(WRITE "${WORK_DIR}/user/clang++.cfg" "-I<CFGDIR>/include \"-DPROBE=__has_in" "clude(<later.h>)\"\n")
file(WRITE "${WORK_DIR}/unit.cpp" "#if PROBE\nconst char* v = \"with-later\";\n#else\nconst char* v = \"without-later\";\n#endif\n")
build("${WRAPPER}" without-later miss)
file(WRITE "${WORK_DIR}/user/include/later.h" "\n")
build("${WRAPPER}" with-later miss)
file(WRITE "${WORK_DIR}/unit.cpp" "const char* v = VALUE;\n")

message(STATUS "4. --no-default-config turns the files off")
build("${WRAPPER}" plain miss --no-default-config -DVALUE="plain")

message(STATUS "Clang configuration integration test passed")
