# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Ambroise Leclerc

# Integration test of `import std;` with GCC and CMake: the BMI of `std` is served from the cache
# when a build is made again from an empty build directory. CMake up to 4.2, and 4.5, compile it
# without the compiler launcher: the workaround of docs/usage.md, RULE_LAUNCH_COMPILE, is then used.
# The test runs with the CMake that runs this script.
#
#   cmake -DCPPMCACHE=<exe> -DCOMPILER=<g++> -DWORK_DIR=<directory> [-DLINK_FLAGS=<flags>]
#         -P StdModule.cmake

foreach(required CPPMCACHE COMPILER WORK_DIR)
    if(NOT DEFINED ${required})
        message(FATAL_ERROR "${required} must be defined")
    endif()
endforeach()

set(workaround "")
if(CMAKE_VERSION VERSION_LESS "4.3" OR CMAKE_VERSION VERSION_GREATER_EQUAL "4.5")
    set(workaround "set_property(GLOBAL PROPERTY RULE_LAUNCH_COMPILE [==[${CPPMCACHE}]==])")
endif()
set(gate "")
if(CMAKE_VERSION VERSION_LESS "4.3")
    set(gate "d0edc3af-4c50-42ea-a356-e2862fe7a444")
elseif(CMAKE_VERSION VERSION_LESS "4.4")
    set(gate "451f2fe2-a8a2-47c3-bc32-94786d8fc91b")
elseif(CMAKE_VERSION VERSION_LESS "4.5")
    set(gate "f35a9ac6-8463-4d38-8eec-5d6008153e7d")
endif()

file(REMOVE_RECURSE "${WORK_DIR}")
file(WRITE "${WORK_DIR}/src/CMakeLists.txt"
    "cmake_minimum_required(VERSION 4.0.3)\n"
    "set(CMAKE_EXPERIMENTAL_CXX_IMPORT_STD \"${gate}\")\n"
    "set(CMAKE_CXX_EXTENSIONS OFF)\n"
    "project(StdModule LANGUAGES CXX)\n"
    "set(CMAKE_CXX_STANDARD 23)\n"
    "set(CMAKE_CXX_MODULE_STD ON)\n"
    "${workaround}\n"
    "add_executable(app main.cpp)\n"
    "target_sources(app PRIVATE FILE_SET CXX_MODULES FILES name.cppm)\n")
file(WRITE "${WORK_DIR}/src/name.cppm"
    "export module name;\nimport std;\nexport std::string name() { return \"cached\"; }\n")
file(WRITE "${WORK_DIR}/src/main.cpp"
    "import name;\nimport std;\nint main() { std::println(\"{}\", name()); }\n")

set(ENVIRONMENT ${CMAKE_COMMAND} -E env "CPPMCACHE_DIR=${WORK_DIR}/cache" --unset=CPPMCACHE_DISABLE
    --unset=CPPMCACHE_RECACHE --unset=CPPMCACHE_REMOTE --unset=CPPMCACHE_BASEDIR --unset=CXXFLAGS)

# Configures and builds from an empty build directory, logging the calls of cppmcache to `log`.
function(build log)
    file(REMOVE_RECURSE "${WORK_DIR}/build")
    foreach(step "-S;${WORK_DIR}/src;-B;${WORK_DIR}/build;-G;Ninja;-DCMAKE_CXX_COMPILER=${COMPILER};-DCMAKE_CXX_COMPILER_LAUNCHER=${CPPMCACHE};-DCMAKE_EXE_LINKER_FLAGS=${LINK_FLAGS}"
                 "--build;${WORK_DIR}/build")
        execute_process(COMMAND ${ENVIRONMENT} "CPPMCACHE_LOG=${WORK_DIR}/${log}" "${CMAKE_COMMAND}" ${step}
            RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE output)
        if(NOT status EQUAL 0)
            message(FATAL_ERROR "the build failed:\n${output}")
        endif()
    endforeach()
endfunction()

build(first.log)
build(second.log)
file(STRINGS "${WORK_DIR}/second.log" missed REGEX "\tmiss\t")
file(STRINGS "${WORK_DIR}/second.log" served REGEX "\thit\t.*std")
if(missed)
    message(FATAL_ERROR "the second build missed with CMake ${CMAKE_VERSION}:\n${missed}")
endif()
if(NOT served)
    file(READ "${WORK_DIR}/second.log" calls)
    message(FATAL_ERROR "`std` was not served from the cache with CMake ${CMAKE_VERSION}:\n${calls}")
endif()
message(STATUS "std module integration test (CMake ${CMAKE_VERSION}) passed")
