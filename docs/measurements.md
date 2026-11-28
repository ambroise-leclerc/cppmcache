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

The remote scenarios use the test server in `tests/integration/CacheServer.py`, which speaks
Bazel's HTTP caching protocol; ccache is not measured against it.

The tables below are not edited by hand: `tools/publish_measurements.py` writes them from the JSON
reports of `tools/compare_caches.py`, together with the README's table.

```sh
# From the artefacts of a CI run:
tools/publish_measurements.py --run <run id> --readme README.md --measurements docs/measurements.md
# From reports measured on a machine of your own, which you name:
tools/publish_measurements.py --block local --where "<machine>" --measurements docs/measurements.md gcc.json
```

## From CI

<!-- measurements:ci:begin -->
<!-- measurements:ci:end -->

## On a workstation

<!-- measurements:local:begin -->
<!-- measurements:local:end -->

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
- **ccache with MSVC.** ccache does cache module units with MSVC, and the build then fails as soon
  as an interface is edited. See [below](#why-ccache-breaks-the-msvc-build).
- **Where cppmcache gains nothing:** the first build of anything (a miss costs a full compilation),
  and, with Clang and MSVC, the units downstream of an interface whose source changed in any way,
  because their BMI changes with it. With GCC, shifting the lines of an interface changes its BMI.

## Why ccache breaks the MSVC build

<!-- Filled in from the BMI counts of a CI run. -->
