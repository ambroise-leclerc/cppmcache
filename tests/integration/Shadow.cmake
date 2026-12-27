# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Ambroise Leclerc

# Integration test of header shadowing: a file created earlier in the include search order, or
# beside the source, changes what the compiler reads although no file it read before has changed.
# The cache must then recompile.
#
#   cmake -DCPPMCACHE=<exe> -DCOMPILER=<compiler> -DFAMILY=gcc|clang|msvc -DWORK_DIR=<directory>
#         -P Shadow.cmake

foreach(required CPPMCACHE COMPILER FAMILY WORK_DIR)
    if(NOT DEFINED ${required})
        message(FATAL_ERROR "${required} must be defined")
    endif()
endforeach()
set(VARIANT plain)
include("${CMAKE_CURRENT_LIST_DIR}/Helpers.cmake")

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}/out" "${WORK_DIR}/first" "${WORK_DIR}/second/shadow" "${WORK_DIR}/src")
set(ENVIRONMENT ${CMAKE_COMMAND} -E env "CPPMCACHE_DIR=${WORK_DIR}/cache" --unset=CPPMCACHE_DISABLE
    --unset=CPPMCACHE_RECACHE --unset=CPPMCACHE_LOG --unset=CPPMCACHE_REMOTE --unset=CPPMCACHE_BASEDIR)

# Both headers are found in the second directory of the search path: one by an angle include with a
# subdirectory, as an SDK header is, the other by a quoted include that is not beside its includer.
file(WRITE "${WORK_DIR}/second/shadow/config.h" "#define CONFIG_VALUE 1\n")
file(WRITE "${WORK_DIR}/second/local.h" "#define LOCAL_VALUE 10\n")
file(WRITE "${WORK_DIR}/src/main.cpp"
    "#include <cstdio>\n#include <shadow/config.h>\n#include \"local.h\"\nint main() { std::printf(\"%d\\n\", CONFIG_VALUE + LOCAL_VALUE); }\n")

if(FAMILY STREQUAL "msvc")
    set(compile /nologo /std:c++latest /EHsc /Ifirst /Isecond /Foout/main.obj /c src/main.cpp)
    set(link /nologo /Feout/probe.exe out/main.obj)
else()
    set(compile -std=c++23 -Ifirst -Isecond -MD -MF out/main.o.d -o out/main.o -c src/main.cpp)
    set(link -o out/probe out/main.o)
endif()

