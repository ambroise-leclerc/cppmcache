# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Ambroise Leclerc

# Integration test: a module (interface + implementation) and a consumer, compiled through cppmcache
# by a real compiler. Checks hits, misses, early cutoff and that the outputs are identical.
#
#   cmake -DCPPMCACHE=<exe> -DCOMPILER=<compiler> -DFAMILY=gcc|clang|msvc -DVARIANT=plain|cmake
#         -DWORK_DIR=<directory> [-DRELEASED_BINARY=ON] -P Modules.cmake
#
# RELEASED_BINARY leaves out the steps added since the latest release, for the jobs that test the
# released binary installed by the action.
#
# The "cmake" variant reproduces the form of the commands CMake writes for scanned units:
# -fmodules-ts and -fdeps-format options for GCC, module options in a response file for Clang and
# MSVC, plus /showIncludes for MSVC.

foreach(required CPPMCACHE COMPILER FAMILY VARIANT WORK_DIR)
    if(NOT DEFINED ${required})
        message(FATAL_ERROR "${required} must be defined")
    endif()
endforeach()

include("${CMAKE_CURRENT_LIST_DIR}/Helpers.cmake")

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}/out")
set(ENVIRONMENT ${CMAKE_COMMAND} -E env "CPPMCACHE_DIR=${WORK_DIR}/cache" --unset=CPPMCACHE_DISABLE
    --unset=CPPMCACHE_RECACHE --unset=CPPMCACHE_LOG --unset=CPPMCACHE_REMOTE)

write_consumer()
write_api("int a;")
write_implementation(2)
set(bmi "api.${BMI_EXTENSION}")

message(STATUS "1. empty cache: three misses")
compile_all(miss miss miss)
expect_output("4 42")
set(outputs api.${OBJ} ${bmi} api_impl.${OBJ} main.${OBJ})
foreach(output IN LISTS outputs)
    file(SHA256 "${WORK_DIR}/out/${output}" reference_${output})
endforeach()

message(STATUS "2. outputs deleted: three hits, outputs identical byte for byte")
file(REMOVE_RECURSE "${WORK_DIR}/out")
compile_all(hit hit hit)
foreach(output IN LISTS outputs)
    file(SHA256 "${WORK_DIR}/out/${output}" restored)
    if(NOT restored STREQUAL reference_${output})
        message(FATAL_ERROR "restored ${output} differs from the original")
    endif()
endforeach()
expect_output("4 42")
if(NOT FAMILY STREQUAL "msvc")
    file(READ "${WORK_DIR}/out/main.${OBJ}.d" depfile)
    if(NOT depfile MATCHES "out/main\\.o:" OR NOT depfile MATCHES "main\\.cpp")
        message(FATAL_ERROR "restored dependency file incomplete:\n${depfile}")
    endif()
    # GCC lists the BMIs it reads; its make-format module rules disappear with -fdeps-format.
    if(FAMILY STREQUAL "gcc" AND NOT depfile MATCHES "out/api\\.gcm")
        message(FATAL_ERROR "BMI missing from the restored dependency file:\n${depfile}")
    endif()
    if(FAMILY STREQUAL "gcc" AND VARIANT STREQUAL "plain" AND NOT depfile MATCHES "CXX_IMPORTS \\+= api")
        message(FATAL_ERROR "module rules missing from the restored dependency file:\n${depfile}")
    endif()
endif()

message(STATUS "3. implementation modified: the BMI does not change, the consumer stays cached")
write_implementation(3)
compile_all(hit miss hit)
expect_output("4 63")

message(STATUS "4. exported layout modified: everything downstream is recompiled")
write_api("int a; double b;")
compile_all(miss miss miss)
expect_output("16 63")

message(STATUS "5. back to the original interface: everything comes back from the cache")
write_api("int a;")
compile_all(hit hit hit)
expect_output("4 63")

# What each compiler puts in a BMI decides which edits of an interface keep its importers cached:
# docs/design.md, "Early cutoff". A word of a comment replaced by another of the same length changes
# no line and no offset.
message(STATUS "5b. a comment of the interface edited in place: the consumer stays cached")
file(READ "${WORK_DIR}/api.cppm" original_api)
string(REPLACE "export module api;\n" "export module api;\n// note: word\n" commented_api "${original_api}")
file(WRITE "${WORK_DIR}/api.cppm" "${commented_api}")
compile(api.cppm out/api.${OBJ} miss)
compile(main.cpp out/main.${OBJ} any)
string(REPLACE "// note: word" "// note: WORD" edited_api "${commented_api}")
file(WRITE "${WORK_DIR}/api.cppm" "${edited_api}")
compile(api.cppm out/api.${OBJ} miss)
read_counter(hit hits_before)
compile(main.cpp out/main.${OBJ} any)
read_counter(hit hits_after)
if(hits_after GREATER hits_before)
    set(cutoff hit)
else()
    set(cutoff miss)
endif()
# MSVC changes its IFC on any edit of the interface source, as CI measured with MSVC 19.52: the
# step holds it to that, so that a change of behaviour is noticed.
set(expected_cutoff hit)
if(FAMILY STREQUAL "msvc")
    set(expected_cutoff miss)
endif()
if(NOT cutoff STREQUAL expected_cutoff)
    message(FATAL_ERROR "a comment edited in place: the consumer was a ${cutoff}, ${expected_cutoff} expected")
endif()
file(WRITE "${WORK_DIR}/api.cppm" "${original_api}")
compile_all(hit hit hit)

