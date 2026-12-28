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
| Incremental build after a comment line inserted above the code | the same edit, which moves every line of a header |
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
which takes about an hour. With the input `webfront`, it compares cppmcache with sccache on WebFront, with GCC and
with MSVC, each round on a runner of its own; `--combine` below joins their reports. In the benchmarks of cppmcache itself and of MduX, `--check-cold` fails the job when the clean build with an
empty cache is slower through cppmcache than through ccache by more than the widest of the ranges,
that of the build with no launcher included, and more than 2 % of ccache's median: three rounds on a
shared runner understate its noise. A regression smaller than that noise is therefore not seen.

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
# Rounds of one comparison, each measured by a job of its own:
tools/publish_measurements.py --combine --block webfront-gcc --where "<runners>" --measurements docs/measurements.md \
    round-1.json round-2.json round-3.json
# The block "mdux", and the chart of the README drawn from the same report:
tools/publish_measurements.py --block mdux --where "<machine>" --measurements docs/measurements.md \
    --chart docs/images/rebuild mdux.json
```

## From CI

<!-- measurements:ci:begin -->
Measured by `tools/compare_caches.py`: run [52302937886](https://github.com/ambroise-leclerc/cppmcache/actions/runs/52302937886) of commit `df9eae3`, 2026-12-28, on GitHub's shared runners.

### Compiler cache comparison: cppmcache built with GCC 16.1 (ccache version 4.11.2)

cppmcache 0.8.0, ccache 4.11.2.

| Scenario | No cache | ccache | cppmcache |
|---|---:|---:|---:|
| Clean build, empty cache | 95.7 s (95.3–96.1) | 96.2 s (96.0–96.3), 0 hits, 3 misses, 53 not cached | 96.0 s (95.1–97.0), 0 hits, 56 misses |
| Clean build, populated cache | 94.9 s (94.8–95.2) | 91.4 s (90.7–91.6), 3 hits, 0 misses, 53 not cached | 12.6 s (12.5–12.7), 56 hits, 0 misses |
| Incremental build after a trailing comment in `src/cppmcache/Hash.cppm` | 56.5 s (56.5–57.0) | 56.7 s (56.5–56.8), 0 hits, 0 misses, 20 not cached | 3.0 s (2.9–3.0), 19 hits, 1 miss |
| Incremental build after reverting that edit | 56.7 s (56.5–57.0) | 56.9 s (56.5–56.9), 0 hits, 0 misses, 20 not cached | 0.3 s (0.3–0.3), 20 hits, 0 misses |
| Incremental build after a comment line inserted above the code of `src/cppmcache/Hash.cppm` | 56.7 s (56.5–56.9) | 56.7 s (56.6–56.9), 0 hits, 0 misses, 20 not cached | 56.8 s (56.7–56.9), 0 hits, 20 misses |
| Clean build of a second checkout, populated cache | – | 91.7 s (91.6–91.9), 3 hits, 0 misses, 53 not cached | 12.8 s (12.7–13.0), 56 hits, 0 misses |
| Clean build, empty local and remote caches | – | – | 96.6 s (96.2–96.8), 0 hits, 56 misses |
| Clean build, empty local cache, populated remote cache | – | – | 12.9 s (12.8–13.0), 56 hits, 0 misses |

Wall-clock time of `cmake --build`, median of 3 rounds, with the lowest and highest time in brackets: a difference within those ranges is not significant. “Not cached” counts compilations the tool passed straight to the compiler. “Build failed” means the build did not complete with that launcher; “–” that the scenario does not apply.

Remote scenarios: the test server on this machine over http, no proxy, uncompressed uploads.

Size of the cache after the first build: ccache 6 MiB, cppmcache 19 MiB.

Time of cppmcache itself, from `CPPMCACHE_LOG`, in the round of median time: the time of each call minus that of the compiler, summed over the calls, and the phases it went to, in seconds.

| Scenario | Calls | Own time | Per call | Phases |
|---|---:|---:|---:|---|
| Clean build, empty cache | 56 | 2.02 s | 36.1 ms | inputs 0.55, key 0.08, prepare 0.05, shadows 0.62, store 0.72 |
| Clean build, populated cache | 56 | 0.98 s | 17.4 ms | fetch 0.05, key 0.02, match 0.71, restore 0.18 |
| Incremental build after a trailing comment in `src/cppmcache/Hash.cppm` | 20 | 0.13 s | 6.5 ms | fetch 0.01, key 0.01, match 0.08, restore 0.04 |
| Incremental build after reverting that edit | 20 | 0.12 s | 6.2 ms | fetch 0.01, match 0.08, restore 0.03 |
| Incremental build after a comment line inserted above the code of `src/cppmcache/Hash.cppm` | 20 | 0.14 s | 6.9 ms | inputs 0.01, key 0.01, match 0.01, prepare 0.01, shadows 0.01, store 0.09 |
| Clean build of a second checkout, populated cache | 56 | 1.35 s | 24.0 ms | fetch 0.05, key 0.07, match 1.06, restore 0.16 |
| Clean build, empty local and remote caches | 56 | 2.51 s | 44.9 ms | inputs 0.58, key 0.09, prepare 0.03, remote 0.18, shadows 0.57, store 0.64, upload 0.43 |
| Clean build, empty local cache, populated remote cache | 56 | 2.70 s | 48.3 ms | fetch 2.23, key 0.08, remote 0.24, restore 0.15 |

### Compiler cache comparison: cppmcache built with Clang 21 and libc++ (ccache version 4.9.1)

cppmcache 0.8.0, ccache 4.9.1.

| Scenario | No cache | ccache | cppmcache |
|---|---:|---:|---:|
| Clean build, empty cache | 42.9 s (41.8–43.4) | 42.3 s (42.3–42.5), 0 hits, 19 misses, 37 not cached | 41.8 s (41.3–43.8), 0 hits, 56 misses |
| Clean build, populated cache | 42.9 s (42.7–43.5) | 33.5 s (32.6–33.9), 19 hits, 0 misses, 37 not cached | 4.6 s (4.6–4.9), 56 hits, 0 misses |
| Incremental build after a trailing comment in `src/cppmcache/Hash.cppm` | 24.9 s (24.2–26.4) | 20.5 s (20.1–21.1), 10 hits, 0 misses, 10 not cached | 24.7 s (24.4–25.0), 0 hits, 20 misses |
| Incremental build after reverting that edit | 25.2 s (24.5–25.5) | 20.5 s (20.5–21.3), 10 hits, 0 misses, 10 not cached | 0.4 s (0.4–0.4), 20 hits, 0 misses |
| Incremental build after a comment line inserted above the code of `src/cppmcache/Hash.cppm` | 24.5 s (24.2–26.6) | 20.7 s (20.2–21.7), 10 hits, 0 misses, 10 not cached | 24.7 s (24.4–25.0), 0 hits, 20 misses |
| Clean build of a second checkout, populated cache | – | 32.9 s (30.9–33.9), 19 hits, 0 misses, 37 not cached | 39.5 s (38.7–40.5), 3 hits, 53 misses |
| Clean build, empty local and remote caches | – | – | 42.2 s (41.7–44.3), 0 hits, 56 misses |
| Clean build, empty local cache, populated remote cache | – | – | 5.0 s (5.0–5.2), 56 hits, 0 misses |

Wall-clock time of `cmake --build`, median of 3 rounds, with the lowest and highest time in brackets: a difference within those ranges is not significant. “Not cached” counts compilations the tool passed straight to the compiler. “Build failed” means the build did not complete with that launcher; “–” that the scenario does not apply.

Remote scenarios: the test server on this machine over http, no proxy, uncompressed uploads.

Size of the cache after the first build: ccache 1 MiB, cppmcache 64 MiB.

Time of cppmcache itself, from `CPPMCACHE_LOG`, in the round of median time: the time of each call minus that of the compiler, summed over the calls, and the phases it went to, in seconds.

| Scenario | Calls | Own time | Per call | Phases |
|---|---:|---:|---:|---|
| Clean build, empty cache | 56 | 2.42 s | 43.2 ms | inputs 0.61, key 0.10, prepare 0.03, shadows 0.70, store 0.98 |
| Clean build, populated cache | 56 | 1.69 s | 30.2 ms | fetch 0.10, key 0.06, match 1.18, restore 0.34 |
| Incremental build after a trailing comment in `src/cppmcache/Hash.cppm` | 20 | 0.23 s | 11.3 ms | inputs 0.01, key 0.01, prepare 0.01, store 0.19 |
| Incremental build after reverting that edit | 20 | 0.45 s | 22.6 ms | fetch 0.01, key 0.02, match 0.26, restore 0.15 |
| Incremental build after a comment line inserted above the code of `src/cppmcache/Hash.cppm` | 20 | 0.25 s | 12.4 ms | inputs 0.01, key 0.01, prepare 0.01, store 0.22 |
| Clean build of a second checkout, populated cache | 56 | 1.47 s | 26.2 ms | fetch 0.01, inputs 0.05, key 0.07, match 0.25, prepare 0.03, shadows 0.14, store 0.91 |
| Clean build, empty local and remote caches | 56 | 3.19 s | 56.9 ms | inputs 0.42, key 0.14, prepare 0.02, remote 0.19, shadows 0.48, store 1.09, upload 0.86 |
| Clean build, empty local cache, populated remote cache | 56 | 4.04 s | 72.2 ms | fetch 3.57, key 0.12, remote 0.16, restore 0.20 |

### Compiler cache comparison: cppmcache built on macOS with Clang 21 and libc++ (ccache version 4.14.4)

cppmcache 0.8.0, ccache 4.14.4.

| Scenario | No cache | ccache | cppmcache |
|---|---:|---:|---:|
| Clean build, empty cache | 57.1 s (50.1–58.9) | 49.9 s (47.7–52.4), 0 hits, 19 misses, 37 not cached | 51.8 s (46.1–55.6), 0 hits, 56 misses |
| Clean build, populated cache | 51.4 s (45.6–57.5) | 43.3 s (43.2–51.2), counts vary | 8.5 s (6.7–9.1), 56 hits, 0 misses |
| Incremental build after a trailing comment in `src/cppmcache/Hash.cppm` | 28.5 s (26.6–36.5) | 29.4 s (23.6–33.0), 0 hits, 10 misses, 10 not cached | 30.1 s (27.9–31.2), 0 hits, 20 misses |
| Incremental build after reverting that edit | 34.4 s (26.7–36.4) | 22.0 s (18.6–28.6), 10 hits, 0 misses, 10 not cached | 0.6 s (0.6–0.8), 20 hits, 0 misses |
| Incremental build after a comment line inserted above the code of `src/cppmcache/Hash.cppm` | 34.2 s (32.3–34.4) | 30.5 s (25.7–31.1), 0 hits, 10 misses, 10 not cached | 32.4 s (25.7–44.4), 0 hits, 20 misses |
| Clean build of a second checkout, populated cache | – | 44.0 s (38.6–49.6), 3 hits, 16 misses, 37 not cached | 56.2 s (46.2–58.2), 3 hits, 53 misses |
| Clean build, empty local and remote caches | – | – | 57.9 s (48.3–58.6), 0 hits, 56 misses |
| Clean build, empty local cache, populated remote cache | – | – | 8.4 s (7.2–8.7), 56 hits, 0 misses |

Wall-clock time of `cmake --build`, median of 3 rounds, with the lowest and highest time in brackets: a difference within those ranges is not significant. “Not cached” counts compilations the tool passed straight to the compiler. “Build failed” means the build did not complete with that launcher; “–” that the scenario does not apply.

Remote scenarios: the test server on this machine over http, no proxy, uncompressed uploads.

Size of the cache after the first build: ccache 7 MiB, cppmcache 122 MiB.

Time of cppmcache itself, from `CPPMCACHE_LOG`, in the round of median time: the time of each call minus that of the compiler, summed over the calls, and the phases it went to, in seconds.

| Scenario | Calls | Own time | Per call | Phases |
|---|---:|---:|---:|---|
| Clean build, empty cache | 56 | 3.41 s | 60.8 ms | inputs 1.16, key 0.26, prepare 0.02, shadows 1.03, store 0.93 |
| Clean build, populated cache | 56 | 2.49 s | 44.5 ms | fetch 0.06, key 0.15, match 2.08, restore 0.04 |
| Incremental build after a trailing comment in `src/cppmcache/Hash.cppm` | 20 | 0.37 s | 18.4 ms | inputs 0.04, key 0.05, match 0.01, prepare 0.03, shadows 0.01, store 0.23 |
| Incremental build after reverting that edit | 20 | 0.45 s | 22.6 ms | key 0.03, match 0.40, restore 0.01 |
| Incremental build after a comment line inserted above the code of `src/cppmcache/Hash.cppm` | 20 | 0.34 s | 17.2 ms | inputs 0.03, key 0.04, match 0.01, prepare 0.01, store 0.24 |
| Clean build of a second checkout, populated cache | 56 | 2.00 s | 35.7 ms | fetch 0.01, inputs 0.12, key 0.20, match 0.60, prepare 0.03, shadows 0.23, store 0.80 |
| Clean build, empty local and remote caches | 56 | 5.01 s | 89.5 ms | inputs 1.81, key 0.27, prepare 0.05, remote 0.14, shadows 1.13, store 1.16, upload 0.44 |
| Clean build, empty local cache, populated remote cache | 56 | 5.20 s | 92.9 ms | fetch 4.68, key 0.22, remote 0.23, restore 0.04 |

### Compiler cache comparison: cppmcache built with MSVC (ccache version 4.14.4)

cppmcache 0.8.0, ccache 4.14.4.

| Scenario | No cache | ccache | cppmcache |
|---|---:|---:|---:|
| Clean build, empty cache | 138.8 s (126.2–147.0) | 127.4 s (126.2–127.7), 0 hits, 3 misses, 53 not cached | 127.7 s (126.6–128.0), 0 hits, 56 misses |
| Clean build, populated cache | 126.1 s (125.3–138.4) | 121.6 s (120.0–121.6), 3 hits, 0 misses, 53 not cached | 10.9 s (10.7–11.1), 56 hits, 0 misses |
| Incremental build after a trailing comment in `src/cppmcache/Hash.cppm` | 64.4 s (64.1–65.4) | 65.2 s (64.9–65.9), 0 hits, 0 misses, 20 not cached | 45.8 s (45.2–45.9), 8 hits, 12 misses |
| Incremental build after reverting that edit | 64.3 s (63.5–64.5) | 64.5 s (64.0–64.7), 0 hits, 0 misses, 20 not cached | 1.2 s (1.1–1.2), 20 hits, 0 misses |
| Incremental build after a comment line inserted above the code of `src/cppmcache/Hash.cppm` | 64.4 s (64.2–66.8) | 64.8 s (64.1–64.8), 0 hits, 0 misses, 20 not cached | 45.6 s (45.4–45.8), 8 hits, 12 misses |
| Clean build of a second checkout, populated cache | – | 126.9 s (126.8–127.0), 0 hits, 3 misses, 53 not cached | 10.7 s (10.6–10.9), 56 hits, 0 misses |
| Clean build, empty local and remote caches | – | – | 128.0 s (127.0–128.2), 0 hits, 56 misses |
| Clean build, empty local cache, populated remote cache | – | – | 11.6 s (11.5–11.8), 56 hits, 0 misses |

Wall-clock time of `cmake --build`, median of 3 rounds, with the lowest and highest time in brackets: a difference within those ranges is not significant. “Not cached” counts compilations the tool passed straight to the compiler. “Build failed” means the build did not complete with that launcher; “–” that the scenario does not apply.

Remote scenarios: the test server on this machine over http, no proxy, uncompressed uploads.

Size of the cache after the first build: ccache 1 MiB, cppmcache 20 MiB.

Time of cppmcache itself, from `CPPMCACHE_LOG`, in the round of median time: the time of each call minus that of the compiler, summed over the calls, and the phases it went to, in seconds.

| Scenario | Calls | Own time | Per call | Phases |
|---|---:|---:|---:|---|
| Clean build, empty cache | 56 | 4.75 s | 84.9 ms | inputs 1.66, key 0.24, prepare 0.08, shadows 1.13, store 1.61 |
| Clean build, populated cache | 56 | 1.96 s | 35.0 ms | fetch 0.08, key 0.20, match 0.79, restore 0.86 |
| Incremental build after a trailing comment in `src/cppmcache/Hash.cppm` | 20 | 0.36 s | 17.9 ms | inputs 0.02, key 0.06, match 0.01, prepare 0.02, restore 0.04, shadows 0.01, store 0.20 |
| Incremental build after reverting that edit | 20 | 0.23 s | 11.5 ms | fetch 0.01, key 0.07, match 0.02, restore 0.12 |
| Incremental build after a comment line inserted above the code of `src/cppmcache/Hash.cppm` | 20 | 0.36 s | 18.2 ms | inputs 0.02, key 0.06, match 0.01, prepare 0.02, restore 0.04, shadows 0.01, store 0.20 |
| Clean build of a second checkout, populated cache | 56 | 2.50 s | 44.6 ms | fetch 0.14, key 0.23, match 1.26, restore 0.83 |
| Clean build, empty local and remote caches | 56 | 14.43 s | 257.6 ms | inputs 1.60, key 0.24, prepare 0.10, remote 9.34, shadows 0.78, store 1.42, upload 0.90 |
| Clean build, empty local cache, populated remote cache | 56 | 7.43 s | 132.7 ms | fetch 4.84, key 0.27, remote 1.55, restore 0.72 |
<!-- measurements:ci:end -->

## MduX

[MduX](https://github.com/ambroise-leclerc/MduX) is a larger project made of modules. cppmcache is
plugged in with `-DENABLE_CACHE=OFF -DCMAKE_CXX_COMPILER_LAUNCHER=cppmcache`, the first option
keeping MduX's own cache script out of the way:

```sh
tools/compare_caches.py --source <MduX> --work <work> --cppmcache <cppmcache> \
    --edit include/mdux/core/Units.cppm --cmake-arg=-DCMAKE_CXX_COMPILER=g++ --cmake-arg=-DENABLE_CACHE=OFF \
    --skip-scenario relocated --skip-scenario remote-cold --skip-scenario remote-warm --runs 3
