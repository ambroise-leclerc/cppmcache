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
which takes about an hour. There, `--check-cold` fails the job when the clean build with an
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
# The block "mdux", and the chart of the README drawn from the same report:
tools/publish_measurements.py --block mdux --where "<machine>" --measurements docs/measurements.md \
    --chart docs/images/rebuild mdux.json
```

## From CI

<!-- measurements:ci:begin -->
Measured by `tools/compare_caches.py`: run [49212732620](https://github.com/ambroise-leclerc/cppmcache/actions/runs/49212732620) of commit `52c8e3f`, 2026-12-14, on GitHub's shared runners.

### Compiler cache comparison: cppmcache built with GCC 16.1 (ccache version 4.11.2)

cppmcache 0.5.1, ccache 4.11.2.

| Scenario | No cache | ccache | cppmcache |
|---|---:|---:|---:|
| Clean build, empty cache | 76.6 s (74.7–79.2) | 74.3 s (74.2–74.5), 0 hits, 3 misses, 44 not cached | 76.8 s (76.7–77.2), 0 hits, 46 misses, 1 not cached |
| Clean build, populated cache | 75.2 s (72.9–77.1) | 72.3 s (70.0–74.9), 3 hits, 0 misses, 44 not cached | 18.3 s (18.2–18.3), 46 hits, 0 misses, 1 not cached |
| Incremental build after a trailing comment in `src/cppmcache/Hash.cppm` | 41.0 s (40.4–42.0) | 41.0 s (40.5–42.6), 0 hits, 0 misses, 15 not cached | 3.0 s (3.0–3.0), 14 hits, 1 miss |
| Incremental build after reverting that edit | 40.9 s (40.2–41.7) | 41.3 s (40.9–42.5), 0 hits, 0 misses, 15 not cached | 0.3 s (0.3–0.3), 15 hits, 0 misses |
| Clean build of a second checkout, populated cache | – | 71.7 s (70.3–74.8), 3 hits, 0 misses, 44 not cached | 18.6 s (18.3–18.8), 46 hits, 0 misses, 1 not cached |
| Clean build, empty local and remote caches | – | – | 78.0 s (78.0–78.7), 0 hits, 46 misses, 1 not cached |
| Clean build, empty local cache, populated remote cache | – | – | 18.8 s (18.7–19.3), 46 hits, 0 misses, 1 not cached |

Wall-clock time of `cmake --build`, median of 3 rounds, with the lowest and highest time in brackets: a difference within those ranges is not significant. “Not cached” counts compilations the tool passed straight to the compiler. “Build failed” means the build did not complete with that launcher; “–” that the scenario does not apply.

Remote scenarios: the test server on this machine over http, no proxy, uncompressed uploads.

Time of cppmcache itself, from `CPPMCACHE_LOG`, in the round of median time: the time of each call minus that of the compiler, summed over the calls, and the phases it went to, in seconds.

| Scenario | Calls | Own time | Per call | Phases |
|---|---:|---:|---:|---|
| Clean build, empty cache | 47 | 1.39 s | 29.7 ms | inputs 0.52, key 0.05, prepare 0.03, shadows 0.29, store 0.20 |
| Clean build, populated cache | 47 | 0.83 s | 17.7 ms | fetch 0.02, inputs 0.03, key 0.02, match 0.50, restore 0.05 |
| Incremental build after a trailing comment in `src/cppmcache/Hash.cppm` | 15 | 0.10 s | 6.3 ms | match 0.07, restore 0.01 |
| Incremental build after reverting that edit | 15 | 0.10 s | 6.7 ms | match 0.08, restore 0.01 |
| Clean build of a second checkout, populated cache | 47 | 0.91 s | 19.4 ms | fetch 0.02, inputs 0.03, key 0.06, match 0.54, restore 0.05 |
| Clean build, empty local and remote caches | 47 | 1.72 s | 36.5 ms | inputs 0.44, key 0.07, prepare 0.02, remote 0.14, shadows 0.29, store 0.19, upload 0.28 |
| Clean build, empty local cache, populated remote cache | 47 | 1.84 s | 39.1 ms | fetch 1.34, inputs 0.06, key 0.05, remote 0.19, restore 0.05 |

### Compiler cache comparison: cppmcache built with Clang 21 and libc++ (ccache version 4.9.1)

cppmcache 0.5.1, ccache 4.9.1.

| Scenario | No cache | ccache | cppmcache |
|---|---:|---:|---:|
| Clean build, empty cache | 36.9 s (35.4–37.5) | 36.6 s (36.5–37.1), 0 hits, 15 misses, 32 not cached | 37.1 s (36.7–38.0), 0 hits, 46 misses, 1 not cached |
| Clean build, populated cache | 36.2 s (36.1–37.8) | 27.0 s (26.3–27.0), 15 hits, 0 misses, 32 not cached | 10.7 s (10.6–11.2), 46 hits, 0 misses, 1 not cached |
| Incremental build after a trailing comment in `src/cppmcache/Hash.cppm` | 20.0 s (19.9–20.7) | 14.7 s (14.7–15.0), 8 hits, 0 misses, 7 not cached | 20.6 s (20.2–21.2), 0 hits, 15 misses |
| Incremental build after reverting that edit | 20.3 s (19.8–20.4) | 14.7 s (14.7–15.1), 8 hits, 0 misses, 7 not cached | 0.2 s (0.2–0.2), 15 hits, 0 misses |
| Clean build of a second checkout, populated cache | – | 27.0 s (26.9–27.1), 15 hits, 0 misses, 32 not cached | 37.2 s (36.4–37.3), 2 hits, 44 misses, 1 not cached |
| Clean build, empty local and remote caches | – | – | 36.8 s (36.7–37.7), 0 hits, 46 misses, 1 not cached |
| Clean build, empty local cache, populated remote cache | – | – | 11.2 s (10.8–11.2), 46 hits, 0 misses, 1 not cached |

Wall-clock time of `cmake --build`, median of 3 rounds, with the lowest and highest time in brackets: a difference within those ranges is not significant. “Not cached” counts compilations the tool passed straight to the compiler. “Build failed” means the build did not complete with that launcher; “–” that the scenario does not apply.

Remote scenarios: the test server on this machine over http, no proxy, uncompressed uploads.

Time of cppmcache itself, from `CPPMCACHE_LOG`, in the round of median time: the time of each call minus that of the compiler, summed over the calls, and the phases it went to, in seconds.

| Scenario | Calls | Own time | Per call | Phases |
|---|---:|---:|---:|---|
| Clean build, empty cache | 47 | 1.20 s | 25.5 ms | inputs 0.34, key 0.06, prepare 0.01, shadows 0.24, store 0.28 |
| Clean build, populated cache | 47 | 1.01 s | 21.6 ms | fetch 0.02, inputs 0.03, key 0.03, match 0.72, restore 0.10 |
| Incremental build after a trailing comment in `src/cppmcache/Hash.cppm` | 15 | 0.07 s | 4.4 ms | inputs 0.01, prepare 0.01, store 0.05 |
| Incremental build after reverting that edit | 15 | 0.27 s | 18.0 ms | match 0.25, restore 0.02 |
| Clean build of a second checkout, populated cache | 47 | 0.86 s | 18.3 ms | inputs 0.12, key 0.06, match 0.08, prepare 0.02, shadows 0.14, store 0.28 |
| Clean build, empty local and remote caches | 47 | 1.81 s | 38.4 ms | inputs 0.37, key 0.08, prepare 0.01, remote 0.15, shadows 0.23, store 0.29, upload 0.47 |
| Clean build, empty local cache, populated remote cache | 47 | 3.27 s | 69.6 ms | fetch 2.80, inputs 0.05, key 0.07, remote 0.17, restore 0.08 |

### Compiler cache comparison: cppmcache built on macOS with Clang 21 and libc++ (ccache version 4.14.4)

cppmcache 0.5.1, ccache 4.14.4.

| Scenario | No cache | ccache | cppmcache |
|---|---:|---:|---:|
| Clean build, empty cache | 45.5 s (34.8–48.9) | 49.1 s (47.6–55.6), 0 hits, 15 misses, 32 not cached | 41.9 s (40.8–47.9), 0 hits, 46 misses, 1 not cached |
| Clean build, populated cache | 44.4 s (34.7–45.8) | 44.1 s (42.4–45.3), 3 hits, 12 misses, 32 not cached | 16.1 s (15.2–17.5), 46 hits, 0 misses, 1 not cached |
| Incremental build after a trailing comment in `src/cppmcache/Hash.cppm` | 25.8 s (19.0–26.8) | 27.8 s (23.0–30.5), 0 hits, 8 misses, 7 not cached | 25.0 s (20.4–28.7), 0 hits, 15 misses |
| Incremental build after reverting that edit | 27.1 s (26.8–29.0) | 26.2 s (20.3–28.9), counts vary | 0.6 s (0.5–0.7), 15 hits, 0 misses |
| Clean build of a second checkout, populated cache | – | 44.0 s (42.9–48.1), 3 hits, 12 misses, 32 not cached | 47.9 s (38.7–50.6), 2 hits, 44 misses, 1 not cached |
| Clean build, empty local and remote caches | – | – | 47.5 s (38.4–55.5), 0 hits, 46 misses, 1 not cached |
| Clean build, empty local cache, populated remote cache | – | – | 16.3 s (14.7–16.9), 46 hits, 0 misses, 1 not cached |

Wall-clock time of `cmake --build`, median of 3 rounds, with the lowest and highest time in brackets: a difference within those ranges is not significant. “Not cached” counts compilations the tool passed straight to the compiler. “Build failed” means the build did not complete with that launcher; “–” that the scenario does not apply.

Remote scenarios: the test server on this machine over http, no proxy, uncompressed uploads.

Time of cppmcache itself, from `CPPMCACHE_LOG`, in the round of median time: the time of each call minus that of the compiler, summed over the calls, and the phases it went to, in seconds.

| Scenario | Calls | Own time | Per call | Phases |
|---|---:|---:|---:|---|
| Clean build, empty cache | 47 | 2.60 s | 55.2 ms | inputs 0.84, key 0.06, prepare 0.02, shadows 0.47, store 0.52 |
| Clean build, populated cache | 47 | 1.22 s | 25.9 ms | fetch 0.02, inputs 0.13, key 0.01, match 0.65, restore 0.03 |
| Incremental build after a trailing comment in `src/cppmcache/Hash.cppm` | 15 | 0.19 s | 12.6 ms | inputs 0.02, key 0.01, prepare 0.01, store 0.14 |
| Incremental build after reverting that edit | 15 | 0.41 s | 27.1 ms | key 0.01, match 0.38, restore 0.01 |
| Clean build of a second checkout, populated cache | 47 | 1.86 s | 39.6 ms | fetch 0.01, inputs 0.33, key 0.09, match 0.14, prepare 0.02, shadows 0.26, store 0.35 |
| Clean build, empty local and remote caches | 47 | 3.52 s | 75.0 ms | inputs 1.12, key 0.08, prepare 0.03, remote 0.14, shadows 0.53, store 0.53, upload 0.32 |
| Clean build, empty local cache, populated remote cache | 47 | 4.54 s | 96.7 ms | fetch 3.34, inputs 0.25, key 0.19, remote 0.35, restore 0.03 |

### Compiler cache comparison: cppmcache built with MSVC (ccache version 4.14.4)

cppmcache 0.5.1, ccache 4.14.4.

| Scenario | No cache | ccache | cppmcache |
|---|---:|---:|---:|
| Clean build, empty cache | 104.0 s (103.8–104.5) | 106.4 s (105.7–127.1), 0 hits, 3 misses, 44 not cached | 105.9 s (105.7–106.0), 0 hits, 46 misses, 1 not cached |
| Clean build, populated cache | 104.0 s (103.7–104.4) | 99.2 s (98.9–100.8), 3 hits, 0 misses, 44 not cached | 24.4 s (24.2–24.7), 46 hits, 0 misses, 1 not cached |
| Incremental build after a trailing comment in `src/cppmcache/Hash.cppm` | 45.3 s (45.3–45.9) | 45.8 s (45.7–46.5), 0 hits, 0 misses, 15 not cached | 31.1 s (30.9–31.6), 6 hits, 9 misses |
| Incremental build after reverting that edit | 45.3 s (45.2–45.9) | 45.8 s (45.7–45.9), 0 hits, 0 misses, 15 not cached | 0.7 s (0.7–0.7), 15 hits, 0 misses |
| Clean build of a second checkout, populated cache | – | 106.5 s (105.4–108.2), 0 hits, 3 misses, 44 not cached | 24.3 s (24.0–24.3), 46 hits, 0 misses, 1 not cached |
| Clean build, empty local and remote caches | – | – | 105.9 s (105.8–106.1), 0 hits, 46 misses, 1 not cached |
| Clean build, empty local cache, populated remote cache | – | – | 24.7 s (24.6–24.8), 46 hits, 0 misses, 1 not cached |

Wall-clock time of `cmake --build`, median of 3 rounds, with the lowest and highest time in brackets: a difference within those ranges is not significant. “Not cached” counts compilations the tool passed straight to the compiler. “Build failed” means the build did not complete with that launcher; “–” that the scenario does not apply.

Remote scenarios: the test server on this machine over http, no proxy, uncompressed uploads.

Time of cppmcache itself, from `CPPMCACHE_LOG`, in the round of median time: the time of each call minus that of the compiler, summed over the calls, and the phases it went to, in seconds.

| Scenario | Calls | Own time | Per call | Phases |
|---|---:|---:|---:|---|
| Clean build, empty cache | 47 | 4.80 s | 102.1 ms | inputs 1.67, key 0.25, prepare 0.10, shadows 0.32, store 0.51 |
| Clean build, populated cache | 47 | 1.53 s | 32.5 ms | fetch 0.02, inputs 0.12, key 0.15, match 0.58, restore 0.28 |
| Incremental build after a trailing comment in `src/cppmcache/Hash.cppm` | 15 | 0.20 s | 13.1 ms | inputs 0.01, key 0.06, match 0.01, prepare 0.01, restore 0.02, store 0.07 |
| Incremental build after reverting that edit | 15 | 0.14 s | 9.1 ms | key 0.05, match 0.03, restore 0.05 |
| Clean build of a second checkout, populated cache | 47 | 1.60 s | 34.1 ms | fetch 0.01, inputs 0.12, key 0.19, match 0.57, restore 0.33 |
| Clean build, empty local and remote caches | 47 | 16.46 s | 350.1 ms | inputs 1.59, key 0.26, prepare 0.11, remote 11.47, shadows 0.22, store 0.52, upload 0.38 |
| Clean build, empty local cache, populated remote cache | 47 | 6.66 s | 141.8 ms | fetch 2.41, inputs 0.19, key 0.24, remote 3.22, restore 0.19 |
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
  In the tables above, one unit of 47 is compiled again as well, `RemoteTransport.cpp`, refused as
  `input changed during the compilation` because the build wrote to the top of the build directory
  while it was compiled ([#99](https://github.com/ambroise-leclerc/cppmcache/issues/99)). On a
  Ryzen 9 3900X with GCC 16.1, medians of 3 rounds, fixing that took the rebuild from 13.1 s
  (12.8–13.2) to 10.0 s (9.8–10.0); zstd's slowest file alone takes 9.7 s of them. Version 0.2.0,
  which had neither zstd nor that refusal, rebuilt in 0.7 to 1.8 s
  ([run 46272711849](https://github.com/ambroise-leclerc/cppmcache/actions/runs/46272711849)).
- **An empty cache with GCC.** In run 49212732620 the GCC job failed its `--check-cold` test: the
  clean build with an empty cache took 76.8 s with cppmcache against 74.3 s with ccache, 3 % more,
  and 76.6 s without a cache. The run of the week before had 99.1 s against 99.0 s.
- **Where cppmcache gains nothing:** the first build of anything (a miss costs a full compilation),
  and, with Clang and MSVC, the units downstream of an interface whose source changed in any way,
  because their BMI changes with it. With GCC, shifting the lines of an interface changes its BMI.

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
