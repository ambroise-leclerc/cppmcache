# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Ambroise Leclerc

# Integration test of CPPMCACHE_IGNORE_MACROS: a unit that does not use a listed macro hits whatever
# its value; one that does, directly, through a header, through another macro or by pasting, is keyed
# with it; and the object a hit restores holds no value the compiler alone would not have written.
#
#   cmake -DCPPMCACHE=<exe> -DCOMPILER=<compiler> -DFAMILY=gcc|clang|msvc -DWORK_DIR=<directory>
#         -P IgnoreMacros.cmake

foreach(required CPPMCACHE COMPILER FAMILY WORK_DIR)
    if(NOT DEFINED ${required})
        message(FATAL_ERROR "${required} must be defined")
    endif()
endforeach()

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")
file(WRITE "${WORK_DIR}/plain.h" "inline int plain() { return 1; }\n")
file(WRITE "${WORK_DIR}/plain.cpp" "#include \"plain.h\"\nint unit() { return plain(); }\n")
file(WRITE "${WORK_DIR}/direct.cpp" "const char* direct() { return BUILD_STAMP; }\n")
file(WRITE "${WORK_DIR}/stamp.h" "inline const char* stamp() { return BUILD_STAMP; }\n")
file(WRITE "${WORK_DIR}/header.cpp" "#include \"stamp.h\"\nconst char* viaHeader() { return stamp(); }\n")
file(WRITE "${WORK_DIR}/macro.cpp" "const char* viaMacro() { return ALIAS; }\n")
file(WRITE "${WORK_DIR}/pasted.cpp" "#define BUILD(x) BUILD_##x\nconst char* pasted() { return BUILD(STAMP); }\n")

set(ENVIRONMENT ${CMAKE_COMMAND} -E env "CPPMCACHE_DIR=${WORK_DIR}/cache" "CPPMCACHE_IGNORE_MACROS=BUILD_STAMP" --unset=CPPMCACHE_BASEDIR
    --unset=CPPMCACHE_REMOTE --unset=CPPMCACHE_RECACHE --unset=CPPMCACHE_DISABLE --unset=CPPMCACHE_MAXSIZE)

function(counter name result)
    execute_process(COMMAND ${ENVIRONMENT} "${CPPMCACHE}" --print-stats OUTPUT_VARIABLE stats RESULT_VARIABLE status)
    if(NOT status EQUAL 0 OR NOT stats MATCHES "(^|\n)${name}\t([0-9]+)")
        message(FATAL_ERROR "unreadable statistics: ${stats}")
    endif()
    set(${result} "${CMAKE_MATCH_2}" PARENT_SCOPE)
endfunction()

function(arguments_of unit stamp result)
    if(FAMILY STREQUAL "msvc")
        set(arguments /nologo /c ${unit}.cpp /Fo${unit}.obj "/DBUILD_STAMP=\"${stamp}\"" ${ARGN})
    else()
        set(arguments -c ${unit}.cpp -o ${unit}.o "-DBUILD_STAMP=\"${stamp}\"" ${ARGN})
    endif()
    set(${result} "${arguments}" PARENT_SCOPE)
endfunction()

# Compiles a unit with a value of BUILD_STAMP and requires a hit or a miss.
function(compile unit stamp expected)
    arguments_of(${unit} ${stamp} arguments ${ARGN})
    counter(hit hits_before)
    execute_process(COMMAND ${ENVIRONMENT} "${CPPMCACHE}" "${COMPILER}" ${arguments}
        WORKING_DIRECTORY "${WORK_DIR}" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE output)
    if(NOT status EQUAL 0)
        message(FATAL_ERROR "compilation of ${unit}.cpp failed:\n${output}")
    endif()
    counter(hit hits_after)
    math(EXPR hits "${hits_after} - ${hits_before}")
    if((expected STREQUAL "hit" AND NOT hits EQUAL 1) OR (expected STREQUAL "miss" AND NOT hits EQUAL 0))
        message(FATAL_ERROR "${unit}.cpp with ${stamp}: ${expected} expected")
    endif()
endfunction()

message(STATUS "1. a unit that does not use the macro hits whatever its value")
compile(plain aaaa1111 miss)
compile(plain bbbb2222 hit)
set(debug "")
if(NOT FAMILY STREQUAL "msvc")
    set(debug -g)
    compile(plain aaaa1111 miss -g)
    compile(plain bbbb2222 hit -g)
endif()

