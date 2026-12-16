# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Ambroise Leclerc

# Integration test of the settings: a value that cannot be read is said, not ignored in silence; the
# switches read 0, false, no and off as false; --show-config says what is in effect; an unknown
# option is refused; and --help, --show-config and the README name the same variables.
#
#   cmake -DCPPMCACHE=<exe> -DCOMPILER=<compiler> -DFAMILY=gcc|clang|msvc -DWORK_DIR=<directory>
#         -DREADME=<README.md> -P Settings.cmake

foreach(required CPPMCACHE COMPILER FAMILY WORK_DIR README)
    if(NOT DEFINED ${required})
        message(FATAL_ERROR "${required} must be defined")
    endif()
endforeach()

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")
file(WRITE "${WORK_DIR}/good.cpp" "int main() { return 0; }\n")

set(BASE_ENVIRONMENT "CPPMCACHE_DIR=${WORK_DIR}/cache" --unset=CPPMCACHE_DISABLE --unset=CPPMCACHE_RECACHE --unset=CPPMCACHE_VERIFY
    --unset=CPPMCACHE_LOG --unset=CPPMCACHE_REMOTE --unset=CPPMCACHE_BASEDIR --unset=CPPMCACHE_COMPILERCHECK
    --unset=CPPMCACHE_MAXSIZE --unset=CPPMCACHE_REMOTE_TIMEOUT_MS --unset=CPPMCACHE_REMOTE_COMPRESSION --unset=CPPMCACHE_REMOTE_READ_ONLY
    --unset=CPPMCACHE_REMOTE_TOKEN --unset=CPPMCACHE_REMOTE_USER --unset=CPPMCACHE_REMOTE_PASSWORD --unset=CPPMCACHE_REMOTE_CA_CERT)

# Runs cppmcache with the given settings and arguments. Sets `status`, `output` and `errors`.
function(cppmcache)
    cmake_parse_arguments(PARSE_ARGV 0 arg "" "" "ENV;ARGS")
    execute_process(COMMAND ${CMAKE_COMMAND} -E env ${BASE_ENVIRONMENT} ${arg_ENV} "${CPPMCACHE}" ${arg_ARGS}
        WORKING_DIRECTORY "${WORK_DIR}" RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors)
    set(status "${status}" PARENT_SCOPE)
    set(output "${output}" PARENT_SCOPE)
    set(errors "${errors}" PARENT_SCOPE)
endfunction()

function(counter name result)
    cppmcache(ARGS --print-stats)
    if(NOT output MATCHES "(^|\n)${name}\t([0-9]+)")
        message(FATAL_ERROR "unreadable statistics: ${output}")
    endif()
    set(${result} "${CMAKE_MATCH_2}" PARENT_SCOPE)
endfunction()

if(FAMILY STREQUAL "msvc")
    set(compile_arguments /nologo /c good.cpp /Fogood.obj)
else()
    set(compile_arguments -c good.cpp -o good.o)
endif()

# One compilation through the cache with the given settings.
function(compile)
    cppmcache(ENV ${ARGN} ARGS "${COMPILER}" ${compile_arguments})
    if(NOT status EQUAL 0)
        message(FATAL_ERROR "compilation failed:\n${output}${errors}")
    endif()
endfunction()

