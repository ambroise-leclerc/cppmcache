# Measurements

Every table says where and how it was measured.

## Method

`tools/compare_caches.py` copies a CMake project twice, as two checkouts, and builds it with no
launcher, with ccache and with cppmcache. It runs the scenarios in rounds: in each round every
launcher runs all of them, one launcher after the other, so that a slow spell of the machine falls
on all of them rather than on one. A cell gives the median of the rounds and, in brackets, the
lowest and highest time. A difference that stays within those ranges is not significant.

| Scenario | What it stands for |
|---|---|
| Clean build, empty cache | the first build of anything |
| Clean build, populated cache | a fresh CI job, or a new build directory |
| Incremental build after a trailing comment | an edit that changes no BMI with GCC |
| Incremental build after reverting that edit | switching back to a branch already built |
| Clean build of a second checkout | another working copy of the same commit; `CCACHE_BASEDIR` and `CPPMCACHE_BASEDIR` are set |
| Clean build, empty local and remote caches | the first build with a remote cache: every result is uploaded |
| Clean build, empty local cache, populated remote cache | a CI runner that only has the remote cache |

With `--profile`, cppmcache runs with `CPPMCACHE_LOG` set, and the report adds where its own time
went in each scenario: the time of every call minus that of the compiler, phase by phase (see
[usage.md](usage.md#reading-the-log)). The Benchmark workflow uses it, so the numbers of cppmcache include the cost of
writing that log, one line per call.

The Benchmark workflow (`.github/workflows/benchmark.yml`) runs these scenarios on every platform
of CI once a week, when it is started by hand, and on a pull request labelled `performance`; it
is not part of CI, which it would hold up for half an hour. Started by hand with the input
`mdux`, it also measures a clean build of MduX with Clang 23 and with MSVC, cold and warm only,
which takes up to three hours. There, `--check-cold` fails the job when the clean build with an
empty cache is slower through cppmcache than through ccache by more than the wider of the two
ranges and more than 2 % of ccache's median: three rounds on a shared runner understate its noise.

The remote scenarios use the test server in `tests/integration/CacheServer.py`, which speaks
Bazel's HTTP caching protocol; ccache is not measured against it.

The tables below are not edited by hand: `tools/publish_measurements.py` writes them from the JSON
reports of `tools/compare_caches.py`, together with the README's table.

```sh
# From the artefacts of a run of the Benchmark workflow:
tools/publish_measurements.py --run <run id> --readme README.md --measurements docs/measurements.md
# From reports measured on a machine you name, into a block <!-- measurements:local:begin/end -->
# that you add where the tables should go:
tools/publish_measurements.py --block local --where "<machine>" --measurements docs/measurements.md gcc.json
```

## From CI

<!-- measurements:ci:begin -->
Measured by `tools/compare_caches.py`: CI run [46192430739](https://github.com/ambroise-leclerc/cppmcache/actions/runs/46192430739) of commit `d0a37ab`, 2026-11-28, on GitHub's shared runners.

### Compiler cache comparison: cppmcache built with GCC 16.1 (ccache version 4.11.2)

cppmcache 0.1.3, ccache 4.11.2.

| Scenario | No cache | ccache | cppmcache |
|---|---:|---:|---:|
| Clean build, empty cache | 50.0 s (50.0–51.1) | 50.3 s (49.6–52.0), 0 hits, 1 miss, 39 not cached | 51.3 s (50.8–54.6), 0 hits, 40 misses |
| Clean build, populated cache | 49.9 s (49.8–50.0) | 49.0 s (48.9–50.7), 1 hit, 0 misses, 39 not cached | 5.8 s (5.8–5.9), 40 hits, 0 misses |
| Incremental build after a trailing comment in `src/cppmcache/Hash.cppm` | 29.8 s (29.0–30.3) | 29.6 s (29.3–30.0), 0 hits, 0 misses, 15 not cached | 3.4 s (3.3–3.5), 14 hits, 1 miss |
| Incremental build after reverting that edit | 29.9 s (29.7–29.9) | 30.1 s (29.2–30.7), 0 hits, 0 misses, 15 not cached | 0.6 s (0.6–0.6), 15 hits, 0 misses |
| Clean build of a second checkout, populated cache | – | 49.7 s (48.9–53.2), 1 hit, 0 misses, 39 not cached | 5.8 s (5.7–6.0), 40 hits, 0 misses |
| Clean build, empty local and remote caches | – | – | 53.1 s (50.0–53.7), 0 hits, 40 misses |
| Clean build, empty local cache, populated remote cache | – | – | 6.2 s (6.1–6.3), 40 hits, 0 misses |

Wall-clock time of `cmake --build`, median of 3 rounds, with the lowest and highest time in brackets: a difference within those ranges is not significant. “Not cached” counts compilations the tool passed straight to the compiler. “Build failed” means the build did not complete with that launcher; “–” that the scenario does not apply.

### Compiler cache comparison: cppmcache built with Clang 21 and libc++ (ccache version 4.9.1)

cppmcache 0.1.3, ccache 4.9.1.

| Scenario | No cache | ccache | cppmcache |
|---|---:|---:|---:|
| Clean build, empty cache | 27.1 s (26.6–27.2) | 27.3 s (27.3–27.7), 0 hits, 11 misses, 29 not cached | 28.4 s (28.3–29.1), 0 hits, 40 misses |
| Clean build, populated cache | 27.0 s (26.7–27.7) | 21.4 s (21.4–21.7), 11 hits, 0 misses, 29 not cached | 5.5 s (5.5–5.6), 40 hits, 0 misses |
| Incremental build after a trailing comment in `src/cppmcache/Hash.cppm` | 15.8 s (15.6–16.4) | 11.9 s (11.8–12.3), 8 hits, 0 misses, 7 not cached | 16.8 s (15.7–17.4), 0 hits, 15 misses |
| Incremental build after reverting that edit | 16.4 s (15.6–16.5) | 11.9 s (11.7–12.2), 8 hits, 0 misses, 7 not cached | 1.2 s (1.2–1.2), 15 hits, 0 misses |
| Clean build of a second checkout, populated cache | – | 21.3 s (21.1–22.0), 11 hits, 0 misses, 29 not cached | 5.5 s (5.4–5.6), 40 hits, 0 misses |
| Clean build, empty local and remote caches | – | – | 28.4 s (28.3–28.7), 0 hits, 40 misses |
| Clean build, empty local cache, populated remote cache | – | – | 6.4 s (6.4–6.4), 40 hits, 0 misses |

Wall-clock time of `cmake --build`, median of 3 rounds, with the lowest and highest time in brackets: a difference within those ranges is not significant. “Not cached” counts compilations the tool passed straight to the compiler. “Build failed” means the build did not complete with that launcher; “–” that the scenario does not apply.

### Compiler cache comparison: cppmcache built on macOS with Clang 21 and libc++ (ccache version 4.14.3)

cppmcache 0.1.3, ccache 4.14.3.

| Scenario | No cache | ccache | cppmcache |
|---|---:|---:|---:|
| Clean build, empty cache | 31.4 s (30.5–31.8) | 35.7 s (34.0–47.2), 0 hits, 11 misses, 29 not cached | 31.9 s (30.8–47.4), 0 hits, 40 misses |
| Clean build, populated cache | 30.5 s (30.2–31.1) | 32.1 s (31.3–51.8), counts vary | 7.6 s (7.3–9.3), 40 hits, 0 misses |
| Incremental build after a trailing comment in `src/cppmcache/Hash.cppm` | 22.1 s (18.0–23.0) | 19.0 s (18.1–29.1), 0 hits, 8 misses, 7 not cached | 18.7 s (16.9–24.1), 0 hits, 15 misses |
| Incremental build after reverting that edit | 21.8 s (21.2–22.7) | 19.0 s (17.4–19.8), counts vary | 1.3 s (1.3–1.9), 15 hits, 0 misses |
| Clean build of a second checkout, populated cache | – | 30.6 s (29.4–39.7), 1 hit, 10 misses, 29 not cached | 7.8 s (7.1–9.1), 40 hits, 0 misses |
| Clean build, empty local and remote caches | – | – | 33.3 s (33.2–45.6), 0 hits, 40 misses |
| Clean build, empty local cache, populated remote cache | – | – | 8.7 s (8.5–10.5), 40 hits, 0 misses |

Wall-clock time of `cmake --build`, median of 3 rounds, with the lowest and highest time in brackets: a difference within those ranges is not significant. “Not cached” counts compilations the tool passed straight to the compiler. “Build failed” means the build did not complete with that launcher; “–” that the scenario does not apply.

### Compiler cache comparison: cppmcache built with MSVC (ccache version 4.14.3)

cppmcache 0.1.3, ccache 4.14.3.

| Scenario | No cache | ccache | cppmcache |
|---|---:|---:|---:|
| Clean build, empty cache | 46.7 s (45.9–49.0) | 47.0 s (46.6–48.8), 0 hits, 40 misses | 46.3 s (45.8–51.1), 0 hits, 40 misses |
| Clean build, populated cache | 46.8 s (46.6–47.8) | 1.3 s (1.2–1.5), 40 hits, 0 misses | 3.3 s (3.2–3.5), counts vary |
| Incremental build after a trailing comment in `src/cppmcache/Hash.cppm` | 21.9 s (21.6–22.7) | build failed | 15.0 s (14.4–16.1), 6 hits, 9 misses |
| Incremental build after reverting that edit | 21.9 s (21.6–22.7) | build failed | 0.4 s (0.4–0.5), 15 hits, 0 misses |
| Clean build of a second checkout, populated cache | – | 47.4 s (46.5–50.7), 0 hits, 40 misses | 3.5 s (3.4–3.7), counts vary |
| Clean build, empty local and remote caches | – | – | 47.4 s (46.1–52.2), 0 hits, 40 misses |
| Clean build, empty local cache, populated remote cache | – | – | 4.2 s (3.9–4.9), counts vary |

Wall-clock time of `cmake --build`, median of 3 rounds, with the lowest and highest time in brackets: a difference within those ranges is not significant. “Not cached” counts compilations the tool passed straight to the compiler. “Build failed” means the build did not complete with that launcher; “–” that the scenario does not apply.

With ccache, the clean build served from the cache left 0 of the 29 module interfaces (BMIs) a compiling build writes.
<!-- measurements:ci:end -->

## MduX

[MduX](https://github.com/ambroise-leclerc/MduX), GCC 16.1, CMake 4.2, Ninja, 24 cores, Release
build: 343 translation units, 113 of them module interfaces. cppmcache is plugged in with
`-DENABLE_CACHE=OFF -DCMAKE_CXX_COMPILER_LAUNCHER=cppmcache`. ccache is absent from the table
because MduX's own launcher script keeps it away from module compilations, which here means all of
them. Each cell is a single run.

| Scenario                                                       | No cache | cppmcache            |
|----------------------------------------------------------------|---------:|----------------------|
| Full build, empty cache                                        |   75.5 s | 75.5 s (343 misses)  |
| Full build from an empty build directory, populated cache      |   75.5 s | 15.2 s (343 hits)    |
| Comment edited in `mdux/core/Units.cppm` (122 units re-run)    |   34.4 s | 1.8 s (121 hits)     |
| Line added at the top of the same file                         |        – | 35.0 s (122 misses)  |
| File restored                                                  |        – | 2.0 s (122 hits)     |

All 950 MduX tests pass on the build served entirely from the cache.

## Reading the tables

- **ccache and modules.** With GCC, ccache passes every unit that imports or provides a module
  straight to the compiler. With Clang it caches the units it can preprocess, and its hits after an
  interface edit are for units re-run because a BMI they import changed: its key does not include
  imported BMIs, so those objects come from the previous build.
- **ccache with MSVC.** ccache does cache module units with MSVC, but restores no BMI, and the
  build then fails as soon as a unit has to be compiled. See [below](#why-ccache-breaks-the-msvc-build).
- **Where cppmcache gains nothing:** the first build of anything (a miss costs a full compilation),
  and, with Clang and MSVC, the units downstream of an interface whose source changed in any way,
  because their BMI changes with it. With GCC, shifting the lines of an interface changes its BMI.

## Why ccache breaks the MSVC build

With MSVC, ccache caches every unit of this repository, module interfaces included, and its clean
build from a populated cache takes about a second. But it restores only the object files: in the
CI run above, that build left **none of the 29 BMIs** (`.ifc` files) that a build which compiles
writes, as the note under the MSVC table says. The build still completes, because no compiler runs.
As soon as one unit has to be compiled again, here the edited `Hash.cppm`, it imports modules
whose BMIs are not there, starting with `std`, and fails: names from `std` appear not to be
declared. Every later build fails the same way until the build directory is rebuilt from scratch.

The working explanation before these counts were taken was that the objects served by ccache no
longer matched the BMIs they had been compiled against. That may also happen, since ccache's key
contains no imported BMI, but it is not what breaks this build: the BMIs are simply missing.
