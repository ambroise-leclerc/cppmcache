# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Ambroise Leclerc

# Integration test of cppmcache-release.cmake, the CMake file published with each release: it is made
# from an archive of the binary of this build, and a project configures with it from a directory in
# place of the release page.
#
#   cmake -DSOURCE_DIR=<repository> -DCPPMCACHE=<exe> -DCOMPILER=<compiler> -DGENERATOR=<generator>
#         -DWORK_DIR=<directory> -P ReleaseFile.cmake
#
# Skipped (77) on a platform that has no release, and with a generator that takes no compiler launcher.

foreach(required SOURCE_DIR CPPMCACHE COMPILER GENERATOR WORK_DIR)
    if(NOT DEFINED ${required})
        message(FATAL_ERROR "${required} must be defined")
    endif()
endforeach()

if(GENERATOR MATCHES "^(Visual Studio|Xcode)")
    message(STATUS "the ${GENERATOR} generator takes no compiler launcher: skipped")
    cmake_language(EXIT 77)
endif()

file(REMOVE_RECURSE "${WORK_DIR}")
cmake_host_system_information(RESULT processor QUERY OS_PLATFORM)
string(TOLOWER "${processor}" processor)
set(extension tar.gz)
set(exe "")
if(CMAKE_HOST_WIN32 AND processor MATCHES "^(amd64|x86_64)$")
    set(platform windows-x86_64)
    set(extension zip)
    set(exe .exe)
elseif(CMAKE_HOST_APPLE AND processor MATCHES "^(arm64|aarch64)$")
    set(platform macos-arm64)