# Each invalid setting: `cppmcache -s` says so on the standard error, the log of a compilation has a
# line, and --show-config says it beside the setting.
foreach(row
        "CPPMCACHE_MAXSIZE=5Go"
        "CPPMCACHE_BASEDIR=relative"
        "CPPMCACHE_COMPILERCHECK=contents"
        "CPPMCACHE_REMOTE_TIMEOUT_MS=abc"
        "CPPMCACHE_REMOTE_COMPRESSION=gzip")
    string(REGEX MATCH "^[A-Z_]+" name "${row}")
    string(REGEX REPLACE "^[A-Z_]+=" "" value "${row}")
    message(STATUS "1. ${row} is reported")
    cppmcache(ENV "${row}" ARGS -s)
    if(NOT status EQUAL 0 OR NOT errors MATCHES "warning: ${name}: '?${value}'?")
        message(FATAL_ERROR "-s says nothing of ${row} (status ${status}):\n${errors}")
    endif()
    cppmcache(ENV "${row}" ARGS -c)
    if(NOT errors MATCHES "warning: ${name}")
        message(FATAL_ERROR "-c says nothing of ${row}:\n${errors}")
    endif()
    cppmcache(ENV "${row}" ARGS --show-config)
    if(NOT output MATCHES "${name} [^\n]*environment\n *! [^\n]*${value}")
        message(FATAL_ERROR "--show-config does not flag ${row}:\n${output}")
    endif()
    file(REMOVE "${WORK_DIR}/settings.log")
    compile("${row}" "CPPMCACHE_LOG=${WORK_DIR}/settings.log")
    file(READ "${WORK_DIR}/settings.log" log)
    if(NOT log MATCHES "config warning\t[^\n]*\t${name}: ")
        message(FATAL_ERROR "the log does not say ${row}:\n${log}")
    endif()
endforeach()

message(STATUS "2. a valid setting gives no warning")
cppmcache(ENV CPPMCACHE_MAXSIZE=2G CPPMCACHE_REMOTE_TIMEOUT_MS=500 CPPMCACHE_REMOTE_COMPRESSION=zstd ARGS -s)
if(errors MATCHES "warning")
    message(FATAL_ERROR "a valid setting is reported:\n${errors}")
endif()

message(STATUS "3. CPPMCACHE_DISABLE=0, false, no and off do not disable the cache; a value that is on does")
cppmcache(ARGS -C)
foreach(off 0 false No OFF)
    cppmcache(ARGS -z)
    compile("CPPMCACHE_DISABLE=${off}")
    counter(miss misses)
    counter(hit hits)
    math(EXPR counted "${misses} + ${hits}")
    if(NOT counted EQUAL 1)
        message(FATAL_ERROR "CPPMCACHE_DISABLE=${off} disables the cache")
    endif()
endforeach()
cppmcache(ARGS -z)
compile(CPPMCACHE_DISABLE=1)
counter(miss misses)
counter(hit hits)
if(NOT misses EQUAL 0 OR NOT hits EQUAL 0)
    message(FATAL_ERROR "CPPMCACHE_DISABLE=1 does not disable the cache")
endif()

message(STATUS "4. CPPMCACHE_RECACHE=0 serves the entry, 1 compiles again")
cppmcache(ARGS -C)
cppmcache(ARGS -z)
compile(CPPMCACHE_RECACHE=0)
compile(CPPMCACHE_RECACHE=0)
counter(hit hits)
counter(miss misses)
if(NOT hits EQUAL 1 OR NOT misses EQUAL 1)
    message(FATAL_ERROR "CPPMCACHE_RECACHE=0: ${hits} hit(s) and ${misses} miss(es), 1 and 1 expected")
endif()
compile(CPPMCACHE_RECACHE=1)
counter(miss misses)
if(NOT misses EQUAL 2)
    message(FATAL_ERROR "CPPMCACHE_RECACHE=1 did not compile again (${misses} miss(es))")
endif()

message(STATUS "5. --show-config gives the value in effect and its source, and masks the credentials")
cppmcache(ENV CPPMCACHE_MAXSIZE=2G CPPMCACHE_REMOTE=https://user:hunter2@cache.example.com/x CPPMCACHE_REMOTE_TOKEN=s3cr3t-token
    CPPMCACHE_REMOTE_PASSWORD=p4ssw0rd ARGS --show-config)
if(NOT status EQUAL 0)
    message(FATAL_ERROR "--show-config failed: ${errors}")
endif()
foreach(secret hunter2 s3cr3t-token p4ssw0rd)
    if(output MATCHES "${secret}")
        message(FATAL_ERROR "--show-config shows a credential:\n${output}")
    endif()