# With debug information, Clang reads the sources of the modules a unit imports and records their
# digest in the object: a comment edited in place leaves the BMI as it was, but not the object.
# RELEASED_BINARY: the test runs against the latest release, which predates this step.
if(FAMILY STREQUAL "clang" AND NOT RELEASED_BINARY)
    message(STATUS "5c. with -g, a comment of the interface edited in place recompiles the consumer")
    block()
        list(APPEND BASE_FLAGS -g)
        file(READ "${WORK_DIR}/api.cppm" original_api)
        compile(api.cppm debug/api.${OBJ} any BMI_DIR debug)
        compile(main.cpp debug/main.${OBJ} any BMI_DIR debug)
        string(REPLACE "export module api;\n" "export module api;\n// note: word\n" commented_api "${original_api}")
        file(WRITE "${WORK_DIR}/api.cppm" "${commented_api}")
        compile(api.cppm debug/api.${OBJ} miss BMI_DIR debug)
        compile(main.cpp debug/main.${OBJ} miss BMI_DIR debug)
        string(REPLACE "// note: word" "// note: WORD" edited_api "${commented_api}")
        file(WRITE "${WORK_DIR}/api.cppm" "${edited_api}")
        compile(api.cppm debug/api.${OBJ} miss BMI_DIR debug)
        compile(main.cpp debug/main.${OBJ} miss BMI_DIR debug)
        file(WRITE "${WORK_DIR}/api.cppm" "${original_api}")
    endblock()

    # What a BMI records is read where it says, without any search, and its __has_include tests were
    # answered when it was built: a header appearing beside the importer changes neither.
    message(STATUS "5d. with -g, what only a BMI read is not watched by its importer")
    block()
        file(WRITE "${WORK_DIR}/probing.cppm"
            "module;\n#if __has_include(\"optional.h\")\n#include \"optional.h\"\n#endif\nexport module probing;\nexport int probed() { return 1; }\n")
        file(WRITE "${WORK_DIR}/prober.cpp" "import probing;\nint use() { return probed(); }\n")
        set(importer ${BASE_FLAGS} -g -fmodule-file=probing=probing.pcm -c prober.cpp -o prober.${OBJ})
        execute_process(COMMAND "${COMPILER}" ${BASE_FLAGS} -g -x c++-module --precompile probing.cppm -o probing.pcm
            WORKING_DIRECTORY "${WORK_DIR}" RESULT_VARIABLE status)
        foreach(expected miss hit)
            read_counter(hit hits_before)
            execute_process(COMMAND ${ENVIRONMENT} "${CPPMCACHE}" "${COMPILER}" ${importer}
                WORKING_DIRECTORY "${WORK_DIR}" RESULT_VARIABLE compiled)
            read_counter(hit hits_after)
            math(EXPR hits "${hits_after} - ${hits_before}")
            if(NOT status EQUAL 0 OR NOT compiled EQUAL 0 OR (expected STREQUAL "hit" AND NOT hits EQUAL 1)
                    OR (expected STREQUAL "miss" AND NOT hits EQUAL 0))
                message(FATAL_ERROR "prober.cpp: ${expected} expected, got ${hits} hit(s)")
            endif()
            file(WRITE "${WORK_DIR}/optional.h" "// appears after the BMI was built\n")
        endforeach()
        file(REMOVE "${WORK_DIR}/optional.h")
    endblock()
endif()

message(STATUS "6. another output directory: the key does not depend on the output paths")
compile(api.cppm elsewhere/api.${OBJ} hit BMI_DIR elsewhere/bmi)
compile(main.cpp elsewhere/main.${OBJ} hit BMI_DIR elsewhere/bmi)
file(SHA256 "${WORK_DIR}/elsewhere/bmi/${bmi}" relocated)
if(NOT relocated STREQUAL reference_${bmi})
    message(FATAL_ERROR "the BMI restored elsewhere differs from the original")
endif()

message(STATUS "7. BMI regenerated later without the cache: consumers stay cached")
execute_process(COMMAND ${CMAKE_COMMAND} -E sleep 1.2)
compile_arguments(api.cppm out/api.${OBJ} out arguments)
execute_process(
    COMMAND "${COMPILER}" ${arguments}
    WORKING_DIRECTORY "${WORK_DIR}" RESULT_VARIABLE status OUTPUT_VARIABLE errors ERROR_VARIABLE errors)
if(NOT status EQUAL 0)
    message(FATAL_ERROR "direct compilation failed:\n${errors}")
endif()
# GCC writes the build time into the BMI: without an interface digest, this case would be a miss.
file(SHA256 "${WORK_DIR}/out/${bmi}" regenerated)
if(FAMILY STREQUAL "gcc" AND regenerated STREQUAL reference_${bmi})
    message(FATAL_ERROR "the regenerated BMI is identical to the original: the test no longer proves anything")
endif()
if(regenerated STREQUAL reference_${bmi})
    message(STATUS "   (this compiler regenerates an identical BMI)")
else()
    message(STATUS "   (this compiler regenerates a different BMI)")
endif()
compile(main.cpp out/main.${OBJ} hit)
compile(api_impl.cpp out/api_impl.${OBJ} hit)
expect_output("4 63")

message(STATUS "8. a compilation error is neither cached nor hidden")
file(WRITE "${WORK_DIR}/broken.cpp" "int main() { return undefined_symbol; }\n")
if(FAMILY STREQUAL "msvc")
    set(arguments /nologo /std:c++latest /Foout/broken.obj /c broken.cpp)
else()
    set(arguments -std=c++23 -o out/broken.o -c broken.cpp)
endif()
foreach(attempt 1 2)
    # MSVC writes its diagnostics on the standard output.
    execute_process(
        COMMAND ${ENVIRONMENT} "${CPPMCACHE}" "${COMPILER}" ${arguments}
        WORKING_DIRECTORY "${WORK_DIR}" RESULT_VARIABLE status OUTPUT_VARIABLE errors ERROR_VARIABLE errors)
    if(status EQUAL 0 OR NOT errors MATCHES "undefined_symbol")
        message(FATAL_ERROR "the compilation error was not relayed (code ${status}):\n${errors}")
    endif()
endforeach()