elseif(CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux" AND processor MATCHES "^(amd64|x86_64)$")
    set(platform linux-x86_64)
elseif(CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux" AND processor MATCHES "^(arm64|aarch64)$")
    set(platform linux-aarch64)
else()
    message(STATUS "no release for this platform: skipped")
    cmake_language(EXIT 77)
endif()

execute_process(COMMAND "${CPPMCACHE}" --version OUTPUT_VARIABLE banner)
if(NOT banner MATCHES "cppmcache version ([^ \r\n]+)")
    message(FATAL_ERROR "no version in '${banner}'")
endif()
set(version "${CMAKE_MATCH_1}")

# The archive, laid out as tools/package_release.py lays it out.
set(name "cppmcache-${version}-${platform}")
file(COPY "${CPPMCACHE}" DESTINATION "${WORK_DIR}/staging/${name}/bin" USE_SOURCE_PERMISSIONS)
file(COPY "${SOURCE_DIR}/cmake/CppmcacheScan.cmake" DESTINATION "${WORK_DIR}/staging/${name}/cmake")
file(MAKE_DIRECTORY "${WORK_DIR}/dist")
if(extension STREQUAL "zip")
    set(format --format=zip)
    set(compression "")
else()
    set(format "")
    set(compression z)
endif()
execute_process(COMMAND ${CMAKE_COMMAND} -E tar c${compression}f "${WORK_DIR}/dist/${name}.${extension}" ${format} "${name}"
    WORKING_DIRECTORY "${WORK_DIR}/staging" RESULT_VARIABLE status)
if(NOT status EQUAL 0)
    message(FATAL_ERROR "the archive cannot be made")
endif()
set(url "file://${WORK_DIR}/dist")
if(CMAKE_HOST_WIN32)
    set(url "file:///${WORK_DIR}/dist")
endif()
execute_process(COMMAND ${CMAKE_COMMAND} -DVERSION=${version} -DDIST=${WORK_DIR}/dist -DURL=${url}
        -DOUTPUT=${WORK_DIR}/cppmcache-release.cmake -DPARTIAL=ON -P "${SOURCE_DIR}/tools/release_cmake.cmake"
    RESULT_VARIABLE status)
if(NOT status EQUAL 0)
    message(FATAL_ERROR "the CMake file of the release cannot be made")
endif()

file(WRITE "${WORK_DIR}/project/CMakeLists.txt"
    "cmake_minimum_required(VERSION 4.0.3)\n"
    "project(consumer LANGUAGES CXX)\n"
    "include(\"${WORK_DIR}/cppmcache-release.cmake\")\n"
    "cppmcache_use_release(PREFER_INSTALLED OFF \${USE})\n"
    "file(WRITE \"\${CMAKE_BINARY_DIR}/launcher.txt\" \"\${CMAKE_CXX_COMPILER_LAUNCHER}\")\n"
    "add_executable(app main.cpp)\n")
file(WRITE "${WORK_DIR}/project/main.cpp" "int main() { return 0; }\n")

set(ENVIRONMENT ${CMAKE_COMMAND} -E env "CPPMCACHE_DIR=${WORK_DIR}/cache" --unset=CPPMCACHE_DISABLE
    --unset=CPPMCACHE_RECACHE --unset=CPPMCACHE_REMOTE --unset=CPPMCACHE_LOG --unset=CPPMCACHE_BASEDIR
    --unset=CPPMCACHE_DOWNLOAD_DIR --unset=CMAKE_C_COMPILER_LAUNCHER --unset=CMAKE_CXX_COMPILER_LAUNCHER)

function(configure build result output)
    execute_process(COMMAND ${ENVIRONMENT} "${CMAKE_COMMAND}" -S "${WORK_DIR}/project" -B "${WORK_DIR}/${build}"
            -G "${GENERATOR}" "-DCMAKE_CXX_COMPILER=${COMPILER}" -DCMAKE_BUILD_TYPE=Release ${ARGN}
        RESULT_VARIABLE status OUTPUT_VARIABLE printed ERROR_VARIABLE printed)
    set(${result} "${status}" PARENT_SCOPE)
    set(${output} "${printed}" PARENT_SCOPE)
endfunction()

message(STATUS "0. an installed candidate does not stand for the release it precedes")
include("${WORK_DIR}/cppmcache-release.cmake")
foreach(case "1.2.0;1.2.0;TRUE" "1.2.0;1.3.0-rc.1;TRUE" "1.2.0;1.2.0-rc.1;FALSE" "1.2.0;1.1.9;FALSE"
        "1.2.0-rc.2;1.2.0;TRUE" "1.2.0-rc.2;1.2.0-rc.1;FALSE" "1.2.0-rc.2;1.2.0-rc.3;TRUE")
    list(GET case 0 CPPMCACHE_RELEASE_VERSION)
    list(GET case 1 installed)
    list(GET case 2 expected)
    _cppmcache_satisfies("${installed}" enough)
    if((enough AND NOT expected) OR (expected AND NOT enough))
        message(FATAL_ERROR "cppmcache ${installed} for release ${CPPMCACHE_RELEASE_VERSION}: ${enough}, not ${expected}")
    endif()
endforeach()

message(STATUS "1. two build trees: one download, and both compile through it")
set(downloads 0)
foreach(build one two)
    configure(${build} status output "-DCPPMCACHE_DOWNLOAD_DIR=${WORK_DIR}/downloads")
    if(NOT status EQUAL 0)
        message(FATAL_ERROR "the configuration failed:\n${output}")
    endif()
    if(output MATCHES "downloading")
        math(EXPR downloads "${downloads} + 1")
    endif()
    file(READ "${WORK_DIR}/${build}/launcher.txt" launcher)
    if(NOT launcher MATCHES "downloads/${name}-[0-9a-f]+/${name}/bin/cppmcache${exe};basedir=${WORK_DIR}/project$")
        message(FATAL_ERROR "the launcher is '${launcher}':\n${output}")
    endif()
    execute_process(COMMAND ${ENVIRONMENT} "${CMAKE_COMMAND}" --build "${WORK_DIR}/${build}"
        RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE output)
    if(NOT status EQUAL 0)
        message(FATAL_ERROR "the build failed:\n${output}")
    endif()
endforeach()
if(NOT downloads EQUAL 1)
    message(FATAL_ERROR "one download expected, ${downloads} made")
endif()
execute_process(COMMAND ${ENVIRONMENT} "${CPPMCACHE}" -s OUTPUT_VARIABLE stats)
if(NOT stats MATCHES "Misses \\(compiled, then stored\\) +[1-9]")
    message(FATAL_ERROR "nothing was compiled through the launcher:\n${stats}")
endif()

message(STATUS "2. a launcher already set is left")
configure(set status output "-DCPPMCACHE_DOWNLOAD_DIR=${WORK_DIR}/downloads" "-DCMAKE_CXX_COMPILER_LAUNCHER=other")
file(READ "${WORK_DIR}/set/launcher.txt" launcher)
if(NOT status EQUAL 0 OR NOT launcher STREQUAL "other")
    message(FATAL_ERROR "the launcher of the user was not left:\n${output}")
endif()

# A generator that ignores compiler launchers, asked of the file alone: none may be installed here.
file(WRITE "${WORK_DIR}/visual-studio.cmake"
    "set(CMAKE_GENERATOR \"Visual Studio 17 2022\")\n"
    "include(\"${WORK_DIR}/cppmcache-release.cmake\")\n"
    "cppmcache_use_release()\n"
    "if(DEFINED CMAKE_CXX_COMPILER_LAUNCHER)\n  message(FATAL_ERROR \"a launcher was set\")\nendif()\n")
execute_process(COMMAND ${ENVIRONMENT} "${CMAKE_COMMAND}" -P "${WORK_DIR}/visual-studio.cmake"
    RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE output)
if(NOT status EQUAL 0 OR NOT output MATCHES "takes no compiler launcher")
    message(FATAL_ERROR "the Visual Studio generator must be told apart:\n${output}")
endif()
execute_process(COMMAND ${ENVIRONMENT} "${CMAKE_COMMAND}" -DCPPMCACHE_REQUIRED=ON -P "${WORK_DIR}/visual-studio.cmake"
    RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE output)
if(status EQUAL 0 OR NOT output MATCHES "takes no compiler launcher")
    message(FATAL_ERROR "CPPMCACHE_REQUIRED must fail with the Visual Studio generator, as REQUIRED does:\n${output}")
endif()

configure(named status output "-DCPPMCACHE_DOWNLOAD_DIR=${WORK_DIR}/downloads" "-DCPPMCACHE_EXECUTABLE=${WORK_DIR}/nothing")
file(READ "${WORK_DIR}/named/launcher.txt" launcher)
if(NOT status EQUAL 0 OR NOT launcher MATCHES "downloads/" OR NOT output MATCHES "cannot be run")
    message(FATAL_ERROR "a program that cannot be run must not become the launcher: '${launcher}'\n${output}")
endif()

configure(off status output "-DCPPMCACHE_DOWNLOAD_DIR=${WORK_DIR}/downloads" "-DCPPMCACHE_BASEDIR=OFF")
file(READ "${WORK_DIR}/off/launcher.txt" launcher)
if(NOT status EQUAL 0 OR NOT launcher MATCHES ";basedir=$")
    message(FATAL_ERROR "BASEDIR OFF must set aside the environment: '${launcher}'\n${output}")
endif()

configure(module status output "-DCPPMCACHE_DOWNLOAD_DIR=${WORK_DIR}/downloads" "-DCPPMCACHE_PREFER_INSTALLED=OFF"
    "-DCMAKE_MODULE_PATH=${WORK_DIR}" "-DCMAKE_PROJECT_TOP_LEVEL_INCLUDES=cppmcache-release")
if(NOT status EQUAL 0 OR NOT output MATCHES "cppmcache: [^\n]*downloads/")
    message(FATAL_ERROR "the file must apply itself when named as a module:\n${output}")
endif()

message(STATUS "3. no release to be reached: the build goes on, unless REQUIRED")
configure(offline status output "-DCPPMCACHE_DOWNLOAD_DIR=${WORK_DIR}/none" "-DCPPMCACHE_RELEASE_URL=${url}/absent")
file(READ "${WORK_DIR}/offline/launcher.txt" launcher)
if(NOT status EQUAL 0 OR NOT launcher STREQUAL "" OR NOT output MATCHES "goes on without it")
    message(FATAL_ERROR "a missing release must not fail the configuration:\n${output}")
endif()
configure(required status output "-DCPPMCACHE_DOWNLOAD_DIR=${WORK_DIR}/none" "-DCPPMCACHE_RELEASE_URL=${url}/absent" -DUSE=REQUIRED)
if(status EQUAL 0)
    message(FATAL_ERROR "REQUIRED must fail the configuration:\n${output}")
endif()
configure(required-variable status output "-DCPPMCACHE_DOWNLOAD_DIR=${WORK_DIR}/none" "-DCPPMCACHE_RELEASE_URL=${url}/absent"
    -DCPPMCACHE_REQUIRED=ON)
if(status EQUAL 0)
    message(FATAL_ERROR "CPPMCACHE_REQUIRED must fail the configuration:\n${output}")
endif()

message(STATUS "4. an archive that is not the one of the digest is refused")
file(COPY "${WORK_DIR}/dist/${name}.${extension}" DESTINATION "${WORK_DIR}/altered")
file(APPEND "${WORK_DIR}/altered/${name}.${extension}" "altered")
string(REPLACE "/dist" "/altered" altered "${url}")
configure(altered status output "-DCPPMCACHE_DOWNLOAD_DIR=${WORK_DIR}/none" "-DCPPMCACHE_RELEASE_URL=${altered}")
if(status EQUAL 0 OR NOT output MATCHES "nothing of it is run")
    message(FATAL_ERROR "an altered archive must stop the configuration:\n${output}")
endif()
message(STATUS "5. given by CMAKE_PROJECT_TOP_LEVEL_INCLUDES: a second build directory is served, `std` with it")
# `import std;` where a plain compiler name is enough for it; elsewhere a unit without it.
set(modules OFF)
if(RUN_STD AND GENERATOR MATCHES "Ninja")
    set(modules ON)
endif()
set(gate "")
if(CMAKE_VERSION VERSION_LESS "4.3")
    set(gate "d0edc3af-4c50-42ea-a356-e2862fe7a444")
elseif(CMAKE_VERSION VERSION_LESS "4.4")
    set(gate "451f2fe2-a8a2-47c3-bc32-94786d8fc91b")
elseif(CMAKE_VERSION VERSION_LESS "4.5")
    set(gate "f35a9ac6-8463-4d38-8eec-5d6008153e7d")
endif()
if(modules)
    file(WRITE "${WORK_DIR}/std/CMakeLists.txt"
        "cmake_minimum_required(VERSION 4.0.3)\n"
        "set(CMAKE_EXPERIMENTAL_CXX_IMPORT_STD \"${gate}\")\n"
        "set(CMAKE_CXX_EXTENSIONS OFF)\n"
        "project(consumer LANGUAGES CXX)\n"
        "set(CMAKE_CXX_STANDARD 23)\n"
        "set(CMAKE_CXX_MODULE_STD ON)\n"
        "add_executable(app main.cpp)\n"
        "target_sources(app PRIVATE FILE_SET CXX_MODULES FILES name.cppm)\n")
    file(WRITE "${WORK_DIR}/std/name.cppm" "export module name;\nimport std;\nexport std::string name() { return \"cached\"; }\n")
    file(WRITE "${WORK_DIR}/std/main.cpp" "import name;\nimport std;\nint main() { std::println(\"{}\", name()); }\n")
else()
    file(WRITE "${WORK_DIR}/std/CMakeLists.txt"
        "cmake_minimum_required(VERSION 4.0.3)\nproject(consumer LANGUAGES CXX)\nadd_executable(app main.cpp)\n")
    file(WRITE "${WORK_DIR}/std/main.cpp" "int main() { return 0; }\n")
endif()
foreach(build one two)
    foreach(step
            "-S;${WORK_DIR}/std;-B;${WORK_DIR}/std/build-${build};-G;${GENERATOR};-DCMAKE_CXX_COMPILER=${COMPILER};-DCMAKE_BUILD_TYPE=Release;-DCMAKE_EXE_LINKER_FLAGS=${LINK_FLAGS};-DCMAKE_PROJECT_TOP_LEVEL_INCLUDES=${WORK_DIR}/cppmcache-release.cmake;-DCPPMCACHE_PREFER_INSTALLED=OFF;-DCPPMCACHE_SCANS=ON;-DCPPMCACHE_DOWNLOAD_DIR=${WORK_DIR}/downloads"
            "--build;${WORK_DIR}/std/build-${build}")
        execute_process(COMMAND ${ENVIRONMENT} "CPPMCACHE_LOG=${WORK_DIR}/${build}.log" "${CMAKE_COMMAND}" ${step}
            RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE output)
        if(NOT status EQUAL 0)
            message(FATAL_ERROR "the build failed:\n${output}")
        endif()
    endforeach()
endforeach()
file(STRINGS "${WORK_DIR}/two.log" missed REGEX "\tmiss\t")
file(STRINGS "${WORK_DIR}/two.log" served REGEX "\thit\t")
# A scan records paths as they are given: it is shared by builds of one location only.
list(FILTER missed EXCLUDE REGEX "\tmiss\t[^\t]*\\.ddi\\.i\t")
if(missed OR NOT served)
    file(READ "${WORK_DIR}/two.log" calls)
    message(FATAL_ERROR "the second build directory must be served from the cache:\n${calls}")
endif()
if(modules)
    file(STRINGS "${WORK_DIR}/two.log" std REGEX "\thit\t.*std")
    if(NOT std)
        file(READ "${WORK_DIR}/two.log" calls)
        message(FATAL_ERROR "`std` must be served from the cache:\n${calls}")
    endif()
endif()
message(STATUS "release file integration test passed")