```

<!-- measurements:mdux:begin -->
Measured by `tools/compare_caches.py`: an AMD Ryzen 9 3900X (12 cores, 24 threads), Ubuntu 26.04, 2026-12-15.

### Compiler cache comparison: MduX at 57a7d1d, GCC 16.1

cppmcache 0.5.1, ccache 4.12.3.

| Scenario | No cache | ccache | cppmcache |
|---|---:|---:|---:|
| Clean build, empty cache | 58.3 s (57.1–63.0) | 59.5 s (58.3–60.4), 0 hits, 0 misses, 336 not cached | 58.6 s (57.8–59.7), 0 hits, 336 misses |
| Clean build, populated cache | 60.9 s (58.6–63.4) | 59.9 s (57.5–60.2), 0 hits, 0 misses, 336 not cached | 6.2 s (6.2–6.5), 336 hits, 0 misses |
| Incremental build after a trailing comment in `include/mdux/core/Units.cppm` | 29.9 s (28.5–30.7) | 30.6 s (29.3–30.7), 0 hits, 0 misses, 125 not cached | 1.7 s (1.6–1.7), 124 hits, 1 miss |
| Incremental build after reverting that edit | 29.1 s (28.8–29.1) | 29.4 s (28.4–29.4), 0 hits, 0 misses, 125 not cached | 1.7 s (1.6–1.7), 125 hits, 0 misses |

Wall-clock time of `cmake --build`, median of 3 rounds, with the lowest and highest time in brackets: a difference within those ranges is not significant. “Not cached” counts compilations the tool passed straight to the compiler. “Build failed” means the build did not complete with that launcher; “–” that the scenario does not apply.
<!-- measurements:mdux:end -->

In an earlier single run, on 343 units, a line added at the top of the same file, which changes its
BMI with GCC, recompiled 122 units in 35.0 s; and all 950 tests of MduX passed on a build served
entirely from the cache.

## Projects by other people

Three projects that the author of cppmcache had no part in, built on 2026-12-23 with the released
cppmcache 0.8.0 (Linux x86_64) on a Ryzen 9 3900X, 24 jobs, in an Ubuntu 26.04 container with
CMake 4.3.6 and Clang 23.1.9. Their sources were not changed.

| Project | Commit | Units | Module units | Build | Standard library | Tests |
|---|---|---:|---:|---|---|---:|
| [bounded-integer](https://github.com/davidstone/bounded-integer) | `d3de60e` | 496 | most of them | Debug, address and undefined sanitizers | libstdc++ 16 | 4 |
| [mp-units](https://github.com/mpusz/mp-units), with its modules | `34cd5d8` | 293 | a few | Release | libc++ | 132 |
| [redumper](https://github.com/superg/redumper) | `5ed2960` | 174 | most of them | Release | libstdc++ 16 | 372 |

Each was built twice without a launcher, which showed that its objects are reproducible, then through
cppmcache from an empty cache, and from an empty build directory with the cache just filled. A comment
was then appended to an interface and to a header, and removed. **After every build, each object had
the bytes of the one that the compiler alone produces, and every test passed on the build served from
the cache.** One run of each: the times show the order of magnitude, not differences of a few per cent.

| Build | bounded-integer | mp-units | redumper |
|---|---:|---:|---:|
| No launcher | 30.9 s | 93.5 s | 170.4 s |
| Empty cache | 37.1 s | 98.5 s | 176.7 s |
| Populated cache | **4.6 s** | **4.5 s** | **10.4 s** |
| … hits, misses, not cached | 462, 0, 34 | 293, 0, 0 | 147, 5, 22 |
| Comment in an interface, units compiled again | 309 | 50 | 74 |
| … and removed | 1.6 s, 309 hits | 1.6 s, 50 hits | 2.2 s, 74 hits |
| Comment in a header, units compiled again | 327 | 196 | 127 of 129 |
| … and removed | 1.9 s, 327 hits | 2.7 s, 196 hits | 4.4 s, 120 hits, 9 compiled |

The files edited are `source/bounded/cast.cpp` and `source/test_assert.hpp`,
`src/core/mp-units-core.cpp` and `framework/quantity.h`, `common.ixx` and `utils/throw_line.hh`. With
Clang, an edit that changes the length of an interface changes its BMI, so its importers are compiled
again.

What was not cached, or missed, is safe but avoidable, and has an issue each:

- the 17 units of redumper that include GoogleTest, which gives `__has_include` another name
  ([#193](https://github.com/ambroise-leclerc/cppmcache/issues/193));
- 10 units of redumper in the first build, compiled while Ninja wrote to the build directory, which is
  one of their include directories. The next build stored 5 of them, and refused 5 again
  ([#194](https://github.com/ambroise-leclerc/cppmcache/issues/194));
- the 34 units of doctest in bounded-integer, compiled with `-std=c++11`, which enables trigraphs
  ([#195](https://github.com/ambroise-leclerc/cppmcache/issues/195)).

**The cost of an empty cache** is 6 s of 31 for bounded-integer: 462 small units that compile fast, on
which the time that cppmcache adds to each weighs more.

**Not covered.** GCC: of these projects, none builds with GCC 16.1, with or without cppmcache: it stops
in the sources of bounded-integer and redumper, and on the modules of mp-units with `recursive lazy
load`. MSVC was not tried. These are single trials: no outside project uses cppmcache in its CI yet
([#111](https://github.com/ambroise-leclerc/cppmcache/issues/111)).

## Remote cache across a network

MduX at commit `57a7d1d`, GCC 16.1, Release, 336 units, built on one Linux machine with 24 cores
against a bazel-remote on the same machine (the image CI uses), measured on 2026-12-01 with

```sh
tools/compare_caches.py --source <MduX> --work <work> --cppmcache <cppmcache> \
    --edit include/mdux/core/Units.cppm --cmake-arg=-DCMAKE_CXX_COMPILER=g++ --cmake-arg=-DENABLE_CACHE=OFF \
    --skip none --skip ccache --skip-scenario edit --skip-scenario revert --skip-scenario relocated \
    --remote-server bazel-remote --remote-tls [--remote-delay-ms D --remote-bandwidth-mbit B] [--remote-compression] \
    --runs 3 --profile
