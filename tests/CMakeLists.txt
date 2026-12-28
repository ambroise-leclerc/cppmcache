# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Ambroise Leclerc

# Unit tests: SpecLab scenarios (https://github.com/ambroise-leclerc/SpecLab), imported through CPM.
# Pinned by SHA and not by tag name: a moving reference would change the test framework under a
# frozen commit. The commit is SpecLab v0.4.0; to upgrade, change the quoted tag and the SHA.
CPMAddPackage(
    NAME SpecLab
    GITHUB_REPOSITORY ambroise-leclerc/SpecLab
    # SpecLab v0.4.0
    GIT_TAG d85c1f74d95a25b2bf2733316149ba7936ed7df6
    OPTIONS
        "SPECLAB_BUILD_TESTS OFF"
        "SPECLAB_BUILD_EXAMPLES OFF"
        "ENABLE_CACHE OFF"
)

add_executable(cppmcache_spec
    spec/SpecMain.cpp
    spec/HashSpec.cpp
    spec/ExplainSpec.cpp
    spec/MacrosSpec.cpp
    spec/CommentsSpec.cpp
    spec/ProtoSpec.cpp
    spec/DriverSpec.cpp
    spec/TidySpec.cpp
    spec/MsvcSpec.cpp
    spec/HttpSpec.cpp
    spec/HpackSpec.cpp
    spec/GrpcSpec.cpp
    spec/RelocationSpec.cpp
    spec/ShadowSpec.cpp
    spec/StoreSpec.cpp)
target_link_libraries(cppmcache_spec PRIVATE cppmcache_core speclab::speclab)
cppmcache_configure_target(cppmcache_spec)

