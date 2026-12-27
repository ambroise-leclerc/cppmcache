# How cppmcache works

The key is hybrid and has two levels.

1. **Manifest key**: the compiler, the normalised arguments (output paths removed), the working
   directory and the content of the source file. It leads to a manifest: the list of input sets
   already seen for that key, each one naming the headers read and the modules imported, with their
   digests.
2. **Action digest**, in the sense of the Remote Execution API: the command plus a Merkle tree of
   the inputs. An imported module appears in that tree under its **name** and the **digest of its
   BMI**, never under its path.

Storage follows the REAPI model: a content-addressable store keyed by SHA-256 and an action cache
holding canonical protobuf `ActionResult` messages. The remote cache holds the same blobs under the
same keys as the local one. A manifest, which is not a REAPI notion, is stored remotely as the
single output of an `ActionResult` filed under the manifest key, so that any server of the protocol
accepts it.

**Early cutoff.** A consumer depends on the content of the BMIs it imports, not on the sources
upstream of them. When an interface unit is edited and its BMI does not change, everything
downstream is served from the cache. Which edits leave the BMI unchanged depends on the compiler
([below](#early-cutoff-and-source-locations)).

**Interface digest.** GCC writes the build time and the working directory into the
`.gnu.c++.README` section of every BMI. That section is informational, so the digest of an imported
BMI covers the name and content of every other section and nothing else; otherwise two identical
compilations, or the same one in two places, would never produce the same key.

The inputs of a compilation are discovered after the fact, from the dependency file (`-MD`) and
from the module mapping (`-fmodule-mapper=` for GCC, `-fmodule-file=name=path` for Clang). For MSVC
they come from the JSON report of `/sourceDependencies`, which cppmcache adds to the command, and
from the `/reference name=path` options. There is no preprocessor pass.

## Commands with declared inputs

cppmcache finds the inputs of a compilation itself: that is its promise, and no compilation is cached
on the word of the caller. `cppmcache run` is a separate command because it makes no such promise. It
reuses the store, the remote cache and the keys as Remote Execution API actions, and discovers nothing:
tracing what a process reads would be another tool, different on each platform. A build that needs
that guarantee for its custom commands should use a build system that runs them in a sandbox.

## clang-tidy

An analysis is a compilation that writes nothing: its result is an ActionResult with a standard output and
no file. What it read has to come from clang-tidy, since it looks for the headers of its own installation
and not for those of the compiler that the command names. clang-tidy removes the dependency options of a
compilation (`-MD` and the like) before Clang sees them, but not `-Wp,-MD,<file>`, which Clang's driver
translates later: cppmcache adds that one, and gets the dependency file of the analysis itself, with no
second run. It asks clang-tidy, not the compiler, for the include search path and for the directories of
Clang's configuration files, with an analysis of an empty file.

The configuration is looked for as clang-tidy does, in the directory of a file and in those above it, for
every file read. An entry holds the paths and the digests of the `.clang-tidy` files found, and is valid
only while the same search finds the same ones.

## Eviction

The local cache records no access times of its own. A hit sets the modification time of the
ActionResult it served and of the manifest that led to it, and eviction orders entries by that time:
ActionResults, manifests, memoised digests and include search paths alike. It keeps the most recent
ones, with every blob an ActionResult kept refers to (its Action and Command messages and its
outputs), until they fill nine tenths of the limit, and removes the rest. An entry too large for the
room left is removed without stopping there: older ones that fit are kept. A blob is removed when no
ActionResult that is kept refers to it.

A concurrent compilation stores its outputs before its ActionResult, and may reuse a blob that an
evicted entry referred to. Storing a blob that exists sets its time, and eviction spares any blob
written or touched since it began. A compilation whose outputs were stored just before that, or that
touches a blob between the moment the eviction checks its time and the moment it removes it, is not
protected: its ActionResult then names a missing blob, which a lookup treats as a miss, and the next
compilation stores it again. The lock is a lock of the system on `size/lock` (`flock`,
`LockFileEx`), which the system releases when the process that holds it ends, killed or not.

Measuring the cache means walking its files, which would cost more than a hit if done at every call.
Each call that stores something appends one byte per KiB it stored to `size/added`, at the latest
when it ends or once it has stored 64 KiB, so a call that is killed leaves less than that uncounted; when that plus
the size last measured (`size/measured`) passes the limit, the call takes the lock, measures the
cache and evicts; a call that finds the lock taken goes on without evicting. Removing a file that
another process is restoring makes that restoration fail, and the compiler runs instead.

## Compressed blobs

A blob is stored zstd-compressed (level 1, one frame for every 4 MiB, `cas/ab/<hash>.zst`) unless the file system of the cache
can clone a file, in which case it is stored as it is (`cas/ab/<hash>`). `CPPMCACHE_COMPRESSION`
forces one or the other. The digest is that of the content in both forms, so keys, ActionResults and
the remote protocol are the same, and a directory may hold both. A blob below 512 bytes, or one that
would not shrink by a tenth, stays as it is.

The default follows the [measurements](measurements.md#compression-of-the-local-cache). Compression
made the cache of a build of MduX about 3.5 times smaller and did not change the time of a build of
hits beyond the spread of its runs, on ext4 or on XFS. A hit on a large BMI does cost more: 10 to
20 ms for GCC's `std`, once per build, and 50 ms on a single processor ([measurements](measurements.md#the-time-of-a-hit)). Where the file system clones (XFS with
`reflink`, Btrfs, APFS), a file restored from a blob stored as it is shares the blob's blocks: each
build folder filled from the cache then costs next to no room, whereas from a compressed blob it
costs its full size again, which is more than compression saved. So cppmcache asks the file system
of the cache once, by cloning a small file, and only when it has a blob to write. A build folder on
another file system than the cache gets a copy either way; the cache is then larger than it needs to
be, and `CPPMCACHE_COMPRESSION=zstd` is the better setting. The setup action sets it, because what
it saves is limited in size and a job restores it into one checkout.

The frames of a large blob are decompressed side by side, which takes most of the cost of a hit on
a large BMI away. Each records the size of its content, and their sum is compared with the digest's
before a hit, as the size of the file is for a blob stored as it is; each carries a checksum, which
is verified when the blob is restored.

The size of a compressed blob is checked before anything is restored, which takes reading it: what was
read is kept for the restoration. Each frame is then written to the file by the thread that decompressed it,
so that the whole content is never in memory.

## Damaged blobs

A blob of the local cache is named by its digest, which records its size. Before a hit restores a
blob, cppmcache compares the size of the file with that of the digest: it costs one `stat`, and it
catches a file that was cut or emptied, which is what a full disk, a copy that stopped halfway or a
power cut that kept a name and lost its content leave. The copy that is put in place is checked
again, so a file damaged between the check and the copy is refused too. A blob that fails is
removed and counted (`damaged_blob`, with a line in the log); the entry is then fetched from the
remote cache if there is one, or compiled and stored again. `casPut()` replaces a blob whose size
is wrong, and `CPPMCACHE_RECACHE` replaces it in every case.

A blob of the right size and the wrong content, such as a flipped bit, is only found by hashing it.
`CPPMCACHE_VERIFY` asks for that on every hit, on the copy that is about to be put in place, so that
a blob changed between the check and the copy is caught as well; the blob is then removed and the
hit is tried again, from the remote cache if there is one. It is off by default because of what it costs.
Measured on 2026-12-15 on an AMD Ryzen 9 3900X (SHA instructions, Linux, GCC 16.1, ext4), a hit on
an object of 31 MB, the size of GCC's `std` BMI, took 28 ms with the size check alone and 52 ms with
the digest: about 0.8 ms per MB, which makes a build with large BMIs noticeably slower and one of
small objects not at all. Twenty hits of each, run twice; the figures differ by less than 2 ms
between runs. A machine without SHA instructions pays more. Blobs that are read anyway, the
manifests, are always checked, and so is every blob before it is sent to a remote cache.

## Hashing files

Checking an entry means hashing every header and BMI it names, and a BMI can be large: the one of
GCC's `std` module is 31 MB. Two things keep that cheap.

- **SHA-256 with the processor's instructions.** The SHA extensions of x86-64 and the SHA2
  instructions of ARMv8 hash about six times faster than portable code (1.6 GB/s against
  280 MB/s on a Ryzen 9 3900X). They are used when the processor has them; the portable code
  remains, and the tests compare the two.
- **Memoised digests.** The digest of a file is memoised under its path, size and modification
  time, and only once no rewrite could keep both: the content must have been read between two
  identical stamps of a file that had settled before the read. A file settles 50 ms after its
  modification if the time falls off the 10 ms grid, as only file systems with fine timestamps
  record it (their clock ticks every 16 ms at worst), and after two seconds otherwise, for exFAT,
  HFS+ and FAT. The BMIs a compilation
  produces are memoised as soon as cppmcache, which reads them to store them, finds them settled;
  a large one usually has by then, and the smaller ones cost little to hash again.

**The inputs of an entry, together.** A hit of a unit that includes a few hundred headers would open the
memo of each, and look for thousands of shadowing headers. Two kinds of memos of a match, in `inputs/`, spare
it that:

- *The places* where a header could shadow a dependency, under the paths and the digests of the
  dependencies, the search path and the macros of the command. They do not depend on the dates of the
  files, so a fresh build directory or a fresh checkout at the same path finds them. Most are in
  directories that do not exist: only the highest of those is listed, and if it has been created since,
  the places are worked out again. Nothing is filed for a command that may use a precompiled header, nor when
  a symbolic link decided where a tested header would be.
- *The state* of the dependencies, under the size and the date of each: that files in this state have the
  digests the entry expects. It is filed once the digest of every dependency is itself memoised, and relies on
  the same rule. The next hit in the same build directory asks the system for the state of each dependency and
  opens none of their memos.

They are compressed, and are the first to go when the cache is over its limit.

## Header shadowing

Learning the inputs from what the compiler read has a blind spot. If a header is created later,
earlier in the search order, `#include <vulkan/vulkan.h>` finds the new file although every file
the previous compilation read is unchanged. Checking the recorded files alone would serve the old
object. ccache's direct mode has this limit; cppmcache checks for it.

- **The search path.** GCC and Clang are asked for it, with `-v`; the answer is memoised per
  compiler, options and existence of the specified include directories. A directory created later
  therefore prompts a fresh query, since the compiler omits absent directories from its report.
  For MSVC the search path is the `/I` directories followed by `INCLUDE`.
- **The candidates.** For each recorded header and each search directory that contains it, the
  name it was presumably included by is its path relative to that directory. The same name in any
  directory searched earlier, or beside a file of the project, which is where a quoted include
  looks first, is a place where a shadowing header would be. Project directories include those
  supplied through the compiler's include-path environment variables. Names relative to project
  directories are also considered, including names containing `..` that leave a search directory.
- **Tested headers.** A header that `__has_include` or `__has_include_next` looks for changes the
  result whether it exists or not, and need not be read: no recorded file points to it. The source
  and every recorded header are therefore scanned for those tests, and each name they give is a
  candidate in every search and project directory, whichever form it was written in. A name tested
  in quotes is also a candidate beside the source and every recorded header, system headers
  included: a quoted test looks first beside the file where it is evaluated, which a macro defined
  in one header can make any other. Entries made before tested headers were recorded are not read
  (format version 7). A dependency with a BMI's extension is skipped only if it is binary, as a BMI
  is: a textual header so named is scanned. After the compilation, a file at one of the watched
  places that is newer than its start means the state the compiler saw is unknown, and nothing is
  stored. So does a directory that changed since, if a file is at a watched place in it, since a file
  moved there keeps its old date, or if the place is that of a tested header or of a precompiled one:
  the compiler can use those without naming them in the dependency file, and a removal leaves no other
  trace. A place where only a shadowing header could be, and where there is no file, asks nothing of
  its directory: a header that had been there and was read would be in the dependency file, and
  missed. Build directories that mirror those of the sources, where other jobs write archives and
  generated files, are therefore harmless. Writing the
  outputs changes the date of the directories that receive them, so those are listed before the
  compiler runs, and a tested file that was in that listing and is gone afterwards counts as
  removed during the compilation. The working directory, where the build tool and its other jobs
  write, is listed too: a file at a watched place there must have been in the listing. Its date is not
  held against a tested header when all that it has gained since the listing are Ninja's own
  `.ninja_deps` and `.ninja_log`, which Ninja creates as the first compilations of a build end, and it
  has lost nothing: a build directory given with `-I` would otherwise keep those compilations out of
  the cache. A tested header both created and removed during one of them would not be seen. When a tested header's directory is gone too, the nearest
  directory that remains is dated instead, up to, but not including, the search, project or
  includer directory the place was formed from: other jobs of a parallel build write into those,
  so the removal of a whole first-level subdirectory of one while the compiler runs is not seen. The scan works on preprocessing tokens, as the compiler forms them: lines are spliced
  first, a comment is a space,
  a string or character literal is one token, and so is a header name after `#include` or
  `__has_include(`, where `//` and `/*` are characters of the name. An unterminated comment or raw
  string counts as a test it cannot read. The operator named in a comment or a literal is text, and
  is ignored. A test whose name comes from a macro could look anywhere, and so could the operator
  under a name that the scan cannot follow. A macro whose whole body is the operator
  (`#define HAS __has_include`, as GoogleTest has, or `-DHAS=__has_include`, since macros defined on
  the command line are read too) is followed: its calls, in any file read, test what their literal
  operand names, and the files are read a second time for them, once per content and set of names.
  Such a name called with a macro, or used without a call, is a test the scan cannot follow, as is the
  operator itself then; `#ifdef`, `#ifndef` or `defined` only asks whether it exists. Trigraphs are
  not replaced by the scan: where a compilation enables them (`-trigraphs`, `/Zc:trigraphs`, or a
  standard mode of GCC or Clang that implies them, C++ before C++17 and every standard C), a unit is
  not stored if a file it reads holds one, since `??/` ending a line would splice it for the compiler
  and not for the scan. Without one, both read the same.
- **Pasted operators.** `##` can build the operator from tokens written apart, possibly in different
  files: `JOIN(__has_, include)`. Pasting joins whole tokens, so the scan records, in macro bodies
  and `#if` conditions, the tokens that are parts of the operator's name, and whether a paste of a
  macro argument could end as the operator. If one could, and the parts recorded across the
  compilation spell the operator end to end, the compilation is not stored. A paste of written
  tokens alone that spells it is refused directly. Standard library headers paste a lot, but write
  few such parts, and stay cacheable.
- **The check.** A manifest entry records which of those places were occupied when it was made. On
  lookup, the entry is valid only if exactly those are occupied: a file that appears can win an
  include or turn a test true, and one that disappears can turn a test false. The same list is part
  of the Action's input tree, as one empty file per place, so two entries that differ only there
  never share a result.

The name an include directive used is not known, so every directory containing the header gives a
hypothesis; the check is conservative. If the compiler does not report its search path, the result
of a compilation is not stored at all: an entry that cannot be checked must not exist.

The places are tens of thousands for a unit with a few hundred headers. They depend on contents only,
so they are filed as a memo when the entry is stored or first matched, and a later hit asks the system
about them without working them out. On Windows, where each question is dear, a directory asked about
often is listed once: a name it does not hold is absent without a question, and a name it does hold is
asked about.

## Early cutoff and source locations

Every compiler records in a BMI where each declaration is, and an edit that moves a declaration
changes the BMI. Measured through cppmcache, with an interface holding a comment, an inline function
and a function template, and a unit that imports it:

| Edit to the interface unit                            | GCC 16.1 | Clang 21 | MSVC 19.52 |
|-------------------------------------------------------|----------|----------|------------|
| a word of a comment replaced by one of the same length | hit      | hit      | miss       |
| a word of a comment replaced by a longer one           | hit      | miss     | not measured |
| a comment added at the end of the file                 | hit      | miss     | not measured |
| a line added at the top                                | miss     | miss     | not measured |
| spaces added inside a declaration                      | miss     | miss     | not measured |
| the implementation unit changed, not the interface     | hit      | hit      | hit        |

- **GCC** records the line and column of each declaration. An edit that moves none of them, such as
  a comment changed on its own lines, gives the same BMI.
- **Clang** records source locations as offsets in the file. Any edit that changes the length of the
  text before a declaration moves all those after it, and an edit after the last one still changes
  the size of the file, which the BMI records. `-fmodules-reduced-bmi` does not change that.
- **MSVC** changes its IFC even when a comment is replaced by one of the same length: CI measures
  that case on every run (step 5b of the integration test). The other edits have not been measured
  one by one; #13 counted 5 hits and 9 misses on this repository after a comment was added at the
  end of an interface.

A digest that ignored locations, as the one of GCC ignores the README section of a BMI, would bring
early cutoff to every edit that changes no declaration. It would also be wrong: importers observe
the locations of what they import. The debug information of an inline function or a template
instantiated in an importer points to the lines of the interface; a diagnostic the importer prints,
which the cache stores and replays, names them; and `std::source_location::current()` written in an
inline function of the interface evaluates to them. Serving an importer's object compiled against
the old lines would give wrong line numbers in a debugger, in warnings and at run time. cppmcache
therefore keys importers on the whole BMI. Early cutoff across such edits needs the compiler itself
to tell the locations apart from the rest of the interface, and an importer that uses them from one
that does not.
