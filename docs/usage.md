# Using cppmcache

The [README](../README.md) has the short version. This page has the details.

## In GitHub Actions

The repository is also an action that installs a released binary, checks it against the checksums
of the release, puts it on the `PATH` and keeps the cache directory between runs.

```yaml
- uses: ambroise-leclerc/cppmcache@v0.8.0
  with:
    compiler: g++-16                    # part of the key of the saved cache
- run: cmake -S . -B build -G Ninja -DCMAKE_CXX_COMPILER=g++-16 -DCMAKE_CXX_COMPILER_LAUNCHER=cppmcache
- run: cmake --build build
- run: cppmcache -s
  if: always()
```

| Input            | Default                    | Meaning                                                        |
|------------------|----------------------------|----------------------------------------------------------------|
| `version`        | the release of the action  | version to install, such as `0.8.0`, or `latest`               |
| `sha256sums`     | empty                      | digests the archive must match, in `SHA256SUMS` format         |
| `verify-provenance` | `auto`                  | check that the Release workflow built the archive: `auto`, `required` or `false` |
| `on-download-failure` | `fail`                | after several attempts, `fail`, or `continue` without cppmcache, see below |
| `cache`          | `true`                     | restore the cache directory with `actions/cache`, and save it if `save` allows |
| `restore`        | `true`                     | restore the most recent cache; `false` starts from an empty one, see below |
| `save`           | the default branch         | which runs save the cache: `always`, `never`, or the name of a branch |
| `explicit-save`  | `false`                    | leave the saving to `ambroise-leclerc/cppmcache/save`, see below |
| `save-additions` | `false`                    | a run that `save` does not allow saves what it added, see below |
| `max-size`       | `1G`                       | sets `CPPMCACHE_MAXSIZE`; empty for cppmcache's default, `5G`  |
| `zero-stats`     | `true`                     | reset the statistics once the cache is restored, so that `cppmcache -s` counts this job only |
| `compiler`       | `$CXX`                     | the compiler, whose version becomes part of the key of the saved cache |
| `cache-key`      | empty                      | text added to the key of the saved cache                       |
| `base-directory` | the workspace              | sets `CPPMCACHE_BASEDIR`; empty leaves relocation off          |
| `remote`         | empty                      | sets `CPPMCACHE_REMOTE`                                        |
| `token`          | the token of the job       | looks up the latest release and reads the attestation          |

It sets `CPPMCACHE_DIR`, `CPPMCACHE_BASEDIR`, `CPPMCACHE_MAXSIZE` and
`CPPMCACHE_COMPILERCHECK=content` for the following steps. Its outputs are `version`, `path`,
`cache-directory`, `cache-key` and `saves`.

- **When GitHub does not answer.** A download that meets an error that may be transient (a 5xx, a 429, a
  connection that is refused, reset or cut) is tried five times, over half a minute. The job then
  fails, or, with `on-download-failure: continue`, goes on without cppmcache and with a warning: the
  output `path` is empty, and a build given that output has no launcher.

  ```yaml
  - uses: ambroise-leclerc/cppmcache@v0.8.0
    id: cppmcache
    with:
      on-download-failure: continue
  - run: cmake -S . -B build -G Ninja -DCMAKE_CXX_COMPILER_LAUNCHER=${{ steps.cppmcache.outputs.path }}
  - run: cppmcache -s
    if: ${{ !cancelled() && steps.cppmcache.outputs.path != '' }}
  ```

  A release that does not exist, a digest that does not match and a provenance that cannot be shown
  fail whatever this input says.
- **What is saved, and when.** Every run restores the most recent cache saved under its key that
  GitHub lets it see: a pull request sees those of its own branch and of the branch it targets. By
  default only the runs of the default branch save one, so pull requests use what it saved and add
  nothing; `save: always` saves from every run, as versions before 0.4 did. A run that saves stores
  a new copy under a key unique to the run, at the end of the job.
- **Saving after a failed job.** The cache is saved at the end of a job that succeeded: a test that
  fails loses what the job compiled, although the objects are good (a compilation that fails stores
  nothing). To keep it, give the setup action `explicit-save: true` and place the save action after
  the build (from 0.8.0):

  ```yaml
  - uses: ambroise-leclerc/cppmcache@v0.8.0
    with:
      explicit-save: true               # restores only; "save" still says which runs save
  - run: cmake --build build
  - uses: ambroise-leclerc/cppmcache/save@v0.8.0
    if: ${{ !cancelled() }}
  - run: ctest --test-dir build
  ```

  The save action also saves nothing when the job added nothing to the restored cache: no miss, and
  no hit served by the remote cache (`skip-unchanged: false` saves all the same). Saving right after
  the build also makes the cache available to the runs that start while the tests
  run. The save action saves nothing for a run that `save` does not allow.