```

The network is a model: `tools/latency_proxy.py` delays every byte by D milliseconds each way,
the TCP handshake included, and shares B Mbit/s each way between all connections. It has no
packet loss and no congestion control, so a real link of the same latency and bandwidth may do
worse. Each cell is the median of 3 rounds, with the lowest and highest in brackets. "Before" is
the client of 0.4 with TLS; "after" adds pipelined requests, zstd and `TCP_NODELAY`, with
`CPPMCACHE_REMOTE_COMPRESSION=zstd`.

| Link (round trip, bandwidth) | Clean build, empty local and remote caches | Clean build, empty local cache, populated remote cache |
|---|---:|---:|
| same machine, before | 55.2 s (54.2–55.4) | 6.6 s (6.6–6.7) |
| same machine, after | 54.0 s (54.0–54.9) | 6.5 s (6.4–6.5) |
| 20 ms, 100 Mbit/s, before | 56.1 s (55.2–57.2) | 11.7 s (11.6–12.0) |
| 20 ms, 100 Mbit/s, after | 55.0 s (55.0–55.5) | 8.2 s (8.0–8.4) |
| 60 ms, 50 Mbit/s, before | 61.6 s (61.5–63.4) | 19.9 s (19.8–20.1) |
| 60 ms, 50 Mbit/s, after | 56.2 s (55.4–57.6) | 12.3 s (12.0–12.6) |

For reference, the same build takes 53–54 s with an empty local cache and no remote one, and
6.0–6.2 s from a populated local cache. What the measurements showed, and what was done:

- **Uploads cost little wall-clock time.** A miss of the first build waits for its uploads, but
  24 compilations run at once and the compiler dominates: the remote cache adds 1 to 2 s to a
  build of about 54 s even at 60 ms. Uploading in the background, after the compilation has
  returned, would save at most that, at the price of uploads that a CI job could end before they
  are done; it was not done.
- **Bandwidth limits a build served by the remote cache.** The results of MduX weigh 71 MB, 13.5
  MB once compressed with zstd: at 50 Mbit/s the transfer alone takes 11 s uncompressed. Content
  blobs are now asked for compressed, which bazel-remote serves from what it stores compressed
  anyway, and can be uploaded compressed.
- **Round trips.** Before, a miss made nine requests one after the other, a hit five. Requests now
  go in pipelined batches: a miss publishes in four round trips. The time of cppmcache spent
  uploading fell by 30 to 40 %, which a parallel build mostly hid already.
- **TLS cost 40 ms per request.** TLS wrote a request in two records, and Nagle's algorithm held
  the second back until the server's delayed acknowledgement: 53 ms per call on the same machine,
  15 ms with `TCP_NODELAY`.
- **A connection per compilation.** At 60 ms a hit still spends about 290 ms talking to the server:
  the TCP and TLS handshakes, then the manifest, then the result, each one round trip, then the
  outputs. A local daemon that kept connections open would save the two handshakes, about 120 ms
  per call at 60 ms, which spread over 24 parallel compilations is about 2 s of the 12.3 s above.
  That is worth less than its cost (a process to start, find and stop, on three platforms) for
  now; HTTP/2 or gRPC (#19) does not change it, since each compilation is still its own process.

### The remote phase on Windows

On the Windows CI runner the remote phase of a compilation that misses took about 220 ms (9.6 s
for 43 compilations) where the issue measured 0.08 to 0.14 s on Linux and about 0.14 s on macOS, and TCP_NODELAY
(#78) changed nothing there. `tools/probe_remote_latency.py` shows that the network is not the
reason: on that runner a GET or a PUT of the test server costs 0.1 to 0.3 ms, Nagle's algorithm
or not, and in the integration test the remote phase of cppmcache, connection included, is 2 to
3 ms. The 15 ms that the probe measures for a connection made right after another was closed
does not show in cppmcache's own figures.

What differs in the benchmark is that the compilers keep every core busy. A process that waits
for the network becomes ready when the answer arrives, then waits for a core, and Windows
hands cores out in quanta of about 15 ms: each of the round trips of a lookup can cost a quantum
for the client and for the server. A hit, when little else runs, spends 23 ms in the remote phase
(1.1 s for 47 compilations). Running the benchmark's test server above normal priority brought
the misses from 9.6 s for 43 compilations to 7.2 s for 47 (154 ms each, one run of each: not a
result to rely on to the percent). The rest is the client waiting for its own turn, which
no server can shorten; fewer round trips in a lookup would be what shortens it.

### Over a real link

The model above leaves out loss, congestion control and jitter. To measure a real link, start a
bazel-remote on another host (a cloud instance, an office server), then, from the machine that
builds:

```sh
export CPPMCACHE_REMOTE_USER=... CPPMCACHE_REMOTE_PASSWORD=...   # if the server asks for them
tools/compare_caches.py --source <MduX> --work <work> --cppmcache <cppmcache> \
    --edit include/mdux/core/Units.cppm --cmake-arg=-DCMAKE_CXX_COMPILER=g++ --cmake-arg=-DENABLE_CACHE=OFF \
    --skip none --skip ccache --skip-scenario edit --skip-scenario revert --skip-scenario relocated \
    --remote-url https://cache.example.com:8443 [--remote-ca-cert ca.pem] \
    --remote-reset-command "ssh cache.example.com sudo /usr/local/bin/reset-bazel-remote" \
    [--remote-compression] --runs 3 --profile
