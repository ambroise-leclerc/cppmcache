<div align="center">

# cppmcache

**The compiler cache that understands C++20 modules.**

Put it in front of GCC, Clang or MSVC, as you would ccache,<br>
and stop recompiling modules that have not changed.

[![CI](https://github.com/ambroise-leclerc/cppmcache/actions/workflows/ci.yml/badge.svg?branch=main)](https://github.com/ambroise-leclerc/cppmcache/actions/workflows/ci.yml)
[![Release](https://img.shields.io/github/v/release/ambroise-leclerc/cppmcache?label=release)](https://github.com/ambroise-leclerc/cppmcache/releases/latest)
[![Licence: GPL-3.0-or-later](https://img.shields.io/badge/licence-GPL--3.0--or--later-blue)](LICENSE)
[![Status: 1.0 release candidate](https://img.shields.io/badge/status-1.0%20release%20candidate-yellow)](https://github.com/ambroise-leclerc/cppmcache/releases/tag/v1.0.0-rc.1)

[![Linux, GCC 16](https://img.shields.io/github/check-runs/ambroise-leclerc/cppmcache/main?nameFilter=Linux%2C%20GCC%2016.1&label=Linux%20%C2%B7%20GCC%2016)](https://github.com/ambroise-leclerc/cppmcache/actions/workflows/ci.yml?query=branch%3Amain)
[![Linux, Clang 21](https://img.shields.io/github/check-runs/ambroise-leclerc/cppmcache/main?nameFilter=Linux%2C%20Clang%2021%20with%20libc%2B%2B&label=Linux%20%C2%B7%20Clang%2021)](https://github.com/ambroise-leclerc/cppmcache/actions/workflows/ci.yml?query=branch%3Amain)
[![Linux, Clang 23](https://img.shields.io/github/check-runs/ambroise-leclerc/cppmcache/main?nameFilter=Linux%2C%20Clang%2023%20with%20libc%2B%2B&label=Linux%20%C2%B7%20Clang%2023)](https://github.com/ambroise-leclerc/cppmcache/actions/workflows/ci.yml?query=branch%3Amain)
[![macOS, Clang 21](https://img.shields.io/github/check-runs/ambroise-leclerc/cppmcache/main?nameFilter=macOS%2C%20Clang%2021%20with%20libc%2B%2B&label=macOS%20%C2%B7%20Clang%2021)](https://github.com/ambroise-leclerc/cppmcache/actions/workflows/ci.yml?query=branch%3Amain)
[![Windows, MSVC](https://img.shields.io/github/check-runs/ambroise-leclerc/cppmcache/main?nameFilter=Windows%2C%20MSVC&label=Windows%20%C2%B7%20MSVC)](https://github.com/ambroise-leclerc/cppmcache/actions/workflows/ci.yml?query=branch%3Amain)

[Quick start](#quick-start) · [Measurements](#what-you-gain) · [Compilers](#supported-compilers) · [Shared cache](#sharing-the-cache) · [Commands](#commands) · [Limits](#limits-to-know-about) · [Documentation](#documentation)

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/images/rebuild-dark.svg">
  <img alt="Build times of MduX. Clean build with a populated cache: 60.9 s without a cache, 59.9 s with ccache, 6.2 s with cppmcache. Rebuild after a comment edit in a core module: 29.9 s, 30.6 s and 1.7 s." src="docs/images/rebuild-light.svg" width="740">
</picture>

<sub><a href="https://github.com/ambroise-leclerc/MduX">MduX</a>, 336 units, GCC 16.1, ccache 4.12.3, Ryzen 9 3900X. Median of 3 rounds, <a href="docs/measurements.md#mdux">measured on 2026-12-15</a>.</sub>

</div>

> [!NOTE]
> **1.0.0-rc.1 is out, for you to try**: `ambroise-leclerc/cppmcache@v1.0.0-rc.1` in a workflow, or its
> [archives](https://github.com/ambroise-leclerc/cppmcache/releases/tag/v1.0.0-rc.1). It becomes 1.0.0 after four
> weeks without a wrong object or a build that fails because of cppmcache. If you meet either, please
> [open an issue](https://github.com/ambroise-leclerc/cppmcache/issues/new/choose). The examples below install the
> latest release, 0.8.0; what they mark "after 0.8.0" is in the candidate.

## Why

You moved to modules, and your compiler cache stopped helping. ccache's manual says that it
[does not support standard C++20 modules](https://ccache.dev/manual/4.14.4.html#_c_modules): on a
modules project it passes most compilations straight to the compiler
([ccache#1252](https://github.com/ccache/ccache/issues/1252)). cppmcache was designed for them.

- **Modules are cached, whole.** Interface units are restored with their object *and* their BMI, and
  so are the units that import them. Header units and precompiled headers are covered too.
- **Edits stop where they stop mattering.** When a change to an interface leaves its BMI as it was,
  every importer is a hit. GCC gains the most from this ([why](docs/design.md#early-cutoff-and-source-locations)).
- **One line to adopt, one line to remove.** It is a CMake compiler launcher: no change to your
  sources or targets. A command it does not understand goes to the compiler unchanged.
- **It tells you why.** `cppmcache -s` lists the reasons why compilations missed or were not cached,
  the most frequent first, and what to set when something can be done about one.
- **More than compilations.** [clang-tidy](docs/usage.md#clang-tidy), the
  [scans for module dependencies](docs/usage.md#scans-for-module-dependencies) and
  [commands whose inputs you declare](docs/usage.md#commands-other-than-compilations) go through the
  same cache.
- **Ready for teams and CI.** A GitHub Action, and a remote cache over HTTP(S) or gRPC that works
  with bazel-remote, Buildbarn and BuildBuddy.

**No modules in your project?** [ccache](https://ccache.dev) and
[sccache](https://github.com/mozilla/sccache) are mature, and modules are what cppmcache adds. It does
cache ordinary units: on a project of 107 units without modules, its clean builds took the time of
sccache's, within the noise of the machines
([comparison](docs/measurements.md#against-sccache-on-a-project-without-modules), which also shows where
each of the two is slower).

## Quick start

### GitHub Actions

Installs a released binary, checks it, and keeps the cache between runs:

```yaml
- uses: ambroise-leclerc/cppmcache@v0.8.0
- run: cmake -S . -B build -G Ninja -DCMAKE_CXX_COMPILER_LAUNCHER=cppmcache
- run: cmake --build build
- run: cppmcache -s
```

By default, the runs of the default branch save the cache, and pull requests start from it. What to save,
how much and when, the check of the binary's provenance and the other inputs are in
[docs/usage.md](docs/usage.md#in-github-actions).

### From the CMake files of a project

Each release carries `cppmcache-release.cmake`, which holds the digests of its own archives: a project
pins it with the one digest that the release notes give, and needs nothing installed.

```cmake
file(DOWNLOAD https://github.com/ambroise-leclerc/cppmcache/releases/download/v<version>/cppmcache-release.cmake
     ${CMAKE_BINARY_DIR}/cppmcache-release.cmake
     EXPECTED_HASH SHA256=<digest from the release notes>)
include(${CMAKE_BINARY_DIR}/cppmcache-release.cmake)
cppmcache_use_release()     # after project(), before the targets
```

It takes an installed `cppmcache` of at least that version, else downloads the archive of the host
once for all build trees. It also sets up what a CMake build needs beyond the launcher: the base
directory, `std` with GCC, and the scans when asked (`SCANS ON`). The releases after 0.8.0 have the file
([details](docs/usage.md#from-the-cmake-files-of-a-project)).

### On your machine

Download the archive of your platform from the
[latest release](https://github.com/ambroise-leclerc/cppmcache/releases/latest): Linux x86_64 and
aarch64 (glibc 2.35 or later), macOS 15 or later on Apple Silicon, Windows x86_64. On Linux x86_64,
for example:

```sh
curl -L https://github.com/ambroise-leclerc/cppmcache/releases/download/v0.8.0/cppmcache-0.8.0-linux-x86_64.tar.gz | tar xz
export CPPMCACHE_BASEDIR=$PWD     # share between build directories and checkouts: the project's root
cmake -S . -B build -G Ninja \
    -DCMAKE_CXX_COMPILER_LAUNCHER=$PWD/cppmcache-0.8.0-linux-x86_64/bin/cppmcache
cmake --build build
```

Delete `build`, configure and build again: the second build comes from the cache. So does a build in
another directory beside it, `build-debug` with the same options for instance, because
`CPPMCACHE_BASEDIR` makes the paths under the project relative. **Without it, a build directory of
another name, or another checkout, shares nothing**: the working directory and every absolute path
are part of the key ([details](docs/usage.md#sharing-a-cache-between-locations)). The variable must
be set for the builds, not only at configure time. A `CMakeLists.txt` can give it instead, in front of the
compiler (after 0.8.0):

```cmake
set(CMAKE_CXX_COMPILER_LAUNCHER cppmcache "basedir=${CMAKE_SOURCE_DIR}")
```

### From source, inside your own build

With [CPM.cmake](https://github.com/cpm-cmake/CPM.cmake)
([requirements](docs/usage.md#importing-it-with-cpm)):

```cmake
CPMAddPackage("gh:ambroise-leclerc/cppmcache#v0.8.0")
cppmcache_enable(my_library my_executable)
```

The importing project sets `CMAKE_EXPERIMENTAL_CXX_IMPORT_STD` itself, up to CMake 4.4.

## What you gain

On [MduX](https://github.com/ambroise-leclerc/MduX), 336 units built with GCC 16.1 on 24 threads, the
whole project rebuilds in **6.2 s instead of 60.9 s**, every unit a hit. After a comment is edited
in a core module interface, the build system runs 125 units again: **1.7 s instead of 29.9 s**,
because the BMI did not change and 124 of them are hits. Those are medians of 3 rounds
([table](docs/measurements.md#mdux)).

The Benchmark workflow measures cppmcache's own build every week, on each platform. This is a
rebuild from an empty build directory with a populated cache — a fresh CI job, a build directory
made again, a branch switch. A build directory of another name and another checkout get the same only
with `CPPMCACHE_BASEDIR` set ([quick start](#on-your-machine); the setup action sets it):

<!-- measurements:gain:begin -->
| Project and compiler | No cache | ccache | cppmcache | Gain |
|---|---:|---:|---:|---:|
| cppmcache itself, GCC 16.1 | 94.9 s | 91.4 s (3 units of 56 cached) | **12.6 s** | 8× |
| cppmcache itself, Clang 21 on Linux | 42.9 s | 33.5 s (19 units of 56 cached) | **4.6 s** | 9× |
| cppmcache itself, Clang 21 on macOS | 51.4 s | 43.3 s (counts vary between rounds) | **8.5 s** | 6× |
| cppmcache itself, MSVC 19.52 | 126.1 s | 121.6 s (3 units of 56 cached) | **10.9 s** | 12× |

Medians of 3 rounds from run [52302937886](https://github.com/ambroise-leclerc/cppmcache/actions/runs/52302937886) of commit `df9eae3`, 2026-12-28, on GitHub's shared runners; the full tables, with the lowest and highest times, are in [docs/measurements.md](docs/measurements.md#from-ci).
<!-- measurements:gain:end -->

Every C++ unit is a hit in those rebuilds; the C files of the bundled zstd, which the benchmark gives
to the compiler directly, make up most of the time left. The sources of the program are the
same in 1.0.0-rc.1.

**On projects by other people.** Three module projects that the author had no part in,
[bounded-integer](https://github.com/davidstone/bounded-integer),
[mp-units](https://github.com/mpusz/mp-units) and [redumper](https://github.com/superg/redumper), were
built with Clang 23 through cppmcache 0.8.0: 30.9 s became 4.6 s, 93.5 s became 4.5 s and 170.4 s became
10.4 s. After every build each object had the bytes that the compiler alone gives, and their tests passed on
the build served from the cache. Those are single runs
([table](docs/measurements.md#projects-by-other-people)).

**Where there is no gain.** The first build of anything: every unit is compiled, then stored, which costs
most on many small units (37.1 s instead of 30.9 s for the 496 of bounded-integer). An edit that changes a
BMI: its importers are compiled again. Method, full tables and the other cases are in
[docs/measurements.md](docs/measurements.md).

## Supported compilers

| Compiler               | Platform       | Module commands cached                                         |
|------------------------|----------------|----------------------------------------------------------------|
| GCC 16                 | Linux          | `-fmodules`, `-fmodule-mapper=<file>`                          |
| Clang 20+              | Linux, macOS   | `-fmodule-output=`, `-fmodule-file=name=path`, `--precompile`  |
| MSVC 19.40+            | Windows        | `/interface`, `/ifcOutput`, `/reference name=path`             |
| clang-cl               | Windows, Linux | none: cl's module options are passed through                   |

These are the commands CMake writes with the Ninja generator. What CI tests, per version:

| Version                | What CI does                                                                      |
|------------------------|-----------------------------------------------------------------------------------|
| GCC 16.1               | builds cppmcache and runs all its tests                                           |
| GCC 16.2               | runs the integration tests of the modules project through the binary (below)      |
| Clang 20, 22           | the same                                                                          |
| Clang 21, 23           | builds cppmcache with libc++ and runs all its tests (21 also on macOS)            |
| MSVC 19.40             | the same as Clang 20: integration tests through the binary                        |
| MSVC of `windows-2025` | builds cppmcache and runs all its tests                                           |

"Through the binary" means the `compilers-*` jobs of CI: they take the binary that the build jobs
produced and compile the small modules project of `tests/integration/Modules.cmake` through it, in
its two variants, with a hit, a miss and an early cutoff checked at each step. GCC 16.2 is there and
not among the builders because it cannot read the BMIs of the test framework
([details](docs/workarounds.md)). A version that no line above names, such as Clang 19 or GCC 15,
is not promised: cppmcache does not refuse it, and caches what it can recognise, so a failure shows
as a miss or as a build error, and a wrong object would be a bug to report.

> [!IMPORTANT]
> With MSVC, Debug builds are not cached unless they use `/Z7`. CMake's default, `/Zi`, writes to a
> PDB shared by the compilations of a target. Configure with
> `-DCMAKE_MSVC_DEBUG_INFORMATION_FORMAT=Embedded` to get `/Z7`
> ([details](docs/usage.md#msvc-debug-builds)).

<details>
<summary>How a compiler is recognised</summary>

By its name (`g++`, `clang++-21`, `cl`…), by the name a symbolic link leads to, or else, for a
program of the machine named `c++` or `cc` such as a copy of a compiler, by what it prints when
asked for `--version`; that answer is part of the key. A compiler that is a script is passed
through: its environment can change the compiler it runs or its options, which nothing in the key
would show.

</details>

## Sharing the cache

| To share between…           | Set                                                              |
|-----------------------------|------------------------------------------------------------------|
| checkouts, or CI runners    | `CPPMCACHE_BASEDIR` to the root of the project: paths under it become relative. With GCC and `import std;`, [CMake 4.3 or later](docs/usage.md#gcc-checkouts-and-the-version-of-cmake) |
| machines                    | `CPPMCACHE_REMOTE=https://host[:port]` (or `http://`), a [bazel-remote](https://github.com/buchgr/bazel-remote) or any server of Bazel's HTTP caching protocol; `grpcs://host[:port][/instance]` (or `grpc://`) for a server of the Remote Execution API's gRPC interface |
| machines with different compiler dates | `CPPMCACHE_COMPILERCHECK=content`                     |

Over `https://` the server's certificate is checked against the system's roots, and credentials
come from the environment or from files, never from the URL. Details are in
[docs/usage.md](docs/usage.md#sharing-a-cache-between-machines).

A digest proves that an object is the one an action result names, not who wrote that action result:
whoever can write to a shared cache is trusted by everyone who reads it. Let only trusted builds
write: [who is trusted](docs/usage.md#who-is-trusted). To report a vulnerability, see
[SECURITY.md](SECURITY.md).

## Commands

| Command                   | What it does                                                         |
|---------------------------|----------------------------------------------------------------------|
| `cppmcache <compiler> …`  | compiles through the cache; [`key=value`](docs/usage.md#settings-of-one-compilation) settings may stand in front of the compiler |
| `cppmcache clang-tidy …`  | analyses through the cache ([how](docs/usage.md#clang-tidy))         |
| `cppmcache run … -- <command>` | caches a command whose inputs and outputs are declared ([how](docs/usage.md#commands-other-than-compilations)) |
| `cppmcache -s`            | shows the statistics and the reasons of what was not a hit ([how to read them](docs/usage.md#reading-the-statistics)); `--print-stats` is for programs |
| `cppmcache --show-config` | shows each setting, its value and where it comes from                |
| `cppmcache -z`, `-c`, `-C` | zeroes the statistics, evicts what is over the limit, empties the cache |

The cache [keeps itself under 5 GiB](docs/usage.md#bounding-the-size-of-the-cache) unless
`CPPMCACHE_MAXSIZE` says otherwise.

## Configuration

Everything can be set through environment variables, and the defaults suit a single machine.

<details>
<summary>All the variables</summary>

| Variable                      | Effect                                                          |
|-------------------------------|-----------------------------------------------------------------|
| `CPPMCACHE_DIR`               | cache directory (default: `~/.cache/cppmcache`; `~/Library/Caches/cppmcache` on macOS; `%LOCALAPPDATA%\cppmcache` on Windows) |
| `CPPMCACHE_MAXSIZE`           | size of the local cache beyond which the entries used least recently are evicted: `500M`, `5G`, `0` for no limit (default: `5G`, powers of 1024) |
| `CPPMCACHE_BASEDIR`           | absolute directory under which paths are made relative          |
| `CPPMCACHE_COMPILERCHECK`     | `content`: identify the compiler by the digest of its executable |
| `CPPMCACHE_REMOTE`            | URL of a remote cache: `http://`, `https://`, `grpc://` or `grpcs://` |
| `CPPMCACHE_REMOTE_TOKEN`      | bearer token sent to the remote cache (or `CPPMCACHE_REMOTE_TOKEN_FILE`, a file that holds it) |
| `CPPMCACHE_REMOTE_USER`, `CPPMCACHE_REMOTE_PASSWORD` | Basic authentication with the remote cache (or `CPPMCACHE_REMOTE_PASSWORD_FILE`) |
| `CPPMCACHE_REMOTE_CA_CERT`    | PEM file of the only roots trusted over `https://` (default: the system's) |
| `CPPMCACHE_COMPRESSION`        | how the local cache stores blobs: `zstd`, `none` or `auto` (default: `zstd` unless the file system can clone) |
| `CPPMCACHE_REMOTE_COMPRESSION` | `zstd`: upload blobs compressed, for bazel-remote (downloads are always asked for compressed) |
| `CPPMCACHE_REMOTE_READ_ONLY`  | fetch from the remote cache but never publish to it             |
| `CPPMCACHE_REMOTE_TIMEOUT_MS` | time allowed for one remote operation (default: 10000)          |
| `CPPMCACHE_LOG`               | file to which each call appends its outcome, the reason and the time of each phase ([format](docs/usage.md#reading-the-log)) |
| `CPPMCACHE_DISABLE`           | run the compiler directly                                       |
| `CPPMCACHE_RECACHE`           | ignore existing entries and replace them                        |
| `CPPMCACHE_VERIFY`            | check the digest of every blob served, not only its size ([cost](docs/design.md#damaged-blobs)) |
| `CPPMCACHE_IGNORE_COMMENTS`   | a header of which only comments changed, without moving a line, is the same (off by default; [details](docs/usage.md#headers-of-which-only-comments-changed)) |
| `CPPMCACHE_IGNORE_MACROS`     | macros of the command line left out of the key of a unit that does not use them ([details](docs/usage.md#macros-that-change-with-every-commit)) |

The five switches (`CPPMCACHE_DISABLE`, `CPPMCACHE_RECACHE`, `CPPMCACHE_VERIFY`,
`CPPMCACHE_IGNORE_COMMENTS`, `CPPMCACHE_REMOTE_READ_ONLY`) are off when unset or set to `0`, `false`, `no` or `off`, in any case,
and on for any other value. A value that cannot be read is ignored and said in the log
(`CPPMCACHE_LOG`) and on the standard error of `cppmcache -s`, `-c`, `-z` and `-C`.
`cppmcache --show-config` lists each setting, the value in effect and where it comes from
(environment or default), with credentials masked.

</details>

## How it works, briefly

- **A key per module, not per path.** An imported module enters the key under its name and the
  digest of its BMI. The key is a Remote Execution API action digest; storage is a
  content-addressable store plus an action cache, locally and remotely.
- **Early cutoff.** A unit depends on the BMIs it imports, not on their sources. If an interface is
  edited and its BMI is unchanged, everything downstream is a hit.
- **Interface digest.** GCC writes the build time and directory into every BMI; cppmcache leaves
  that out of the digest, so identical interfaces compare equal.
- **No preprocessor pass.** Inputs are read from what the compiler reports: the dependency file and
  module mapping for GCC and Clang, `/sourceDependencies` for MSVC.
- **Header shadowing is detected.** A header created earlier in the search order than one a unit
  included changes what the compiler reads without changing any file it read. So does a header that
  a `__has_include` test looks for, when it appears or disappears, even if nothing includes it.
  cppmcache checks the places where such a file would be, and recompiles.

The full description is in [docs/design.md](docs/design.md).

## Limits to know about

- The format of the cache may change between versions, which costs one build of misses. The interfaces that
  1.0 keeps stable are [listed](docs/usage.md#stable-interfaces).
- Early cutoff needs the compiler to produce an identical BMI. With GCC, moving a declaration of an
  interface changes it; with Clang, so does any edit that changes the length of the file, and with
  MSVC even a comment edited in place
  ([details](docs/design.md#early-cutoff-and-source-locations)).
- With Clang, modules are not shared between checkouts at different paths: a Clang BMI records the
  absolute paths of its sources ([details](docs/usage.md#known-limitations)).
- With GCC and `import std;`, CMake 4.3 and 4.4 pass the `std` module through the launcher. Up to 4.2,
  and again in 4.5, they do not ([CMake issue 28338](https://gitlab.kitware.com/cmake/cmake/-/work_items/28338)):
  use the [workaround](docs/usage.md#caching-the-std-module-with-gcc). Up to 4.2 the BMI is also named
  after the build directory, so that checkouts share next to nothing
  ([details](docs/usage.md#gcc-checkouts-and-the-version-of-cmake)).
- With GCC, a module that imports other modules and is listed in several targets is compiled once
  per target: its BMI records where the BMIs it imports are ([why](docs/usage.md#a-module-in-several-targets)).
- A macro of the command line that holds an absolute path, and the unity files that CMake generates, keep the
  units concerned from being shared between checkouts
  ([what to set](docs/usage.md#sharing-a-cache-between-locations)).
- Every edit of a header is a miss for the units that read it, comments included, unless
  [`CPPMCACHE_IGNORE_COMMENTS`](docs/usage.md#headers-of-which-only-comments-changed) is set.
- A cache directory that is read-only serves its hits and stores nothing, and one that cannot be
  used at all is ignored with a message ([details](docs/usage.md#when-the-cache-directory-cannot-be-used)).
- Not cached: profiling builds other than coverage, MSVC's `/Zi` (`/Z7` is), GCC module mappers
  that are programs, streams or sockets ([why](docs/usage.md#gcc-module-mappers)), and linking.

The complete list is in [docs/usage.md](docs/usage.md#known-limitations).

## Documentation

| Page                                       | What is in it                                                     |
|--------------------------------------------|-------------------------------------------------------------------|
| [docs/usage.md](docs/usage.md)             | the action, every setting, sharing, the statistics and the log, the limits, the stable interfaces |
| [docs/design.md](docs/design.md)           | how a key is made, what is stored, how a header that shadows another is seen |
| [docs/measurements.md](docs/measurements.md) | the method and every table                                      |
| [docs/workarounds.md](docs/workarounds.md) | the compiler and library defects that the code works around       |
| [CHANGELOG.md](CHANGELOG.md)               | what each version changes for its users                           |
| [SECURITY.md](SECURITY.md)                 | how to report a vulnerability, and what counts as one             |

## Building from source

cppmcache is itself written with C++23 modules and `import std;`. It needs CMake 4.0.3 to 4.4, Ninja,
and GCC 16.1, Clang 20+ with libc++, or MSVC 19.40+. CMake 4.5 builds it without its tests
(`-DCPPMCACHE_BUILD_TESTS=OFF`), which SpecLab has not qualified there.

```sh
cmake -S . -B build -G Ninja -DCMAKE_CXX_COMPILER=g++
cmake --build build && ctest --test-dir build
```

Other compilers and options are in [docs/usage.md](docs/usage.md#building-it).

## Contributing

See [CONTRIBUTING.md](CONTRIBUTING.md). The project is written in British English throughout. If
cppmcache proves useful, it is intended as the basis of a proposal to ccache.

## Licence

GNU General Public Licence, version 3 or (at your option) any later version, like ccache. See
[LICENSE](LICENSE).

The remote cache client is built on [stdnet](https://github.com/ambroise-leclerc/stdnet) and
[stdexec](https://github.com/NVIDIA/stdexec) (Apache 2.0 with LLVM exceptions). The tests use
[SpecLab](https://github.com/ambroise-leclerc/SpecLab). All are fetched at configure time by
[CPM.cmake](https://github.com/cpm-cmake/CPM.cmake) (MIT, vendored in `cmake/CPM.cmake`).
