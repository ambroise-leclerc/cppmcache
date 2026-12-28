# Changes to what users rely on

The release notes of each version list its pull requests. This file adds, by hand, what a user of
a [stable interface](docs/usage.md#stable-interfaces) has to know: a changed meaning, a value that no
longer does what it did, a warning that is new. It starts at 0.6.0.

## 1.0.0-rc.1

The candidate for 1.0, which only gets fixes until 1.0.0. From 1.0.0, the interfaces listed in
[docs/usage.md](docs/usage.md#stable-interfaces) change only in a major version. When upgrading from 0.8.0, two
things can be seen: the first build compiles everything again, and an unknown `key=value` in front of the compiler
stops the call.

- The list of the [stable interfaces](docs/usage.md#stable-interfaces) is complete for 1.0: it now names
  `cppmcache run`, `-V`, `-h`, starting under the name of the compiler, `CppmcacheScan.cmake`, the save
  and prune actions, and the exit code 127. None of them changed.
- Windows: a hit asks the file system far less. For a unit with a few hundred headers and `windows.h`,
  on an i7-8700 with real-time antivirus protection, the first hit goes from 4.5 s to 0.6 s and the later
  ones from 1.5 s to 0.27 s; on the CI runner, without it, from 1.2 s and 0.16 s to 87 ms and 32 ms.
- A miss of a unit with many headers in many directories costs less: working out where a header could shadow
  another goes through the directories once instead of in pairs.
- New: `basedir`, `compilercheck`, `disable`, `ignore_macros`, `log` and `recache` can be written in
  front of the compiler, `cppmcache basedir=/src/app g++ …`, and win over the environment.
- Changed: a `key=value` in front of the compiler that is not a known setting now stops the call with
  exit code 2. It was accepted and ignored.
- A miss of a source already compiled from another directory is counted as
  `compiled from another directory`, not as `no earlier entry for this object`, and `-s` names
  `CPPMCACHE_BASEDIR` when it is not set.
- With `CPPMCACHE_BASEDIR`, a macro whose value holds a path of the project no longer keeps the units that do
  not use it from being shared between checkouts. The units that use it are compiled in each.
- New: `CPPMCACHE_IGNORE_COMMENTS`, and `ignore_comments=` in front of the compiler: a header of which only comments
  changed, without moving a line, no longer makes its units miss. Off by default.
- New: the input `save-additions` of the setup action, with which a pull request keeps what it compiled for its
  next push without storing the whole cache again. Off by default.
- New: `-std=c++14` and the other modes that replace trigraphs no longer keep a unit out of the cache
  unless a file it reads holds one.
- Fixed: a first build with `-I<build directory>` no longer leaves out of the cache the units compiled
  while Ninja creates its own files there.
- With CMake 4.5 and GCC, `std` is compiled outside the launcher again: the documentation says so and
  gives the workaround. cppmcache now configures with CMake 4.5, without its tests.
- New: each release carries `cppmcache-release.cmake`, whose `cppmcache_use_release()` downloads the
  released binary from a project that pins one digest, and sets up the base directory, `std` with GCC
  and, when asked, the scans. The archives now hold `cmake/CppmcacheScan.cmake`.
- New: a unit that reads a binary file with `#embed` is cached.
- New: a unit that calls `__has_include` under another name, as those that include GoogleTest do, is
  cached.
- Changed: the format of the cache. Entries of 0.8.0 are not read, so the first build after the
  upgrade compiles everything again: they were stored without watching what `#embed` and `__has_embed`
  look for.
- Fixed: on Windows, an object whose path has 227 characters or more was compiled at every build, because
  the temporary file of its restoration did not fit in the 260 that the system allows. Elsewhere, so was
  one whose name has more than 222 bytes.
- An output that a hit could not write gives its own reason, `an output could not be restored`, with its
  path. It was reported as `the entry was evicted`.
- The reason of a miss is worked out against what the same build directory last stored, not against another
  checkout that shares the cache. The log and `cppmcache -s` name `-ffile-prefix-map` when a working directory
  that only debug information records made the miss, and `CPPMCACHE_IGNORE_MACROS` for a macro that holds a path.

## 0.8.0

- New: `cppmcache run` caches a command whose inputs and outputs are declared. Such calls are counted
  in the statistics with the compilations.
- New: `cmake/CppmcacheScan.cmake` caches the scans for module dependencies of CMake with GCC,
  Clang and MSVC. Each scan is counted as a call, hit or miss, in the statistics.
- A unit that holds the assembler's `.incbin` or `.include` directive is no longer stored: a change
  of the file it reads was not seen, and the old object was served. Such units are counted under
  `.incbin or .include in the source`, `in a header` or `in a macro definition`.
- A command with `--config`, `--config-system-dir` or `--config-user-dir` is passed through, as are
  `-fauto-profile`, `-ivfsoverlay` and the other options listed in
  [docs/usage.md](docs/usage.md#clang-configuration-files): a change of the file they name was not
  seen. The configuration files Clang reads without being told are now part of the key.
- On Windows, relocation passes paths to the compiler as they are written, no longer in lower case:
  `__FILE__` and `std::source_location` give the same spelling as without cppmcache.
- Started under another name than one that begins with `cppmcache`, cppmcache is the compiler of
  that name ([docs/usage.md](docs/usage.md#under-the-name-of-the-compiler)). Before, the compiler's
  `-c` was read as `--cleanup`, and nothing was compiled. A copy renamed so that it no longer begins
  with `cppmcache` has to be renamed back.
- The blobs of the local cache are stored zstd-compressed, except where the file system of the
  cache can clone files (`CPPMCACHE_COMPRESSION`, `zstd`, `none` or `auto`). zstd is therefore part
  of every build of cppmcache, also with `CPPMCACHE_REMOTE=OFF`. The setup action compresses.
- Entries stored by earlier versions are not served: the first build compiles everything again.
- New: the input `explicit-save` of the setup action and the action
  `ambroise-leclerc/cppmcache/save`, to save the cache right after the build, even when a later step
  fails.
- New: `CPPMCACHE_IGNORE_MACROS`, the macros of the command line that are left out of the key of a
  unit that does not use them.
- With Clang and debug information, a hit of a unit that imports modules no longer searches for what
  could shadow the sources their BMI records. With `import std`, such a hit took longer than the
  compilation.
- A miss says why: `-s` lists "Misses, by reason", `--print-stats` has `miss:<reason>` lines, and a
  `miss` line of the log ends with the reason, in a new last field.
- **The setup action installs the release it belongs to by default**, and no longer the latest one.
  A workflow that names no `version` and is pinned to a tag or a commit now keeps that version; give
  `version: latest` for the former behaviour.
- The setup action checks the provenance of the archive with `gh attestation verify` (input
  `verify-provenance`), against the commit it is pinned to: a commit that is not that of a release
  fails unless `sha256sums` is given or the check is turned off.
- New: the action `ambroise-leclerc/cppmcache/prune` deletes the caches that newer ones supersede.
  The save action saves nothing when the job added nothing to the cache.
- The setup action resets the statistics once it has restored the cache, so that `cppmcache -s` at
  the end of a job counts that job only, and no longer all the runs since the cache was created. The
  new input `zero-stats: false` keeps the totals.
- Over `CPPMCACHE_MAXSIZE`, the results of the build in progress are now kept ahead of older ones,
  and of them the earliest, so that a build slightly larger than the limit keeps most of its hits.
  `--cleanup` marks the start of a build. `-s` says when the limit is too low; `--print-stats` has the
  new names `evicted`, `evicted_bytes` and `evicted_current_build`, and the log an `evicted` line.
- The setup action tries its downloads again after an error that may be transient. The new input
  `on-download-failure: continue` lets the job go on without cppmcache when they all failed: the
  outputs are then empty.
- New: the input `restore` of the setup action. With `false`, the job starts from an empty cache
  directory, and still saves it if `save` allows.
- A unit is no longer refused, under `input changed during the compilation`, because another job of
  the build wrote to a directory where a header could shadow one of its headers and none does.
- Clang's source-based coverage (`-fprofile-instr-generate`, `-fcoverage-mapping`, `-fcoverage-mcdc`) is
  cached. It was passed through.
- New: clang-tidy is cached when cppmcache stands in front of it
  (`CMAKE_CXX_CLANG_TIDY="cppmcache;clang-tidy-21"`). It was passed through. Each analysis is counted as
  a call, hit or miss, in the statistics.
- A hit of a unit that reads many headers takes a fraction of the time it did, from the second one on for
  the same files: their state is looked at together.
- `-s` shows since when it counts, and `--print-stats` has a new name, `stats_zeroed`.

## 0.7.0

- No stable interface changes. The list of the interfaces that 1.0 will freeze is in
  [docs/usage.md](docs/usage.md#stable-interfaces); the trust model of a shared cache and the way to
  report a vulnerability are in [docs/usage.md](docs/usage.md#who-is-trusted) and `SECURITY.md`.

## 0.6.0

- `CPPMCACHE_DISABLE=0` no longer disables the cache. `0`, `false`, `no` and `off`, in any case, are
  false for `CPPMCACHE_DISABLE`, `CPPMCACHE_RECACHE`, `CPPMCACHE_VERIFY` and
  `CPPMCACHE_REMOTE_READ_ONLY`; any other value is still true. Before, any value set the switch.
- A setting that cannot be read (`CPPMCACHE_MAXSIZE=5Go`, a relative `CPPMCACHE_BASEDIR`, an unknown
  `CPPMCACHE_COMPILERCHECK` or `CPPMCACHE_REMOTE_COMPRESSION`, `CPPMCACHE_REMOTE_TIMEOUT_MS=10ms`)
  is reported, in the log as `config warning` and on the standard error of `-s`, `-c`, `-z` and `-C`,
  and its default is used. `CPPMCACHE_REMOTE_TIMEOUT_MS` used to read a trailing text such as `10ms`
  as 10; it is now refused.
- `cppmcache --show-config` is new.
- An option that cppmcache does not know (`cppmcache --foo`) answers `unknown option --foo` with exit
  code 2, where it tried to launch `--foo`.
- A cache directory that cannot be used makes the build go on without the cache, with one line on
  the standard error, where it used to fail the compilation.
- `damaged blob` lines can appear in `CPPMCACHE_LOG`, and `damaged_blob` in `--print-stats`.