# CMake compiles the modules of an imported target, `std` with GCC among them, into a BMI alone.
# RELEASED_BINARY: the test runs against the latest release, which predates this step.
if(FAMILY STREQUAL "gcc" AND NOT RELEASED_BINARY)
    message(STATUS "9. a BMI-only compilation (-fmodule-only) is cached, and restores no object")
    compile_arguments(api.cppm bmionly/api.gcm bmionly arguments)
    foreach(expected miss hit)
        file(REMOVE "${WORK_DIR}/bmionly/api.gcm")
        read_counter(${expected} before)
        execute_process(
            COMMAND ${ENVIRONMENT} "${CPPMCACHE}" "${COMPILER}" -fmodule-only ${arguments}
            WORKING_DIRECTORY "${WORK_DIR}" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE output)
        read_counter(${expected} after)
        math(EXPR counted "${after} - ${before}")
        if(NOT status EQUAL 0 OR NOT counted EQUAL 1)
            message(FATAL_ERROR "-fmodule-only: ${expected} expected (code ${status}, counter ${before} -> ${after}):\n${output}")
        endif()
        if(NOT EXISTS "${WORK_DIR}/bmionly/api.gcm")
            message(FATAL_ERROR "-fmodule-only: no BMI after the ${expected}")
        endif()
        file(SHA256 "${WORK_DIR}/bmionly/api.gcm" bmi_only_${expected})
    endforeach()
    if(NOT bmi_only_hit STREQUAL bmi_only_miss)
        message(FATAL_ERROR "-fmodule-only: the restored BMI differs from the compiled one")
    endif()
endif()

# A module compiled in two targets, as when two libraries list the same interface. GCC records in a
# BMI the paths of the BMIs it imports, and importers load them from there: the BMI of `top`, which
# imports `base2`, must not be restored into the other target, where it would point to the first
# target's `base2`. RELEASED_BINARY: the test runs against the latest release, which predates this.
if(FAMILY STREQUAL "gcc" AND NOT RELEASED_BINARY)
    message(STATUS "12. a module that imports another is not shared between two targets")
    file(WRITE "${WORK_DIR}/two/base2.cppm" "export module base2;\nexport inline int one() { return 1; }\n")
    file(WRITE "${WORK_DIR}/two/top.cppm" "export module top;\nexport import base2;\nexport inline int two() { return one() + one(); }\n")
    file(WRITE "${WORK_DIR}/two/use.cpp" "import top;\nint use() { return two() + one(); }\n")
    function(compile_in_target target source expected)
        file(MAKE_DIRECTORY "${WORK_DIR}/two/${target}")
        set(object "two/${target}/${source}.o")
        file(WRITE "${WORK_DIR}/${object}.modmap" "$root .\nbase2 two/${target}/base2.gcm\ntop two/${target}/top.gcm\n")
        read_counter(hit hits_before)
        read_counter(miss misses_before)
        execute_process(
            COMMAND ${ENVIRONMENT} "${CPPMCACHE}" "${COMPILER}" ${BASE_FLAGS} -MD -MT "${object}" -MF "${object}.d"
                    "-fmodule-mapper=${object}.modmap" -x c++ -o "${object}" -c "two/${source}"
            WORKING_DIRECTORY "${WORK_DIR}" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE output)
        read_counter(hit hits_after)
        read_counter(miss misses_after)
        math(EXPR hits "${hits_after} - ${hits_before}")
        math(EXPR misses "${misses_after} - ${misses_before}")
        if(NOT status EQUAL 0)
            message(FATAL_ERROR "${source} in ${target}: compilation failed:\n${output}")
        endif()
        if((expected STREQUAL "hit" AND NOT hits EQUAL 1) OR (expected STREQUAL "miss" AND NOT misses EQUAL 1))
            message(FATAL_ERROR "${source} in ${target}: ${expected} expected, got ${hits} hit(s) and ${misses} miss(es)")
        endif()
    endfunction()
    compile_in_target(first base2.cppm miss)
    compile_in_target(first top.cppm miss)
    # base2 imports nothing: its BMI is the same in both targets, and is shared.
    compile_in_target(second base2.cppm hit)
    compile_in_target(second top.cppm miss)
    file(REMOVE_RECURSE "${WORK_DIR}/two/first")
    compile_in_target(second use.cpp miss)
endif()

# Commands that write a file beside the object: it must be restored with the object, identical.
# RELEASED_BINARY: the test runs against the latest release, which predates this step.
if(NOT FAMILY STREQUAL "msvc" AND NOT RELEASED_BINARY)
    message(STATUS "13. coverage, split debug information, -MP and -MMD are cached with the files they write")
    file(WRITE "${WORK_DIR}/extra.h" "inline int twice(int x) { return 2 * x; }\n")
    file(WRITE "${WORK_DIR}/extra.cpp" "#include <cstddef>\n#include \"extra.h\"\nint extra(int x) { return x > 0 ? twice(x) : 0; }\n")
    function(compile_extra name expected)
        set(object "extra-${name}/extra.cpp.o")
        file(MAKE_DIRECTORY "${WORK_DIR}/extra-${name}")
        read_counter(${expected} before)
        execute_process(
            COMMAND ${ENVIRONMENT} "${CPPMCACHE}" "${COMPILER}" ${ARGN} "-DEXTRA_CASE=${name}" -MD -MF "${object}.d" -o "${object}" -c extra.cpp
            WORKING_DIRECTORY "${WORK_DIR}" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE output)
        read_counter(${expected} after)
        math(EXPR counted "${after} - ${before}")
        if(NOT status EQUAL 0 OR NOT counted EQUAL 1)
            message(FATAL_ERROR "${name}: ${expected} expected (code ${status}, counter ${before} -> ${after}):\n${output}")
        endif()
    endfunction()
    # Each case is `name|extension|options...`.
    set(cases "coverage|gcno|--coverage" "phony|d|-MP" "user|d|-MMD")
    # Mach-O has no split debug information: Clang on macOS writes no `.dwo` file.
    if(NOT CMAKE_HOST_APPLE)
        list(APPEND cases "split|dwo|-g|-gsplit-dwarf")
    endif()
    foreach(case IN LISTS cases)
        string(REPLACE "|" ";" case "${case}")
        list(POP_FRONT case name extension)
        compile_extra(${name} miss ${case})
        set(side "${WORK_DIR}/extra-${name}/extra.cpp.${extension}")
        if(extension STREQUAL "d")
            set(side "${WORK_DIR}/extra-${name}/extra.cpp.o.d")
        endif()
        if(NOT EXISTS "${side}")
            message(FATAL_ERROR "${name}: ${side} was not written")
        endif()
        file(SHA256 "${side}" compiled)
        if(name STREQUAL "user")
            file(READ "${side}" dependencies)
            if(NOT dependencies MATCHES "extra\\.h" OR dependencies MATCHES "cstddef")
                message(FATAL_ERROR "-MMD: the dependency file of the miss has system headers or lacks extra.h:\n${dependencies}")
            endif()
        endif()
        file(REMOVE_RECURSE "${WORK_DIR}/extra-${name}")
        compile_extra(${name} hit ${case})
        if(NOT EXISTS "${side}")
            message(FATAL_ERROR "${name}: ${side} was not restored")
        endif()
        file(SHA256 "${side}" restored)
        if(NOT extension STREQUAL "d" AND NOT restored STREQUAL compiled)
            message(FATAL_ERROR "${name}: the restored ${side} differs from the compiled one")
        endif()
    endforeach()
    file(READ "${WORK_DIR}/extra-user/extra.cpp.o.d" dependencies)
    if(NOT dependencies MATCHES "extra\\.h" OR dependencies MATCHES "cstddef")
        message(FATAL_ERROR "-MMD: the restored dependency file has system headers or lacks extra.h:\n${dependencies}")
    endif()
    file(READ "${WORK_DIR}/extra-phony/extra.cpp.o.d" phony)
    if(NOT phony MATCHES "\nextra\\.h:\n")
        message(FATAL_ERROR "-MP: no empty rule for the header in the restored dependency file:\n${phony}")
    endif()