- **A pull request that recompiles the same units at every push.** By default it restores what the
  default branch saved, so each push compiles again what the first one changed. `save: always` spares
  that, but every run stores the whole cache again. With `save-additions: true` (not yet in a
  release), a run that `save` does not allow stores only what it added, and the next runs of the same
  branch or pull request restore that on top of the cache of the default branch:

  ```yaml
  - uses: ambroise-leclerc/cppmcache@<commit>
    with:
      explicit-save: true
      save-additions: true
  - run: cmake --build build
  - uses: ambroise-leclerc/cppmcache/save@<commit>
    if: ${{ !cancelled() }}
  ```

  What earlier pushes added is stored again with the rest, so that the last entry is enough; the prune
  action deletes the others. [measurements.md](measurements.md#in-the-github-actions-cache-against-sccache)
  compares the three.
- **A default branch that compiles everything.** Where the binaries of the default branch must hold no
  object that came from a cache, its runs can still fill the cache of the pull requests (from 0.8.0):

  ```yaml
  env:
    ON_DEFAULT_BRANCH: ${{ github.ref == format('refs/heads/{0}', github.event.repository.default_branch) }}
  steps:
    - uses: ambroise-leclerc/cppmcache@v0.8.0
      with:
        restore: ${{ env.ON_DEFAULT_BRANCH != 'true' }}
    - run: cmake --build build
      env:
        CPPMCACHE_RECACHE: ${{ env.ON_DEFAULT_BRANCH }}
  ```

  `CPPMCACHE_RECACHE` is what guarantees it: every unit is compiled, whatever the local or the remote
  cache holds. `restore: false` spares a download that nothing would read, and keeps the entries of
  units that have changed since out of what is saved: the cache then holds one build, instead of
  growing up to `max-size`. The key is the same, so that pull requests restore it as usual.
- **Superseded caches.** Every run that saves adds an entry, and only the newest one of a key is
  restored: the older ones count against the repository's limit (10 GB by default) until GitHub
  evicts them, and that eviction can remove caches still in use. The prune action (from 0.8.0) keeps
  the newest entry of each key, per branch or pull request, and leaves every other cache alone. Give
  it a workflow of its own, with the permission to delete caches, which a job that builds a pull
  request must not have:

  ```yaml
  name: Prune the compiler caches
  on:
    schedule:
      - cron: "17 3 * * *"
    workflow_dispatch:
  permissions:
    actions: write
  jobs:
    prune:
      runs-on: ubuntu-latest
      steps:
        - uses: ambroise-leclerc/cppmcache/prune@v0.8.0
          with:
            unused-days: 14     # optional: the last cache of a compiler no longer used goes too
  ```

  `dry-run: true` lists what it would delete, and `token` replaces the token of the job, which must
  have the permission above.
- **The key** names the operating system, the architecture and the compiler: its name and a digest
  of the first line it prints for `--version` (for `cl`, of its banner), so that two compilers on
  one runner do not share a cache, and an upgrade of the compiler starts a new one. Without
  `compiler` or `CXX`, the key says `any-compiler`. `cache-key` tells apart jobs that differ in
  something else.
- **The size.** The restored cache is brought within `max-size` at once, and each compilation that
  stores something evicts the entries used least recently as needed, so the saved cache does not
  exceed it by more than what the last compilation stored. With a version of cppmcache older than
  0.4, which does not evict, the cache is left as it is.
- **The statistics** are not printed by the action at the end of the job: a composite action has no
  step of its own there. Add a step `cppmcache -s` with `if: always()`, as above.
- Binaries are published for Linux x86_64 and aarch64 (glibc 2.35 or later: Ubuntu 22.04,
  Debian 12), macOS 15 or later on Apple Silicon, and Windows x86_64.
  Intel Macs have no binary after 0.5.0. On another
  platform, build cppmcache inside your build with CPM, as below. The Linux binaries link the C++
  runtime statically and the C library dynamically, since the remote cache resolves host names;
  the few functions of a newer glibc that the static C++ runtime asks for are supplied by the binary
  itself (`CPPMCACHE_GLIBC_COMPAT`, `src/GlibcCompat.cpp`). The Linux and macOS binaries carry
  OpenSSL, linked statically, and find the system's roots wherever the distribution keeps them
  (`SSL_CERT_FILE` overrides it); the Windows binary uses Schannel and the Windows certificate store.
- **What is installed.** From 0.8.0, the action installs the release it belongs to, so one line names
  the version of the action and of the binary, and an update bot can maintain it:

  ```yaml
  - uses: ambroise-leclerc/cppmcache@<commit>   # v0.8.0
  ```

  `version` chooses another release, or `latest`. Before 0.8.0, the default was `latest`, whatever
  the action was pinned to. A release candidate, such as `1.0.0-rc.1`, is installed only by its own
  name: `latest` never leads to it.
- **Provenance.** Each release carries a `SHA256SUMS` file, which the action checks, and a build
  provenance attestation. The action verifies the attestation with `gh attestation verify`: the
  Release workflow of this repository must have built the archive from the tag of the release, and,
  when the action is pinned to a commit and installs its own release, **from that commit**. Pinning
  the commit of a release therefore pins the binary. A commit that is not that of a release fails
  this check: pin a release, or give `sha256sums`.
- Where `gh` cannot check, as in a container image without it, the action warns that the provenance
  was **not** checked; `verify-provenance: required` fails there instead, and `false` does not check.
  `SHA256SUMS` comes from the same release as the archive, so alone it detects a corrupted download
  and not a release whose archive and `SHA256SUMS` were both replaced.
- To pin the binary without `gh`, pass the digests you trust as `sha256sums`, in the same format. The
  action then compares the archive with them before extracting it or running anything from it, does
  not download the release's file and does not check the attestation. One value serves every
  platform, since each runner picks the line for its own archive:

  ```yaml
  - uses: ambroise-leclerc/cppmcache@<commit>   # v0.8.0
    with:
      version: 0.8.0
      sha256sums: |
        <sha256>  cppmcache-0.8.0-linux-x86_64.tar.gz
        <sha256>  cppmcache-0.8.0-linux-aarch64.tar.gz
        <sha256>  cppmcache-0.8.0-macos-arm64.tar.gz
        <sha256>  cppmcache-0.8.0-windows-x86_64.zip
  ```

- The token the action is given serves to look up the latest release and to read the attestation; it
  is removed from the environment before the downloaded binary runs.

## Under the name of the compiler

Where a build has no launcher setting, such as a plain makefile, cppmcache can stand for the compiler:
a symbolic link (on Windows, a link or a copy) named as the compiler, in a directory that comes first
in the `PATH`.

```sh
mkdir -p ~/cppmcache-links
ln -s "$(command -v cppmcache)" ~/cppmcache-links/g++
export PATH="$HOME/cppmcache-links:$PATH"
```

Under any name that does not start with `cppmcache`, every argument is the compiler's, `-c` and `-C`
included, and the compiler is the next program of that name in the `PATH` that is not cppmcache. If
there is none, the command fails with 127. The settings are those of the environment variables. To manage the
cache, call cppmcache by its own name.

## Scans for module dependencies

CMake scans each C++ source for the modules it provides and imports, without the compiler launcher.
Once every compilation is a hit, those scans are much of what a rebuild costs. With GCC, Clang and
MSVC, they can go through cppmcache too, by including [CppmcacheScan.cmake](../cmake/CppmcacheScan.cmake)
after `project()`, or without a change to the project:

```sh
cmake -DCMAKE_PROJECT_INCLUDE=/path/to/cppmcache/cmake/CppmcacheScan.cmake ...
```

The module prefixes CMake's scan rule with the cppmcache found on the `PATH`, or the one that
`CPPMCACHE_EXECUTABLE` names. A scan is then a call like any other, counted as a hit or a miss.
Its outputs record paths as given, so nothing of it is relocated: it is shared between builds of the
same location only. The scans of clang-cl are not cached.

**Measure before enabling it.** A hit checks the headers of the unit and the places where another
could shadow them, which for many headers can cost more than the scan
([measurements](measurements.md#scans-for-module-dependencies)).

## clang-tidy

An analysis by clang-tidy takes longer than the compilation of the same unit, and is cached like it.
Put cppmcache in front of the tool:

```sh
cmake -S . -B build "-DCMAKE_CXX_CLANG_TIDY=cppmcache;clang-tidy-21;--warnings-as-errors=*"
```

Outside CMake, the command takes the compilation after `--`: `cppmcache clang-tidy-21 a.cpp -- clang++ -c
a.cpp`. One that relies on a compilation database (`-p`, or no `--`) is passed through.

A hit prints what the analysis printed. Only an analysis that exits with 0 is stored: one that finds an
error runs again until it is fixed. Each counts as a call in the statistics, hit or miss, beside the
compilation of the same unit. The key and the entry hold:

- clang-tidy, by its path and the digest of its executable and of the libraries of LLVM it loads, its
  options, and the files that `--config-file` and `--load` name. A file that a plugin reads by itself is
  not followed: name it in front of the tool, `cppmcache extra_files_to_hash=rules.txt clang-tidy …`;
- every `.clang-tidy` in the directories of the source and of the files read, and above them: the options
  of a check can be those of the header it looks at. One that appears, changes or goes runs the analysis
  again;
- what the analysis read, as clang-tidy itself reports it: the headers, the BMIs of the imported modules
  and the sources of those modules, and where a header could shadow another;
- the compilation with its arguments, and the working directory. Nothing is relocated, since the findings
  name the files: an analysis is shared between builds at the same location only.

Passed through: the options that write or read a file other than those (`--fix`, `--export-fixes`,
`--store-check-profile`, `--vfsoverlay`…), an option that cppmcache does not know, a clang-tidy that is a
script, such as the one of Python's package, or that runs with `LD_PRELOAD` or `DYLD_INSERT_LIBRARIES`, and a compilation by MSVC or clang-cl. An analysis whose
configuration has `ExtraArgs` runs and is not stored.

## Data read with `#embed`

A unit that reads a file with `#embed` is cached like any other, whatever the file holds: it is not
preprocessed, so its digest says all there is to say. The directive has to name it as written,
`#embed "shader.spv"` or `#embed <shader.spv>`. A file is also looked for where one of the same name
would be read in its stead (beside the file of the directive for a quoted name, then in the
directories of `--embed-dir`), so that a file which appears there is seen.

A binary file that no such directive accounts for keeps its unit out of the cache: a textual header
with a stray NUL byte, or one that holds an `#embed` directive of its own. A unit that embeds a name
which a macro gives is not cached either, whatever the file holds. A file that a directive names is read for
`__has_include` tests too, since it may also be included. A unit that calls `__has_embed` is not
cached: its answer depends on files that the compiler does not report.

## Commands other than compilations

Code generators, shader compilers and asset converters run again in every fresh build directory. When
such a command is deterministic, its result can be cached like that of a compilation:

```sh
cppmcache run --input recipe.toml --input-list inputs.txt --output report.json --env LANG \
    -- tool recipe.toml -o report.json
```

**Nothing is guessed, unlike for a compiler: what is not declared is not tracked.** A file the command
reads that is not declared gives a stale result, silently. The key holds:

- the program, by the digest of its executable, the name it is called by and its path, and its
  arguments. The interpreter of a script, and the
  libraries and data that a program loads, are inputs to declare when they can change;
- the content of each `--input`, of each `--input-list` and of each file it names, one per line;
- the value of each variable named with `--env`, or that it is not set. The command still sees the whole
  environment;
- the names of the outputs, and the working directory: a result is shared between builds at the same
  location.

A hit writes the outputs and replays the standard output and error. Only a command that exits with 0
and writes every declared output is stored: the outputs it had are set aside while it runs, and put
back if it writes none. The command therefore starts without its outputs, as in a fresh build
directory: one that updates a file in place cannot be cached. `CPPMCACHE_RECACHE` runs the command every time, `CPPMCACHE_DISABLE` leaves the
cache out, and the remote cache is used as for compilations. A command that cannot be cached, a missing
input for instance, is run and counted as passed through.

`--check` runs the command even when its result is cached, and fails with 1 if an output differs from
the cached one: it shows a command that is not deterministic, or an input that was forgotten. It can only
show what differs on the machine and at the time it runs. Do not replay a step whose execution is the
point, such as a verification that serves as evidence.

With CMake, put it in front of a custom command:

```cmake
add_custom_command(OUTPUT report.json
    COMMAND cppmcache run --input "${recipe}" --output report.json -- $<TARGET_FILE:tool> "${recipe}"
    DEPENDS tool "${recipe}")
```

## Macros that change with every commit

A commit hash or a build number defined on the command line of many targets makes all of them miss at
every commit, although few files use it. Keeping the definition out of those targets is the best fix;
where that cannot be done, name the macro:

```sh
export CPPMCACHE_IGNORE_MACROS=BUILD_SHA,BUILD_NUMBER
```

A unit that does not use a listed macro then shares its entry whatever the value. A unit that uses it
is keyed with its value, as always. A macro is taken to be used when a file the compilation read, or
another definition, writes its name, comments included, or what looks like a part of it to be pasted.
**A name that a macro builds out of pieces in another way is not seen**: list only names that the code
writes whole, or not at all.

The list has no effect on a compilation where the macros are held by something that no scan reads: a
unit that provides a module or writes or uses a precompiled header or a header unit, or an option that
records macros or the command line in the object (`-g3`, `-fdebug-macro`, `-frecord-command-line`,
CodeView with MSVC: `/Z7`, `/Zi`). Such units are keyed with every definition. With Clang, the BMI of
a module unit records its definitions, so its importers can miss when it is compiled again with another
value: keep the macro off the units that provide modules. Reserved names (`_X…`, `…__…`) and `NDEBUG`
cannot be listed.

## Headers of which only comments changed

An edit to the comments of a header used everywhere compiles everything again. With

```sh
export CPPMCACHE_IGNORE_COMMENTS=1
```

a unit still hits when the only differences in the headers it reads are comments that nothing follows on
their last line, and empty lines at the end of a file. A comment may be reworded, removed, or added beside
code or in place of an empty line. The object restored is the one the compiler would have written: **an edit
that moves a line of code is a miss**, since `__LINE__`, `std::source_location` and debug information record
the lines.

It is off by default because it trusts cppmcache to tell comments from code, where a digest trusts nothing.
It changes nothing in these cases, where comments matter or could:

- the source itself: any edit of it is a miss;
- with Clang, `-g`, and with MSVC and clang-cl, `/Z7` and `/Zi`: the debug information holds a digest of each
  file. That of GCC holds none;
- a unit that provides a module, or writes or uses a precompiled header or a header unit, and any command
  with `-include`, which may use one;
- C, and C++ before C++14;
- a coverage mapping, `-Wdocumentation`, `-Weverything`, `-Wimplicit-fallthrough=1`, `-Wtrailing-whitespace`,
  `-Wleading-whitespace`, `/analyze`, `-Xclang`, `-mllvm` and plug-ins;
- a unit whose compilation printed a warning, which may quote a comment;
- a comment that holds `fall`, as `// fall through` silences a warning, `/*`, or characters beyond ASCII: it
  counts as code;
- a header with a trigraph, a line spliced inside a word, or an apostrophe left open in text that `#if` skips.

## Settings of one compilation

A setting can be written in front of the compiler, `key=value`, as with ccache. It is how a
`CMakeLists.txt` gives one to cppmcache, since it cannot set a variable of the environment for the
compilations of a build:

```cmake
set(CMAKE_CXX_COMPILER_LAUNCHER cppmcache "basedir=${CMAKE_SOURCE_DIR}")
```

| Key                   | Stands for                                                                  |
|-----------------------|-----------------------------------------------------------------------------|
| `basedir`             | `CPPMCACHE_BASEDIR` ([sharing between locations](#sharing-a-cache-between-locations)) |
| `compilercheck`       | `CPPMCACHE_COMPILERCHECK`                                                   |
| `disable`             | `CPPMCACHE_DISABLE`                                                         |
| `ignore_comments`     | `CPPMCACHE_IGNORE_COMMENTS` ([comments](#headers-of-which-only-comments-changed)) |
| `ignore_macros`       | `CPPMCACHE_IGNORE_MACROS` ([macros](#macros-that-change-with-every-commit)) |
| `log`                 | `CPPMCACHE_LOG`                                                             |
| `recache`             | `CPPMCACHE_RECACHE`                                                         |
| `extra_files_to_hash` | files added to the key, separated by `:` (`;` on Windows); no variable      |

- A value is read as that of the variable, and the command wins over the environment. An empty value,
  `basedir=`, leaves the variable out.
- Any other key stops the call with exit code 2 and a message that names it: a setting that is
  accepted and ignored would be believed to be in effect.
- `--show-config` shows the settings of the environment only, since it is not a compilation. With a
  log, a value that cannot be read is said there, as for a variable.

## Sharing a cache between locations

By default the working directory and every absolute path of a command are part of its key, so two
checkouts of a project share nothing. Set `CPPMCACHE_BASEDIR` to the root of the checkout, as with
ccache's `base_dir`:

```sh
export CPPMCACHE_BASEDIR=$PWD        # the directory that holds both the sources and the build tree
```

- Absolute paths under that directory — source files and the values of options such as `-I` — are
  rewritten relative to the working directory, in the key **and in the command the compiler is run
  with**, so its outputs do not record the location either. Diagnostics then show relative paths.
- Paths outside it, such as system headers, stay absolute: they must be the same wherever the cache
  is shared.
- A path in a macro definition, `-DDATA_DIR="$PWD/data"`, is part of the program and is not rewritten: a
  unit that uses such a macro is compiled in each checkout. One that does not use it is shared, as if
  [`CPPMCACHE_IGNORE_MACROS`](#macros-that-change-with-every-commit) named it, and with the same exceptions.
  Nobody has said how the code uses the name, so it is also taken to be used where the files read could paste
  it together: from words of three letters or more anywhere, comments included (`DATA` and `DIR` in any header
  are enough), and from shorter ones in the body of a macro or in one call. A command that also undefines a
  macro (`-U`) keeps them all in the key.
- The unity files that CMake generates (`UNITY_BUILD`) include their sources by absolute path, and are
  compiled in each checkout. With CMake 4.0 or later, `-DCMAKE_UNITY_BUILD_RELOCATABLE=ON` makes those paths
  relative, and the files are shared.
- The working directory leaves the key, unless the object records it: with debug information, and
  no `-fdebug-prefix-map=` or `-ffile-prefix-map=` whose old directory contains the working
  directory, nor a relative `-fdebug-compilation-dir=` (Clang); and with the
  [coverage mapping](#coverage-split-debug-information-and-dependency-files) of Clang.
- A prefix map names the checkout by its absolute path. In the key, the directory it replaces is
  written relative to the working directory when it lies under the base, as other paths are, so
  `-ffile-prefix-map=$PWD=.` gives the same key in every checkout. The compiler still receives the
  map as written. This applies to `-fdebug-prefix-map=`, `-ffile-prefix-map=`,
  `-fmacro-prefix-map=`, `-fprofile-prefix-map=` and `-fcoverage-prefix-map=`, given once each
  with a single `=`: GCC and Clang read other forms differently, and they are left as written.
- The compiler compares the text of a map's directory, so a map of `/src/a` also rewrites
  `/src/ab/x.h`. A compilation that reads such a file is not stored. A path that only a `#line`
  directive names is not checked: a source that names the absolute path of another checkout in
  one would be served the object of that checkout.
- The build tree may lie outside the base directory, provided it keeps the same position relative
  to it in every checkout: the paths under the base are written relative to the working directory.
- Two machines also need the same compiler identity. The default one includes the date of the
  executable; `CPPMCACHE_COMPILERCHECK=content` uses its content instead.

Measured on this repository, built by CMake from one directory and then from another with the same
cache: 37 misses, then 37 hits. Between two machines, one filling a remote cache and the other
reading it, 25 misses became 25 hits ([measurements](measurements.md#between-two-machines)).

### GCC, checkouts and the version of CMake

GCC writes into a BMI the path of every BMI it imports, and reads them from there
([below](#a-module-in-several-targets)), so a module is shared between two checkouts only if the BMIs
it imports have the same path relative to the build directory in both. CMake chooses those paths.
For a module of an imported target it compiles a BMI of its own, in `<target>@synth_<hash>.dir`, and
the hash can depend on where the checkout is:

| CMake | `import std;` | Modules of a package found by `find_package` |
|---|---|---|
| up to 4.2 | not shared: `std` is an imported target, and the hash is that of the absolute build directory | not shared, for the same reason |
| 4.3 | shared: `std` is compiled by an ordinary target | not shared |
| 4.4 | shared | shared, when the package is installed at the same path: the directory has a number instead of a hash |
| 4.5 | shared, with [the workaround](#caching-the-std-module-with-gcc): the directory has a number instead of a hash | not measured |

"Not shared" holds for every unit that imports such a module, directly or not: it misses in the
second checkout, and is compiled. Rebuilding in the same checkout is not affected.

CMake 4.4 also compiles a second BMI of a module of the project for a target that imports it with
another C++ standard, `CXX_EXTENSIONS`, `CXX_STANDARD_REQUIRED` or compile option (warnings, macros
and include directories do not count). It names that BMI after the absolute path of its source, so
the units that import it are not shared. Giving both targets the same settings avoids it.

On this repository with GCC 16.1, the build of a second checkout served from the cache of the first
has 3 hits and 42 misses with CMake 4.1.6 and 4.2.3, 47 hits and no miss with 4.3.6, and 36 hits and
11 misses with 4.4.5, where the 11 are the tests, which import SpecLab with other settings.

## Sharing a cache between machines

With `CPPMCACHE_REMOTE` set, cppmcache also uses a server of
[Bazel's HTTP caching protocol](https://bazel.build/remote/caching#http-caching): blobs under
`/cas/<sha256>`, action results under `/ac/<sha256>`. That is what
[bazel-remote](https://github.com/buchgr/bazel-remote) serves, and the layout ccache's own HTTP
storage calls `bazel`.

```sh
docker run -d -p 8080:8080 buchgr/bazel-remote-cache --max_size=10 --dir=/data
export CPPMCACHE_REMOTE=http://localhost:8080
```

- The local cache is always consulted first: a local hit costs no network request.
- A result missing locally is fetched from the server, checked against its digest, and kept in the
  local cache. A new result is published after it has been stored locally, unless the cache is
  read-only.
- The server never fails a build. If it cannot be reached, or refuses the credentials, cppmcache
  counts a remote error, leaves it alone for the rest of that compilation, and carries on with the
  local cache.
- Requests are pipelined: a compilation sends its requests in a few batches without waiting for
  each answer, and a miss publishes its result in four round trips. A server, or a proxy in front
  of it, must therefore accept pipelined HTTP/1.1 requests, as bazel-remote and nginx do. It
  should also disable Nagle's algorithm on its connections (`TCP_NODELAY`, the default of both):
  otherwise each answer of a batch after the first waits for the client's delayed acknowledgement,
  40 ms. A server that refuses pipelining altogether is detected, and then sent one request at a
  time.
- Content blobs are asked for compressed (`Accept-Encoding: zstd`): bazel-remote stores them
  compressed and sends them so, about five times smaller for object files and BMIs. With
  `CPPMCACHE_REMOTE_COMPRESSION=zstd` they are uploaded compressed too (`Content-Encoding: zstd`
  and `X-Digest-SizeBytes`, as bazel-remote takes them). Leave it unset with a server that does not
  understand that encoding: it would store the compressed bytes, which every client would then
  refuse as not matching their digest.

### The gRPC interface

A `grpc://` or `grpcs://` URL makes cppmcache speak the gRPC interface of the
[Remote Execution API](https://github.com/bazelbuild/remote-apis) instead, as servers such as
BuildBuddy, Buildbarn or bazel-remote (on its gRPC port, 9092 by default) offer it:

```sh
export CPPMCACHE_REMOTE=grpcs://cache.example.com/my-instance
```

- `grpcs://` is gRPC over TLS (ALPN `h2`), with the same server authentication and credentials as
  `https://` below; `grpc://` is HTTP/2 without TLS. The default port is 443 for `grpcs://`, 80 for
  `grpc://`: a server on 9092 needs it written.
- The path, if any, is the instance name (`my-instance` above).
- Results and blobs go through ActionCache.GetActionResult and UpdateActionResult,
  ContentAddressableStorage.FindMissingBlobs, BatchReadBlobs and BatchUpdateBlobs, and
  ByteStream.Read and Write for blobs above 3 MiB. A manifest is stored as an ActionResult, as over
  HTTP, under a digest whose size is a nominal 1.
- CI runs the same test against bazel-remote, Buildbarn (bb-storage) and BuildBuddy, which differ
  in the limit on the size of a batch, the status of a missing blob and the names of ByteStream
  resources, and against a small server of its own that refuses batches, to cover the fallback: a
  batch that a server refuses with INVALID_ARGUMENT or RESOURCE_EXHAUSTED is sent blob by blob
  through ByteStream. Recent Buildbarn releases need content-defined chunking in their
  configuration, which cppmcache does not use; CI runs the last one without it.
- Blobs travel uncompressed, and the client is written in this project (HTTP/2 and HPACK
  included) rather than taken from the gRPC libraries, which would weigh on every project that
  imports cppmcache.

### TLS and credentials

An `https://` URL makes every connection TLS 1.3, and the server is authenticated with the Web PKI:
its certificate must chain to a trusted root and name the host of the URL, and be within its dates.
The roots are the system's, or only those of `CPPMCACHE_REMOTE_CA_CERT`, a PEM file, for a server
whose certificate comes from a private authority. There is no option to skip the verification.

The system's roots are the ones the platform trusts: the Windows ROOT store, the anchors that
Security.framework gives on macOS, and the distribution's CA bundle (or `SSL_CERT_FILE`) elsewhere.
CI installs a test root in the system's store on macOS (the System keychain) and on Windows (the
Root store) and checks that https then accepts it, so a company root installed there needs no
`CPPMCACHE_REMOTE_CA_CERT`. On Linux, add it to the bundle of the distribution
(`update-ca-certificates`).

```sh
export CPPMCACHE_REMOTE=https://cache.example.com
export CPPMCACHE_REMOTE_TOKEN_FILE=/run/secrets/cache-token   # or CPPMCACHE_REMOTE_TOKEN=...
```

| Variable                          | Sent as                                                    |
|-----------------------------------|------------------------------------------------------------|
| `CPPMCACHE_REMOTE_TOKEN`          | `Authorization: Bearer <token>`                            |
| `CPPMCACHE_REMOTE_USER` and `CPPMCACHE_REMOTE_PASSWORD` | `Authorization: Basic …` (RFC 7617), as bazel-remote's `--htpasswd_file` expects |

- Each secret can be given in a file instead, named by the same variable followed by `_FILE`
  (`CPPMCACHE_REMOTE_TOKEN_FILE`, `CPPMCACHE_REMOTE_PASSWORD_FILE`); a trailing line break is
  ignored. A token and a user are exclusive.
- Credentials in the URL (`https://user:password@host`) are refused, and no message, log line or
  statistic repeats a URL as it was given, a token or a password.
- Credentials are sent over `http://` too, in clear text: keep that to a network you trust.
- In GitHub Actions, pass a secret through the environment of the build step:
  `env: CPPMCACHE_REMOTE_TOKEN: ${{ secrets.CACHE_TOKEN }}`.

The TLS of a build depends on its platform: Schannel on Windows (Windows 10 has no TLS 1.3 client:
Windows 11 or Windows Server 2022 is needed), OpenSSL 3 elsewhere. The released binaries carry
what they need; see [Building it](#building-it) for a build of your own.

## Who is trusted

A shared cache moves objects from the machine that built them to the machines that link them. What
the checks of cppmcache prove, and what they cannot, decides who may be allowed to write to it.

**What the digests protect from.** Every blob that cppmcache fetches is hashed and compared with the
digest that named it: a server that corrupts a file, a proxy that truncates it, or a disk that
flips a bit is noticed, the blob is refused, and the unit is compiled. A damaged local entry is
treated the same way (the size is always checked, the digest with `CPPMCACHE_VERIFY`). The TLS of
`https://` and `grpcs://` protects the connection: nobody on the path reads or changes it.

**What they do not protect from.** A digest proves that a blob is the one an action result names.
It says nothing of who wrote that action result. Whoever can write to the remote cache can publish
an action result, for the key of a compilation they know, that names an object of their choice with
its correct digest; the machines that then ask for that compilation fetch the object, find it
matches, and link it. This is true of every cache of the Remote Execution API, not only of
cppmcache, and no client can tell such a result from a good one. So:

- A remote cache that many people can write to is as trusted as the least trusted of them, and what
  they publish ends up in the binaries of everyone who reads it.
- A cache that CI fills from branches that anyone can push to, or from pull requests, is a way to
  put an object into the builds of the main branch.

**The recommended setting** is to let only trusted builds write, and everyone else read:

- Builds of the main branch, run by the maintainers, publish: they have the credentials of a
  writing account.
- Every other build, developers' machines and pull requests, sets `CPPMCACHE_REMOTE_READ_ONLY=1`,
  with credentials of an account that can only read. The variable is a promise of the client, no
  more: it restrains nobody who edits the environment or runs another client. What keeps a
  reader from writing is the server, which has to refuse writes for the credentials that readers
  have (bazel-remote with `--htpasswd_file` and `--allow_unauthenticated_reads` accepts reads from
  anyone and writes only with a password; a proxy that lets only `GET` and `HEAD` through does the
  same for a server that has no accounts).
- Where there are no readers' credentials, the remote cache is for trusted builds only.

**Pull requests from forks.** A workflow triggered by `pull_request` from a fork gets no secrets and
a read-only token: it cannot write to a remote cache that wants credentials, and cannot save the
cache of the setup action. Keep it so. In particular:

- Do not give the credentials of a writing account to a job that runs the code of a pull request,
  which includes `pull_request_target` and `workflow_run` workflows that check it out: the code can
  read them, and publish what it likes.
- A default branch that compiles everything, with `CPPMCACHE_RECACHE=1` and the `restore: false` of the
  setup action ([above](#in-github-actions)), puts no object of a cache into what it builds, while the
  pull requests still get their hits.
- With the setup action, `save` defaults to the default branch: the runs of pull requests restore
  the cache and never save one. Do not set `save: always` on a repository that builds code from
  forks, because then a pull request can store a cache that the next run of another branch
  restores. That cache is a local cache in the sense of the next paragraph: whoever can write to it
  is trusted.
- Prefer the remote cache of readers: with `remote` set and no credentials that can write, a fork's
  pull request can use what the main branch published and add nothing.

**The local cache.** `CPPMCACHE_DIR` is read as it is: whoever can write to it can replace an
object, together with the entry that names it, and the next build links that object. A directory
shared between users is shared trust. cppmcache does not set the permissions of what it creates:
on Linux the directories and the blobs follow the umask (775 and 664 were seen with a umask of
002), so on a shared machine set a umask of 077 for the user who builds, or point each user to a
directory of their own. The cache of a CI job that runs untrusted code is that job's: do not keep it
for a more trusted job.

**Credentials.** A token or a password is never printed, logged or counted: not in a message, in a
line of `CPPMCACHE_LOG`, in `--show-config` or in the statistics, and a URL that the client
rejects is never repeated as it was given. Credentials in a URL are refused. Over `http://` they are sent in
clear text, with everything else the client sends; keep `http://` to a network that you trust, and
use `https://` or `grpcs://` otherwise. Give secrets through the environment of the step, or in a
file (`CPPMCACHE_REMOTE_TOKEN_FILE`), not on a command line.

To report a vulnerability, see [SECURITY.md](../SECURITY.md).

## Importing it with CPM

A project can fetch cppmcache with [CPM.cmake](https://github.com/cpm-cmake/CPM.cmake), build it as
part of its own tree and compile chosen targets through it:

```cmake
CPMAddPackage("gh:ambroise-leclerc/cppmcache#<commit>")
cppmcache_enable(my_library my_executable)
```

`cppmcache_enable()` makes cppmcache the compiler launcher of each target and makes the target
depend on the tool, so it is built before the first cached compilation. An imported cppmcache
builds no tests, installs nothing and leaves the importing project's settings alone. Because it is
written with `import std;`, the importing project must open CMake's gate for it, by setting
`CMAKE_EXPERIMENTAL_CXX_IMPORT_STD` before its own `project()` call (up to CMake 4.4: 4.5 has no
gate).

## From the CMake files of a project

`cppmcache-release.cmake`, an asset of each release after 0.8.0, downloads the binary of that release
and makes it the compiler launcher, with CMake 3.21 or later:

```cmake
file(DOWNLOAD https://github.com/ambroise-leclerc/cppmcache/releases/download/v<version>/cppmcache-release.cmake
     ${CMAKE_BINARY_DIR}/cppmcache-release.cmake
     EXPECTED_HASH SHA256=<digest from the release notes>)
include(${CMAKE_BINARY_DIR}/cppmcache-release.cmake)
cppmcache_use_release([REQUIRED] [PREFER_INSTALLED ON|OFF] [BASEDIR <directory>|OFF] [SCANS ON|OFF])
```

The digest pins the file, and the file holds the digests of the four archives, so that an update
changes two values: the version in the address and that digest. `cppmcache_use_release()`:

- takes `CPPMCACHE_EXECUTABLE` when it names a program; else an installed `cppmcache` of at least
  that version (`PREFER_INSTALLED`, on by default); else the archive of the host, downloaded into
  `CPPMCACHE_DOWNLOAD_DIR` (a variable of CMake or of the environment) or the cache directory of the
  user, checked and extracted once for all build trees;
- sets `CMAKE_C_COMPILER_LAUNCHER` and `CMAKE_CXX_COMPILER_LAUNCHER`, and leaves one that is set, in
  which case nothing below is done either;
- gives the launcher [`basedir=`](#settings-of-one-compilation), the source directory by default, so
  that build directories inside it and other checkouts share the cache with no environment variable
  (left out when `CPPMCACHE_BASEDIR` is in the environment; `BASEDIR OFF` gives an empty one, which sets
  the environment aside);
- with GCC and a CMake that compiles `std` without the launcher (up to 4.2, and 4.5), sets
  [`RULE_LAUNCH_COMPILE`](#caching-the-std-module-with-gcc), unless it is set or a C launcher of the
  project is left, which that rule would reach too;
- with `SCANS ON`, runs the [dependency scans](#scans-for-module-dependencies) of modules through cppmcache: measure
  first;
- goes on without a launcher, with one message, when the generator takes none (Visual Studio and
  Xcode ignore it), when the platform has no archive or it cannot be
  downloaded; `REQUIRED` makes that an error. An archive whose digest differs is always an error.

Without a change to the project, a copy of the file is enough, given with
`-DCMAKE_PROJECT_TOP_LEVEL_INCLUDES=<path>`: it applies itself, and the variables
`CPPMCACHE_PREFER_INSTALLED`, `CPPMCACHE_BASEDIR`, `CPPMCACHE_SCANS` and `CPPMCACHE_REQUIRED` stand for
the arguments. It needs CMake 3.29 or later.

`CPPMCACHE_RELEASE_URL` names another place for the archives, such as a mirror: the digests still say
which files are accepted. A build that must not reach the network can also keep a copy of the file
in the repository and set `CPPMCACHE_EXECUTABLE`.

## Caching the `std` module with GCC

With Clang and MSVC, CMake builds the `std` module in a target of its own, which uses the compiler
launcher like any other, and CMake 4.3 and 4.4 do so with GCC too. With GCC, CMake up to 4.2,
and 4.5 again, declares `std` as an imported target, whose BMI is compiled for its consumers by a
target CMake synthesises (`__CMAKE__CXX23@synth_<hash>`, or `@cmake_cxx_std@synth_<number>` with
4.5), with `-fmodule-only`. The Ninja generator never applies the launcher to those compilations:
`cmNinjaTargetGenerator::WriteCxxModuleBmiBuildStatement()` does not set the `LAUNCHER` variable
the rule expects, up to CMake's current development branch
([CMake issue 28338](https://gitlab.kitware.com/cmake/cmake/-/work_items/28338)). With every version of CMake, the
same holds for every module of an imported target, such as an installed library that exports
modules. The `std` module is the
longest compilation of a small project (about 4 s with GCC 16.1), and every unit waits for it.

`RULE_LAUNCH_COMPILE` does reach those compilations. Setting it in the top-level `CMakeLists.txt`,
or in a file passed with `-DCMAKE_PROJECT_TOP_LEVEL_INCLUDES=<file>`, caches them too:

```cmake
set_property(GLOBAL PROPERTY RULE_LAUNCH_COMPILE /path/to/cppmcache)
```

On this repository with GCC 16.1, a clean build from a populated cache then takes 0.8 s instead of
4.7 s (medians of three rounds on a 12-core Ryzen 9 3900X). Two things to know:

- CMake documents `RULE_LAUNCH_COMPILE` as meant for its own use by CTest; it may change.
- It also prefixes the dependency scans (`-E`), which cppmcache passes straight to the compiler
  and counts as passed through.

The workaround caches the BMI, but does not change its path: it does not make checkouts
[share their modules](#gcc-checkouts-and-the-version-of-cmake).

It can be combined with `CMAKE_CXX_COMPILER_LAUNCHER=cppmcache`: cppmcache named twice in a row
runs once.

## MSVC Debug builds

CMake compiles MSVC's Debug and RelWithDebInfo configurations with `/Zi` by default. `/Zi` writes the
debug information to a PDB that every compilation of the target updates in turn, through the
`mspdbsrv` server: `/Fd` names one file per target, not per object. Restoring a cached copy of that
file would replace what the other compilations wrote to it, so cppmcache passes these commands to
the compiler, and `cppmcache -s` counts them under `unsupported option /Zi`.

`/Z7` puts the debug information in each object instead, where the linker collects it into the
program's PDB as before; cppmcache caches it. With CMake 3.25 or later and policy CMP0141 set to
`NEW`, which `cmake_minimum_required(VERSION 3.25)` or later does, configure with:

```sh
cmake -S . -B build -G Ninja -DCMAKE_MSVC_DEBUG_INFORMATION_FORMAT=Embedded
```

Without that policy, the option is part of `CMAKE_CXX_FLAGS_DEBUG` and
`CMAKE_CXX_FLAGS_RELWITHDEBINFO`: replace `/Zi` with `/Z7` there.

## Clang's two-phase compilation

Clang can compile a module interface in two steps: `--precompile` writes its BMI, then
`-c api.pcm` compiles that BMI to an object. Both are cached. The first is like any compilation,
its output being the BMI. The second reads the BMI it compiles and those of the command, and Clang
writes no dependency file for it; it also reads the sources the BMIs were compiled from, so those,
as `clang -module-file-info` lists them, are its dependencies.

## Paths outside ASCII on Windows

cppmcache works in UTF-8 on Windows: its manifest sets the code page of the process to UTF-8, so its
arguments, its environment and the command lines it starts carry any character, not only those of
the machine's ANSI code page. This needs Windows 10 version 1903 or later, or Windows Server 2022;
on an older system the ANSI code page applies, as before.

- A response file in UTF-16 with a byte order mark, which MSVC and clang-cl accept, is read and
  cached like any other.
- One without a mark is read by cl in the machine's code page: cppmcache reads it if it is ASCII,
  and otherwise passes the command through, since it cannot know which file it names. Write such
  a file in UTF-16 to have it cached.
- The response file cppmcache writes for a relocated MSVC command is in UTF-16 when it names a path
  outside ASCII.

## clang-cl

clang-cl, Clang behind MSVC's command line, is cached for ordinary compilations. It takes cl's
options, and cppmcache asks it for Clang's dependency file with `/clang:-MD`. `/Zi` is cached with
it, since clang-cl writes the debug information in the object, as `/Z7` does. cl's module options
(`/interface`, `/ifcOutput`, `/reference`), `/sourceDependencies`, and Clang's own options handed
over with `/clang:` or `-Xclang` are passed through.

## GCC module mappers

GCC learns where the BMI of each module is from a module mapper. cppmcache caches the commands
whose mapper is a file, `-fmodule-mapper=<file>`, which is what CMake writes. The other forms are
passed through, counted under `-fmodule-mapper is not a file`:

| Form                                | What GCC talks to                                   |
|-------------------------------------|-----------------------------------------------------|
| `<file>?<ident>`                    | a file, read for one identifier                     |
| `\|<program> [args]`                | a program GCC starts                                |
| `<>`, `<>N`, `<IN>OUT`              | its standard streams or other descriptors           |
| `=<socket>`, `<host>:<port>`        | a server on a local or TCP socket                   |

Why they are not cached:

- **The key needs the BMIs before the compiler runs.** An entry names each imported module by its
  name and the digest of its BMI. To check one, cppmcache must know where each BMI is now; with a
  file it reads the file, with the others it would have to ask the mapper itself, in GCC's place,
  with the module mapper protocol (`HELLO`, `MODULE-IMPORT`…).
- **Asking is not free of effects.** The one build system known to use these forms, build2, talks
  to GCC over its standard streams (`<>`) from inside the build, and answers a request by building
  what is asked for, header units in particular. A launcher would have to sit between the two and
  relay the conversation, answering in GCC's place on a hit, which changes what the build system
  sees and when. A wrong answer there breaks the build rather than costing a miss.
- **A program or a socket server is outside the command.** What it answers depends on its own
  state and arguments, which the key cannot see.
- A file read for one identifier (`?<ident>`) could be read as GCC reads it; no build system is
  known to write one, and it is passed through until one does.

Supporting the other forms would mean proxying the protocol between GCC and the build system. It
will be reconsidered when a build system in use needs it.

## Header units

GCC's header units are cached: `-fmodule-header` compiles a header into a BMI that the module map
names by the header's path (`./units/hu.h units/hu.gcm`), and `import "hu.h";` reads it.

- A header unit is found by looking its header up in the search path, then its BMI by the header's
  path; the dependency file names only the BMI. The header is therefore a dependency of the units
  that import it, so that a header that comes to shadow it is seen, as for an include.
- In the input tree of an action, a header unit is named by the digest of its path, which would
  otherwise read as directories.
- Clang's header units are cached too: `-fmodule-header` writes the BMI as the output of the
  command, as `--precompile` does, and `-fmodule-file=<path>`, without a module name, gives it to
  an importer. Such a BMI is keyed by its path and its digest, and the sources it was compiled
  from, as `clang -module-file-info` lists them, are dependencies of the importer, so that a header
  that comes to shadow them is seen. Clang calls its header units experimental.
- MSVC's header units are cached too: `/exportHeader` compiles a header into the BMI that
  `/ifcOutput` names, and `/headerUnit header=BMI` gives it to an importer, which designates it by
  the header as written. MSVC's report names the header units a unit imported with their header
  and BMI; the header is a dependency. A report of an older toolset, which names the header alone,
  makes the result uncacheable.

## Precompiled headers

GCC, Clang and MSVC precompiled headers are cached, as CMake's `target_precompile_headers()`
writes them.

- A unit that uses one does not name it, nor the headers it holds, in its dependency file: GCC
  takes `p.h.gch` in place of a header named by `-include p.h`, Clang takes the file named by
  `-include-pch`, or `p.h.pch` beside `p.h`. cppmcache watches the places where the compiler would
  find one, as for a shadowing header, and a precompiled header found there is a dependency of the
  unit: a change of its header, which changes it, recompiles the unit.
- GCC writes a different precompiled header at every compilation, so its users miss whenever it is
  compiled again, and hit when it comes from the cache.
- Clang records the dates of the headers in a precompiled header and refuses it when they differ,
  so one restored into another checkout would break every unit that uses it. A Clang precompiled
  header is cached only when it is made with `-Xclang -fno-pch-timestamp`; otherwise it is passed
  through, counted under `Clang precompiled header without -fno-pch-timestamp`, and its users are
  still cached. With CMake, add the option to the targets that precompile headers.
- Clang refuses a precompiled header whose headers have changed: those headers, as
  `clang -module-file-info` lists them, are dependencies of a Clang unit that uses one. A change
  of their dates alone, which Clang also refuses when the precompiled header has timestamps, is not
  seen.
- A precompiled header records the absolute paths of its headers: it is not shared between
  checkouts.
- MSVC's are cached too: `/Yc` makes the precompiled header that `/Fp` names, which is stored
  with the object, and `/Yu` uses it, which makes it a dependency of the unit. A command without
  `/Fp` is passed through, and so are clang-cl's `/Yc` and `/Yu`.

## A module in several targets

Two targets that list the same module interface compile it twice, each into its own BMI. The key of
a compilation leaves out its output paths, so the second compilation is a hit when the two commands
are otherwise the same. They are not when the targets give the module different macro definitions or
options, which is then the reason it is compiled twice.

With GCC, a module that imports other modules is compiled once per target even then. GCC writes into
a BMI the path of every BMI it imports, and a unit that imports that module loads those modules from
there, not from its own module map. A BMI made in one target points to the BMIs of that target:
restored into another, it would make its importers read files that may not exist, which fails with
`failed to read compiled module`, or that are stale. The paths of the BMIs it imports are therefore
part of the key of a unit that provides a module. A module that imports nothing is shared.

Clang and MSVC are given every module a unit reads, by `-fmodule-file=` and `/reference`, and do not
look elsewhere: with Clang 21, a module that imports another is shared between targets, and its
importers compile with the BMIs of their own target. MSVC has not been measured.

## Coverage, split debug information and dependency files

`--coverage`, `-ftest-coverage`, `-fprofile-arcs` and `-gsplit-dwarf` (with Clang, also
`-gsplit-dwarf=split` and `=single`) are cached. The `.gcno` or `.dwo` file the compiler writes
beside the object, named after it (`obj/a.cpp.o` gives `obj/a.cpp.gcno`), is stored and restored
with it.

- The object records the name of its `.dwo` file, so with `-gsplit-dwarf` the path of the object is
  part of the key. A compilation that writes no `.dwo` file, as Clang without `-g` or on macOS,
  stores none.
- With coverage, the object records the absolute path of the `.gcda` file it writes at run time, and
  the `.gcno` file the working directory: both are part of the key, so coverage builds are not
  shared between checkouts.
- Clang's source-based coverage, `-fprofile-instr-generate[=<file>]` with `-fcoverage-mapping` and
  `-fcoverage-mcdc`, is cached as well, and writes nothing but the object. The object records the working
  directory, which is part of the key, and the names of the sources as the command spells them, which
  `llvm-cov` reports: the paths of such a command are not rewritten under `CPPMCACHE_BASEDIR`. With a
  relative `-fcoverage-compilation-dir=` (or `-ffile-compilation-dir=`) and `CPPMCACHE_BASEDIR`, the
  working directory leaves the key: build directories share their objects, and so do checkouts if the
  command names its files by relative paths. The options that read a profile (`-fprofile-instr-use=`,
  `-fprofile-use=`, `-fprofile-sample-use=`) are passed through.
- `-MP` is cached too: the dependency file written on a hit has an empty rule for every header, as
  the compiler's does.
- `-MMD` is cached. An entry must record every header, so the compiler is run with `-MD`, and
  cppmcache writes the dependency file the command asked for, without the headers of the
  compiler's own directories: those of its search path that neither the command nor the
  environment names. GCC decides by how a header was found, which cppmcache cannot see, so it lists
  more than GCC would: the headers of `-isystem` directories, and a project header included from a
  system header. A file of the compiler's directories included by an absolute path would be left
  out.
  When the result cannot be stored, the dependency file is the compiler's, with every header.
- `-MG` is valid only with `-M` or `-MM`, which preprocess without compiling: nothing to cache.

## Date and time macros

A unit that uses `__DATE__`, `__TIME__` or `__TIMESTAMP__` produces a different object at every
compilation, so it is compiled and not stored. The source, the headers it reads and the macros
defined on the command line are searched for them as the preprocessor reads them: a name inside a
comment, a string literal or a longer identifier does not count. Such units are counted under
`date or time macro in the source`, `in a header` or `in a macro definition`.

A macro built by token pasting is found when the paste is written in a macro body
(`#define D(x) __DA ## x`), or when two pieces of the name are handed to one
(`CAT(__DA, TE__)`). A name spelt from three pieces or more, each handed to a paste as an
argument, is not found.

## Clang configuration files

A command that names a configuration file (`--config`, `--config-system-dir`, `--config-user-dir`, and
`--config` or `/config` for clang-cl) is passed through: the file supplies options the key would not
see.

Clang also reads files that the command does not name, such as `clang++.cfg` beside the compiler or
in the directories its build sets for the system and the user. cppmcache asks each Clang once where
those are, and puts the path and content of every `.cfg` file there, and of the files they include,
in the key: changing one compiles again. A file whose options would pass a command through, or add an
input or an output (a module file, `-include`, `-gsplit-dwarf`…), passes every compilation of that
compiler through, counted under `option in a Clang configuration file`.
`--no-default-config` and `CLANG_NO_DEFAULT_CONFIG` turn these files off, for cppmcache as for Clang.

Other options that name a file whose content neither the key nor the dependency file would follow
are passed through too: `-fauto-profile`, and with Clang `-ivfsoverlay` (`/vfsoverlay` with clang-cl),
`-frandomize-layout-seed-file`, `-fsanitize-coverage-allowlist`, `-fsanitize-coverage-ignorelist`,
`-fbasic-block-sections=list=` and `-fmemory-profile-use`.

## `.incbin` and `.include` in the assembler

A file read by the assembler's `.incbin` or `.include` directive is an input of the compilation that
no compiler names in its dependency report. A unit that holds one of these directives is therefore
compiled and not stored. The source (assembly sources given with `-x` included), the headers it reads
and the macros defined on the command line are searched for them, inside string literals, where
`asm()` takes them, and bare. Comments do not count. Such units are counted under
`.incbin or .include in the source`, `in a header` or `in a macro definition`.

The search does not see:

- a directive put together by the compiler or the preprocessor: adjacent literals (`".inc" "bin"`),
  token pasting, a string built by a `constexpr` function;
- one that reaches a unit through a BMI or a precompiled header, such as inline assembly in a
  template of a module that the unit instantiates. The unit that writes the BMI is not stored, but
  its importers are.

## Bounding the size of the cache

The local cache holds at most `CPPMCACHE_MAXSIZE`, 5 GiB by default. A size is a number of bytes,
or of KiB, MiB, GiB or TiB with the suffix `K`, `M`, `G` or `T` (`Ki`, `KiB` and `KB` are read the
same: all are powers of 1024). `0` removes the limit.

```sh
export CPPMCACHE_MAXSIZE=2G
cppmcache --cleanup        # or -c: evicts now, if the cache exceeds the limit
```

- When the cache exceeds its limit, the entries used least recently are removed until it holds nine
  tenths of the limit, so that the next eviction is not due at the next compilation. A hit counts
  as a use. The blobs an entry needs, its objects and BMIs, are kept as long as one entry that is
  kept refers to them. An entry too large for the room left is evicted, and older ones that fit
  are still kept.
- The cache counts what each call stores, and only walks its files to measure itself when that
  count, added to the size it last measured, passes the limit. Every call checks it, hits included,
  so a limit lowered since applies at the next call. One process evicts at a time; the others go on
  compiling.
- Memoised digests and include search paths are evicted with the rest, by the time they were
  written: they only cost a computation to replace.
- What is stored while the limit is `0` is counted too, so a limit set later applies at once.
- An entry being evicted while another process restores it is not an error: that process compiles
  instead, as on a miss. A blob that a compilation stores, or stores again, while an eviction runs
  is spared; one it stored just before the eviction began may be removed before its entry is
  written, and that entry then misses once. Temporary files that a killed process left behind are
  removed after a day.
- `cppmcache -s` shows the size of the cache and its limit; `--print-stats` gives both in bytes.
- Blobs are stored zstd-compressed, and the limit counts what they take, except where the file
  system of the cache can clone files (XFS with `reflink`, Btrfs, APFS): there they are stored as
  they are, so that a restored file shares their blocks. `CPPMCACHE_COMPRESSION=zstd` compresses
  everywhere, which suits a build folder on another file system than the cache; `none` never does.
  Both forms are read whatever the setting, so changing it loses nothing
  ([why](design.md#compressed-blobs)).

## `-march=native` and the processor

`-march=native`, `-mtune=native` and `-mcpu=native` mean the processor of the machine that compiles,
which the text of the option does not say. The setup action makes compiler identities equal
between machines (`CPPMCACHE_COMPILERCHECK=content`), and a remote cache is shared by machines
of different generations: with the text alone, one could be served code that uses instructions
the other lacks, and stops with `SIGILL`.

For these options cppmcache asks the compiler what they stand for, with `-###`, which expands them
without compiling anything, and puts the answer in the key: the processor, its features and, with
GCC, the cache sizes. Two processors never share an entry, and two machines with the same one
do. It costs one run of the compiler's driver per call, a few milliseconds; the answer is not
kept in the cache directory, because it would travel with it to a machine of another processor.

A compiler that does not say what the option stands for is passed through, with the reason `the
compiler does not say what a native processor option stands for`. So is clang-cl, whose
`-march=native` is not asked about (`native processor option with clang-cl`). MSVC has no such
option: `/arch` and `/favor` name their target.

## When the cache directory cannot be used

A cache never makes a build fail that the compiler alone would pass. The cache directory is checked
once per call, and what happens depends on what is wrong with it:

| State of the directory | What cppmcache does |
|---|---|
| it cannot be created (its parent is read-only, or is a file), is a file, or its default place is under a home directory that does not exist | the compiler runs as if cppmcache were not there; the standard error says once, `cppmcache: the cache directory <path> cannot be used (<error>): compiling without the cache` |
| it exists and holds the entries, but no new file can be created in it (a cache mounted read-only) | hits are served; a miss compiles and is not stored, as `uncacheable: the cache directory is read-only`; the files of the call go to the system's temporary directory; nothing is printed |
| the disk is full | as for the first row, with the error `No space left on device`; if it fills up during a compilation, the diagnostics captured so far may be incomplete, so the compiler is run again without the cache |

A read-only cache directory serves a remote cache's hits only if their blobs are already in it:
fetching them means storing them locally.

A disk that fills up is noticed by the free space left where the compiler's output is captured. A
quota that is reached while the disk still has room is not: the diagnostics of that call may be
incomplete.

## The size of the cache

`CPPMCACHE_MAXSIZE` (5G by default, 1G with the setup action) should hold what one build needs, with
a margin: build once from an empty cache with `CPPMCACHE_MAXSIZE=0`, which sets no limit, and read
"Cache size" in `cppmcache -s`. With debug information and sanitizers, a build of a few hundred units
can need more than a gigabyte.

When the cache is over its limit, the entries used least recently are evicted until it holds nine
tenths of it. Those of the build in progress are spared first: that build is what was stored or used
since `cppmcache --cleanup` last ran in the past 24 hours, as the setup action does before the job's
build, and otherwise in the last hour. If they alone do not fit, the most recent ones are evicted, not the oldest: a build
asks for its units in about the same order each time, so a cache a little too small then still gives
hits for the part that fits, instead of none. `cppmcache -s` says when that happened ("This build
needs more than CPPMCACHE_MAXSIZE"), and the log has an `evicted` line.

## Reading the statistics

Every compilation has one outcome, and the same word names it in the statistics and in the log:

| Outcome       | What happened                                                                     |
|---------------|-----------------------------------------------------------------------------------|
| `hit`         | the outputs were restored from the cache                                          |
| `miss`        | the compiler ran and its outputs were stored                                      |
| `uncacheable` | the compiler ran, but its outputs could not be stored: an input could not be identified |
| `passthrough` | the command was handed to the compiler unchanged: cppmcache cannot cache it       |
| `failed`      | the compiler ran and failed; nothing was stored                                   |

The counters cover the time since `cppmcache -z` last reset them, or since the cache directory was
created if it never did; `-s` shows that date. They live in the cache directory, and so travel with
it. The setup action resets them once it has restored the cache, so that in a workflow they cover the
compilations of the job (`zero-stats: false` keeps the totals).

`cppmcache -s` counts them, then lists why compilations missed, were passed through or were not
stored, the most frequent reasons first:

```text
Misses, by reason:
  option -DBUILD_SHA: value changed                           279
  the BMI of an imported module changed                         6
Passed through, by reason:
  unsupported option /Zi                                        6
  not a compilation (-c missing)                                2
```

`cppmcache --print-stats` prints the same counters for programs, one `name<TAB>value` per line. The
names below are stable: they are not renamed or removed in a later version, and new ones may be
added. A program should ignore the names it does not know.

| Name               | Counts                                                     |
|--------------------|------------------------------------------------------------|
| `hit`              | hits, remote ones included                                 |
| `miss`             | misses                                                     |
| `uncacheable`      | compilations not stored                                    |
| `passthrough`      | commands passed through                                    |
| `failed`           | failed compilations                                        |
| `remote_hit`       | hits whose result came from the remote cache               |
| `remote_miss`      | lookups that the remote cache could not answer either      |
| `remote_store`     | results published to the remote cache                      |
| `remote_error`     | failed requests to the remote cache, each one counted      |
| `damaged_blob`     | blobs of the local cache found damaged and removed         |
| `cache_size`       | size of the local cache, in bytes (not a counter)          |
| `max_size`         | the limit of `CPPMCACHE_MAXSIZE`, in bytes; 0 for none     |
| `evicted`          | results evicted to keep the cache within its limit         |
| `evicted_bytes`    | bytes those evictions removed                              |
| `evicted_current_build` | of the results evicted, those the build in progress had stored or used |
| `stats_zeroed`     | when the counters were last reset, in seconds since 1970; 0 if never (not a counter) |

Then come the reasons, one line each: `miss:<reason>`, `passthrough:<reason>` or `uncacheable:<reason>`, followed by
the count. A reason is a short phrase without file names, such as `unsupported option -fprofile-*`;
the file concerned, if any, is in the log. Before version 0.3, `passthrough` was named `bypass`;
what a cache counted under that name is still counted.

### Why a compilation missed

A miss is compared with the last entry stored for the same object file, and the first thing that
differs is its reason: no earlier entry for the object; the same source compiled from another
directory (below); the compiler; an option added, removed or
changed, by its name (`-DNAME`, or `/DNAME` with MSVC, for a macro, whose value is never shown); the order of the options;
an environment variable or the working directory; the source; a header, then the BMI of an imported
module, by its name; the set of headers or modules read; a header that could shadow another; an output
that could not be restored although the entry matched; or the entry was evicted. The log gives the name of the file or module concerned at the end of the `miss`
line. A chain of misses has one root: hundreds of "the BMI of an imported module changed" lead to
the one unit whose option changed. A cache that was just restored from another branch explains its
misses against what that branch last stored. Checkouts that share a cache are each compared with what they
stored themselves, and with another's only for an object they never stored.

Where something can be set against the reason, the log says it after the reason, and `cppmcache -s` below
it: `-ffile-prefix-map=` for a working directory that only debug information records, and
[`CPPMCACHE_IGNORE_MACROS`](#macros-that-change-with-every-commit) for a macro that holds a path.

**Compiled from another directory.** Without `CPPMCACHE_BASEDIR`, a second build directory or
checkout shares nothing, and has no entry of its own for its objects. When the same source was
compiled into an object of the same name, from the working directory, by the same compiler with the
same options and values (paths apart, which differ with the directory), the reason says so and the log names that directory; `cppmcache -s` then adds a line
that names the variable. See [Sharing a cache between locations](#sharing-a-cache-between-locations).

## Reading the log

`CPPMCACHE_LOG=<file>` makes every call append one tab-separated line to that file: the time the call
started, in UTC, the outcome (one of those above, `remote hit`, `remote error` or `error`), the
object file, the reason or the digest of the action, then where the time went, in milliseconds:

```text
2026-11-29T17:10:32.714Z	miss	CMakeFiles/app.dir/main.cpp.o	3f2a…	total=4890.2 key=1.3 match=0.4 prepare=0.2 compile=4861.0 inputs=18.9 shadows=2.1 store=6.3
```

A `remote error` line is written for every failed request to the remote cache, and a `damaged blob`
line for every blob of the local cache that was found damaged and removed. An `evicted` line says that
a call made room in the cache, and a `config warning` line that a setting cannot be read. In all four
cases the call goes on, and has its own line. `cppmcache run --check` logs `check passed` or
`check failed` where it had a result to compare with. A command passed through is logged after the
compiler has run, with its time under `compile`.

| Phase     | What it covers                                                                  |
|-----------|---------------------------------------------------------------------------------|
| `key`     | reading the command, hashing the source and identifying the compiler            |
| `match`   | checking one recorded entry against the files on disk; one per entry tried      |
| `remote`  | asking the remote cache for the manifest, when no local entry matched           |
| `fetch`   | reading the result of a matching entry, from the remote cache if need be        |
| `restore` | writing the object and the BMIs of a hit                                        |
| `prepare` | what happens between the lookup and the start of the compiler                   |
| `compile` | the compiler itself                                                             |
| `inputs`  | hashing the headers and BMIs the compiler read                                  |
| `shadows` | looking for headers that could shadow them, and asking the compiler its search path the first time |
| `store`   | hashing and storing the outputs, the action and the manifest                    |
| `upload`  | publishing the result to the remote cache                                       |

The time of cppmcache itself is `total` minus `compile`.

## Stable interfaces

From 1.0.0, what follows is what you can rely on; the rest can change in any release. The release
candidates of 1.0.0 already have these interfaces: one of them would change only to repair a defect. A
change to the stable part is written in [CHANGELOG.md](../CHANGELOG.md).

**Stable.** An interface of this list is changed or removed only in a major version, and was
announced as deprecated in an earlier release, in its notes and, where cppmcache can tell that it
is used, by a warning on the standard error.

- The environment variables of `cppmcache --help`, the values they accept and what a value means,
  and what the default means (not the number: the default size of the cache may change, that it is
  bounded may not).
- The command line: `-s`/`--show-stats`, `--print-stats`, `--show-config`, `-z`/`--zero-stats`,
  `-c`/`--cleanup`, `-C`/`--clear`, `-V`/`--version`, `-h`/`--help`,
  `[key=value...] <compiler> [arguments...]`, where the compiler may be clang-tidy, and
  `run [options] -- <command> [arguments...]` with its options `--input`, `--input-list`, `--output`,
  `--env` and `--check`. A program whose name starts with `cppmcache` is cppmcache; under any other
  name it [stands for the compiler](#under-the-name-of-the-compiler) of that name.
- The [keys of the settings](#settings-of-one-compilation) that stand in front of a compiler, and what
  their values mean.
- What `run` [puts in the key and restores](#commands-other-than-compilations): what is declared, and
  nothing that is guessed.
- The exit codes: that of the compiler or of the command when cppmcache runs it or passes it through;
  2 for an option or a setting of a command that does not exist and for a `run` that is not well formed; 127 when cppmcache
  stands for a compiler that the `PATH` does not hold; 1 for a cleanup that another process is doing,
  for a `run --check` that finds a difference and for an error of cppmcache's own. A build that the
  compiler alone would pass is never made to fail by the cache.
- The inputs and the outputs of the setup action (`action.yml`), and the inputs of the save and prune
  actions (`save/action.yml`, `prune/action.yml`).
- The names of `--print-stats`, which are listed [above](#reading-the-statistics): none is renamed
  or removed, others may be added, so a program ignores the names it does not know.
- A line of `CPPMCACHE_LOG`: the order of its fields, the words that name an outcome, and the names
  of the phases of [the log](#reading-the-log). A field may be added at the end, and a phase or an
  outcome may be added; none changes meaning.
- `cppmcache_enable()`, and the CMake options of a cppmcache that is imported: `CPPMCACHE_BUILD_TESTS`,
  `CPPMCACHE_INSTALL`, `CPPMCACHE_REMOTE` (build the client of the remote cache, `ON` or `OFF`: not the
  URL, which only the environment variable of the same name gives), `CPPMCACHE_TLS`.
- The asset `cppmcache-release.cmake` of a release, its function `cppmcache_use_release()` with its
  arguments, and the variables `CPPMCACHE_EXECUTABLE`, `CPPMCACHE_DOWNLOAD_DIR`,
  `CPPMCACHE_RELEASE_URL`, `CPPMCACHE_PREFER_INSTALLED`, `CPPMCACHE_BASEDIR`, `CPPMCACHE_SCANS` and
  `CPPMCACHE_REQUIRED`.
- `cmake/CppmcacheScan.cmake`, its place in the repository included, and the variable
  `CPPMCACHE_EXECUTABLE` that it reads.

**Not stable.**

- The layout and the format of the cache, local or remote. The version of the format is part of
  every key, so that a new one costs misses, and never a wrong object: a cache that an older or a
  newer cppmcache wrote is a cache that misses, not one that lies.
- Text meant for people: `-s`, `--show-config`, `--help`, the messages on the standard error, the
  wording of the reasons of a passthrough or an uncacheable compilation (the names of the outcomes
  are stable, the reasons that follow `miss:`, `passthrough:` and `uncacheable:` in `--print-stats` are not).
- The C++ modules of `src/`: cppmcache is a program, and is not meant to be linked.
- The CMake options that serve to develop and package cppmcache: `CPPMCACHE_SANITIZE`,
  `CPPMCACHE_FUZZ`, `CPPMCACHE_GLIBC_COMPAT`; the variable `CPPMCACHE_LLVM_ROOT` of its toolchain files;
  and the variables that the actions, the CMake file of a release and cppmcache itself set for their own
  use, such as `CPPMCACHE_SAVE_KEY`, `CPPMCACHE_SETUP_*`, `CPPMCACHE_RELEASE_VERSION` and `CPPMCACHE_LINK`.
- The way a key is made: what is hashed, in which order, so which compilations share an entry. An
  improvement of the key can make entries that used to be shared distinct.

**Two versions on one cache.** A local directory and a remote cache may be used by two versions of
cppmcache, one after the other or at the same time. Each uses the entries that it can read and
leaves the others alone; when the format is the same (the case between 0.6.0 and 0.7.0) one finds
what the other stored, and when it is not (the cases between 0.7.0, 0.8.0 and 1.0.0) each writes its own.
CI checks the first case on every change with the latest release: each version writes a directory
and a server, the other reads them, then the first reads again, with the same bytes at each step
(`integration.versions`, from `tests/integration/Versions.cmake`). The test does not require that
the second version finds the entries of the first, since the format is not stable. A change that
makes a version unable to use the cache of another without a miss is a change of the format, and
bumps `formatVersion`.

**Which versions get fixes.** Only the latest release does, before 1.0 and after: from 1.0, the
latest release of the major version, with security fixes (see [SECURITY.md](../SECURITY.md)) for
that one as well. Pin an old version and you pin its bugs.

**Notes of a change.** The release notes that GitHub generates list pull requests. A change to a
stable interface, or to something that a user can see and was relying on (the meaning of a value, the
words of a log line), is in addition written by hand in `CHANGELOG.md` by the pull request that makes
it, under "Unreleased", and the release moves it under its version.

## Building it

cppmcache is itself written with C++23 modules and `import std;`, so it needs a recent toolchain:
CMake 4.0.3 to 4.4, Ninja, and GCC 16.1, Clang 20 or later with libc++, or MSVC 19.40 or later.
CMake 4.5 builds it without its tests (`-DCPPMCACHE_BUILD_TESTS=OFF`): SpecLab, which they are written
with, has not qualified it.
There are no CMake presets; the build is configured like any other CMake project.

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build
cmake --install build --prefix ~/.local
```

| Compiler         | Add to the configure command                                    |
|------------------|-----------------------------------------------------------------|
| GCC              | `-DCMAKE_CXX_COMPILER=g++`                                      |
| Clang and libc++ | `--toolchain cmake/toolchains/linux-clang-libcxx.cmake`, which picks the newest `/usr/lib/llvm-<N>` that ships libc++ modules, or `CPPMCACHE_LLVM_ROOT` |
| MSVC             | `-DCMAKE_CXX_COMPILER=cl`, from a Developer prompt              |
| Clang on macOS   | `--toolchain cmake/toolchains/macos-llvm.cmake`, which uses Homebrew's `llvm@21` or `CPPMCACHE_LLVM_ROOT`. Apple's Clang cannot build cppmcache: it has no `std` module. |

`-DCPPMCACHE_BUILD_TESTS=OFF` leaves the test suite, and its SpecLab download, out of the build.
`-DCPPMCACHE_REMOTE=OFF` leaves out the remote cache client and the download of
[stdnet](https://github.com/ambroise-leclerc/stdnet), the networking library it is built on.
`CPPMCACHE_TLS` chooses the TLS of `https://` URLs: `AUTO` (the default) takes Schannel on Windows
and OpenSSL 3 elsewhere when CMake finds it (`OPENSSL_ROOT_DIR` points it to one, and
`OPENSSL_USE_STATIC_LIBS=ON` links it statically); without OpenSSL the client accepts `http://`
only, and the configure step says so. `openssl` or `schannel` require one, and `OFF` leaves TLS out.

## Known limitations

- Without `CPPMCACHE_BASEDIR`, absolute paths and the working directory are part of the key:
  nothing is shared between two checkouts of the same project.
- With Clang, modules are not shared between checkouts. A Clang BMI records the absolute paths of
  its sources, which its importers read with debug information, and the second phase of a
  two-phase compilation with or without it: one made in another checkout would lead them there. A
  command that writes a Clang BMI keeps the working directory in its key, and its importers, keyed
  on the BMI, follow. Units that import no module are shared as before.
- With MSVC, a module is shared across locations only when its BMI comes from the cache. One that
  is recompiled elsewhere outside the launcher is a different file, and its importers miss. With
  GCC this does not matter: the interface digest ignores what a BMI says about its location.
- Early cutoff depends on the compiler producing an identical BMI. With GCC, moving a declaration
  of an interface changes its BMI; with Clang, so does any edit that changes the length of the file,
  and with MSVC even a comment edited in place
  ([details](design.md#early-cutoff-and-source-locations)).
- A header created where it shadows a recorded one is detected, and the unit is recompiled (see
  [design.md](design.md#header-shadowing)). The detection covers the directories of the search path
  and those of the project's own files. It does not cover a header added inside the toolchain's
  directories next to a toolchain header that includes it with quotes, nor macOS frameworks. A
  header that `__has_include` tests is detected in the same places when it appears or disappears,
  whether or not the unit includes it.
- Not cached: profiling builds (`-fprofile-generate`, `-fprofile-use` and the other `-fprofile-`
  options but `-fprofile-arcs` and Clang's `-fprofile-instr-generate`), units that use `__DATE__`, `__TIME__` or `__TIMESTAMP__` ([below](#date-and-time-macros)), units that hold an
  `.incbin` or `.include` directive of the assembler ([below](#incbin-and-include-in-the-assembler)), units that read a
  `__has_include` test whose header name comes from a macro, or that uses the operator under another
  name other than by calling it with a literal name (`#define HAS __has_include` then `HAS(<version>)`,
  as GoogleTest does, is followed), or spelt by token pasting, units that hold a trigraph (`??=`, `??/`…) when
  trigraphs are enabled (`-trigraphs`, `/Zc:trigraphs`, `-ansi`, or a non-GNU `-std=` before C++17 or
  for C), options forwarded with
  `-Xpreprocessor`, units that depend on a binary file (one that holds a NUL byte) other than a BMI
  or the data of a [`#embed`](#data-read-with-embed) directive, and linking.
- With MSVC, `/Zi` and `/ZI` are not cached ([below](#msvc-debug-builds)). `/MP` is cached when the command has a single source, where it changes
  nothing; a command with several sources is passed through. A `/sourceDependencies` report the
  command asks for is read like the one cppmcache asks for otherwise, and written on a hit, with
  absolute paths as MSVC writes them.
- With GCC, CMake up to 4.2 compiles the BMI of `std` without the launcher, so it is rebuilt in
  every fresh build directory unless the workaround [below](#caching-the-std-module-with-gcc) is used.
- With GCC, whether checkouts share the units that import `std` or the modules of a package depends
  on the version of CMake ([above](#gcc-checkouts-and-the-version-of-cmake)).
- The digest of a file is memoised once the file is 50 ms old by the local clock (two seconds on
  file systems with coarse times; see [design.md](design.md#hashing-files)). On a network
  file system whose server clock runs behind the client's by more than that, a file rewritten
  with the same size within the delay could keep a stale digest. Keep the clocks synchronised, as
  NTP does; ccache's direct mode makes the same assumption.
- A compiler named `c++` or `cc` that no link leads to a known name is recognised by what it
  prints for `--version`, which is part of the key. A program of that name that only wraps a
  compiler and adds options of its own, chosen by its environment, would not be seen: the key
  would not follow those options. A script is always passed through.
- Over gRPC, blobs are not compressed, and calls go one after the other on the connection. A miss
  waits for its uploads, which a parallel build hides ([measurements](measurements.md#remote-cache-across-a-network)).
  Each compilation opens its own connection, so over `https://` each one also makes a TLS
  handshake; revocation of the server's certificate is not checked.
- A restored dependency file is rewritten, not copied: the same dependencies, laid out differently.