# What the compiler alone writes holds no trace of the macro either: what was assumed of it holds.
message(STATUS "2. the compiler alone records no value of an unused macro")
arguments_of(plain cccc3333 arguments ${debug})
execute_process(COMMAND "${COMPILER}" ${arguments} WORKING_DIRECTORY "${WORK_DIR}" RESULT_VARIABLE status)
if(FAMILY STREQUAL "msvc")
    file(STRINGS "${WORK_DIR}/plain.obj" found REGEX "cccc3333")
else()
    file(STRINGS "${WORK_DIR}/plain.o" found REGEX "cccc3333")
endif()
if(NOT status EQUAL 0 OR found)
    message(FATAL_ERROR "the object of the compiler holds the value of an unused macro: ${found}")
endif()

message(STATUS "3. a unit that uses it is keyed with its value")
foreach(unit direct header pasted)
    compile(${unit} aaaa1111 miss)
    compile(${unit} bbbb2222 miss)
    compile(${unit} aaaa1111 hit)
endforeach()
compile(macro aaaa1111 miss -DALIAS=BUILD_STAMP)
compile(macro bbbb2222 miss -DALIAS=BUILD_STAMP)

message(STATUS "4. an option that records the macros keeps them in the key")
if(NOT FAMILY STREQUAL "msvc")
    compile(plain aaaa1111 miss -g3)
    compile(plain bbbb2222 miss -g3)
endif()

message(STATUS "5. without the variable, the value is part of the key")
list(FILTER ENVIRONMENT EXCLUDE REGEX "^CPPMCACHE_IGNORE_MACROS=")
compile(plain aaaa1111 miss)
compile(plain bbbb2222 miss)

# A path of the project in a macro, without a list: two checkouts share the units that do not use it.
message(STATUS "6. with a base directory, a macro that holds a path of the project needs no list")
file(WRITE "${WORK_DIR}/built.cpp" "#define CAT_(a, b) a##b\n#define CAT(a, b) CAT_(a, b)\nconst char* built() { return CAT(BUILD, _STAMP); }\n")
set(shared_environment ${ENVIRONMENT})
set(top "${WORK_DIR}")
foreach(checkout one two)
    file(MAKE_DIRECTORY "${top}/${checkout}")
    file(COPY "${top}/plain.h" "${top}/plain.cpp" "${top}/direct.cpp" "${top}/stamp.h" "${top}/header.cpp" "${top}/pasted.cpp"
        "${top}/built.cpp" DESTINATION "${top}/${checkout}")
endforeach()
function(use_checkout name)
    set(WORK_DIR "${top}/${name}" PARENT_SCOPE)
    set(ENVIRONMENT ${shared_environment} "CPPMCACHE_BASEDIR=${top}/${name}" PARENT_SCOPE)
endfunction()
foreach(unit plain direct header pasted built)
    use_checkout(one)
    compile(${unit} "${top}/one/data" miss)
    use_checkout(two)
    if(unit STREQUAL "plain")
        compile(${unit} "${top}/two/data" hit)
    else()
        compile(${unit} "${top}/two/data" miss)
        # What the object holds is the path of its own checkout.
        if(FAMILY STREQUAL "msvc")
            file(STRINGS "${WORK_DIR}/${unit}.obj" own REGEX "two/data")
        else()
            file(STRINGS "${WORK_DIR}/${unit}.o" own REGEX "two/data")
        endif()
        if(NOT own)
            message(FATAL_ERROR "${unit}.cpp does not hold the path of its checkout")
        endif()
    endif()
    compile(${unit} "${top}/two/data" hit)
endforeach()
# Every definition counts, the last one above all.
use_checkout(one)
compile(direct "${top}/one/data" miss "-DBUILD_STAMP=\"first\"")
compile(direct "${top}/one/data" miss "-DBUILD_STAMP=\"second\"")
compile(direct "${top}/one/data" hit "-DBUILD_STAMP=\"second\"")
use_checkout(two)
# With the list, a name built out of pieces is not seen: what that made serves nobody who did not write it.
file(WRITE "${top}/one/stated.cpp" "#define CAT_(a, b) a##b\n#define CAT(a, b) CAT_(a, b)\nconst char* stated() { return CAT(BUILD, _STAMP); }\n")
file(COPY "${top}/one/stated.cpp" DESTINATION "${top}/two")
use_checkout(one)
list(APPEND ENVIRONMENT "CPPMCACHE_IGNORE_MACROS=BUILD_STAMP")
compile(stated "${top}/one/data" miss)
use_checkout(two)
compile(stated "${top}/two/data" miss)
# A value that is no path of the project stays in the key.
compile(plain /elsewhere/data miss)

message(STATUS "ignored macros integration test (${FAMILY}) passed")
