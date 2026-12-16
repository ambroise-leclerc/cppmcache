# Workarounds for compiler and library defects

Each workaround is in the code with a comment that names the compiler or library and its version.
This page records, for each one, whether the defect is still there, where it is reported, and what
would let the workaround go. It is reviewed at each release
([#28](https://github.com/ambroise-leclerc/cppmcache/issues/28)).

Last review: 2026-11-30, on Linux, with GCC 16.1.0 and 16.2.0 (the `gcc` images) and the headers of
libc++ 21. Nothing was run on macOS for this review: the two macOS lines rest on libc++'s
availability markup and on the comments of the release workflow. The `statvfs` line was added on
2026-12-16 with the work on [#104](https://github.com/ambroise-leclerc/cppmcache/issues/104) and was seen on Linux with libc++ only;
the other lines were not reviewed again for 0.6.0.

| Workaround | Where | Still needed | Reported | It can go when |
|---|---|---|---|---|
| A hand-written `operator==` for `Digest` | `Hash.cppm` | yes, for GCC 16.1 | not yet: [reproducer below](#gcc-a-defaulted-friend-comparison-in-an-exported-type) | CI moves to a GCC that compiles the reproducer |
| JSON numbers parsed with `strtod` | `Json.cppm` | yes | no defect: an availability | the macOS binary targets a macOS whose libc++ has the floating-point `from_chars` |
| The environment through `_NSGetEnviron()` | `Process.cppm` | yes | no defect: the documented interface | never |
| Durations converted to nanoseconds before formatting | `Store.cppm`, `Cache.cppm` | yes | no defect | never: it costs nothing |
| stdnet imported as system headers | `CMakeLists.txt` | yes | [stdnet#40](https://github.com/ambroise-leclerc/stdnet/issues/40) | stdnet fixes the warning and the pinned commit follows |
| stdexec fetched at configure time | through stdnet | yes | no defect: not implemented yet | libstdc++ provides `std::execution` in C++23 mode |
| GCC pinned to 16.1.0 in CI | workflows | yes | [SpecLab#17](https://github.com/ambroise-leclerc/SpecLab/issues/17); not yet to GCC | a GCC 16.2.x builds SpecLab's BMIs |
| CMake pinned to 4.3.6, 4.5 unsupported | `CMakeLists.txt`, workflows | yes | no defect: a policy | SpecLab qualifies a newer series |
| The free space read with `statvfs`, not `std::filesystem::space()` | `Store.cppm` | yes, for libc++ 21 | not yet: seen with a full tmpfs, not reduced | libc++ answers a number, not "unknown", for a file system with no free block |
| The macOS binary linked against the system libc++ | release workflow | yes | not yet: not reduced | LLVM's libc++ linked statically runs |

## What was checked

### GCC: a defaulted friend comparison in an exported type

GCC 16.1.0 crashes with a segmentation fault when the `Digest` of `Hash.cppm` declares
`friend bool operator==(const Digest&, const Digest&) = default;`: the build of cppmcache stops on
`Hash.cppm` itself, not only in importers as the comment used to say. GCC 16.2.0 builds the same
tree. Reduced to a file that includes `<string>` instead of importing `std`, the crash remains in
16.2.0:

```cpp
// g++ -std=c++23 -fmodules -c a.cppm   → internal compiler error: Segmentation fault (16.1.0, 16.2.0)
module;
#include <string>
export module a;
export struct Digest {
    std::string hash;
    long        size = 0;
    friend bool operator==(const Digest&, const Digest&) = default;
};
```

With an `int` member instead of the string, both versions compile it. MduX met the same crash. No
report was found in GCC's Bugzilla; filing one needs an account there.

### GCC 16.2.0 and module BMIs

GCC 16.2.0 builds cppmcache alone, but not its test suite: reading the BMIs of SpecLab fails with
`failed to read compiled module cluster …: Bad file data`, the defect SpecLab#17 records. CI stays
on 16.1.0 until a 16.2.x reads them. The report to GCC needs a reduced case that does not exist
yet.

### stdnet

`io_context.hpp` still warns with `-Wextra` on stdnet's `develop` (5cd0259):
`(want_write ? EPOLLOUT : 0)` mixes an enumerator and an `int`. Reported as stdnet#40.

### libc++ on macOS

The floating-point `std::from_chars` is marked available from LLVM 20's libc++, which no macOS
version that libc++ 21 knows of ships: with the system libc++ the binary links against, it stays
unavailable. The static libc++ that aborts at start-up was not reduced in this review.

### The others

`_NSGetEnviron()` is how a macOS program reaches its environment; the conversion to nanoseconds
avoids formatting libc++'s 128-bit file clock and costs nothing; stdexec and the CMake pin follow
the libraries and tools, not a defect.