```

`--remote-url` also takes `grpc://` and `grpcs://`. The reset command is required, and it must leave the server
empty (stop bazel-remote, delete its cache directory, start it again: restarting a container keeps
its volume): the remote-cold scenario is only a cold one if nothing was stored by an earlier round
or by another client.
The report states the round trip, measured as the median time of 20 TCP connections to the server,
which is what to write next to a row of the table, with the machine, the kind of link (home
connection, office network, VPN) and its bandwidth, which the script cannot measure. A row from a
real link replaces none of the rows of the model: it sits beside them.

To let one machine fill the server and another read it, run the script on both, one after the other,
with the same compiler, the same `--work` and the options above:

```sh
# On the first machine: it empties the server, then measures the build that fills it.
tools/compare_caches.py ... --remote-url <URL> --remote-reset-command "<command>" --remote-role fill
# On the second one: it measures the build that the server serves, and publishes nothing.
tools/compare_caches.py ... --remote-url <URL> --remote-role read --runs 3
```

The same `--work`, because the dependencies that CPM fetches lie outside `CPPMCACHE_BASEDIR`, and are
part of the key by their absolute path. The report of the second machine gives the reason of each miss.

### Between two machines

The Benchmark workflow measures what one machine gets from another. A first runner of GitHub fills a
bazel-remote; a second one, which has built nothing, serves the directory of that server to its own
builds. Each compiles this repository without its tests, with the `gcc:16.1.0` image, in the same
directory. In [run 51203342835](https://github.com/ambroise-leclerc/cppmcache/actions/runs/51203342835), 2026-12-23:

| Machine | Scenario | Time | Hits | Misses |
|---|---|---:|---:|---:|
| first | Clean build, empty local and remote caches | 59.2 s, one run | 0 | 25 |
| second | Clean build, empty cache | 67.6 s (67.3–67.8) | 0 | 25 |
| second | Clean build, empty local cache, populated remote cache | 12.5 s (12.4–12.7) | 25 | 0 |

The second runner got every result from the first. **The network is not measured here**: the server
moved with its directory, and answered on the loopback of each machine. The measurement over a real
link, as above, is still to be made ([#112](https://github.com/ambroise-leclerc/cppmcache/issues/112)).

What has to be equal on both sides is the compiler, compared by its content
(`CPPMCACHE_COMPILERCHECK=content`, which the script sets), and every path outside `CPPMCACHE_BASEDIR`.
With another `--work`, on two containers of one machine, 22 of the 25 units missed: the dependencies
that CPM fetches were at another path.

## Reading the tables

- **ccache and modules.** With GCC, ccache passes every unit that imports or provides a module
  straight to the compiler. With Clang it caches the units it can preprocess. Up to 4.13 its key did
  not include the BMIs named by `-fmodule-file=`, so its hits after an interface edit could be
  objects of the previous build; ccache 4.14 hashes them. The Linux jobs above use the ccache of
  their distribution, 4.11.2 and 4.9.1: the versions are written above each table.
- **ccache with MSVC.** Since 4.14.4, ccache passes to the compiler the commands that produce or
  consume a module. Earlier versions cached them and broke the build
  ([below](#how-ccache-used-to-break-the-msvc-build)).
- **What is left of a clean build from a populated cache.** The C files of the bundled zstd go
  straight to the compiler, with every launcher: the script sets `CMAKE_CXX_COMPILER_LAUNCHER` only.
  The tables above say 0.8.0, the version that the commit measured still bore, but it has the sources
  of 1.0.0-rc.1. Up to 0.5.2, one unit of 47 was compiled again as well, `RemoteTransport.cpp`, refused as
  `input changed during the compilation` because the build wrote to the top of the build directory
  while it was compiled ([#99](https://github.com/ambroise-leclerc/cppmcache/issues/99)). On a
  Ryzen 9 3900X with GCC 16.1, medians of 3 rounds, fixing that took the rebuild from 13.1 s
  (12.8–13.2) to 10.0 s (9.8–10.0); zstd's slowest file alone takes 9.7 s of them. The runners differ
  from one run to the next, so the times of two runs do not measure the fix. Version 0.2.0,
  which had neither zstd nor that refusal, rebuilt in 0.7 to 1.8 s
  ([run 46272711849](https://github.com/ambroise-leclerc/cppmcache/actions/runs/46272711849)).
- **A second checkout with GCC** depends on the version of CMake: the workflow uses 4.3.6, and up to
  4.2 nearly every unit misses (4.5 shares them again, with the workaround for `std`) ([usage.md](usage.md#gcc-checkouts-and-the-version-of-cmake)).
- **An empty cache with GCC.** The `--check-cold` test passed in the run above, 96.0 s with cppmcache
  against 96.2 s with ccache. It had failed on 2026-12-14, in
  [run 49212732620](https://github.com/ambroise-leclerc/cppmcache/actions/runs/49212732620): 76.8 s
  against 74.3 s, 3 % more. That was the noise of the runner: the build with no launcher took 76.6 s
  (74.7–79.2) in the same run, more than ccache too. The check now counts that range.
- **Where cppmcache gains nothing:** the first build of anything (a miss costs a full compilation),
  and, with Clang and MSVC, the units downstream of an interface whose source changed in any way,
  because their BMI changes with it. With GCC, shifting the lines of an interface changes its BMI.

## Hits of units that import `std` with debug information

With Clang and `-g`, the object of a unit records a digest of the sources of the modules it imports,
so cppmcache checks them on a hit: about a thousand files for `import std`. Until it marked them as
read only through the BMI, it also searched for files that could shadow each of them, which cost more
than the compilation.

A `main.cpp` of one `std::println`, `-g`, libc++'s `std` module precompiled beforehand, Homebrew
Clang 23.1.6 on macOS arm64 (Apple M2), times taken from the log of cppmcache:

| one call                     | before  | after   |
| ---------------------------- | ------: | ------: |
| compilation alone, on a miss |  0.31 s |  0.44 s |
| miss, everything included    |  2.97 s |  0.89 s |
| hit                          |  2.0 s  |  0.03 s |

The compilation itself did not change between the two builds: its two times show the variation of a
single run. The three hits measured after the first miss agree within 10%.

## Scans for module dependencies

One scan by Homebrew Clang 23.1.6 on macOS arm64 (Apple M2), alone, against a hit of the same scan
in cppmcache:

| unit                                                       |  scan |    hit |
| ---------------------------------------------------------- | ----: | -----: |
| no include                                                 | 47 ms |   3 ms |
| `<print>`, `<ranges>`, `<vector>`, `<map>`                 | 75 ms |  33 ms |
| the same, libc++ given with `-nostdinc++ -isystem`         | 85 ms | 415 ms |

In the last case, each directory of an `-isystem` tree counts as one of the project's, and the headers
are sought beside all of them. Caching that scan makes the build slower.

## How ccache used to break the MSVC build

ccache 4.14.4 fixed this ([ccache#1837](https://github.com/ccache/ccache/pull/1837)); what follows
was measured with 4.14.3, in
[run 46272711849](https://github.com/ambroise-leclerc/cppmcache/actions/runs/46272711849).

ccache cached every unit of this repository, module interfaces included, and its clean build from a
populated cache took about a second. But it restored only the object files, and none of the 30 BMIs
(`.ifc` files) that a build which compiles writes. The build still completed, because no compiler
ran. As soon as one unit had to be compiled again, here the edited `Hash.cppm`, it imported modules
whose BMIs were not there, starting with `std`, and failed. Every later build failed the same way
until the build directory was rebuilt from scratch.

## The time of a hit

Measured on 2026-12-17 on an AMD Ryzen 9 3900X (12 cores, Linux, CMake 4.2.3, Ninja), on ext4 and on XFS with
`reflink`, for [#169](https://github.com/ambroise-leclerc/cppmcache/issues/169). "Before" is commit `3c0766f`, "after"
the pull requests of that issue. The machine was a desktop that was not idle; "busy" adds 24 loops that keep every
hardware thread at work.

A cell is the median of 21 hits that follow one another, in milliseconds, and between brackets the part of the `match`
phase, which checks a recorded entry against the files on disk:

| Unit | File system, blobs | Before | After | Before, busy | After, busy |
|---|---|---:|---:|---:|---:|
| one function, no header (GCC 16.1) | ext4, zstd | 0.7 (0.2) | 0.6 (0.1) | 1.0 (0.2) | 0.9 (0.2) |
| `<print>`, `<regex>` and `<map>`, 290 headers (GCC) | ext4, zstd | 20.1 (18.9) | 2.8 (1.7) | 58.1 (55.4) | 7.4 (3.3) |
| the same | XFS, as they are | 21.4 (20.0) | 3.3 (1.9) | 62.7 (58.7) | 5.5 (3.1) |
| `import std` with `-g` (Clang 21, libc++) | ext4, zstd | 32.2 (27.9) | 10.3 (6.0) | 51.4 (43.2) | 15.8 (9.1) |
| the same | XFS, as they are | 34.8 (30.4) | 10.4 (6.1) | 85.5 (72.7) | 28.7 (15.6) |
| the `std` module, a BMI of 32 MB (GCC) | ext4, zstd | 78.7 (33.9) | 36.5 (3.2) | 145.2 (61.7) | 89.4 (7.4) |
| the same | ext4, as they are | 54.1 (34.0) | 26.9 (3.2) | 98.1 (56.6) | 58.1 (10.5) |
| the same | XFS, zstd | 70.2 (35.9) | 25.2 (3.2) | 147.5 (64.3) | 76.2 (7.5) |
| the same | XFS, as they are | 37.2 (35.1) | 4.9 (3.0) | 56.9 (53.9) | 7.4 (4.5) |

Where the time of the `std` module goes, on ext4 with zstd: `match` 33.9 → 3.2 ms, `fetch` 7.8 → 6.6 ms, `restore`
35.0 → 25.9 ms.

**What the `match` phase did.** For the unit of 290 headers, it opened some 600 memos, those of each header twice, and
asked the system for the state of 4700 paths, 2900 of them places where a header could shadow another, most in directories
that do not exist. [design.md](design.md#hashing-files) says what it files now.

**Whole builds.** Every object is a hit, built in a fresh directory each time (the objects only, 5 rounds, the two
versions alternating):

| Project | File system, blobs | | Build | Median hit | All hits of a build, added up |
|---|---|---|---:|---:|---:|
| MduX at `e59ab0d9`, 692 units with modules, GCC | ext4, zstd | before | 7.0 s (6.9–7.2) | 4.2 ms | 8.6 s |
| | | after | 6.9 s (6.7–7.2) | 3.8 ms | 5.8 s |
| | XFS, as they are | before | 7.2 s (7.1–7.3) | 3.8 ms | 8.7 s |
| | | after | 7.0 s (6.8–7.3) | 3.4 ms | 5.7 s |
| WebFront at `28b7c9aa` with its tests, 153 units without modules, Clang 21 | ext4, zstd | before | 11.8 s (11.6–40.1) | 494 ms | 91.0 s |
| | | after | 10.3 s (10.2–10.5) | 66 ms | 9.8 s |

WebFront names two libraries with `-isystem`, whose headers count as the project's and are sought beside every directory of
theirs that was read: the places where a header could shadow another are many, and most of a hit was working them
out. Its build takes longer than its hits because of one unit that does not compile here, and runs the compiler for 10 s
each time. The slowest build "before"
compiled 6 units that had been refused when the cache was filled.

MduX gains little. In a fresh directory its generated files have new dates, so that their digests are looked up one by
one, and with CMake 4.2 and GCC the BMI of `std` is built there without the launcher: the first units to import it each hash
its 32 MB. The 20 hits of a build whose `match` phase takes more than 40 ms, up to 168 ms, make 1.8 s of the 4.4 s that this
phase still takes. CMake 4.3 passes that BMI through the cache.

**What was not done, and why.**

- *Leaving very large blobs uncompressed.* For `std`, that would save 10 ms of 36 ms on ext4, and 20 ms on XFS, once per
  build, and 50 ms when pinned to one processor (75 ms against 24 ms). It costs 24 MB more in the cache for each variant of
  the BMI, half of what all of MduX takes, and the setup action downloads the cache in every job.
  `CPPMCACHE_COMPRESSION=none` remains for who prefers the time.
- *Restoring the outputs of one compilation side by side.* In MduX, no unit has two outputs above 2 MB, and the
  restorations of its 692 units take 0.5 s in all, spread over the jobs of the build.
- *A decompressor faster than zstd.* Not tried. On a machine with free processors, most of a restoration is the
  writing of the file, which no decompressor shortens, and it would add a dependency and compress less. With one processor it
  could win some of the 50 ms above, once per build.

## Against sccache, on a project without modules

Measured on 2026-12-27 on an Intel Core i7-8700 (6 cores, 12 threads) in WSL 2 (Ubuntu 26.10, 8 GB, ext4), for
[#204](https://github.com/ambroise-leclerc/cppmcache/issues/204), which found the warm build of
[WebFront](https://github.com/BareNative/WebFront) 17 to 55 % slower through cppmcache 0.8.0 than through sccache.
WebFront is at `96cecd3e`, built with GCC 16.1 and `-g`, without module scans. **Eight units of its tests**, not the
whole build, are compiled by their own commands one after the other: one group of a unity build, whose compilation takes
100 s, and seven units that take 3 to 53 s. sccache is the released 0.23.0; the settings are the defaults, with the base
directory of each tool set. "Now" is the pull requests of #204, based on `65a72af`.

A cell is the mean time of a hit over the eight units, in milliseconds, the last row excepted, which is the time of all:

| | cppmcache 0.8.0 | cppmcache now | sccache 0.23.0 |
|---|---:|---:|---:|
| First hit after the entry was made | 238 (227–290) | 42 (42–45) | not measured apart |
| Later hits | 36–38 | 36–39 | 34–47 |
| Later hits of the eight units, six at a time | 107–128 | 101–122 | 119–142 |

The first row is what cppmcache logs, which leaves out the start of the process: the median and the range of three
rounds, each from a copy of the cache as the compilations left it. The others are the ranges of five rounds of the three
tools in turn, from the start of the launcher to its end; the first round of cppmcache, which holds first hits, is left out
of the second row.

**The gap was the first hit**, which is what a rebuild after `ninja -t clean` consists of. Up to 0.8.0, an entry did not
say where a header could come to shadow another, and the first hit worked those places out again: its `match` phase
took 210 to 266 ms on average, and 500 ms for the unity group. They are now filed when the entry is stored
([#216](https://github.com/ambroise-leclerc/cppmcache/pull/216)), and that phase takes 23 to 24 ms.

**The target** is that a hit, the first included, costs no more than sccache's within the noise of the machine. It is met
here for later hits. The first one takes some milliseconds more than a later one, and was not compared with sccache's.

Two more things of that issue, on the units that compile in less than 15 s, each compiled once, then built again:

| Change | cppmcache now |
|---|---|
| Another checkout, with `-ffile-prefix-map=<checkout>=.` and no list of macros, though three of them hold a path of it | 6 hits of 6 |
| A comment appended to `WebFront.hpp`, then one reworded on its first line, with `CPPMCACHE_IGNORE_COMMENTS` | 6 hits of 6, twice |
| The same without the setting | 5 hits, and a miss of the unit that reads that header |

**What this does not say.** Nothing about MSVC, a whole build or the cost of a miss, which the next section measures, nor
about a remote cache; the rounds of a virtual machine on a desktop spread by a third.

### The whole build, on shared runners

Measured on 2026-12-28 with the pull requests of #204; the version printed below, 0.8.0, is the one they start from.
WebFront is at `41b4af85`, without module scans, and its 107 units are the tests and what they need. Both tools have their
base directories set, and GCC is given `-ffile-prefix-map=<checkout>=.`. cppmcache has no list of macros.

Each round is a job on a machine of its own, where the three launchers follow one another. The ranges are therefore mostly
those of the machines: the build with no cache takes 381 to 704 s with MSVC. Only a wide gap means something.

- **Clean builds, with an empty or a full cache, and the edit that moves every line**: no significant difference.
- **A comment appended to the central header**: with `CPPMCACHE_IGNORE_COMMENTS=1`, off by default, all 22 units hit with
  both compilers. sccache hits with GCC and misses with MSVC.
- **A second checkout**: with GCC, cppmcache compiles 10 units and sccache 105. With MSVC sccache compiles none, and
  **cppmcache is the slower one, by a factor of about six**: it compiles 10 units there too.

Most of those 10 are unity files, in which CMake writes the absolute path of each source: WebFront has 8 with GCC. A unit
that uses a macro holding a path of the project is compiled again too. `-DCMAKE_UNITY_BUILD_RELOCATABLE=ON` (CMake 4.0 or later) makes the paths relative: tried
with GCC on the i7-8700 above, on those 8 files alone and once, a second checkout then had 8 hits of 8. The tables are
without it.

**What a miss costs.** An earlier run of the same jobs ([GCC](https://github.com/ambroise-leclerc/cppmcache/actions/runs/52183419797), [MSVC](https://github.com/ambroise-leclerc/cppmcache/actions/runs/52184157226)), one round of each,
had the phase `shadows` at 58 and 84 s for the 107 units of the first build. The pull requests now bring it to 17 and 23 s
below, on other machines of the same kind. These are sums over calls that run four at a time.

<!-- measurements:webfront-gcc:begin -->
Measured by `tools/compare_caches.py`: GitHub's shared runners, one per round, in [run 52192501458](https://github.com/ambroise-leclerc/cppmcache/actions/runs/52192501458) of the Benchmark workflow.

### Compiler cache comparison: WebFront at 41b4af85, Debug, GCC 16.1

cppmcache 0.8.0, sccache 0.23.0.

| Scenario | No cache | sccache | cppmcache |
|---|---:|---:|---:|
| Clean build, empty cache | 747.7 s (651.5–767.0) | 785.0 s (674.7–794.1), 0 hits, 107 misses | 680.9 s (669.1–789.4), 0 hits, 107 misses |
| Clean build, populated cache | – | 13.7 s (11.6–14.0), 107 hits, 0 misses | 12.9 s (12.5–14.7), 107 hits, 0 misses |
| Incremental build after a trailing comment in `include/webfront/WebFront.hpp` | – | 22.5 s (20.9–25.7), 22 hits, 0 misses | 18.0 s (15.3–19.7), 22 hits, 0 misses |
| Incremental build after a comment line inserted above the code of `include/webfront/WebFront.hpp` | – | 460.4 s (398.5–478.4), 0 hits, 22 misses | 410.3 s (392.2–458.4), 0 hits, 22 misses |
| Clean build of a second checkout, populated cache | – | 750.0 s (674.9–821.0), 2 hits, 105 misses | 228.4 s (223.8–244.1), 97 hits, 10 misses |

Wall-clock time of `cmake --build`, median of 3 rounds, with the lowest and highest time in brackets: a difference within those ranges is not significant. “Not cached” counts compilations the tool passed straight to the compiler. “Build failed” means the build did not complete with that launcher; “–” that the scenario does not apply.

Size of the cache after the first build: sccache 288 MiB, cppmcache 313 MiB.

Settings of cppmcache besides its directory and base directory: `CPPMCACHE_IGNORE_COMMENTS=1`.

Time of cppmcache itself, from `CPPMCACHE_LOG`, in the round of median time: the time of each call minus that of the compiler, summed over the calls, and the phases it went to, in seconds.

| Scenario | Calls | Own time | Per call | Phases |
|---|---:|---:|---:|---|
| Clean build, empty cache | 107 | 32.37 s | 302.5 ms | inputs 1.51, key 0.28, prepare 0.03, shadows 17.24, store 13.31 |
| Clean build, populated cache | 107 | 5.72 s | 53.5 ms | fetch 0.52, key 0.03, match 2.79, restore 2.35 |
| Incremental build after a trailing comment in `include/webfront/WebFront.hpp` | 22 | 21.82 s | 992.0 ms | fetch 0.20, key 0.01, match 0.82, restore 15.50 |
| Incremental build after a comment line inserted above the code of `include/webfront/WebFront.hpp` | 22 | 14.34 s | 651.7 ms | inputs 0.35, key 0.01, match 0.29, prepare 0.01, shadows 6.77, store 6.90 |
| Clean build of a second checkout, populated cache | 107 | 20.23 s | 189.0 ms | fetch 1.49, inputs 0.28, key 0.29, match 12.40, restore 1.52, shadows 2.17, store 2.04 |
<!-- measurements:webfront-gcc:end -->

<!-- measurements:webfront-msvc:begin -->
Measured by `tools/compare_caches.py`: GitHub's shared runners, one per round, in [run 52192501458](https://github.com/ambroise-leclerc/cppmcache/actions/runs/52192501458) of the Benchmark workflow.

### Compiler cache comparison: WebFront at 41b4af85, /Od, MSVC 19.52

cppmcache 0.8.0, sccache 0.23.0.

| Scenario | No cache | sccache | cppmcache |
|---|---:|---:|---:|
| Clean build, empty cache | 499.3 s (380.5–704.4) | 487.9 s (422.9–668.1), 0 hits, 107 misses | 488.0 s (392.0–701.9), 0 hits, 107 misses |
| Clean build, populated cache | – | 9.4 s (8.4–10.2), 107 hits, 0 misses | 9.7 s (7.5–10.6), 107 hits, 0 misses |
| Incremental build after a trailing comment in `include/webfront/WebFront.hpp` | – | 277.4 s (228.1–369.6), 0 hits, 22 misses | 9.1 s (7.4–10.3), 22 hits, 0 misses |
| Incremental build after a comment line inserted above the code of `include/webfront/WebFront.hpp` | – | 287.7 s (243.4–368.9), 0 hits, 22 misses | 283.3 s (230.8–409.7), 0 hits, 22 misses |
| Clean build of a second checkout, populated cache | – | 38.8 s (35.4–53.5), 107 hits, 0 misses | 223.2 s (188.0–229.7), 97 hits, 10 misses |

Wall-clock time of `cmake --build`, median of 3 rounds, with the lowest and highest time in brackets: a difference within those ranges is not significant. “Not cached” counts compilations the tool passed straight to the compiler. “Build failed” means the build did not complete with that launcher; “–” that the scenario does not apply.

Size of the cache after the first build: sccache 125 MiB, cppmcache 134 MiB.

Settings of cppmcache besides its directory and base directory: `CPPMCACHE_IGNORE_COMMENTS=1`.

Time of cppmcache itself, from `CPPMCACHE_LOG`, in the round of median time: the time of each call minus that of the compiler, summed over the calls, and the phases it went to, in seconds.

| Scenario | Calls | Own time | Per call | Phases |
|---|---:|---:|---:|---|
| Clean build, empty cache | 107 | 47.06 s | 439.8 ms | inputs 5.06, key 0.44, prepare 0.12, shadows 23.27, store 18.09 |
| Clean build, populated cache | 107 | 13.16 s | 123.0 ms | fetch 0.56, key 0.25, match 7.44, restore 4.79 |
| Incremental build after a trailing comment in `include/webfront/WebFront.hpp` | 22 | 4.90 s | 222.5 ms | fetch 0.35, key 0.08, match 3.04, restore 1.40 |
| Incremental build after a comment line inserted above the code of `include/webfront/WebFront.hpp` | 22 | 17.09 s | 776.8 ms | inputs 1.32, key 0.06, match 0.73, prepare 0.03, shadows 7.62, store 7.30 |
| Clean build of a second checkout, populated cache | 107 | 19.14 s | 178.9 ms | fetch 0.39, inputs 0.44, key 0.35, match 12.24, prepare 0.01, restore 1.08, shadows 1.99, store 2.59 |
<!-- measurements:webfront-msvc:end -->

## In the GitHub Actions cache, against sccache

Measured on 2026-12-28 on `windows-2025` runners, by the Benchmark workflow with the input `actions-cache`
([run 52192501458](https://github.com/ambroise-leclerc/cppmcache/actions/runs/52192501458)): WebFront at `41b4af85`, MSVC, `/Od`, 107 units, one round. The first push fills
the cache, as the default branch does. The second changes the central header, the third also one test, each on a fresh
runner. sccache keeps one entry per object; cppmcache keeps its directory, as the setup action does.

| Cache | Push | Hits | Restore | Build | Save | Stored |
|---|---|---:|---:|---:|---:|---:|
| sccache | default branch | 0 | – | 373 s | – | 113 MiB in 108 entries |
| | the header | 85 | – | 294 s | – | 68 MiB in 22 |
| | a test | 106 | – | 46 s | – | under 1 MiB in 1 |
| cppmcache, saved by every run (`save: always`) | default branch | 0 | 0 s | 406 s | 6 s | 118 MiB in 1 |
| | the header | 85 | 3 s | 257 s | 8 s | 190 MiB in 1 |
| | a test | 106 | 4 s | 9 s | 7 s | 190 MiB in 1 |
| cppmcache, `save-additions` | the header | 85 | 4 s | 270 s | 4 s | 72 MiB in 1 |
| | a test | 106 | 5 s | 10 s | 8 s | 72 MiB in 1 |
| cppmcache, saved by the default branch only (the default) | a test | 84 | 4 s | 288 s | – | nothing |

sccache reads and writes its entries during the build, so its transfers are within that time.

- **Saving the directory is enough for the same hits**, and the last push takes less time than through sccache: about
  20 s with the transfers (23 s with `save-additions`), against 46 s. An earlier run ([52184157226](https://github.com/ambroise-leclerc/cppmcache/actions/runs/52184157226)) gave the same order: 20 s and 43 s.
- **What it costs is room.** The limit of a repository is 10 GB, and `save: always` stores the whole directory at each push.
  `save-additions` stores 72 MiB here in place of 190. An unchanged object is stored once by sccache, but at each push by
  `save-additions` until the prune action deletes the earlier ones: sccache still stores the least.
- **The default is not enough** for a pull request of several pushes: each compiles again what the first one changed.

**What this does not say.** The trial did not run in a repository at its limit. WebFront's own is there, with sccache: on
2026-12-27 its cache held 10.7 GB in 3847 entries. Of eight recent Windows jobs, six compiled at most 4 units and built in 68 to
398 s; the other two compiled 147 and 160 units, in 1469 and 2769 s. Their logs do not say whether entries had been
evicted or the units had changed. Nor was a large project tried, whose directory takes longer to transfer.

## Compression of the local cache

Measured on 2026-12-16 on an AMD Ryzen 9 3900X (Linux, GCC 16.1, CMake 4.2.3, Ninja), on ext4 (one
NVMe disk, no clones) and on XFS with `reflink` (two such disks in RAID 0, clones), so the two file
systems are not to be compared with each other, only the two settings on each. The machine was a
desktop that was not idle.

Each round empties the cache and builds twice from an empty build folder, the second time from the
cache, with `CPPMCACHE_COMPRESSION=none`, then `zstd`, the order swapped from one round to the next.
Only the object files and BMIs are built, so that linking and the generators of MduX, which no cache
spares, stay out of the times. A cell is the median with the lowest and highest time.

MduX at `e59ab0d9`, 697 units with modules, 3 rounds, every unit a hit in the second build:

| File system | Setting | Blobs | Build, empty cache | Build from the cache |
|---|---|---:|---:|---:|
| ext4 | none | 160.5 MB | 136.1 s (135.0–138.0) | 6.76 s (6.74–7.01) |
| ext4 | zstd | 44.4 MB | 136.5 s (136.2–140.6) | 6.79 s (6.66–6.95) |
| XFS | none | 160.6 MB | 149.9 s (137.9–150.4) | 7.15 s (6.77–7.34) |
| XFS | zstd | 44.5 MB | 149.6 s (144.1–154.3) | 7.33 s (7.12–7.65) |

WebFront at `28b7c9aa`, C++ without modules, 5 rounds, the 57 objects of its tests that GCC 16.1
compiles without crashing:

| File system | Setting | Blobs | Build, empty cache | Build from the cache |
|---|---|---:|---:|---:|
| ext4 | none | 10.3 MB | 28.0 s (25.9–29.8) | 4.9 s (4.5–8.6) |
| ext4 | zstd | 3.2 MB | 27.2 s (25.5–28.0) | 8.5 s (5.3–9.1) |
| XFS | none | 10.3 MB | 27.7 s (26.6–28.4) | 5.6 s (4.6–9.1) |
| XFS | zstd | 3.2 MB | 27.6 s (27.4–29.4) | 5.3 s (4.8–9.7) |

The wide ranges of the second WebFront column come from three units generated by its build: now and
then one of them is refused in the first build (`input changed during the compilation`) and is
compiled again in the second, with either setting
([#140](https://github.com/ambroise-leclerc/cppmcache/issues/140), corrected since). The medians of five rounds therefore say nothing
about compression here.

The limit of the cache counts the blobs and the entries: the whole cache of MduX went from 163 MB to
47 MB, that of WebFront from 12.6 MB to 5.5 MB.

**A large BMI.** With CMake 4.2 and GCC the `std` module is not compiled through the launcher
([usage.md](usage.md#caching-the-std-module-with-gcc)), so it is in neither build above. Its
compilation alone (`-std=c++23 -O2 -g`, a BMI of 32 MB, 9.5 MB of blobs once compressed against
33 MB), medians of 21 hits:

| File system | none | zstd | zstd, on one processor |
|---|---:|---:|---:|
| ext4 | 50 ms | 73 ms | 103 ms |
| XFS | 37 ms | 69 ms | not measured |

A compressed blob is one zstd frame for every 4 MiB, decompressed by up to 8 threads. Pinned to one
processor (`taskset -c 0`), which is what a build that keeps every processor busy comes closest to,
the threads gain nothing and the hit takes what a single frame took, 107 ms. The rest of the
difference is that the file has to be written, where it was copied, or cloned on XFS. A build pays
this once per such BMI; blobs of a few hundred KB, which are most of them, decompress in under a
millisecond.

Before the frames, a decompression of this BMI took 30 ms out of a restoration of 43 ms; in eight
frames it takes 5 ms out of 17 ms (measured outside cppmcache, against 11.5 ms to write the file
alone). zstd's assembly decoder, which the build leaves out, and the faster levels `--fast=1` to
`--fast=7` changed these times by less than 10 ms, and the faster levels compress less.
\n\n### On Windows

Measured on 2026-12-27 for [#197](https://github.com/ambroise-leclerc/cppmcache/issues/197) with
[`tools/measure_hit.py`](../tools/measure_hit.py): one unit that includes 260 headers in 26 directories,
half of them given with `-external:I`, the standard library as headers and `windows.h`, compiled by MSVC
19.52 on an Intel Core i7-8700, Windows 11, NTFS, with Microsoft Defender's real-time protection on. Times
are in milliseconds: the miss, the first hit, and the median of the eight that follow. "Before" is the
head of the pull requests under this one, "after" the change of the issue.

| | miss | of which `shadows` | first hit | of which `match` | later hits | of which `match` |
|---|---:|---:|---:|---:|---:|---:|
| before | 13030 | 6980 | 4546 | 4514 | 1491 | 1476 |
| after | 9690 | 3370 | 626 | 601 | 271 | 256 |

The same unit on the `windows-2025` runner of the CI (Intel Xeon Platinum 8573C, real-time protection
off, MSVC 19.52), where "before" is the released 0.8.0 binary:

| | miss | of which `shadows` | first hit | of which `match` | later hits | of which `match` |
|---|---:|---:|---:|---:|---:|---:|
| 0.8.0 | 6703 | 1254 | 1170 | 1162 | 160 | 152 |
| after | 6399 | 1027 | 87 | 79 | 32 | 24 |

The CI times the unit at every run and writes the table in the summary of the job.

**What the `match` phase did.** For this unit it asked about some 45000 places where a header could shadow
another at the first hit, 19000 at the later ones, and about 560 dependencies, with three questions to the
system for each file that exists. A question is now one call, a directory asked about often is listed
once, and the places worked out at the miss are kept.