# Compiles through the cache, requires the given outcome, then links, runs and compares the output.
function(build expected output)
    read_counter(hit hits_before)
    read_counter(miss misses_before)
    execute_process(COMMAND ${ENVIRONMENT} "${CPPMCACHE}" "${COMPILER}" ${compile}
        WORKING_DIRECTORY "${WORK_DIR}" RESULT_VARIABLE status OUTPUT_VARIABLE log ERROR_VARIABLE log)
    if(NOT status EQUAL 0)
        message(FATAL_ERROR "compilation failed:\n${log}")
    endif()
    read_counter(hit hits_after)
    read_counter(miss misses_after)
    math(EXPR hits "${hits_after} - ${hits_before}")
    math(EXPR misses "${misses_after} - ${misses_before}")
    if(expected STREQUAL "hit" AND (NOT hits EQUAL 1 OR NOT misses EQUAL 0))
        message(FATAL_ERROR "hit expected, got ${hits} hit(s) and ${misses} miss(es)")
    elseif(expected STREQUAL "miss" AND (NOT hits EQUAL 0 OR NOT misses EQUAL 1))
        message(FATAL_ERROR "miss expected, got ${hits} hit(s) and ${misses} miss(es): a stale object was served")
    elseif(expected STREQUAL "uncached" AND (NOT hits EQUAL 0 OR NOT misses EQUAL 0))
        message(FATAL_ERROR "neither a hit nor a stored miss expected, got ${hits} hit(s) and ${misses} miss(es)")
    endif()
    execute_process(COMMAND "${COMPILER}" ${link}
        WORKING_DIRECTORY "${WORK_DIR}" RESULT_VARIABLE status OUTPUT_VARIABLE log ERROR_VARIABLE log)
    if(NOT status EQUAL 0)
        message(FATAL_ERROR "linking failed:\n${log}")
    endif()
    execute_process(COMMAND "${WORK_DIR}/out/probe${EXE}" OUTPUT_VARIABLE printed OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(NOT printed STREQUAL output)
        message(FATAL_ERROR "the program prints '${printed}', expected '${output}': it was built with the wrong header")
    endif()
endfunction()

message(STATUS "1. empty cache, then an unchanged rebuild")
build(miss 11)
build(hit 11)

message(STATUS "2. a header of the same name appears earlier in the search order: no recorded file changed, the object must not be reused")
file(MAKE_DIRECTORY "${WORK_DIR}/first/shadow")
file(WRITE "${WORK_DIR}/first/shadow/config.h" "#define CONFIG_VALUE 2\n")
build(miss 12)
build(hit 12)

message(STATUS "3. it disappears again: the first result is valid once more")
file(REMOVE_RECURSE "${WORK_DIR}/first/shadow")
build(hit 11)

message(STATUS "4. a header appears beside the source, where a quoted include looks first")
file(WRITE "${WORK_DIR}/src/local.h" "#define LOCAL_VALUE 20\n")
build(miss 21)
build(hit 21)

message(STATUS "5. both shadows at once, then none")
file(MAKE_DIRECTORY "${WORK_DIR}/first/shadow")
file(WRITE "${WORK_DIR}/first/shadow/config.h" "#define CONFIG_VALUE 2\n")
build(miss 22)
file(REMOVE "${WORK_DIR}/src/local.h")
file(REMOVE_RECURSE "${WORK_DIR}/first/shadow")
build(hit 11)

message(STATUS "6. an unrelated file in an earlier directory changes nothing")
file(WRITE "${WORK_DIR}/first/unrelated.h" "#define UNRELATED 1\n")
build(hit 11)

if(NOT FAMILY STREQUAL "msvc")
    message(STATUS "7. an absent include directory is created after the search path was memoised")
    set(compile -std=c++23 -Ilater -Isecond -MD -MF out/main.o.d -o out/main.o -c src/main.cpp)
    build(miss 11)
    build(hit 11)
    file(MAKE_DIRECTORY "${WORK_DIR}/later/shadow")
    file(WRITE "${WORK_DIR}/later/shadow/config.h" "#define CONFIG_VALUE 3\n")
    build(miss 13)
    build(hit 13)
    file(REMOVE_RECURSE "${WORK_DIR}/later")
    build(hit 11)

    message(STATUS "8. a header found through CPATH includes a header beside itself")
    file(MAKE_DIRECTORY "${WORK_DIR}/environment/sub")
    file(WRITE "${WORK_DIR}/environment/sub/a.h" "#include \"local.h\"\n")
    file(WRITE "${WORK_DIR}/src/environment.cpp"
        "#include <cstdio>\n#include <sub/a.h>\nint main() { std::printf(\"%d\\n\", LOCAL_VALUE); }\n")
    set(compile -std=c++23 -MD -MF out/main.o.d -o out/main.o -c src/environment.cpp)
    if(WIN32)
        set(path_separator "\\;")
    else()
        set(path_separator ":")
    endif()
    list(APPEND ENVIRONMENT "CPATH=${WORK_DIR}/environment${path_separator}${WORK_DIR}/second")
    build(miss 10)
    build(hit 10)
    file(WRITE "${WORK_DIR}/environment/sub/local.h" "#define LOCAL_VALUE 30\n")
    build(miss 30)
    build(hit 30)
    file(REMOVE "${WORK_DIR}/environment/sub/local.h")
    build(hit 10)
endif()

message(STATUS "24. hits that look at the dependencies together see what the others do")
# Once a hit found the files settled, the next ones read one memo for all of them.
function(count_memos result)
    file(GLOB_RECURSE files "${WORK_DIR}/cache/inputs/*")
    list(LENGTH files count)
    set(${result} ${count} PARENT_SCOPE)
endfunction()
file(MAKE_DIRECTORY "${WORK_DIR}/one" "${WORK_DIR}/two/deep/er")
file(WRITE "${WORK_DIR}/two/deep/er/together.h" "#define VALUE 1\n")
file(WRITE "${WORK_DIR}/src/together.cpp"
    "#include <cstdio>\n#include <deep/er/together.h>\nint main() { std::printf(\"%d\\n\", VALUE); }\n")
if(FAMILY STREQUAL "msvc")
    set(compile /nologo /std:c++latest /EHsc /Ione /Itwo /Foout/main.obj /c src/together.cpp)
else()
    set(compile -std=c++23 -Ione -Itwo -MD -MF out/main.o.d -o out/main.o -c src/together.cpp)
endif()
# Longer than the delay after which the digest of a file is memoised, on any file system.
execute_process(COMMAND ${CMAKE_COMMAND} -E sleep 2.5)
build(miss 1)
count_memos(before)
build(hit 1)
count_memos(after)
if(NOT after GREATER before)
    message(FATAL_ERROR "the hit left no memo of its dependencies (${before}, then ${after})")
endif()
build(hit 1)
# In a directory that was not there, then in one that is.
file(WRITE "${WORK_DIR}/one/deep/er/together.h" "#define VALUE 2\n")
build(miss 2)
file(REMOVE "${WORK_DIR}/one/deep/er/together.h")
build(hit 1)
build(hit 1)
file(WRITE "${WORK_DIR}/one/deep/er/together.h" "#define VALUE 2\n")
build(hit 2)
file(REMOVE_RECURSE "${WORK_DIR}/one/deep")
build(hit 1)
# The same size, another content.
file(WRITE "${WORK_DIR}/two/deep/er/together.h" "#define VALUE 3\n")
build(miss 3)
build(hit 3)
file(REMOVE "${WORK_DIR}/two/deep/er/together.h")
file(WRITE "${WORK_DIR}/one/deep/er/together.h" "#define VALUE 4\n")
build(miss 4)

message(STATUS "9. a directory at a candidate path is replaced by a header")
file(MAKE_DIRECTORY "${WORK_DIR}/first/directory.h")
file(WRITE "${WORK_DIR}/second/directory.h" "#define VALUE 1\n")
file(WRITE "${WORK_DIR}/src/directory.cpp"
    "#include <cstdio>\n#include <directory.h>\nint main() { std::printf(\"%d\\n\", VALUE); }\n")
if(FAMILY STREQUAL "msvc")
    set(compile /nologo /std:c++latest /EHsc /Ifirst /Isecond /Foout/main.obj /c src/directory.cpp)
else()
    set(compile -std=c++23 -Ifirst -Isecond -MD -MF out/main.o.d -o out/main.o -c src/directory.cpp)
endif()
build(miss 1)
build(hit 1)
file(REMOVE_RECURSE "${WORK_DIR}/first/directory.h")
file(WRITE "${WORK_DIR}/first/directory.h" "#define VALUE 2\n")
build(miss 2)
build(hit 2)

message(STATUS "10. a relative include resolves outside a search directory")
file(MAKE_DIRECTORY "${WORK_DIR}/src/sub" "${WORK_DIR}/src/shared" "${WORK_DIR}/inc" "${WORK_DIR}/shared")
file(WRITE "${WORK_DIR}/src/sub/a.h" "#include \"../shared/x.h\"\n")
file(WRITE "${WORK_DIR}/shared/x.h" "#define VALUE 1\n")
file(WRITE "${WORK_DIR}/src/relative.cpp"
    "#include <cstdio>\n#include \"sub/a.h\"\nint main() { std::printf(\"%d\\n\", VALUE); }\n")
if(FAMILY STREQUAL "msvc")
    set(compile /nologo /std:c++latest /EHsc /Iinc /Foout/main.obj /c src/relative.cpp)
else()
    set(compile -std=c++23 -Iinc -MD -MF out/main.o.d -o out/main.o -c src/relative.cpp)
endif()
build(miss 1)
build(hit 1)
file(WRITE "${WORK_DIR}/src/shared/x.h" "#define VALUE 2\n")
build(miss 2)
build(hit 2)

message(STATUS "11. a header tested with __has_include, absent, then created: no file read before has changed")
# The operator's name is split so that this script, were it ever scanned, would test nothing itself.
set(has_include "__has_include")
file(MAKE_DIRECTORY "${WORK_DIR}/probe")
file(WRITE "${WORK_DIR}/src/probe.cpp"
    "#include <cstdio>\n#if ${has_include}(\"optional.h\")\n#include \"optional.h\"\n#endif\n"
    "#ifndef VALUE\n#define VALUE 1\n#endif\nint main() { std::printf(\"%d\\n\", VALUE); }\n")
if(FAMILY STREQUAL "msvc")
    set(compile /nologo /std:c++latest /EHsc /Iprobe /Foout/main.obj /c src/probe.cpp)
else()
    set(compile -std=c++23 -Iprobe -MD -MF out/main.o.d -o out/main.o -c src/probe.cpp)
endif()
build(miss 1)
build(hit 1)
file(WRITE "${WORK_DIR}/probe/optional.h" "#define VALUE 2\n")
build(miss 2)
build(hit 2)
file(REMOVE "${WORK_DIR}/probe/optional.h")
build(hit 1)

message(STATUS "12. a header name supplied by a macro: where it would appear cannot be known, nothing is stored")
file(WRITE "${WORK_DIR}/src/computed.cpp"
    "#include <cstdio>\n#define NAME \"optional.h\"\n#if ${has_include}(NAME)\n#include NAME\n#endif\n"
    "#ifndef VALUE\n#define VALUE 1\n#endif\nint main() { std::printf(\"%d\\n\", VALUE); }\n")
if(FAMILY STREQUAL "msvc")
    set(compile /nologo /std:c++latest /EHsc /Iprobe /Foout/main.obj /c src/computed.cpp)
else()
    set(compile -std=c++23 -Iprobe -MD -MF out/main.o.d -o out/main.o -c src/computed.cpp)
endif()
build(uncached 1)
file(WRITE "${WORK_DIR}/probe/optional.h" "#define VALUE 2\n")
build(uncached 2)

message(STATUS "13. a header only tested, never included: it appears, then disappears, and each state has its own result")
# The test is written as GCC and Clang accept it, through a comment and a spliced line, which the
# scan must see as the preprocessor does. MSVC gets the plain form.
if(FAMILY STREQUAL "msvc")
    set(test "${has_include}(\"flag.h\")")
else()
    string(REPLACE "include" "\\\ninclude" spliced "${has_include}")
    set(test "${spliced} /* a comment */ (\"flag.h\")")
endif()
file(WRITE "${WORK_DIR}/src/flag.cpp"
    "#include <cstdio>\n#if ${test}\n#define VALUE 2\n#else\n#define VALUE 1\n#endif\n"
    "int main() { std::printf(\"%d\\n\", VALUE); }\n")
file(REMOVE "${WORK_DIR}/probe/optional.h")
if(FAMILY STREQUAL "msvc")
    set(compile /nologo /std:c++latest /EHsc /Iprobe /Foout/main.obj /c src/flag.cpp)
else()
    set(compile -std=c++23 -Iprobe -MD -MF out/main.o.d -o out/main.o -c src/flag.cpp)
endif()
build(miss 1)
build(hit 1)
file(WRITE "${WORK_DIR}/probe/flag.h" "")
build(miss 2)
build(hit 2)
file(REMOVE "${WORK_DIR}/probe/flag.h")
build(hit 1)
file(WRITE "${WORK_DIR}/probe/flag.h" "")
build(hit 2)

message(STATUS "14. the operator under another name: its calls are followed, unless a macro gives the name")
file(WRITE "${WORK_DIR}/src/alias.cpp"
    "#include <cstdio>\n#define HAS ${has_include}\n#if HAS(\"flag.h\")\n#define VALUE 2\n#else\n#define VALUE 1\n#endif\n"
    "int main() { std::printf(\"%d\\n\", VALUE); }\n")
file(REMOVE "${WORK_DIR}/probe/flag.h")
if(FAMILY STREQUAL "msvc")
    set(compile /nologo /std:c++latest /EHsc /Iprobe /Foout/main.obj /c src/alias.cpp)
else()
    set(compile -std=c++23 -Iprobe -MD -MF out/main.o.d -o out/main.o -c src/alias.cpp)
endif()
build(miss 1)
build(hit 1)
file(WRITE "${WORK_DIR}/probe/flag.h" "")
build(miss 2)
build(hit 2)
# Defined in one file and called in another, as GoogleTest does, with a fallback for old compilers.
file(WRITE "${WORK_DIR}/probe/alias.h" "#ifdef ${has_include}\n#define HAS ${has_include}\n#else\n#define HAS(...) 0\n#endif\n")
file(WRITE "${WORK_DIR}/src/alias.cpp"
    "#include <cstdio>\n#include <alias.h>\n#if HAS(<later.h>)\n#define VALUE 2\n#else\n#define VALUE 1\n#endif\nint main() { std::printf(\"%d\\n\", VALUE); }\n")
build(miss 1)
build(hit 1)
file(WRITE "${WORK_DIR}/probe/later.h" "")
build(miss 2)
file(WRITE "${WORK_DIR}/src/alias.cpp"
    "#include <cstdio>\n#include <alias.h>\n#define JOIN(a, b) a ## b\n#if JOIN(H, AS)(<later.h>)\n#define VALUE 2\n#else\n#define VALUE 1\n#endif\nint main() { std::printf(\"%d\\n\", VALUE); }\n")
build(uncached 2)
file(WRITE "${WORK_DIR}/src/alias.cpp"
    "#include <cstdio>\n#include <alias.h>\n#define NAME <later.h>\n#if HAS(NAME)\n#define VALUE 2\n#else\n#define VALUE 1\n#endif\nint main() { std::printf(\"%d\\n\", VALUE); }\n")
build(uncached 2)

message(STATUS "20. a textual header named like a BMI is scanned for its tests too")
file(WRITE "${WORK_DIR}/src/textual.pcm" "#if ${has_include}(\"flag.h\")\n#define VALUE 2\n#else\n#define VALUE 1\n#endif\n")
file(WRITE "${WORK_DIR}/src/textual.cpp"
    "#include <cstdio>\n#include \"textual.pcm\"\nint main() { std::printf(\"%d\\n\", VALUE); }\n")
file(REMOVE "${WORK_DIR}/probe/flag.h")
if(FAMILY STREQUAL "msvc")
    set(compile /nologo /std:c++latest /EHsc /Iprobe /Foout/main.obj /c src/textual.cpp)
else()
    set(compile -std=c++23 -Iprobe -MD -MF out/main.o.d -o out/main.o -c src/textual.cpp)
endif()
build(miss 1)
build(hit 1)
file(WRITE "${WORK_DIR}/probe/flag.h" "")
build(miss 2)
build(hit 2)
file(REMOVE "${WORK_DIR}/probe/flag.h")

if(NOT FAMILY STREQUAL "msvc")
    message(STATUS "15. the operator spelt by token pasting: what it tests cannot be followed, nothing is stored")
    string(SUBSTRING "${has_include}" 0 6 has_prefix)
    file(WRITE "${WORK_DIR}/src/paste.cpp"
        "#include <cstdio>\n#define JOIN(a, b) a ## b\n#if JOIN(${has_prefix}, include)(\"flag.h\")\n#define VALUE 2\n#else\n#define VALUE 1\n#endif\n"
        "int main() { std::printf(\"%d\\n\", VALUE); }\n")
    file(REMOVE "${WORK_DIR}/probe/flag.h")
    set(compile -std=c++23 -Iprobe -MD -MF out/main.o.d -o out/main.o -c src/paste.cpp)
    build(uncached 1)
    file(WRITE "${WORK_DIR}/probe/flag.h" "")
    build(uncached 2)

    message(STATUS "15b. the operator renamed on the command line: its calls are followed")
    file(WRITE "${WORK_DIR}/src/defined.cpp"
        "#include <cstdio>\n#if HAS(\"flag.h\")\n#define VALUE 2\n#else\n#define VALUE 1\n#endif\n"
        "int main() { std::printf(\"%d\\n\", VALUE); }\n")
    file(REMOVE "${WORK_DIR}/probe/flag.h")
    set(compile -std=c++23 -DHAS=${has_include} -Iprobe -MD -MF out/main.o.d -o out/main.o -c src/defined.cpp)
    build(miss 1)
    build(hit 1)
    file(WRITE "${WORK_DIR}/probe/flag.h" "")
    build(miss 2)

    message(STATUS "16. // inside an angle header name does not hide the test after it")
    file(WRITE "${WORK_DIR}/src/slashes.cpp"
        "#include <cstdio>\n#if ${has_include}(<a//b>) || ${has_include}(\"flag.h\")\n#define VALUE 2\n#else\n#define VALUE 1\n#endif\n"
        "int main() { std::printf(\"%d\\n\", VALUE); }\n")
    file(REMOVE "${WORK_DIR}/probe/flag.h")
    set(compile -std=c++23 -Iprobe -MD -MF out/main.o.d -o out/main.o -c src/slashes.cpp)
    build(miss 1)
    build(hit 1)
    file(WRITE "${WORK_DIR}/probe/flag.h" "")
    build(miss 2)
    build(hit 2)

    message(STATUS "17. a system header tests a name beside itself, a directory no -I names")
    # -iwithprefixbefore adds a search directory that no -I names, as a system directory is. On
    # macOS, --sysroot would not add it. printf is declared, so nothing else is needed from it.
    file(MAKE_DIRECTORY "${WORK_DIR}/sysroot/usr/include/vendor")
    file(WRITE "${WORK_DIR}/sysroot/usr/include/vendor/probe.h"
        "#if ${has_include}(\"flag.h\")\n#define VALUE 2\n#else\n#define VALUE 1\n#endif\n")
    file(WRITE "${WORK_DIR}/src/system.cpp"
        "extern \"C\" int printf(const char*, ...);\n#include <vendor/probe.h>\nint main() { printf(\"%d\\n\", VALUE); }\n")
    set(compile -std=c++23 -iprefix sysroot/ -iwithprefixbefore usr/include -MD -MF out/main.o.d -o out/main.o -c src/system.cpp)
    build(miss 1)
    build(hit 1)
    file(WRITE "${WORK_DIR}/sysroot/usr/include/vendor/flag.h" "")
    build(miss 2)
    build(hit 2)
    file(REMOVE "${WORK_DIR}/sysroot/usr/include/vendor/flag.h")
    build(hit 1)

    message(STATUS "19. a quoted test in a macro looks beside the header that expands it")
    file(MAKE_DIRECTORY "${WORK_DIR}/sysroot/usr/include/vendor/expand")
    file(WRITE "${WORK_DIR}/sysroot/usr/include/vendor/define.h" "#define HAS_FLAG ${has_include}(\"flag.h\")\n")
    file(WRITE "${WORK_DIR}/sysroot/usr/include/vendor/expand/use.h"
        "#include <vendor/define.h>\n#if HAS_FLAG\n#define VALUE 2\n#else\n#define VALUE 1\n#endif\n")
    file(WRITE "${WORK_DIR}/src/expand.cpp"
        "extern \"C\" int printf(const char*, ...);\n#include <vendor/expand/use.h>\nint main() { printf(\"%d\\n\", VALUE); }\n")
    set(compile -std=c++23 -iprefix sysroot/ -iwithprefixbefore usr/include -MD -MF out/main.o.d -o out/main.o -c src/expand.cpp)
    build(miss 1)
    build(hit 1)
    file(WRITE "${WORK_DIR}/sysroot/usr/include/vendor/expand/flag.h" "")
    build(miss 2)
    build(hit 2)
    file(REMOVE "${WORK_DIR}/sysroot/usr/include/vendor/expand/flag.h")
    build(hit 1)

    message(STATUS "21. a tested header that appears or disappears while the compiler runs: nothing is stored")
    # A wrapper, named so that it is recognised as the compiler, changes the tested header right
    # after the real compiler has evaluated the test.
    set(real_compiler "${COMPILER}")
    if(FAMILY STREQUAL "gcc")
        set(wrapper "${WORK_DIR}/racing-g++")
    else()
        set(wrapper "${WORK_DIR}/racing-clang++")
    endif()
    file(WRITE "${WORK_DIR}/src/race.cpp"
        "#include <cstdio>\n#if ${has_include}(\"flag.h\")\n#define VALUE 2\n#else\n#define VALUE 1\n#endif\n"
        "int main() { std::printf(\"%d\\n\", VALUE); }\n")
    set(compile -std=c++23 -Iprobe -MD -MF out/main.o.d -o out/main.o -c src/race.cpp)
    foreach(change "touch" "remove")
        if(change STREQUAL "touch")
            file(REMOVE "${WORK_DIR}/probe/flag.h")
            set(action ": > probe/flag.h")
            set(printed 1)
        else()
            file(WRITE "${WORK_DIR}/probe/flag.h" "")
            set(action "rm -f probe/flag.h")
            set(printed 2)
        endif()
        file(WRITE "${wrapper}" "#!/bin/sh\n\"${real_compiler}\" \"$@\" || exit $?\ncase \" $* \" in *\" src/race.cpp \"*) ${action} ;; esac\n")
        file(CHMOD "${wrapper}" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE)
        set(COMPILER "${wrapper}")
        build(uncached ${printed})
        set(COMPILER "${real_compiler}")
    endforeach()
    file(REMOVE "${WORK_DIR}/probe/flag.h")
    # The same removal from the directory that also receives the object, whose date the object
    # changes anyway.
    file(WRITE "${WORK_DIR}/out/flag.h" "")
    file(WRITE "${wrapper}" "#!/bin/sh\n\"${real_compiler}\" \"$@\" || exit $?\ncase \" $* \" in *\" src/race.cpp \"*) rm -f out/flag.h ;; esac\n")
    set(compile -std=c++23 -Iout -MD -MF out/main.o.d -o out/main.o -c src/race.cpp)
    set(COMPILER "${wrapper}")
    build(uncached 2)
    set(COMPILER "${real_compiler}")
    # And the removal of the whole directory that held it.
    file(REMOVE "${WORK_DIR}/out/flag.h")
    file(MAKE_DIRECTORY "${WORK_DIR}/nest/deep/er")
    file(WRITE "${WORK_DIR}/nest/deep/er/flag.h" "")
    file(WRITE "${WORK_DIR}/src/nested.cpp"
        "#include <cstdio>\n#if ${has_include}(\"deep/er/flag.h\")\n#define VALUE 2\n#else\n#define VALUE 1\n#endif\n"
        "int main() { std::printf(\"%d\\n\", VALUE); }\n")
    file(WRITE "${wrapper}" "#!/bin/sh\n\"${real_compiler}\" \"$@\" || exit $?\ncase \" $* \" in *\" src/nested.cpp \"*) rm -rf nest/deep/er ;; esac\n")
    set(compile -std=c++23 -Inest -MD -MF out/main.o.d -o out/main.o -c src/nested.cpp)
    set(COMPILER "${wrapper}")
    build(uncached 2)
    set(COMPILER "${real_compiler}")

    message(STATUS "22. the build writes to the working directory while the compiler runs")
    # `second/top.h`, spelt `../top.h` from `second/sub`, is watched as `first/../top.h`: a place at
    # the top of the working directory. Nothing the compiler reads changes there.
    file(MAKE_DIRECTORY "${WORK_DIR}/second/sub")
    file(WRITE "${WORK_DIR}/second/top.h" "#define VALUE 1\n")
    file(WRITE "${WORK_DIR}/src/busy.cpp"
        "#include <cstdio>\n#include \"top.h\"\nint main() { std::printf(\"%d\\n\", VALUE); }\n")
    set(compile -std=c++23 -Ifirst -Isecond -Isecond/sub -MD -MF out/main.o.d -o out/main.o -c src/busy.cpp)
    file(WRITE "${wrapper}" "#!/bin/sh\n\"${real_compiler}\" \"$@\" || exit $?\ncase \" $* \" in *\" src/busy.cpp \"*) : > build.log ;; esac\n")
    set(COMPILER "${wrapper}")
    build(miss 1)
    file(REMOVE "${WORK_DIR}/build.log")
    build(hit 1)
    # A header both tested and read: `conf/lib/site.h`, where one could shadow it, ends like the
    # tested name but is not a place where the test looks, and none of its directories exists.
    file(MAKE_DIRECTORY "${WORK_DIR}/pkg/conf/lib" "${WORK_DIR}/pkg/sub")
    file(WRITE "${WORK_DIR}/pkg/conf/lib/site.h" "#define VALUE 1\n")
    file(WRITE "${WORK_DIR}/src/busy.cpp"
        "#include <cstdio>\n#if ${has_include}(<lib/site.h>)\n#include <lib/site.h>\n#endif\nint main() { std::printf(\"%d\\n\", VALUE); }\n")
    set(compile -std=c++23 -Ifirst -Ipkg/conf -Ipkg/sub -MD -MF out/main.o.d -o out/main.o -c src/busy.cpp)
    build(miss 1)
    file(REMOVE "${WORK_DIR}/build.log")
    build(hit 1)
    set(compile -std=c++23 -Ifirst -Isecond -Isecond/sub -MD -MF out/main.o.d -o out/main.o -c src/busy.cpp)
    # A header moved to that place keeps its old date: the listing tells that it appeared.
    file(WRITE "${WORK_DIR}/aged/top.h" "#define VALUE 2\n")
    file(WRITE "${WORK_DIR}/src/busy.cpp"
        "#include <cstdio>\n#include \"top.h\"\nint main() { std::printf(\"%d\\n\", VALUE + 2); }\n")
    file(WRITE "${wrapper}" "#!/bin/sh\n\"${real_compiler}\" \"$@\" || exit $?\ncase \" $* \" in *\" src/busy.cpp \"*) mv aged/top.h top.h ;; esac\n")
    build(uncached 3)
    file(REMOVE "${WORK_DIR}/top.h")
    # A tested header that comes and goes there leaves no trace but the date of the directory.
    file(WRITE "${WORK_DIR}/src/fleeting.cpp"
        "#include <cstdio>\n#if ${has_include}(\"fleeting.h\")\n#define VALUE 2\n#else\n#define VALUE 1\n#endif\n"
        "int main() { std::printf(\"%d\\n\", VALUE); }\n")
    set(compile -std=c++23 -I. -MD -MF out/main.o.d -o out/main.o -c src/fleeting.cpp)
    file(WRITE "${wrapper}" "#!/bin/sh\ncase \" $* \" in *\" src/fleeting.cpp \"*) : > fleeting.h ;; esac\n\"${real_compiler}\" \"$@\" || exit $?\nrm -f fleeting.h\n")
    build(uncached 2)
    # Ninja creates its files there while the first compilations of a build run: they account for the
    # date of the directory, and nothing else then keeps the unit out.
    file(REMOVE "${WORK_DIR}/.ninja_deps" "${WORK_DIR}/.ninja_log")
    file(WRITE "${wrapper}" "#!/bin/sh\n\"${real_compiler}\" \"$@\" || exit $?\ncase \" $* \" in *\" src/fleeting.cpp \"*) : > .ninja_deps; : > .ninja_log ;; esac\n")
    build(miss 1)
    build(hit 1)
    # A tested header that appears then still keeps the unit out.
    file(REMOVE "${WORK_DIR}/.ninja_deps" "${WORK_DIR}/.ninja_log")
    file(WRITE "${WORK_DIR}/src/fleeting.cpp"
        "#include <cstdio>\n#if ${has_include}(\"fleeting.h\")\n#define VALUE 2\n#else\n#define VALUE 1\n#endif\nint main() { std::printf(\"%d\\n\", VALUE + 4); }\n")
    file(WRITE "${wrapper}" "#!/bin/sh\n\"${real_compiler}\" \"$@\" || exit $?\ncase \" $* \" in *\" src/fleeting.cpp \"*) : > .ninja_deps; : > fleeting.h ;; esac\n")
    build(uncached 5)
    file(REMOVE "${WORK_DIR}/fleeting.h" "${WORK_DIR}/.ninja_deps")
    set(COMPILER "${real_compiler}")

    message(STATUS "23. another job writes to a directory of the build that mirrors one of the sources")
    # `lib/part/w.h`, spelt `../lib/part/w.h` from `apps`, is watched as `mirror/lib/part/w.h`: a place
    # that never existed, in a directory where the build archives a library.
    file(MAKE_DIRECTORY "${WORK_DIR}/lib/part" "${WORK_DIR}/apps" "${WORK_DIR}/mirror/lib/part" "${WORK_DIR}/mirror/include")
    file(WRITE "${WORK_DIR}/lib/part/w.h" "#define VALUE 1\n")
    file(WRITE "${WORK_DIR}/mirror/include/generated.h" "#define GENERATED 1\n")
    file(WRITE "${WORK_DIR}/apps/mirrored.cpp"
        "#include <cstdio>\n#include \"generated.h\"\n#include \"../lib/part/w.h\"\nint main() { std::printf(\"%d\\n\", VALUE); }\n")
    set(compile -std=c++23 -Imirror/include -MD -MF out/main.o.d -o out/main.o -c apps/mirrored.cpp)
    file(WRITE "${wrapper}" "#!/bin/sh\n\"${real_compiler}\" \"$@\" || exit $?\ncase \" $* \" in *\" apps/mirrored.cpp \"*) : > mirror/lib/part/libpart.a ;; esac\n")
    set(COMPILER "${wrapper}")
    build(miss 1)
    file(REMOVE "${WORK_DIR}/mirror/lib/part/libpart.a")
    build(hit 1)
    # A header that does appear there is still seen, on a later call and while the compiler runs,
    # with its old date.
    file(WRITE "${WORK_DIR}/mirror/lib/part/w.h" "#define VALUE 2\n")
    set(COMPILER "${real_compiler}")
    build(miss 1)
    set(COMPILER "${wrapper}")
    file(RENAME "${WORK_DIR}/mirror/lib/part/w.h" "${WORK_DIR}/aged/w.h")
    file(WRITE "${WORK_DIR}/apps/mirrored.cpp"
        "#include <cstdio>\n#include \"generated.h\"\n#include \"../lib/part/w.h\"\nint main() { std::printf(\"%d\\n\", VALUE + 2); }\n")
    file(WRITE "${wrapper}" "#!/bin/sh\n\"${real_compiler}\" \"$@\" || exit $?\ncase \" $* \" in *\" apps/mirrored.cpp \"*) mv aged/w.h mirror/lib/part/w.h ;; esac\n")
    build(uncached 3)
    set(COMPILER "${real_compiler}")
    file(REMOVE "${WORK_DIR}/mirror/lib/part/w.h")

    message(STATUS "18. trigraphs replaced before lines are spliced: a unit that holds one is not stored")
    string(REPLACE "include" "??/\ninclude" trigraph "${has_include}")
    file(WRITE "${WORK_DIR}/src/trigraph.cpp"
        "#include <cstdio>\n#if ${trigraph}(\"flag.h\")\n#define VALUE 2\n#else\n#define VALUE 1\n#endif\n"
        "int main() { std::printf(\"%d\\n\", VALUE); }\n")
    file(REMOVE "${WORK_DIR}/probe/flag.h")
    set(compile -std=c++23 -trigraphs -Wno-trigraphs -Iprobe -MD -MF out/main.o.d -o out/main.o -c src/trigraph.cpp)
    if(FAMILY STREQUAL "clang")
        set(compile -std=c++23 -ftrigraphs -Wno-trigraphs -Iprobe -MD -MF out/main.o.d -o out/main.o -c src/trigraph.cpp)
    endif()
    build(uncached 1)
    file(WRITE "${WORK_DIR}/probe/flag.h" "")
    build(uncached 2)

    # The mode alone keeps nothing out: a unit without a trigraph reads the same either way.
    file(WRITE "${WORK_DIR}/src/trigraph.cpp" "#include <cstdio>\nint main() { std::printf(\"%d\\n\", 3); }\n")
    set(compile -std=c++14 -Iprobe -MD -MF out/main.o.d -o out/main.o -c src/trigraph.cpp)
    build(miss 3)
    build(hit 3)
endif()

message(STATUS "header shadowing integration test (${FAMILY}) passed")