# One CTest test per scenario: discovery queries the executable when ctest starts, with the
# script that SpecLab uses for its own tests.
set(spec_discovery "${CMAKE_CURRENT_BINARY_DIR}/cppmcache_spec_discovery.cmake")
file(GENERATE OUTPUT "${spec_discovery}" CONTENT
"include(\"${SpecLab_SOURCE_DIR}/tests/DiscoverScenarios.cmake\")
speclab_discover_scenarios(\"$<TARGET_FILE:cppmcache_spec>\" \"spec.\")
")
set_property(DIRECTORY APPEND PROPERTY TEST_INCLUDE_FILES "${spec_discovery}")

# Integration tests: a small modules project compiled through cppmcache by a real compiler.
# Two variants: minimal command, then the options that CMake adds to scanned units.
function(cppmcache_integration_test family compiler)
    foreach(variant plain cmake)
        add_test(NAME integration.${family}.${variant}
            COMMAND ${CMAKE_COMMAND}
                -DCPPMCACHE=$<TARGET_FILE:cppmcache>
                -DCOMPILER=${compiler}
                -DFAMILY=${family}
                -DVARIANT=${variant}
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/integration-${family}-${variant}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/integration/Modules.cmake)
        set_tests_properties(integration.${family}.${variant} PROPERTIES LABELS "integration;${family}")
    endforeach()
endfunction()

# The build compiler is always tested; the other family is tested if a version that supports
# modules is installed.
function(cppmcache_find_other_compiler family minimum result)
    set(${result} "" PARENT_SCOPE)
    find_program(CPPMCACHE_TEST_${family} NAMES ${ARGN} DOC "Compiler for the integration tests of the ${family} driver")
    if(NOT CPPMCACHE_TEST_${family})
        return()
    endif()
    execute_process(COMMAND "${CPPMCACHE_TEST_${family}}" -dumpversion
        OUTPUT_VARIABLE version OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET RESULT_VARIABLE status)
    # The name does not settle the family: on macOS, `g++` is Apple's Clang.
    execute_process(COMMAND "${CPPMCACHE_TEST_${family}}" --version OUTPUT_VARIABLE banner ERROR_QUIET)
    set(is_clang FALSE)
    if(banner MATCHES "clang")
        set(is_clang TRUE)
    endif()
    if((family STREQUAL "gcc" AND is_clang) OR (family STREQUAL "clang" AND NOT is_clang))
        message(STATUS "${family} integration tests skipped: ${CPPMCACHE_TEST_${family}} is not a ${family} compiler")
        return()
    endif()
    if(status EQUAL 0 AND version VERSION_GREATER_EQUAL "${minimum}")
        set(${result} "${CPPMCACHE_TEST_${family}}" PARENT_SCOPE)
    else()
        message(STATUS "${family} integration tests skipped: ${CPPMCACHE_TEST_${family}} ${version} < ${minimum}")
    endif()
endfunction()

if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    cppmcache_integration_test(gcc "${CMAKE_CXX_COMPILER}")
    cppmcache_find_other_compiler(clang 18 other clang++ clang++-23 clang++-22 clang++-21 clang++-20 clang++-19 clang++-18)
    if(other)
        cppmcache_integration_test(clang "${other}")
    endif()
elseif(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    cppmcache_integration_test(msvc "${CMAKE_CXX_COMPILER}")
elseif(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    cppmcache_integration_test(clang "${CMAKE_CXX_COMPILER}")
    cppmcache_find_other_compiler(gcc 15 other g++ g++-16 g++-15)
    if(other)
        cppmcache_integration_test(gcc "${other}")
    endif()
endif()

# A project that imports cppmcache with CPM and compiles through it with cppmcache_enable(). The
# nested build uses the generator, compiler and toolchain of this one.
# Relocation: the same project compiled from two locations shares its cache entries.
string(TOLOWER "${CMAKE_CXX_COMPILER_ID}" relocation_family)
if(relocation_family STREQUAL "gnu")
    set(relocation_family gcc)
endif()
add_test(NAME integration.relocation
    COMMAND ${CMAKE_COMMAND}
        -DCPPMCACHE=$<TARGET_FILE:cppmcache>
        -DCOMPILER=${CMAKE_CXX_COMPILER}
        -DFAMILY=${relocation_family}
        -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/integration-relocation
        -P ${CMAKE_CURRENT_SOURCE_DIR}/integration/Relocate.cmake)
set_tests_properties(integration.relocation PROPERTIES LABELS "integration;relocation")

# Two versions on one cache: a previous release, whose binary the CPPMCACHE_PREVIOUS_RELEASE variable
# names, and the build under test, share a directory and a server (docs/usage.md, "Stable
# interfaces"). CI downloads the latest release for it.
set(CPPMCACHE_PREVIOUS_RELEASE "" CACHE FILEPATH "A released cppmcache binary, for integration.versions")
find_package(Python3 COMPONENTS Interpreter)
if(CPPMCACHE_PREVIOUS_RELEASE AND Python3_Interpreter_FOUND)
    add_test(NAME integration.versions
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/integration/CacheServer.py --
            ${CMAKE_COMMAND}
            -DCPPMCACHE=$<TARGET_FILE:cppmcache>
            -DPREVIOUS=${CPPMCACHE_PREVIOUS_RELEASE}
            -DCOMPILER=${CMAKE_CXX_COMPILER}
            -DFAMILY=${relocation_family}
            -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/integration-versions
            -P ${CMAKE_CURRENT_SOURCE_DIR}/integration/Versions.cmake)
    set_tests_properties(integration.versions PROPERTIES LABELS "integration;versions" SKIP_RETURN_CODE 77)
endif()

# A damaged cache: a blob that is cut, emptied or altered is compiled again, not served.
foreach(compression zstd none)
    add_test(NAME integration.damage.${compression}
        COMMAND ${CMAKE_COMMAND}
            -DCPPMCACHE=$<TARGET_FILE:cppmcache>
            -DCOMPILER=${CMAKE_CXX_COMPILER}
            -DFAMILY=${relocation_family}
            -DCOMPRESSION=${compression}
            -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/integration-damage-${compression}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/integration/Damage.cmake)
    set_tests_properties(integration.damage.${compression} PROPERTIES LABELS "integration;robustness")
endforeach()

# A cache directory that cannot be used: the build gives what the compiler alone would give.
add_test(NAME integration.unusable-cache
    COMMAND ${CMAKE_COMMAND}
        -DCPPMCACHE=$<TARGET_FILE:cppmcache>
        -DCOMPILER=${CMAKE_CXX_COMPILER}
        -DFAMILY=${relocation_family}
        -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/integration-unusable-cache
        -P ${CMAKE_CURRENT_SOURCE_DIR}/integration/Unusable.cmake)
set_tests_properties(integration.unusable-cache PROPERTIES LABELS "integration;robustness")

# Outputs whose path or name is close to the longest that the system takes.
add_test(NAME integration.long-path
    COMMAND ${CMAKE_COMMAND}
        -DCPPMCACHE=$<TARGET_FILE:cppmcache>
        -DCOMPILER=${CMAKE_CXX_COMPILER}
        -DFAMILY=${relocation_family}
        -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/integration-long-path
        -P ${CMAKE_CURRENT_SOURCE_DIR}/integration/LongPath.cmake)
set_tests_properties(integration.long-path PROPERTIES LABELS "integration;robustness")

# The assembler's directives that read a file no dependency report names, with the compilers of GNU's
# command line.
if(NOT relocation_family STREQUAL "msvc" AND NOT CMAKE_HOST_WIN32)
    add_test(NAME integration.assembler-input
        COMMAND ${CMAKE_COMMAND}
            -DCPPMCACHE=$<TARGET_FILE:cppmcache>
            -DCOMPILER=${CMAKE_CXX_COMPILER}
            -DFAMILY=${relocation_family}
            -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/integration-assembler-input
            -P ${CMAKE_CURRENT_SOURCE_DIR}/integration/AssemblerInput.cmake)
    set_tests_properties(integration.assembler-input PROPERTIES LABELS "integration;robustness")
endif()

# Clang's configuration files, with whichever Clang is tested. A shell wrapper stands for a Clang
# built with a configuration directory, so this needs a POSIX shell.
set(configuration_clang "")
if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang" AND NOT CMAKE_CXX_SIMULATE_ID STREQUAL "MSVC")
    set(configuration_clang "${CMAKE_CXX_COMPILER}")
elseif(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    set(configuration_clang "${other}")
endif()
if(configuration_clang AND NOT CMAKE_HOST_WIN32)
    add_test(NAME integration.clang-configuration
        COMMAND ${CMAKE_COMMAND}
            -DCPPMCACHE=$<TARGET_FILE:cppmcache>
            -DCOMPILER=${configuration_clang}
            -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/integration-clang-configuration
            -P ${CMAKE_CURRENT_SOURCE_DIR}/integration/ClangConfiguration.cmake)
    set_tests_properties(integration.clang-configuration PROPERTIES LABELS "integration;clang")
endif()

# clang-tidy behind cppmcache, with the one installed beside the Clang tested: an analysis reads the BMIs
# of that version only.
if(configuration_clang AND NOT CMAKE_HOST_WIN32)
    get_filename_component(tidy_directory "${configuration_clang}" REALPATH)
    get_filename_component(tidy_directory "${tidy_directory}" DIRECTORY)
    if(EXISTS "${tidy_directory}/clang-tidy")
        add_test(NAME integration.clang-tidy
            COMMAND ${CMAKE_COMMAND}
                -DCPPMCACHE=$<TARGET_FILE:cppmcache>
                -DTIDY=${tidy_directory}/clang-tidy
                -DCOMPILER=${configuration_clang}
                -DGENERATOR=${CMAKE_GENERATOR}
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/integration-clang-tidy
                -P ${CMAKE_CURRENT_SOURCE_DIR}/integration/Tidy.cmake)
        set_tests_properties(integration.clang-tidy PROPERTIES LABELS "integration;clang")
    else()
        message(STATUS "clang-tidy integration test skipped: none beside ${configuration_clang}")
    endif()
endif()

# cppmcache installed as a link, or a copy, named after the compiler.
add_test(NAME integration.compiler-link
    COMMAND ${CMAKE_COMMAND}
        -DCPPMCACHE=$<TARGET_FILE:cppmcache>
        -DCOMPILER=${CMAKE_CXX_COMPILER}
        -DFAMILY=${relocation_family}
        -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/integration-compiler-link
        -P ${CMAKE_CURRENT_SOURCE_DIR}/integration/CompilerLink.cmake)
set_tests_properties(integration.compiler-link PROPERTIES LABELS "integration;robustness")

# -march=native and its siblings: two processors never share an entry. The test simulates the
# processor with a shell wrapper around the compiler, so it needs a POSIX shell.
if(NOT relocation_family STREQUAL "msvc" AND NOT CMAKE_HOST_WIN32)
    add_test(NAME integration.native-processor
        COMMAND ${CMAKE_COMMAND}
            -DCPPMCACHE=$<TARGET_FILE:cppmcache>
            -DCOMPILER=${CMAKE_CXX_COMPILER}
            -DFAMILY=${relocation_family}
            -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/integration-native-processor
            -P ${CMAKE_CURRENT_SOURCE_DIR}/integration/Native.cmake)
    set_tests_properties(integration.native-processor PROPERTIES LABELS "integration;robustness")
endif()

# The settings: what cannot be read is said, the switches read 0 as false, --show-config shows what is
# in effect, and --help and the README list the same variables.
add_test(NAME integration.settings
    COMMAND ${CMAKE_COMMAND}
        -DCPPMCACHE=$<TARGET_FILE:cppmcache>
        -DCOMPILER=${CMAKE_CXX_COMPILER}
        -DFAMILY=${relocation_family}
        -DREADME=${PROJECT_SOURCE_DIR}/README.md
        -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/integration-settings
        -P ${CMAKE_CURRENT_SOURCE_DIR}/integration/Settings.cmake)
set_tests_properties(integration.settings PROPERTIES LABELS "integration;robustness")

# The dependency scans of a CMake build go through cppmcache.
if(NOT CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC" OR CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
  if(CMAKE_GENERATOR MATCHES "Ninja")
    add_test(NAME integration.scan
        COMMAND ${CMAKE_COMMAND}
            -DCPPMCACHE=$<TARGET_FILE:cppmcache>
            -DCOMPILER=${CMAKE_CXX_COMPILER}
            -DMODULE=${PROJECT_SOURCE_DIR}/cmake/CppmcacheScan.cmake
            -DGENERATOR=${CMAKE_GENERATOR}
            -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/integration-scan
            -P ${CMAKE_CURRENT_SOURCE_DIR}/integration/Scan.cmake)
    set_tests_properties(integration.scan PROPERTIES LABELS "integration;robustness")
  endif()
endif()

# cppmcache run: a command with declared inputs and outputs.
add_test(NAME integration.run
    COMMAND ${CMAKE_COMMAND}
        -DCPPMCACHE=$<TARGET_FILE:cppmcache>
        -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/integration-run
        -P ${CMAKE_CURRENT_SOURCE_DIR}/integration/Run.cmake)
set_tests_properties(integration.run PROPERTIES LABELS "integration;robustness")

# CPPMCACHE_IGNORE_MACROS: a unit that does not use a listed macro hits whatever its value.
add_test(NAME integration.ignore-macros
    COMMAND ${CMAKE_COMMAND}
        -DCPPMCACHE=$<TARGET_FILE:cppmcache>
        -DCOMPILER=${CMAKE_CXX_COMPILER}
        -DFAMILY=${relocation_family}
        -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/integration-ignore-macros
        -P ${CMAKE_CURRENT_SOURCE_DIR}/integration/IgnoreMacros.cmake)
set_tests_properties(integration.ignore-macros PROPERTIES LABELS "integration;robustness")

# CPPMCACHE_IGNORE_COMMENTS: a header whose comments alone changed, no line moving, is a hit.
add_test(NAME integration.ignore-comments
    COMMAND ${CMAKE_COMMAND}
        -DCPPMCACHE=$<TARGET_FILE:cppmcache>
        -DCOMPILER=${CMAKE_CXX_COMPILER}
        -DFAMILY=${relocation_family}
        -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/integration-ignore-comments
        -P ${CMAKE_CURRENT_SOURCE_DIR}/integration/IgnoreComments.cmake)
set_tests_properties(integration.ignore-comments PROPERTIES LABELS "integration;robustness")

# A miss says what changed since the last entry of its object.
add_test(NAME integration.explain
    COMMAND ${CMAKE_COMMAND}
        -DCPPMCACHE=$<TARGET_FILE:cppmcache>
        -DCOMPILER=${CMAKE_CXX_COMPILER}
        -DFAMILY=${relocation_family}
        -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/integration-explain
        -P ${CMAKE_CURRENT_SOURCE_DIR}/integration/Explain.cmake)
set_tests_properties(integration.explain PROPERTIES LABELS "integration;robustness")

# A cache a little too small for a build: it gives hits for the part that fits, and says so.
add_test(NAME integration.eviction
    COMMAND ${CMAKE_COMMAND}
        -DCPPMCACHE=$<TARGET_FILE:cppmcache>
        -DCOMPILER=${CMAKE_CXX_COMPILER}
        -DFAMILY=${relocation_family}
        -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/integration-eviction
        -P ${CMAKE_CURRENT_SOURCE_DIR}/integration/Eviction.cmake)
set_tests_properties(integration.eviction PROPERTIES LABELS "integration;robustness;eviction")

# Header shadowing: a file created earlier in the search order must force a recompilation.
add_test(NAME integration.shadow
    COMMAND ${CMAKE_COMMAND}
        -DCPPMCACHE=$<TARGET_FILE:cppmcache>
        -DCOMPILER=${CMAKE_CXX_COMPILER}
        -DFAMILY=${relocation_family}
        -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/integration-shadow
        -P ${CMAKE_CURRENT_SOURCE_DIR}/integration/Shadow.cmake)
set_tests_properties(integration.shadow PROPERTIES LABELS "integration;shadow")

# `#embed`: the data is cached by its digest, with the compilers that know the directive.
if(NOT relocation_family STREQUAL "msvc")
    add_test(NAME integration.embed
        COMMAND ${CMAKE_COMMAND}
            -DCPPMCACHE=$<TARGET_FILE:cppmcache>
            -DCOMPILER=${CMAKE_CXX_COMPILER}
            -DFAMILY=${relocation_family}
            -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/integration-embed
            -P ${CMAKE_CURRENT_SOURCE_DIR}/integration/Embed.cmake)
    set_tests_properties(integration.embed PROPERTIES LABELS "integration;shadow" SKIP_RETURN_CODE 77)
endif()

# cppmcache-release.cmake, the CMake file of a release, made from the binary of this build.
add_test(NAME integration.release-file
    COMMAND ${CMAKE_COMMAND}
        -DSOURCE_DIR=${PROJECT_SOURCE_DIR}
        -DCPPMCACHE=$<TARGET_FILE:cppmcache>
        -DCOMPILER=${CMAKE_CXX_COMPILER}
        -DGENERATOR=${CMAKE_GENERATOR}
        -DRUN_STD=$<STREQUAL:${CMAKE_CXX_COMPILER_ID},GNU>
        -DLINK_FLAGS=${CMAKE_EXE_LINKER_FLAGS}
        -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/integration-release-file
        -P ${CMAKE_CURRENT_SOURCE_DIR}/integration/ReleaseFile.cmake)
set_tests_properties(integration.release-file PROPERTIES LABELS "integration;release" SKIP_RETURN_CODE 77)

# `import std;` through CMake: `std` is a hit from an empty build directory.
if(relocation_family STREQUAL "gcc" AND CMAKE_GENERATOR MATCHES "Ninja")
    add_test(NAME integration.std-module
        COMMAND ${CMAKE_COMMAND}
            -DCPPMCACHE=$<TARGET_FILE:cppmcache>
            -DCOMPILER=${CMAKE_CXX_COMPILER}
            -DLINK_FLAGS=${CMAKE_EXE_LINKER_FLAGS}
            -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/integration-std-module
            -P ${CMAKE_CURRENT_SOURCE_DIR}/integration/StdModule.cmake)
    set_tests_properties(integration.std-module PROPERTIES LABELS "integration;gcc")
endif()

# A toolchain file given as a relative path is resolved here, as CMake resolved it: the nested
# build is configured from another directory.
set(consumer_toolchain "${CMAKE_TOOLCHAIN_FILE}")
if(consumer_toolchain AND NOT IS_ABSOLUTE "${consumer_toolchain}")
    foreach(base "${CMAKE_BINARY_DIR}" "${CMAKE_SOURCE_DIR}")
        if(EXISTS "${base}/${consumer_toolchain}")
            get_filename_component(consumer_toolchain "${base}/${consumer_toolchain}" ABSOLUTE)
            break()
        endif()
    endforeach()
endif()
add_test(NAME integration.cpm-consumer
    COMMAND ${CMAKE_COMMAND}
        -DSOURCE_DIR=${PROJECT_SOURCE_DIR}
        -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/integration-cpm-consumer
        -DCPPMCACHE=$<TARGET_FILE:cppmcache>
        -DGENERATOR=${CMAKE_GENERATOR}
        -DCOMPILER=${CMAKE_CXX_COMPILER}
        -DTOOLCHAIN=${consumer_toolchain}
        -P ${CMAKE_CURRENT_SOURCE_DIR}/integration/Consumer.cmake)
set_tests_properties(integration.cpm-consumer PROPERTIES LABELS "integration;cpm" TIMEOUT 900)

# The action that prunes superseded caches, against a server that answers as GitHub's does.
find_package(Python3 COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    add_test(NAME integration.prune-action
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/integration/PruneAction.py ${PROJECT_SOURCE_DIR}/prune/prune.py)
    set_tests_properties(integration.prune-action PROPERTIES LABELS "integration;action")
endif()

# What `tools/compare_caches.py --check-cold` calls a regression, on reports of the Benchmark workflow.
if(Python3_Interpreter_FOUND)
    add_test(NAME integration.check-cold
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/integration/CheckCold.py ${PROJECT_SOURCE_DIR}/tools)
    set_tests_properties(integration.check-cold PROPERTIES LABELS "integration;tools")
endif()

# What the setup action tries again when it downloads, against a server that fails as told.
if(Python3_Interpreter_FOUND AND NOT CMAKE_HOST_WIN32)
    add_test(NAME integration.download
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/integration/Download.py ${PROJECT_SOURCE_DIR}/setup/download.sh)
    set_tests_properties(integration.download PROPERTIES LABELS "integration;action")
endif()

# The stable interfaces of docs/usage.md are those of the program and of the actions.
if(Python3_Interpreter_FOUND)
    add_test(NAME integration.interfaces
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/integration/Interfaces.py ${PROJECT_SOURCE_DIR} $<TARGET_FILE:cppmcache>)
    set_tests_properties(integration.interfaces PROPERTIES LABELS "integration;cli")
endif()

# A release candidate: its version in CMakeLists.txt, and what the setup action installs while it is out.
if(Python3_Interpreter_FOUND AND NOT CMAKE_HOST_WIN32)
    add_test(NAME integration.release-candidate
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/integration/ReleaseCandidate.py ${PROJECT_SOURCE_DIR})
    set_tests_properties(integration.release-candidate PROPERTIES LABELS "integration;action")
endif()

# How the setup action decides to check the provenance of what it downloads, with a fake gh.
if(NOT CMAKE_HOST_WIN32)
    add_test(NAME integration.provenance
        COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/integration/Provenance.sh ${PROJECT_SOURCE_DIR}/setup/verify-provenance.sh
            ${CMAKE_CURRENT_BINARY_DIR}/integration-provenance)
    set_tests_properties(integration.provenance PROPERTIES LABELS "integration;action")
endif()

# What a job adds to the cache that the setup action restored. The script also runs on Windows, in the
# job of the setup action.
if(NOT CMAKE_HOST_WIN32)
    add_test(NAME integration.additions
        COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/integration/Additions.sh ${PROJECT_SOURCE_DIR}/setup/additions.sh
            $<TARGET_FILE:cppmcache> ${CMAKE_CXX_COMPILER} ${CMAKE_CURRENT_BINARY_DIR}/integration-additions)
    set_tests_properties(integration.additions PROPERTIES LABELS "integration;action")
endif()

# The remote cache: several local cache directories share one server. CacheServer.py starts a
# server of Bazel's HTTP caching protocol for the duration of the test, unless
# CPPMCACHE_TEST_REMOTE already names one (CI does that with a real bazel-remote).
find_package(Python3 COMPONENTS Interpreter)
if(CPPMCACHE_REMOTE AND Python3_Interpreter_FOUND)
    string(TOLOWER "${CMAKE_CXX_COMPILER_ID}" remote_family)
    if(remote_family STREQUAL "gnu")
        set(remote_family gcc)
    endif()
    # https-token and https-basic: TLS with the test root of integration/tls, and a server that
    # requires credentials. They need a cppmcache built with TLS.
    # close: a server that closes the connection after every response, which interrupts every
    # pipelined batch.
    # grpc: the gRPC server of GrpcServer.py. grpc-fallback and grpc-fallback-invalid: a server that
    # refuses every batch of blobs, with RESOURCE_EXHAUSTED and with INVALID_ARGUMENT, which the
    # client answers by moving the blobs to ByteStream. grpcs-basic: gRPC over TLS with credentials.
    set(remote_variants plain chunked close grpc grpc-fallback grpc-fallback-invalid)
    if(NOT cppmcache_tls_engine STREQUAL "OFF")
        list(APPEND remote_variants https-token https-basic grpcs-basic)
    endif()
    foreach(encoding IN LISTS remote_variants)
        set(server_options "")
        if(encoding STREQUAL "chunked")
            set(server_options --chunked)
        elseif(encoding STREQUAL "close")
            set(server_options --close)
        elseif(encoding STREQUAL "https-token")
            set(server_options --tls --token test-token-a1b2c3)
        elseif(encoding STREQUAL "https-basic")
            set(server_options --tls --basic tester:test-password-d4e5f6)
        elseif(encoding STREQUAL "grpc")
            set(server_options --grpc --expect-call ContentAddressableStorage.BatchUpdateBlobs --expect-call ContentAddressableStorage.BatchReadBlobs
                --expect-call ByteStream.Read --expect-call ByteStream.Write)
        elseif(encoding STREQUAL "grpc-fallback")
            set(server_options --grpc --batch-limit 0 --batch-refusal 8 --expect-call ContentAddressableStorage.BatchUpdateBlobs
                --expect-call ByteStream.Write>=10 --expect-call ByteStream.Read>=5)
        elseif(encoding STREQUAL "grpc-fallback-invalid")
            set(server_options --grpc --batch-limit 0 --batch-refusal 3 --expect-call ContentAddressableStorage.BatchReadBlobs
                --expect-call ByteStream.Write>=10 --expect-call ByteStream.Read>=5)
        elseif(encoding STREQUAL "grpcs-basic")
            set(server_options --grpc --tls --basic tester:test-password-d4e5f6)
        endif()
        add_test(NAME integration.remote.${encoding}
            COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/integration/CacheServer.py ${server_options} --
                ${CMAKE_COMMAND}
                -DCPPMCACHE=$<TARGET_FILE:cppmcache>
                -DCOMPILER=${CMAKE_CXX_COMPILER}
                -DFAMILY=${remote_family}
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/integration-remote-${encoding}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/integration/Remote.cmake)
        set_tests_properties(integration.remote.${encoding} PROPERTIES LABELS "integration;remote" SKIP_RETURN_CODE 77)
    endforeach()
else()
    message(STATUS "Remote cache integration tests skipped: they need CPPMCACHE_REMOTE=ON and a Python 3 interpreter")
endif()