endif()

# Clang's source-based coverage: the object records the working directory and the names of the sources,
# which llvm-cov reports.
if(FAMILY STREQUAL "clang" AND NOT RELEASED_BINARY)
    message(STATUS "13b. source-based coverage is cached, and names the sources as without cppmcache")
    set(plain_environment "${ENVIRONMENT}")
    # Compiles extra.cpp by its absolute path in `directory`, and compares the object with that of the
    # compiler alone if `compared`.
    function(compile_covered directory expected compared)
        file(MAKE_DIRECTORY "${WORK_DIR}/${directory}")
        set(arguments -std=c++23 -fprofile-instr-generate -fcoverage-mapping ${ARGN} -c "${WORK_DIR}/extra.cpp")
        read_counter(${expected} before)
        execute_process(COMMAND ${ENVIRONMENT} "${CPPMCACHE}" "${COMPILER}" ${arguments} -o cached.o
            WORKING_DIRECTORY "${WORK_DIR}/${directory}" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE output)
        read_counter(${expected} after)
        math(EXPR counted "${after} - ${before}")
        if(NOT status EQUAL 0 OR NOT counted EQUAL 1)
            message(FATAL_ERROR "coverage in ${directory}: ${expected} expected (code ${status}, counter ${before} -> ${after}):\n${output}")
        endif()
        if(compared)
            execute_process(COMMAND "${COMPILER}" ${arguments} -o alone.o WORKING_DIRECTORY "${WORK_DIR}/${directory}" COMMAND_ERROR_IS_FATAL ANY)
            file(SHA256 "${WORK_DIR}/${directory}/cached.o" cached)
            file(SHA256 "${WORK_DIR}/${directory}/alone.o" alone)
            if(NOT cached STREQUAL alone)
                message(FATAL_ERROR "coverage in ${directory}: the object (${expected}) differs from the compiler's")
            endif()
        endif()
    endfunction()
    compile_covered(covered-1 miss TRUE)
    compile_covered(covered-1 hit TRUE)
    compile_covered(covered-2 miss TRUE)
    compile_covered(covered-1 miss TRUE -fcoverage-mcdc)
    # Under a base directory too, the names stay those of the command, unless it says that the directory
    # does not matter: two build directories then share the object.
    list(APPEND ENVIRONMENT "CPPMCACHE_BASEDIR=${WORK_DIR}")
    compile_covered(covered-1 hit TRUE)
    compile_covered(covered-2 hit TRUE)
    compile_covered(covered-3 miss TRUE)
    compile_covered(covered-1 miss FALSE -fcoverage-compilation-dir=.)
    compile_covered(covered-2 hit FALSE -fcoverage-compilation-dir=.)
    set(ENVIRONMENT "${plain_environment}")
endif()

# A command that asks MSVC for its own /sourceDependencies report, as with /MP: a hit writes the
# report. RELEASED_BINARY: the test runs against the latest release, which predates this step.
if(FAMILY STREQUAL "msvc" AND NOT RELEASED_BINARY)
    message(STATUS "14. /sourceDependencies and /MP are cached, and a hit writes the report")
    file(MAKE_DIRECTORY "${WORK_DIR}/report")
    foreach(source api.cppm main.cpp)
        compile_arguments(${source} out/${source}.obj out arguments)
        list(APPEND arguments /MP /sourceDependencies "report/${source}.json")
        foreach(attempt 1 2)
            file(REMOVE "${WORK_DIR}/report/${source}.json")
            read_counter(hit hits_before)
            execute_process(
                COMMAND ${ENVIRONMENT} "${CPPMCACHE}" "${COMPILER}" ${arguments}
                WORKING_DIRECTORY "${WORK_DIR}" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE output)
            read_counter(hit hits_after)
            if(NOT status EQUAL 0 OR NOT EXISTS "${WORK_DIR}/report/${source}.json")
                message(FATAL_ERROR "${source}: no report (code ${status}):\n${output}")
            endif()
        endforeach()
        if(NOT hits_after GREATER hits_before)
            message(FATAL_ERROR "${source}: the second compilation with a report was not a hit")
        endif()
        file(READ "${WORK_DIR}/report/${source}.json" report)
        string(JSON provided GET "${report}" Data ProvidedModule)
        string(JSON includes LENGTH "${report}" Data Includes)
        string(JSON imported LENGTH "${report}" Data ImportedModules)
        if(source STREQUAL "api.cppm" AND NOT provided STREQUAL "api")
            message(FATAL_ERROR "the report written on a hit does not name the module provided:\n${report}")
        endif()
        if(source STREQUAL "main.cpp" AND (includes EQUAL 0 OR NOT imported EQUAL 1))
            message(FATAL_ERROR "the report written on a hit lacks the headers or the import:\n${report}")
        endif()
    endforeach()
