# Workarounds for compiler and library defects

Each workaround is in the code with a comment that names the compiler or library and its version.
This page records, for each one, whether the defect is still there, where it is reported, and what
would let the workaround go. It is reviewed at each release
([#28](https://github.com/ambroise-leclerc/cppmcache/issues/28)).

Last review: 2026-12-28, for 1.0.0-rc.1, on Linux. Tested again: the `Digest` line, with GCC 16.1.0 of
conda-forge and GCC 16.2.0 of Ubuntu, and the `statvfs` line, with libc++ 21.1.8 and a full tmpfs. For
SpecLab, only the state of its issue was read, still open. The others were not checked: the stdnet line
stands as tested on 2026-12-22 with the `gcc:16.1.0` image, and the rest as reviewed on 2026-11-30 with the
headers of libc++ 21. Nothing was run on macOS: the two macOS lines rest on libc++'s availability markup
and on the comments of the release workflow.

| Workaround | Where | Still needed | Reported | It can go when |
|---|---|---|---|---|
| A hand-written `operator==` for `Digest` | `Hash.cppm` | yes, for GCC 16.1 and 16.2 | not yet: [reproducer below](#gcc-a-defaulted-friend-comparison-in-an-exported-type) | CI moves to a GCC that compiles the reproducer |
| JSON numbers parsed with `strtod` | `Json.cppm` | yes | no defect: an availability | the macOS binary targets a macOS whose libc++ has the floating-point `from_chars` |
| The environment through `_NSGetEnviron()` | `Process.cppm` | yes | no defect: the documented interface | never |
| Durations converted to nanoseconds before formatting | `Store.cppm`, `Cache.cppm` | yes | no defect | never: it costs nothing |
| stdnet imported as system headers | `CMakeLists.txt` | no, with GCC 16.1 | [stdnet#40](https://github.com/ambroise-leclerc/stdnet/issues/40), fixed | any time: it is kept so that a later stdnet is not held to this project's warning level |
| stdexec fetched at configure time | through stdnet | yes | no defect: not implemented yet | libstdc++ provides `std::execution` in C++23 mode |
| GCC pinned to 16.1.0 in CI | workflows | yes | [SpecLab#17](https://github.com/ambroise-leclerc/SpecLab/issues/17); not yet to GCC | a GCC 16.2.x builds SpecLab's BMIs |
| CMake pinned to 4.3.6, 4.5 unsupported | `CMakeLists.txt`, workflows | yes | no defect: a policy | SpecLab qualifies a newer series |
| The free space read with `statvfs`, not `std::filesystem::space()` | `Store.cppm` | yes, for libc++ 21 | not yet: [reproducer below](#libc-the-free-space-of-a-full-file-system) | libc++ answers a number, not "unknown", for a file system with no free block |
| The macOS binary linked against the system libc++ | release workflow | yes | not yet: not reduced | LLVM's libc++ linked statically runs |

## What was checked

### GCC: a defaulted friend comparison in an exported type

GCC 16.1.0 and 16.2.0 crash with a segmentation fault in a unit that imports an exported type and
compares it, when the type declares `friend bool operator==(const T&, const T&) = default;`. The
module that declares the type compiles: with that line in the `Digest` of `Hash.cppm`, `Hash.cppm`
builds and a unit that compares two `Digest` does not. The review of 2026-11-30 placed the crash in
the module itself and gave a reproducer without an importer, which both versions compile. This one
crashes both, and so does a `std::string` member when the importer also imports `std`:

```cpp
// a.cppm   g++ -std=c++23 -fmodules -c a.cppm   → compiles
export module a;
import std;
export struct Digest {
    int  hash;
    long size = 0;
    friend bool operator==(const Digest&, const Digest&) = default;
};

// u.cpp    g++ -std=c++23 -fmodules -c u.cpp    → internal compiler error: Segmentation fault
import a;
bool same(const Digest& x, const Digest& y) { return x == y; }
```

MduX met the same crash. No report was found in GCC's Bugzilla; filing one needs an account there.

### libc++: the free space of a full file system

On a tmpfs that `dd` has filled, `statvfs()` gives 0 for `f_bavail`, and `std::filesystem::space()` of libc++ 21.1.8
gives `static_cast<std::uintmax_t>(-1)` for `free` and `available`, the value that stands for "unknown", with no error:

```cpp
// unshare -rm sh -c 'mount -t tmpfs -o size=1m none full; dd if=/dev/zero of=full/x; ./space full'
std::error_code error;
const auto space = std::filesystem::space(argv[1], error);   // space.available == -1, no error
```

### GCC 16.2.0 and module BMIs

GCC 16.2.0 builds cppmcache alone, but not its test suite: reading the BMIs of SpecLab fails with
`failed to read compiled module cluster …: Bad file data`, the defect SpecLab#17 records. CI stays
on 16.1.0 until a 16.2.x reads them. The report to GCC needs a reduced case that does not exist
yet.

### stdnet

The warning of `io_context.hpp` with `-Wextra` (stdnet#40) is fixed in stdnet v0.5, the pinned
commit. Built with GCC 16.1.0 and `SYSTEM NO`, cppmcache gets no warning from stdnet's headers; Clang
and MSVC were not tried that way.

### libc++ on macOS

The floating-point `std::from_chars` is marked available from LLVM 20's libc++, which no macOS
version that libc++ 21 knows of ships: with the system libc++ the binary links against, it stays
unavailable. The static libc++ that aborts at start-up was not reduced in this review.

### The others

`_NSGetEnviron()` is how a macOS program reaches its environment; the conversion to nanoseconds
avoids formatting libc++'s 128-bit file clock and costs nothing; stdexec and the CMake pin follow
the libraries and tools, not a defect.