endforeach()
if(NOT output MATCHES "CPPMCACHE_MAXSIZE +2147483648 bytes +environment" OR NOT output MATCHES "CPPMCACHE_RECACHE +off +default"
        OR NOT output MATCHES "CPPMCACHE_REMOTE_TOKEN +\\*+ +environment")
    message(FATAL_ERROR "--show-config:\n${output}")
endif()

message(STATUS "5b. a remote URL that is rejected is said, without repeating its credentials, and the source of the directory is named")
cppmcache(ENV "CPPMCACHE_REMOTE=cache.example.com/?token=s3cr3t-query" ARGS --show-config)
if(output MATCHES "s3cr3t-query" OR NOT output MATCHES "CPPMCACHE_REMOTE [^\n]*environment\n *! ")
    message(FATAL_ERROR "--show-config and a rejected URL:\n${output}")
endif()
cppmcache(ENV "CPPMCACHE_REMOTE=https://user:secret/part@host" ARGS --show-config)
if(output MATCHES "secret" OR NOT output MATCHES "rejected, not shown")
    message(FATAL_ERROR "--show-config repeats a rejected URL:\n${output}")
endif()
cppmcache(ENV --unset=CPPMCACHE_DIR "XDG_CACHE_HOME=${WORK_DIR}/xdg" ARGS --show-config)
if(NOT output MATCHES "CPPMCACHE_DIR [^\n]*default, from XDG_CACHE_HOME")
    message(FATAL_ERROR "--show-config does not say where the directory comes from:\n${output}")
endif()

message(STATUS "6. an unknown option is refused, not launched")
cppmcache(ARGS --foo)
if(status EQUAL 0 OR NOT errors MATCHES "unknown option --foo" OR errors MATCHES "launch")
    message(FATAL_ERROR "cppmcache --foo (status ${status}): ${errors}")
endif()

message(STATUS "7. --help, --show-config and the README name the same variables")
function(variables_of text result)
    string(REGEX MATCHALL "CPPMCACHE_[A-Z_]+[A-Z]" found "${text}")
    list(REMOVE_DUPLICATES found)
    list(SORT found)
    set(${result} "${found}" PARENT_SCOPE)
endfunction()
cppmcache(ARGS --help)
variables_of("${output}" from_help)
cppmcache(ARGS --show-config)
variables_of("${output}" from_config)
file(READ "${README}" readme)
string(FIND "${readme}" "<summary>All the variables</summary>" begin)
string(SUBSTRING "${readme}" ${begin} -1 table)
string(FIND "${table}" "</details>" end)
string(SUBSTRING "${table}" 0 ${end} table)
variables_of("${table}" from_readme)
if(NOT from_help STREQUAL from_config)
    message(FATAL_ERROR "--help names:\n${from_help}\n--show-config names:\n${from_config}")
endif()
if(NOT from_help STREQUAL from_readme)
    message(FATAL_ERROR "--help names:\n${from_help}\nthe README names:\n${from_readme}")
endif()

message(STATUS "8. -z resets the counters, and -s and --print-stats say since when they count")
cppmcache(ARGS -C)
compile(CPPMCACHE_RECACHE=0)
cppmcache(ARGS -z)
counter(miss misses)
counter(stats_zeroed zeroed)
if(NOT misses EQUAL 0 OR zeroed EQUAL 0)
    message(FATAL_ERROR "after -z: ${misses} miss(es), zeroed at ${zeroed}")
endif()
cppmcache(ARGS -s)
if(NOT output MATCHES "Counted since: [0-9][0-9][0-9][0-9]-[0-9][0-9]-[0-9][0-9] [0-9][0-9]:[0-9][0-9]:[0-9][0-9] UTC\n")
    message(FATAL_ERROR "-s does not say since when it counts:\n${output}")
endif()

message(STATUS "settings integration test (${FAMILY}) passed")