endif()

# A compiler that is a script is passed through: its environment can change the compiler it runs or
# its options, which nothing in the key would show. RELEASED_BINARY: the test runs against the
# latest release, which predates this step.
if(NOT FAMILY STREQUAL "msvc" AND NOT CMAKE_HOST_WIN32 AND NOT RELEASED_BINARY)
    message(STATUS "15. a compiler that is a script is passed through")
    file(MAKE_DIRECTORY "${WORK_DIR}/wrapper")
    file(WRITE "${WORK_DIR}/wrapper/c++" "#!/bin/sh\nexec \"${COMPILER}\" \"$@\"\n")
    file(CHMOD "${WORK_DIR}/wrapper/c++" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE)
    read_counter(passthrough before)
    execute_process(
        COMMAND ${ENVIRONMENT} "${CPPMCACHE}" "${WORK_DIR}/wrapper/c++" -DWRAPPED -c extra.cpp -o wrapper/extra.o
        WORKING_DIRECTORY "${WORK_DIR}" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE output)
    read_counter(passthrough after)
    read_counter("passthrough:unsupported compiler" scripts)
    math(EXPR counted "${after} - ${before}")
    if(NOT status EQUAL 0 OR NOT counted EQUAL 1 OR NOT scripts EQUAL 1)
        message(FATAL_ERROR "a script compiler: passed through once expected (code ${status}, ${before} -> ${after}):\n${output}")
    endif()
endif()

# Clang's two-phase compilation: --precompile writes the BMI, which is then compiled to an object.
# RELEASED_BINARY: the test runs against the latest release, which predates this step.
if(FAMILY STREQUAL "clang" AND NOT RELEASED_BINARY)
    message(STATUS "16. Clang's two-phase compilation is cached, both phases")
    foreach(expected miss hit)
        file(REMOVE_RECURSE "${WORK_DIR}/phases")
        file(MAKE_DIRECTORY "${WORK_DIR}/phases")
        foreach(phase "--precompile;api.cppm;-o;phases/api.pcm" "-c;phases/api.pcm;-o;phases/api.o"
                      "-c;api_impl.cpp;-fmodule-file=api=phases/api.pcm;-o;phases/api_impl.o"
                      "-c;main.cpp;-fmodule-file=api=phases/api.pcm;-o;phases/main.o")
            read_counter(${expected} before)
            execute_process(
                COMMAND ${ENVIRONMENT} "CPPMCACHE_LOG=${WORK_DIR}/phases.log" "${CPPMCACHE}" "${COMPILER}" ${BASE_FLAGS} ${phase}
                WORKING_DIRECTORY "${WORK_DIR}" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE output)
            read_counter(${expected} after)
            math(EXPR counted "${after} - ${before}")
            if(NOT status EQUAL 0 OR NOT counted EQUAL 1)
                # The log says what was done instead, and why.
                file(READ "${WORK_DIR}/phases.log" log)
                message(FATAL_ERROR "two phases, ${phase}: ${expected} expected (code ${status}, counter ${before} -> ${after}):\n${output}\n${log}")
            endif()
        endforeach()
        execute_process(COMMAND "${COMPILER}" -o phases/probe phases/api.o phases/api_impl.o phases/main.o
            WORKING_DIRECTORY "${WORK_DIR}" RESULT_VARIABLE status ERROR_VARIABLE output)
        execute_process(COMMAND "${WORK_DIR}/phases/probe" OUTPUT_VARIABLE printed OUTPUT_STRIP_TRAILING_WHITESPACE)
        if(NOT status EQUAL 0 OR NOT printed STREQUAL "4 63")
            message(FATAL_ERROR "two phases (${expected}): the program printed '${printed}':\n${output}")
        endif()
    endforeach()
endif()

# Precompiled headers: the dependency file of a unit that uses one names neither the precompiled
# header nor what it holds, so a change of the header must still recompile the unit.
# RELEASED_BINARY: the test runs against the latest release, which predates this step.
if(NOT FAMILY STREQUAL "msvc" AND NOT RELEASED_BINARY)
    message(STATUS "17. a unit that uses a precompiled header follows the header")
    file(WRITE "${WORK_DIR}/pchv.cpp" "int pch_value() { return VALUE; }\n")
    if(FAMILY STREQUAL "gcc")
        set(produce -x c++-header -c pchv.h -o pchv.h.gch)
        set(consume -include pchv.h -Winvalid-pch -c pchv.cpp -o pchv.o)
    else()
        set(produce -Xclang -emit-pch -Xclang -fno-pch-timestamp -x c++-header -c pchv.h -o pchv.h.pch)
        set(consume -Xclang -include-pch -Xclang pchv.h.pch -c pchv.cpp -o pchv.o)
    endif()
    function(run_pch arguments expected)
        read_counter(${expected} before)
        execute_process(
            COMMAND ${ENVIRONMENT} "${CPPMCACHE}" "${COMPILER}" -std=c++23 ${arguments}
            WORKING_DIRECTORY "${WORK_DIR}" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE output)
        read_counter(${expected} after)
        math(EXPR counted "${after} - ${before}")
        if(NOT status EQUAL 0 OR NOT counted EQUAL 1)
            message(FATAL_ERROR "${arguments}: ${expected} expected (code ${status}, counter ${before} -> ${after}):\n${output}")
        endif()
    endfunction()
    foreach(step "1|miss" "2|miss" "1|hit")
        string(REPLACE "|" ";" step "${step}")
        list(POP_FRONT step value expected)
        file(WRITE "${WORK_DIR}/pchv.h" "#define VALUE ${value}\n")
        run_pch("${produce}" ${expected})
        run_pch("${consume}" ${expected})
    endforeach()
endif()

