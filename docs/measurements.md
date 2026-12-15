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
```

## From CI

<!-- measurements:ci:begin -->
Measured by `tools/compare_caches.py`: run [46272711849](https://github.com/ambroise-leclerc/cppmcache/actions/runs/46272711849) of commit `23be186`, 2026-11-29, on GitHub's shared runners.

### Compiler cache comparison: cppmcache built with GCC 16.1 (ccache version 4.11.2)

cppmcache 0.2.0, ccache 4.11.2.

| Scenario | No cache | ccache | cppmcache |
|---|---:|---:|---:|
| Clean build, empty cache | 76.8 s (75.8–77.0) | 76.6 s (76.1–76.8), 0 hits, 2 misses, 40 not cached | 76.7 s (76.6–77.0), 0 hits, 42 misses |
| Clean build, populated cache | 76.1 s (75.7–76.9) | 75.2 s (74.7–75.4), 2 hits, 0 misses, 40 not cached | 1.0 s (0.9–1.0), 42 hits, 0 misses |
| Incremental build after a trailing comment in `src/cppmcache/Hash.cppm` | 43.8 s (43.5–44.4) | 43.7 s (43.6–43.8), 0 hits, 0 misses, 15 not cached | 3.9 s (3.8–3.9), 14 hits, 1 miss |
| Incremental build after reverting that edit | 43.6 s (43.1–44.0) | 44.3 s (44.0–44.6), 0 hits, 0 misses, 15 not cached | 0.2 s (0.2–0.2), 15 hits, 0 misses |
| Clean build of a second checkout, populated cache | – | 74.8 s (74.3–74.9), 2 hits, 0 misses, 40 not cached | 0.9 s (0.9–0.9), 42 hits, 0 misses |
| Clean build, empty local and remote caches | – | – | 77.0 s (76.6–77.5), 0 hits, 42 misses |
| Clean build, empty local cache, populated remote cache | – | – | 2.0 s (2.0–2.0), 42 hits, 0 misses |

Wall-clock time of `cmake --build`, median of 3 rounds, with the lowest and highest time in brackets: a difference within those ranges is not significant. “Not cached” counts compilations the tool passed straight to the compiler. “Build failed” means the build did not complete with that launcher; “–” that the scenario does not apply.

Time of cppmcache itself, from `CPPMCACHE_LOG`, in the round of median time: the time of each call minus that of the compiler, summed over the calls, and the phases it went to, in seconds.

| Scenario | Calls | Own time | Per call | Phases |
|---|---:|---:|---:|---|
| Clean build, empty cache | 42 | 1.37 s | 32.6 ms | inputs 0.49, key 0.08, prepare 0.02, shadows 0.51, store 0.28 |
| Clean build, populated cache | 42 | 1.68 s | 39.9 ms | fetch 0.01, key 0.01, match 1.60, restore 0.04 |
| Incremental build after a trailing comment in `src/cppmcache/Hash.cppm` | 15 | 0.10 s | 6.4 ms | match 0.08, restore 0.01 |
| Incremental build after reverting that edit | 15 | 0.11 s | 7.1 ms | key 0.01, match 0.08, restore 0.01 |
| Clean build of a second checkout, populated cache | 42 | 1.54 s | 36.7 ms | fetch 0.01, key 0.04, match 1.45, restore 0.04 |
| Clean build, empty local and remote caches | 42 | 1.80 s | 43.0 ms | inputs 0.47, key 0.09, prepare 0.02, remote 0.13, shadows 0.52, store 0.25, upload 0.33 |
| Clean build, empty local cache, populated remote cache | 42 | 5.31 s | 126.4 ms | fetch 3.59, key 0.03, remote 1.66, restore 0.03 |

### Compiler cache comparison: cppmcache built with Clang 21 and libc++ (ccache version 4.9.1)

cppmcache 0.2.0, ccache 4.9.1.

| Scenario | No cache | ccache | cppmcache |
|---|---:|---:|---:|
| Clean build, empty cache | 28.5 s (27.5–28.8) | 28.2 s (28.1–28.8), 0 hits, 12 misses, 30 not cached | 28.6 s (28.2–29.0), 0 hits, 42 misses |
| Clean build, populated cache | 28.6 s (27.0–29.2) | 22.4 s (21.5–22.7), 12 hits, 0 misses, 30 not cached | 0.7 s (0.7–0.7), 42 hits, 0 misses |
| Incremental build after a trailing comment in `src/cppmcache/Hash.cppm` | 17.0 s (16.7–17.3) | 12.3 s (12.2–12.7), 8 hits, 0 misses, 7 not cached | 17.2 s (16.3–18.6), 0 hits, 15 misses |
| Incremental build after reverting that edit | 16.9 s (16.6–16.9) | 12.5 s (12.4–12.8), 8 hits, 0 misses, 7 not cached | 0.2 s (0.2–0.2), 15 hits, 0 misses |
| Clean build of a second checkout, populated cache | – | 21.8 s (21.4–22.4), 12 hits, 0 misses, 30 not cached | 0.8 s (0.7–0.8), 42 hits, 0 misses |
| Clean build, empty local and remote caches | – | – | 28.7 s (27.9–30.1), 0 hits, 42 misses |
| Clean build, empty local cache, populated remote cache | – | – | 1.9 s (1.9–1.9), 42 hits, 0 misses |

Wall-clock time of `cmake --build`, median of 3 rounds, with the lowest and highest time in brackets: a difference within those ranges is not significant. “Not cached” counts compilations the tool passed straight to the compiler. “Build failed” means the build did not complete with that launcher; “–” that the scenario does not apply.

Time of cppmcache itself, from `CPPMCACHE_LOG`, in the round of median time: the time of each call minus that of the compiler, summed over the calls, and the phases it went to, in seconds.

| Scenario | Calls | Own time | Per call | Phases |
|---|---:|---:|---:|---|
| Clean build, empty cache | 42 | 1.20 s | 28.6 ms | inputs 0.36, key 0.05, prepare 0.02, shadows 0.38, store 0.38 |
| Clean build, populated cache | 42 | 1.55 s | 36.8 ms | fetch 0.02, key 0.01, match 1.46, restore 0.06 |
| Incremental build after a trailing comment in `src/cppmcache/Hash.cppm` | 15 | 0.08 s | 5.1 ms | inputs 0.01, prepare 0.01, store 0.06 |
| Incremental build after reverting that edit | 15 | 0.25 s | 16.8 ms | key 0.01, match 0.23, restore 0.02 |
| Clean build of a second checkout, populated cache | 42 | 1.85 s | 44.0 ms | fetch 0.02, key 0.03, match 1.74, restore 0.05 |
| Clean build, empty local and remote caches | 42 | 1.83 s | 43.5 ms | inputs 0.38, key 0.05, prepare 0.01, remote 0.12, shadows 0.38, store 0.39, upload 0.50 |
| Clean build, empty local cache, populated remote cache | 42 | 5.38 s | 128.1 ms | fetch 3.83, key 0.03, remote 1.49, restore 0.04 |

### Compiler cache comparison: cppmcache built on macOS with Clang 21 and libc++ (ccache version 4.14.3)

cppmcache 0.2.0, ccache 4.14.3.

| Scenario | No cache | ccache | cppmcache |
|---|---:|---:|---:|
| Clean build, empty cache | 30.2 s (27.5–31.9) | 31.3 s (29.3–33.9), 0 hits, 12 misses, 30 not cached | 31.7 s (28.1–32.2), 0 hits, 42 misses |
| Clean build, populated cache | 30.4 s (30.1–35.6) | 30.8 s (28.4–31.0), 2 hits, 10 misses, 30 not cached | 1.8 s (1.8–1.8), 42 hits, 0 misses |
| Incremental build after a trailing comment in `src/cppmcache/Hash.cppm` | 17.6 s (15.9–18.6) | 16.6 s (15.3–17.1), 0 hits, 8 misses, 7 not cached | 18.1 s (16.7–19.9), 0 hits, 15 misses |
| Incremental build after reverting that edit | 16.2 s (16.2–17.7) | 16.8 s (15.7–18.4), 2 hits, 6 misses, 7 not cached | 0.5 s (0.4–0.5), 15 hits, 0 misses |
| Clean build of a second checkout, populated cache | – | 28.9 s (28.0–34.3), 2 hits, 10 misses, 30 not cached | 2.1 s (2.0–2.1), 42 hits, 0 misses |
| Clean build, empty local and remote caches | – | – | 31.3 s (30.6–33.7), 0 hits, 42 misses |
| Clean build, empty local cache, populated remote cache | – | – | 2.9 s (2.8–3.7), 42 hits, 0 misses |

Wall-clock time of `cmake --build`, median of 3 rounds, with the lowest and highest time in brackets: a difference within those ranges is not significant. “Not cached” counts compilations the tool passed straight to the compiler. “Build failed” means the build did not complete with that launcher; “–” that the scenario does not apply.

Time of cppmcache itself, from `CPPMCACHE_LOG`, in the round of median time: the time of each call minus that of the compiler, summed over the calls, and the phases it went to, in seconds.

| Scenario | Calls | Own time | Per call | Phases |
|---|---:|---:|---:|---|
| Clean build, empty cache | 42 | 2.09 s | 49.8 ms | inputs 0.85, key 0.11, prepare 0.04, shadows 0.61, store 0.47 |
| Clean build, populated cache | 42 | 1.90 s | 45.3 ms | fetch 0.04, key 0.02, match 1.73, restore 0.03 |
| Incremental build after a trailing comment in `src/cppmcache/Hash.cppm` | 15 | 0.11 s | 7.5 ms | inputs 0.02, prepare 0.01, store 0.08 |
| Incremental build after reverting that edit | 15 | 0.32 s | 21.0 ms | key 0.01, match 0.29, restore 0.01 |
| Clean build of a second checkout, populated cache | 42 | 3.42 s | 81.4 ms | fetch 0.02, key 0.20, match 3.09, restore 0.03 |
| Clean build, empty local and remote caches | 42 | 2.33 s | 55.4 ms | inputs 0.89, key 0.06, prepare 0.06, remote 0.12, shadows 0.48, store 0.46, upload 0.26 |
| Clean build, empty local cache, populated remote cache | 42 | 4.27 s | 101.6 ms | fetch 3.76, key 0.11, remote 0.29, restore 0.05 |

### Compiler cache comparison: cppmcache built with MSVC (ccache version 4.14.3)

cppmcache 0.2.0, ccache 4.14.3.

| Scenario | No cache | ccache | cppmcache |
|---|---:|---:|---:|
| Clean build, empty cache | 50.0 s (49.8–53.5) | 52.4 s (52.0–56.2), 0 hits, 42 misses | 52.7 s (50.6–61.8), 0 hits, 42 misses |
| Clean build, populated cache | 49.4 s (49.0–53.9) | 1.6 s (1.5–1.6), 42 hits, 0 misses | 1.3 s (1.2–1.4), 42 hits, 0 misses |
| Incremental build after a trailing comment in `src/cppmcache/Hash.cppm` | 24.9 s (23.6–26.4) | build failed | 17.1 s (16.5–17.3), 6 hits, 9 misses |
| Incremental build after reverting that edit | 25.8 s (24.9–26.7) | build failed | 0.5 s (0.5–0.5), 15 hits, 0 misses |
| Clean build of a second checkout, populated cache | – | 53.1 s (50.8–54.9), 0 hits, 42 misses | 1.3 s (1.2–1.3), 42 hits, 0 misses |
| Clean build, empty local and remote caches | – | – | 51.6 s (51.0–53.1), 0 hits, 42 misses |
| Clean build, empty local cache, populated remote cache | – | – | 2.0 s (1.7–2.2), 42 hits, 0 misses |

Wall-clock time of `cmake --build`, median of 3 rounds, with the lowest and highest time in brackets: a difference within those ranges is not significant. “Not cached” counts compilations the tool passed straight to the compiler. “Build failed” means the build did not complete with that launcher; “–” that the scenario does not apply.

With ccache, the clean build served from the cache left 0 of the 30 module interfaces (BMIs) a compiling build writes.

Time of cppmcache itself, from `CPPMCACHE_LOG`, in the round of median time: the time of each call minus that of the compiler, summed over the calls, and the phases it went to, in seconds.

| Scenario | Calls | Own time | Per call | Phases |
|---|---:|---:|---:|---|
| Clean build, empty cache | 42 | 2.03 s | 48.3 ms | inputs 0.80, key 0.15, prepare 0.04, shadows 0.55, store 0.48 |
| Clean build, populated cache | 42 | 1.30 s | 31.0 ms | fetch 0.01, key 0.09, match 1.03, restore 0.15 |
| Incremental build after a trailing comment in `src/cppmcache/Hash.cppm` | 15 | 0.13 s | 8.4 ms | inputs 0.01, key 0.04, match 0.01, prepare 0.01, restore 0.01, store 0.04 |
| Incremental build after reverting that edit | 15 | 0.09 s | 6.1 ms | key 0.04, match 0.01, restore 0.04 |
| Clean build of a second checkout, populated cache | 42 | 1.27 s | 30.4 ms | fetch 0.01, key 0.10, match 1.00, restore 0.14 |
| Clean build, empty local and remote caches | 42 | 9.55 s | 227.4 ms | inputs 0.98, key 0.16, prepare 0.05, remote 7.18, shadows 0.51, store 0.39, upload 0.26 |
| Clean build, empty local cache, populated remote cache | 42 | 2.57 s | 61.2 ms | fetch 1.90, key 0.16, remote 0.39, restore 0.10 |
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
