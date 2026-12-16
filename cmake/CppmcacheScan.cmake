# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Ambroise Leclerc

#[=======================================================================[.rst:
CppmcacheScan
-------------

Runs the scans for module dependencies of a CMake build through cppmcache, with GCC and Clang. CMake
starts them without the compiler launcher, so this prefixes the command of its scan rule, with MSVC
too. Include it
after ``project()``, or without a change to the project::

  cmake -DCMAKE_PROJECT_INCLUDE=/path/to/CppmcacheScan.cmake ...

``CPPMCACHE_EXECUTABLE`` names the cppmcache to use; by default, the one found on the PATH.
#]=======================================================================]

if(CMAKE_CXX_SCANDEP_SOURCE AND NOT CMAKE_CXX_SCANDEP_SOURCE MATCHES "cppmcache"
        AND (CMAKE_CXX_COMPILER_ID MATCHES "^(GNU|MSVC)$"
             OR (CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND NOT CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")))
    find_program(CPPMCACHE_EXECUTABLE cppmcache REQUIRED)
    set(CMAKE_CXX_SCANDEP_SOURCE "\"${CPPMCACHE_EXECUTABLE}\" ${CMAKE_CXX_SCANDEP_SOURCE}")
endif()