# clang-cl, beside the Clang under test: cl's options, Clang's dependency file.
# RELEASED_BINARY: the test runs against the latest release, which predates this step.
if(FAMILY STREQUAL "clang" AND NOT RELEASED_BINARY)
    file(REAL_PATH "${COMPILER}" real_compiler)
    get_filename_component(compiler_directory "${real_compiler}" DIRECTORY)
    find_program(clang_cl NAMES clang-cl PATHS "${compiler_directory}" NO_DEFAULT_PATH)
    if(clang_cl)
        message(STATUS "18. clang-cl is cached, /Zi included, and follows its headers")
        file(MAKE_DIRECTORY "${WORK_DIR}/clangcl/include")
        file(WRITE "${WORK_DIR}/clangcl/a.cpp" "#include \"value.h\"\nint clang_cl_value() { return VALUE; }\n")
        foreach(step "1|miss" "1|hit" "2|miss")
            string(REPLACE "|" ";" step "${step}")
            list(POP_FRONT step value expected)
            file(WRITE "${WORK_DIR}/clangcl/include/value.h" "#define VALUE ${value}\n")
            read_counter(${expected} before)
            execute_process(
                COMMAND ${ENVIRONMENT} "${CPPMCACHE}" "${clang_cl}" /nologo /c /Zi /Iinclude a.cpp /Foa.obj
                WORKING_DIRECTORY "${WORK_DIR}/clangcl" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE output)
            read_counter(${expected} after)
            math(EXPR counted "${after} - ${before}")
            if(NOT status EQUAL 0 OR NOT counted EQUAL 1)
                execute_process(COMMAND ${ENVIRONMENT} "${CPPMCACHE}" -s OUTPUT_VARIABLE summary)
                message(FATAL_ERROR "clang-cl, VALUE ${value}: ${expected} expected (code ${status}, counter ${before} -> ${after}):\n${output}\n${summary}")
            endif()
        endforeach()
    endif()
endif()

# Header units: a header compiled into a BMI, imported with `import "hu.h";`. GCC finds the BMI
# through its module map, Clang is given it by its path.
# RELEASED_BINARY: the test runs against the latest release, which predates this step.
if(NOT FAMILY STREQUAL "msvc" AND NOT RELEASED_BINARY)
    message(STATUS "19. a header unit and its importer are cached, and follow the header")
    file(MAKE_DIRECTORY "${WORK_DIR}/units")
    file(WRITE "${WORK_DIR}/units/map" "./units/hu.h units/hu.gcm\n")
    file(WRITE "${WORK_DIR}/units/use.cpp" "import \"hu.h\";\nint use_unit() { return HU * unit(); }\n")
    foreach(step "2|miss" "2|hit" "3|miss")
        string(REPLACE "|" ";" step "${step}")
        list(POP_FRONT step value expected)
        file(WRITE "${WORK_DIR}/units/hu.h" "#pragma once\n#define HU ${value}\ninline int unit() { return ${value}; }\n")
        if(FAMILY STREQUAL "gcc")
            set(commands "-fmodule-mapper=units/map|-fmodule-header|-c|./units/hu.h"
                         "-fmodule-mapper=units/map|-Iunits|-c|units/use.cpp|-o|units/use.o")
        else()
            set(commands "-fmodule-header=user|units/hu.h|-o|units/hu.pcm"
                         "-Wno-experimental-header-units|-fmodule-file=units/hu.pcm|-Iunits|-c|units/use.cpp|-o|units/use.o")
        endif()
        foreach(command IN LISTS commands)
            string(REPLACE "|" ";" command "${command}")
            read_counter(${expected} before)
            execute_process(
                COMMAND ${ENVIRONMENT} "${CPPMCACHE}" "${COMPILER}" ${BASE_FLAGS} ${command}
                WORKING_DIRECTORY "${WORK_DIR}" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE output)
            read_counter(${expected} after)
            math(EXPR counted "${after} - ${before}")
            if(NOT status EQUAL 0 OR NOT counted EQUAL 1)
                message(FATAL_ERROR "header unit, ${command}, HU ${value}: ${expected} expected (code ${status}, counter ${before} -> ${after}):\n${output}")
            endif()
        endforeach()
    endforeach()
endif()

# MSVC's precompiled headers: /Yc makes the file /Fp names, /Yu uses it, and the report of a unit
# that uses it may not name what it holds. RELEASED_BINARY: the test runs against the latest
# release, which predates this step.
if(FAMILY STREQUAL "msvc" AND NOT RELEASED_BINARY)
    message(STATUS "20. MSVC's precompiled headers are cached, and their users follow the header")
    file(MAKE_DIRECTORY "${WORK_DIR}/msvcpch")
    file(WRITE "${WORK_DIR}/msvcpch/pch.cpp" "#include \"pch.h\"\n")
    file(WRITE "${WORK_DIR}/msvcpch/use.cpp" "#include \"pch.h\"\nint pch_value() { return VALUE; }\n")
    foreach(step "1|miss" "1|hit" "2|miss")
        string(REPLACE "|" ";" step "${step}")
        list(POP_FRONT step value expected)
        file(WRITE "${WORK_DIR}/msvcpch/pch.h" "#define VALUE ${value}\n")
        foreach(command "/Ycpch.h|pch.cpp|/Fopch.obj" "/Yupch.h|use.cpp|/Fouse.obj")
            string(REPLACE "|" ";" command "${command}")
            read_counter(${expected} before)
            execute_process(
                COMMAND ${ENVIRONMENT} "${CPPMCACHE}" "${COMPILER}" /nologo /EHsc /Z7 /c /Fpall.pch ${command}
                WORKING_DIRECTORY "${WORK_DIR}/msvcpch" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE output)
            read_counter(${expected} after)
            math(EXPR counted "${after} - ${before}")
            if(NOT status EQUAL 0 OR NOT counted EQUAL 1)
                message(FATAL_ERROR "precompiled header, ${command}, VALUE ${value}: ${expected} expected (code ${status}, counter ${before} -> ${after}):\n${output}")
            endif()
        endforeach()
    endforeach()
endif()

