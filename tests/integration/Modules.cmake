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
    execute_process(
        COMMAND ${ENVIRONMENT} "CPPMCACHE_LOG=${WORK_DIR}/cppmcache.log" "${CPPMCACHE}" "${COMPILER}" ${preprocess} plain.cpp
        WORKING_DIRECTORY "${WORK_DIR}" RESULT_VARIABLE status OUTPUT_QUIET ERROR_VARIABLE output)
    if(NOT status EQUAL 0)
        message(FATAL_ERROR "preprocessing through cppmcache failed (code ${status}):\n${output}")
    endif()
    read_counter(passthrough passed)
    read_counter("passthrough:unsupported option ${preprocess}" passed_preprocessing)
    if(NOT passed EQUAL 1 OR NOT passed_preprocessing EQUAL 1)
        message(FATAL_ERROR "passthrough counted ${passed} times, for preprocessing ${passed_preprocessing} times")
    endif()
    execute_process(COMMAND ${ENVIRONMENT} "${CPPMCACHE}" -s OUTPUT_VARIABLE summary RESULT_VARIABLE status)
    if(NOT status EQUAL 0 OR NOT summary MATCHES "Passed through, by reason:\n  unsupported option ${preprocess} +1\n")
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

message(STATUS "${FAMILY} integration test (${VARIANT}) passed")
