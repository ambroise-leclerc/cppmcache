# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Ambroise Leclerc

# Integration test of a cache directory that cannot be used: whatever its state, a compilation ends
# with the compiler's own exit code and its object, and the message, if any, names the cache
# directory and the error, not the compiler.
#
#   cmake -DCPPMCACHE=<exe> -DCOMPILER=<compiler> -DFAMILY=gcc|clang|msvc -DWORK_DIR=<directory>
#         -P Unusable.cmake

foreach(required CPPMCACHE COMPILER FAMILY WORK_DIR)
    if(NOT DEFINED ${required})
        message(FATAL_ERROR "${required} must be defined")
    endif()
endforeach()

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")
file(WRITE "${WORK_DIR}/good.cpp" "int main() { return 0; }\n")
file(WRITE "${WORK_DIR}/other.cpp" "int other() { return 1; }\n")
file(WRITE "${WORK_DIR}/bad.cpp" "int x = ;\n")

# Whether permissions keep this user out: not so for root, nor on Windows.
set(permissions_apply FALSE)
if(NOT CMAKE_HOST_WIN32)
    execute_process(COMMAND id -u OUTPUT_VARIABLE user OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    if(NOT user STREQUAL "0")
        set(permissions_apply TRUE)
    endif()
endif()

# Compiles `source` to `object` through cppmcache with the given environment settings. Sets
# `status`, `messages` (both streams) and requires the object to exist when `expect` is `success`.
function(run source object expect)
    cmake_parse_arguments(PARSE_ARGV 3 arg "" "" "ENV")
    file(REMOVE "${WORK_DIR}/${object}")
    if(FAMILY STREQUAL "msvc")
        set(arguments /nologo /c "${source}" "/Fo${object}")
    else()
        set(arguments -c "${source}" -o "${object}")
    endif()
    execute_process(
        COMMAND ${CMAKE_COMMAND} -E env --unset=CPPMCACHE_DISABLE --unset=CPPMCACHE_RECACHE --unset=CPPMCACHE_LOG
            --unset=CPPMCACHE_REMOTE ${arg_ENV} "${CPPMCACHE}" "${COMPILER}" ${arguments}
        WORKING_DIRECTORY "${WORK_DIR}" RESULT_VARIABLE status OUTPUT_VARIABLE messages ERROR_VARIABLE messages)
    if(expect STREQUAL "success")
        if(NOT status EQUAL 0)
            message(FATAL_ERROR "${source}: exit code ${status}, 0 expected:\n${messages}")
        endif()
        if(NOT EXISTS "${WORK_DIR}/${object}")
            message(FATAL_ERROR "${source}: no object was produced")
        endif()
    else()
        if(status EQUAL 0)
            message(FATAL_ERROR "${source}: the compilation of an invalid source succeeded")
        endif()
        if(NOT messages MATCHES "bad\\.cpp")
            message(FATAL_ERROR "the compiler's diagnostics were lost:\n${messages}")
        endif()
    endif()
    if(messages MATCHES "cannot launch")
        message(FATAL_ERROR "the cache directory is taken for a launch failure of the compiler:\n${messages}")
    endif()
    set(status "${status}" PARENT_SCOPE)
    set(messages "${messages}" PARENT_SCOPE)
endfunction()

# The message names the directory and says what is wrong with it.
function(expect_named directory)
    string(FIND "${messages}" "${directory}" position)
    if(position EQUAL -1)
        message(FATAL_ERROR "the message does not name the cache directory ${directory}:\n${messages}")
    endif()
    if(NOT messages MATCHES "cache directory")
        message(FATAL_ERROR "the message does not speak of the cache directory:\n${messages}")
    endif()
endfunction()

message(STATUS "1. the cache directory is a file")
file(WRITE "${WORK_DIR}/afile" "not a directory\n")
run(good.cpp a.o success ENV "CPPMCACHE_DIR=${WORK_DIR}/afile")
expect_named("${WORK_DIR}/afile")
run(bad.cpp a.o failure ENV "CPPMCACHE_DIR=${WORK_DIR}/afile")

message(STATUS "2. the cache directory lies under a file")
run(good.cpp a.o success ENV "CPPMCACHE_DIR=${WORK_DIR}/afile/cache")
expect_named("${WORK_DIR}/afile/cache")

message(STATUS "3. the default directory is under a home directory that does not exist")
if(CMAKE_HOST_WIN32)
    set(home_settings "LOCALAPPDATA=${WORK_DIR}/afile/local")
else()
    set(home_settings --unset=XDG_CACHE_HOME "HOME=${WORK_DIR}/afile/home")
endif()
run(good.cpp a.o success ENV --unset=CPPMCACHE_DIR ${home_settings})
run(bad.cpp a.o failure ENV --unset=CPPMCACHE_DIR ${home_settings})

if(permissions_apply)
    message(STATUS "4. the parent of the cache directory is read-only")
    file(MAKE_DIRECTORY "${WORK_DIR}/readonly")
    file(CHMOD "${WORK_DIR}/readonly" PERMISSIONS OWNER_READ OWNER_EXECUTE)
    run(good.cpp a.o success ENV "CPPMCACHE_DIR=${WORK_DIR}/readonly/cache")
    expect_named("${WORK_DIR}/readonly/cache")
    file(CHMOD "${WORK_DIR}/readonly" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE)

    message(STATUS "5. a populated cache is made read-only: its hits are served, its misses compile")
    set(populated "CPPMCACHE_DIR=${WORK_DIR}/populated")
    run(good.cpp a.o success ENV ${populated} "CPPMCACHE_LOG=${WORK_DIR}/populated.log")
    file(CHMOD_RECURSE "${WORK_DIR}/populated" PERMISSIONS OWNER_READ OWNER_EXECUTE)
    run(good.cpp a.o success ENV ${populated} "CPPMCACHE_LOG=${WORK_DIR}/readonly.log")
    file(READ "${WORK_DIR}/readonly.log" log)
    if(NOT log MATCHES "\thit\t")
        message(FATAL_ERROR "a hit was expected from the read-only cache:\n${log}")
    endif()
    run(other.cpp b.o success ENV ${populated} "CPPMCACHE_LOG=${WORK_DIR}/readonly.log")
    run(bad.cpp b.o failure ENV ${populated})
    file(CHMOD_RECURSE "${WORK_DIR}/populated" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE)

    message(STATUS "5b. the same, archived without its tmp directory: its hits are served as well")
    file(REMOVE_RECURSE "${WORK_DIR}/populated/tmp")
    file(CHMOD_RECURSE "${WORK_DIR}/populated" PERMISSIONS OWNER_READ OWNER_EXECUTE)
    file(REMOVE "${WORK_DIR}/readonly.log")
    run(good.cpp a.o success ENV ${populated} "CPPMCACHE_LOG=${WORK_DIR}/readonly.log")
    file(READ "${WORK_DIR}/readonly.log" log)
    if(NOT log MATCHES "\thit\t")
        message(FATAL_ERROR "a hit was expected from the read-only cache without a tmp directory:\n${log}")
    endif()
    file(CHMOD_RECURSE "${WORK_DIR}/populated" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE)
else()
    message(STATUS "4-5. skipped: file permissions do not keep this user out")
endif()

# A disk without room: a file system of 256 KiB that a file fills, in a mount namespace of its
# own. It needs the privileges of `unshare --map-root-user`, which not every machine grants.
message(STATUS "6. the disk of the cache directory is full")
find_program(UNSHARE unshare)
set(full_done FALSE)
if(UNSHARE AND CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux")
    file(MAKE_DIRECTORY "${WORK_DIR}/small")
    execute_process(COMMAND "${UNSHARE}" --map-root-user --mount sh -c "mount -t tmpfs -o size=256k tmpfs '${WORK_DIR}/small'"
        RESULT_VARIABLE mounted OUTPUT_QUIET ERROR_QUIET)
    if(mounted EQUAL 0)
        set(script "
            mount -t tmpfs -o size=256k tmpfs '${WORK_DIR}/small' || exit 77
            dd if=/dev/zero of='${WORK_DIR}/small/fill' bs=1k count=252 2>/dev/null
            cd '${WORK_DIR}'
            rm -f a.o
            CPPMCACHE_DIR='${WORK_DIR}/small/cache' '${CPPMCACHE}' '${COMPILER}' -c good.cpp -o a.o 2>messages.txt
            code=$?
            [ \"$code\" = 0 ] && [ -f a.o ] || { echo \"exit code $code\"; cat messages.txt; exit 1; }
            rm -f a.o
            CPPMCACHE_DIR='${WORK_DIR}/small/cache' '${CPPMCACHE}' '${COMPILER}' -c bad.cpp -o a.o 2>messages.txt
            [ \"$?\" != 0 ] && grep -q 'bad.cpp' messages.txt || { echo 'diagnostics lost'; cat messages.txt; exit 1; }
            grep -q 'cache directory' messages.txt || { echo 'no message about the cache directory'; cat messages.txt; exit 1; }
        ")
        execute_process(COMMAND "${UNSHARE}" --map-root-user --mount sh -c "${script}"
            RESULT_VARIABLE full_status OUTPUT_VARIABLE full_output ERROR_VARIABLE full_output)
        if(full_status EQUAL 77)
            message(STATUS "   skipped: a file system cannot be mounted")
        elseif(NOT full_status EQUAL 0)
            message(FATAL_ERROR "full disk: ${full_output}")
        else()
            set(full_done TRUE)
        endif()
    else()
        message(STATUS "   skipped: no mount namespace for an unprivileged user")
    endif()
else()
    message(STATUS "   skipped: Linux with unshare only")
endif()

message(STATUS "unusable cache directory integration test (${FAMILY}) passed")