# MSVC's header units: /exportHeader compiles a header into the BMI /ifcOutput names, and
# /headerUnit gives it to an importer. RELEASED_BINARY: the test runs against the latest release,
# which predates this step.
if(FAMILY STREQUAL "msvc" AND NOT RELEASED_BINARY)
    message(STATUS "21. MSVC's header units are cached, and their importers follow the header")
    file(MAKE_DIRECTORY "${WORK_DIR}/msvcunits")
    file(WRITE "${WORK_DIR}/msvcunits/use.cpp" "import \"hu.h\";\nint use_unit() { return HU * unit(); }\n")
    foreach(step "2|miss" "2|hit" "3|miss")
        string(REPLACE "|" ";" step "${step}")
        list(POP_FRONT step value expected)
        file(WRITE "${WORK_DIR}/msvcunits/hu.h" "#pragma once\n#define HU ${value}\ninline int unit() { return ${value}; }\n")
        foreach(command "/exportHeader|/headerName:quote|hu.h|/ifcOutput|hu.h.ifc|/Fohu.obj|/sourceDependencies|hu.json"
                        "/headerUnit:quote|hu.h=hu.h.ifc|use.cpp|/Fouse.obj|/sourceDependencies|use.json")
            string(REPLACE "|" ";" command "${command}")
            read_counter(${expected} before)
            execute_process(
                COMMAND ${ENVIRONMENT} "${CPPMCACHE}" "${COMPILER}" /nologo /std:c++latest /EHsc /c ${command}
                WORKING_DIRECTORY "${WORK_DIR}/msvcunits" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE output)
            read_counter(${expected} after)
            math(EXPR counted "${after} - ${before}")
            if(NOT status EQUAL 0 OR NOT counted EQUAL 1)
                message(FATAL_ERROR "header unit, ${command}, HU ${value}: ${expected} expected (code ${status}, counter ${before} -> ${after}):\n${output}")
            endif()
        endforeach()
        # The report written on a hit names the header unit with its header and BMI.
        file(READ "${WORK_DIR}/msvcunits/use.json" report)
        string(JSON units LENGTH "${report}" Data ImportedHeaderUnits)
        string(JSON header GET "${report}" Data ImportedHeaderUnits 0 Header)
        if(NOT units EQUAL 1 OR NOT header MATCHES "hu\\.h$")
            message(FATAL_ERROR "the report of the importer (${expected}) does not name the header unit:\n${report}")
        endif()
    endforeach()
endif()

# RELEASED_BINARY: the test runs against the latest release, which predates this step.
if(NOT RELEASED_BINARY)
    message(STATUS "10. a passed-through compilation is counted with its reason, and logged with the time")
    file(WRITE "${WORK_DIR}/plain.cpp" "int plain() { return 0; }\n")
    if(FAMILY STREQUAL "msvc")
        set(preprocess /E)
    else()
        set(preprocess -E)
    endif()
    file(REMOVE "${WORK_DIR}/cppmcache.log")
    read_counter(passthrough passed_before)
    execute_process(
        COMMAND ${ENVIRONMENT} "CPPMCACHE_LOG=${WORK_DIR}/cppmcache.log" "${CPPMCACHE}" "${COMPILER}" ${preprocess} plain.cpp
        WORKING_DIRECTORY "${WORK_DIR}" RESULT_VARIABLE status OUTPUT_QUIET ERROR_VARIABLE output)
    if(NOT status EQUAL 0)
        message(FATAL_ERROR "preprocessing through cppmcache failed (code ${status}):\n${output}")
    endif()
    read_counter(passthrough passed_after)
    math(EXPR passed "${passed_after} - ${passed_before}")
    read_counter("passthrough:unsupported option ${preprocess}" passed_preprocessing)
    if(NOT passed EQUAL 1 OR NOT passed_preprocessing EQUAL 1)
        message(FATAL_ERROR "passthrough counted ${passed} times, for preprocessing ${passed_preprocessing} times")
    endif()
    execute_process(COMMAND ${ENVIRONMENT} "${CPPMCACHE}" -s OUTPUT_VARIABLE summary RESULT_VARIABLE status)
    if(NOT status EQUAL 0 OR NOT summary MATCHES "Passed through, by reason:\n(  [^\n]*\n)*  unsupported option ${preprocess} +1\n")
        message(FATAL_ERROR "the reason is missing from the statistics:\n${summary}")
    endif()
    if(FAMILY STREQUAL "msvc")
        message(STATUS "11. /Zi is passed through, and -s says how to have it cached")
        execute_process(
            COMMAND ${ENVIRONMENT} "${CPPMCACHE}" "${COMPILER}" /nologo /c /Zi /Foplain.obj /Fdplain.pdb plain.cpp
            WORKING_DIRECTORY "${WORK_DIR}" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE output)
        execute_process(COMMAND ${ENVIRONMENT} "${CPPMCACHE}" -s OUTPUT_VARIABLE summary)
        if(NOT status EQUAL 0 OR NOT summary MATCHES "unsupported option /Zi +1\n +[^\n]*CMAKE_MSVC_DEBUG_INFORMATION_FORMAT=Embedded")
            message(FATAL_ERROR "/Zi: no reason or no remedy (code ${status}):\n${output}\n${summary}")
        endif()
    endif()
    file(READ "${WORK_DIR}/cppmcache.log" log)
    if(NOT log MATCHES "^[0-9][0-9][0-9][0-9]-[0-9][0-9]-[0-9][0-9]T[0-9:.]+Z\tpassthrough\t[^\t]*\tunsupported option ${preprocess}\ttotal=[0-9.]+ key=[0-9.]+ compile=[0-9.]+\n$")
        message(FATAL_ERROR "unexpected log line:\n${log}")
    endif()
endif()

# Eviction: a cleanup brings the cache under its limit, and a limit below one compilation's outputs
# evicts everything after each call. A build is never broken by what was evicted.
# RELEASED_BINARY: the test runs against the latest release, which predates this step.
if(NOT RELEASED_BINARY)
    message(STATUS "20. a cache over its size limit evicts the entries used least recently")
    set(unbounded_environment ${ENVIRONMENT})
    set(ENVIRONMENT ${unbounded_environment} "CPPMCACHE_DIR=${WORK_DIR}/cache-bounded" "CPPMCACHE_MAXSIZE=0")
    write_api("int a;")
    write_implementation(5)
    file(REMOVE_RECURSE "${WORK_DIR}/out")
    compile_all(miss miss miss)
    expect_output("4 105")
    read_counter(cache_size full_size)
    math(EXPR limit "${full_size} / 2")
    execute_process(COMMAND ${ENVIRONMENT} "CPPMCACHE_MAXSIZE=${limit}" "${CPPMCACHE}" --cleanup
        OUTPUT_VARIABLE output ERROR_VARIABLE output RESULT_VARIABLE status)
    read_counter(cache_size bounded_size)
    if(NOT status EQUAL 0 OR bounded_size GREATER limit OR NOT output MATCHES "files removed")
        message(FATAL_ERROR "cleanup to ${limit} bytes left ${bounded_size} of ${full_size} (code ${status}):\n${output}")
    endif()
    read_counter(miss misses_before)
    file(REMOVE_RECURSE "${WORK_DIR}/out")
    compile_all(any any any)
    expect_output("4 105")
    read_counter(miss misses_after)
    if(NOT misses_after GREATER misses_before)
        message(FATAL_ERROR "nothing was evicted: every compilation was a hit")
    endif()

    set(ENVIRONMENT ${unbounded_environment} "CPPMCACHE_DIR=${WORK_DIR}/cache-bounded" "CPPMCACHE_MAXSIZE=1")
    execute_process(COMMAND ${ENVIRONMENT} "${CPPMCACHE}" --cleanup OUTPUT_QUIET RESULT_VARIABLE status)
    read_counter(cache_size emptied_size)
    if(NOT status EQUAL 0 OR NOT emptied_size EQUAL 0)
        message(FATAL_ERROR "a cleanup to one byte left ${emptied_size} bytes (code ${status})")
    endif()
    file(REMOVE_RECURSE "${WORK_DIR}/out")
    compile_all(miss miss miss)
    expect_output("4 105")
    read_counter(cache_size tiny_size)
    read_counter(max_size max_size)
    if(NOT tiny_size EQUAL 0 OR NOT max_size EQUAL 1)
        message(FATAL_ERROR "with a limit of one byte, the cache holds ${tiny_size} bytes (limit ${max_size})")
    endif()
    set(ENVIRONMENT ${unbounded_environment})
endif()

# Paths outside ASCII: on Windows, outside the ANSI code page too, which the arguments of a program
# and the command lines it starts were limited to. RELEASED_BINARY: the test runs against the latest
# release, which predates this step.
if(NOT RELEASED_BINARY)
    message(STATUS "21. a path outside ASCII and outside the ANSI code page reaches the compiler, and is cached")
    set(unicode_dir "${WORK_DIR}/ünï-模块")
    file(MAKE_DIRECTORY "${unicode_dir}")
    file(WRITE "${unicode_dir}/unicode.h" "inline int unicodeValue() { return 7; }\n")
    file(WRITE "${unicode_dir}/unicode.cpp" "#include \"unicode.h\"\nint unicode() { return unicodeValue(); }\n")
    if(FAMILY STREQUAL "msvc")
        set(unicode_object "${unicode_dir}/unicode.obj")
        set(unicode_command /nologo /c "${unicode_dir}/unicode.cpp" "/Fo${unicode_object}")
    else()
        set(unicode_object "${unicode_dir}/unicode.o")
        set(unicode_command -c "${unicode_dir}/unicode.cpp" -o "${unicode_object}")
    endif()
    # Relocated, MSVC is given the arguments in a response file of cppmcache's own, in UTF-16.
    foreach(base "" "${WORK_DIR}")
        foreach(expected miss hit)
            file(REMOVE "${unicode_object}")
            read_counter(${expected} before)
            execute_process(COMMAND ${ENVIRONMENT} "CPPMCACHE_BASEDIR=${base}" "${CPPMCACHE}" "${COMPILER}" ${unicode_command}
                WORKING_DIRECTORY "${WORK_DIR}" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE output)
            read_counter(${expected} after)
            math(EXPR counted "${after} - ${before}")
            if(NOT status EQUAL 0 OR NOT EXISTS "${unicode_object}" OR NOT counted EQUAL 1)
                message(FATAL_ERROR "a source under ${unicode_dir} (base '${base}'): ${expected} expected, "
                    "counted ${counted} (code ${status}):\n${output}")
            endif()
        endforeach()
    endforeach()

    # A response file in UTF-16, which MSVC accepts and a build system may write, is expanded.
    if(FAMILY STREQUAL "msvc")
        file(TO_NATIVE_PATH "${unicode_dir}/unicode.rsp" response_file)
        execute_process(COMMAND ${CMAKE_COMMAND} -E env "RSP=${response_file}"
            "RSP_CONTENT=/nologo /c \"${unicode_dir}/unicode.cpp\" \"/Fo${unicode_object}\""
            powershell -NoProfile -Command "[IO.File]::WriteAllText($env:RSP, $env:RSP_CONTENT, [Text.Encoding]::Unicode)"
            RESULT_VARIABLE status)
        file(REMOVE "${unicode_object}")
        read_counter(passthrough passed_before)
        read_counter(hit hits_before)
        execute_process(COMMAND ${ENVIRONMENT} "${CPPMCACHE}" "${COMPILER}" "@${response_file}"
            WORKING_DIRECTORY "${WORK_DIR}" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE output)
        read_counter(passthrough passed_after)
        read_counter(hit hits_after)
        if(NOT status EQUAL 0 OR NOT EXISTS "${unicode_object}" OR NOT passed_after EQUAL passed_before OR hits_after EQUAL hits_before)
            message(FATAL_ERROR "a UTF-16 response file was not expanded and served (code ${status}, "
                "passthrough ${passed_before} -> ${passed_after}, hits ${hits_before} -> ${hits_after}):\n${output}")
        endif()
    endif()
endif()

message(STATUS "${FAMILY} integration test (${VARIANT}) passed")
