// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ambroise Leclerc
/**
 * @file StoreSpec.cpp
 * @brief Scenarios for the local storage and the manifests.
 */
import std;
import speclab;
import cppmcache.cache;
import cppmcache.files;
import cppmcache.hash;
import cppmcache.reapi;
import cppmcache.store;

namespace {

namespace fs = std::filesystem;
using namespace cppmcache;
using speclab::core::Assertions;
using speclab::core::Checks;

// One temporary folder per scenario, removed at the end of the scenario.
struct Sandbox {
    fs::path root = fs::temp_directory_path() / std::format("cppmcache-spec-{}-{}", std::random_device{}(), std::random_device{}());
    Store    store{root / "cache"};
    Digest   digest;

    Sandbox()                          = default;
    Sandbox(const Sandbox&)            = delete;
    Sandbox& operator=(const Sandbox&) = delete;
    ~Sandbox() {
        std::error_code error;
        fs::remove_all(root, error);
    }
};

const speclab::Register casRoundTrip{"Storage: round trip through the CAS", "unit,store", [] {
                                         return speclab::Test<Sandbox>("STORE-001")
                                             .When("a blob is stored",
                                                   [](Sandbox& sandbox) {
                                                       sandbox.digest = sandbox.store.casPut("content");
                                                   })
                                             .Then("it is found by its digest and is restored identically",
                                                   [](Sandbox& sandbox) {
                                                       const fs::path restored = sandbox.root / "outputs" / "sub" / "file.o";
                                                       Checks         checks;
                                                       checks.expect(sandbox.digest == digestOf("content"), "content digest");
                                                       checks.expect(sandbox.store.casHas(sandbox.digest), "blob present");
                                                       checks.expect(!sandbox.store.casHas(digestOf("absent")), "absent blob");
                                                       checks.expect(sandbox.store.casRestore(sandbox.digest, restored),
                                                                     "restoration, folders created as needed");
                                                       checks.expect(readFile(restored).value_or("") == "content", "content restored");
                                                       checks.expect(!sandbox.store.casRestore(digestOf("absent"), sandbox.root / "outputs" / "nothing"),
                                                                     "absent blob refused");
                                                       checks.raise();
                                                   })
                                             .Execute();
                                     }};

const speclab::Register longOutput{"Storage: an output whose path is close to the longest", "unit,store", [] {
                                       return speclab::Test<Sandbox>("STORE-LONG-PATH")
                                           .When("a blob is stored",
                                                 [](Sandbox& sandbox) {
                                                     sandbox.digest = sandbox.store.casPut("content");
                                                 })
                                           .Then("it is restored, although the temporary name beside the output is longer",
                                                 [](Sandbox& sandbox) {
                                                     // Windows takes 259 characters, and this executable does not opt in to
                                                     // more; elsewhere a name takes 255 bytes.
                                                     const std::size_t used = (sandbox.root / "x" / "").string().size();
                                                     Checks            checks;
                                                     for (const std::size_t length : {std::size_t{226}, std::size_t{227}, std::size_t{250}, std::size_t{259}}) {
                                                         const std::size_t name     = std::min(length - used, std::size_t{250});
                                                         const fs::path    restored = sandbox.root / "x" / std::string(name, 'n');
                                                         checks.expect(sandbox.store.casRestore(sandbox.digest, restored),
                                                                       std::format("{} characters", length));
                                                         checks.expect(readFile(restored).value_or("") == "content", "content restored");
                                                     }
                                                     const auto files = std::ranges::distance(fs::directory_iterator{sandbox.root / "x"},
                                                                                              fs::directory_iterator{});
                                                     checks.expect(files >= 1 && files <= 4, "no temporary file is left");
                                                     checks.raise();
                                                 })
                                           .Execute();
                                   }};

const speclab::Register siblings{"Storage: the names beside an output", "unit,store", [] {
                                     return speclab::Test<int>("STORE-SIBLING")
                                         .Then("they keep the name of the output, unless it is too long for a suffix",
                                               [](int&) {
                                                   Checks         checks;
                                                   const fs::path directory{"build"};
                                                   checks.expect(siblingPath(directory / "a.o", ".tmp.1") == directory / "a.o.tmp.1", "a short name");
                                                   checks.expect(siblingPath(directory / std::string(250, 'n'), ".tmp.1") == directory / "cppmcache.tmp.1",
                                                                 "a long one");
                                                   checks.expect(extendedPath(directory / "a.o") == directory / "a.o", "a short path is left as it is");
#ifdef _WIN32
                                                   const std::string deep(250, 'd');
                                                   checks.expect(extendedPath("C:/" + deep + "/a.o").string() == R"(\\?\C:\)" + deep + R"(\a.o)", "a drive");
                                                   checks.expect(extendedPath("//server/share/" + deep).string() == R"(\\?\UNC\server\share\)" + deep,
                                                                 "a share");
                                                   checks.expect(extendedPath("C:/b/../" + deep + "/a.o").string() == R"(\\?\C:\)" + deep + R"(\a.o)",
                                                                 "that form is not normalised by the system");
#endif
                                                   checks.raise();
                                               })
                                         .Execute();
                                 }};

const speclab::Register actionCache{"Storage: ActionCache and manifests", "unit,store", [] {
                                        return speclab::Test<Sandbox>("STORE-002")
                                            .Then("a written value reads back, an unknown key returns nothing",
                                                  [](Sandbox& sandbox) {
                                                      const Digest key = digestOf("action");
                                                      sandbox.store.actionPut(key, "result");
                                                      sandbox.store.manifestPut(key.hash, "manifest");
                                                      Checks checks;
                                                      checks.expect(sandbox.store.actionGet(key).value_or("") == "result", "ActionCache");
                                                      checks.expect(!sandbox.store.actionGet(digestOf("other")), "unknown action");
                                                      checks.expect(sandbox.store.manifestGet(key.hash).value_or("") == "manifest", "manifest");
                                                      checks.raise();
                                                  })
                                            .Execute();
                                    }};

const speclab::Register fileDigests{"Storage: digest of a file and timestamp macros", "unit,store", [] {
                                        return speclab::Test<Sandbox>("STORE-003")
                                            .Given("an ordinary header and a header that uses the date macro",
                                                   [](Sandbox& sandbox) {
                                                       fs::create_directories(sandbox.root);
                                                       std::ofstream{sandbox.root / "plain.h", std::ios::binary} << "int f();\n";
                                                       std::ofstream{sandbox.root / "dated.h", std::ios::binary} << "const char* d = __DATE__;\n";
                                                   })
                                            .Then("the digest follows the content and the macro is reported",
                                                  [](Sandbox& sandbox) {
                                                      const auto plain = sandbox.store.fileInfo(sandbox.root / "plain.h");
                                                      const auto dated = sandbox.store.fileInfo(sandbox.root / "dated.h");
                                                      Checks     checks;
                                                      checks.expect(plain && plain->digest == digestOf("int f();\n") && !plain->timeMacros, "ordinary header");
                                                      checks.expect(dated && dated->timeMacros, "timestamp macro detected");
                                                      checks.expect(!sandbox.store.fileInfo(sandbox.root / "missing"), "nonexistent file");
                                                      checks.raise();
                                                  })
                                            .Execute();
                                    }};

const speclab::Register digestMemo{"Storage: the memoised digest does not survive a rewrite", "unit,store", [] {
                                       return speclab::Test<Sandbox>("STORE-004")
                                           .Given("a file old enough for its digest to be memoised",
                                                  [](Sandbox& sandbox) {
                                                      fs::create_directories(sandbox.root);
                                                      std::ofstream{sandbox.root / "f.h", std::ios::binary} << "content";
                                                      fs::last_write_time(sandbox.root / "f.h", fs::file_time_type::clock::now() - std::chrono::hours{1});
                                                  })
                                           .Then("two reads agree, then a rewrite of the same size is seen",
                                                 [](Sandbox& sandbox) {
                                                     const fs::path file   = sandbox.root / "f.h";
                                                     const auto     first  = sandbox.store.fileInfo(file);
                                                     const auto     second = sandbox.store.fileInfo(file);
                                                     std::ofstream{file, std::ios::binary | std::ios::trunc} << "CONTENT";
                                                     fs::last_write_time(file, fs::file_time_type::clock::now() - std::chrono::minutes{30});
                                                     const auto rewritten = sandbox.store.fileInfo(file);
                                                     Checks     checks;
                                                     checks.expect(first && second && first->digest == digestOf("content") && second->digest == first->digest,
                                                                   "memoised digest");
                                                     checks.expect(rewritten && rewritten->digest == digestOf("CONTENT"), "rewrite detected");
                                                     checks.raise();
                                                 })
                                           .Execute();
                                   }};

const speclab::Register counters{"Storage: counters and clearing", "unit,store", [] {
                                     return speclab::Test<Sandbox>("STORE-005")
                                         .When("two hits and one miss are counted",
                                               [](Sandbox& sandbox) {
                                                   sandbox.store.count("hit");
                                                   sandbox.store.count("hit");
                                                   sandbox.store.count("miss");
                                                   sandbox.digest = sandbox.store.casPut("content");
                                               })
                                         .Then("the counters can be read and reset to zero, and the cache can be cleared",
                                               [](Sandbox& sandbox) {
                                                   Checks checks;
                                                   checks.expect(sandbox.store.counter("hit") == 2, "two hits");
                                                   checks.expect(sandbox.store.counter("absent") == 0, "unknown counter");
                                                   sandbox.store.zeroCounters();
                                                   checks.expect(sandbox.store.counter("hit") == 0, "counters reset to zero");
                                                   sandbox.store.clear();
                                                   checks.expect(!sandbox.store.casHas(sandbox.digest), "cache cleared");
                                                   checks.raise();
                                               })
                                         .Execute();
                                 }};

const speclab::Register manifestRoundTrip{"Manifest: round trip and corrupted entry", "unit,cache", [] {
                                              return speclab::Test("MANIFEST-001")
                                                  .Then("the entries read back identically and a corrupted manifest is ignored",
                                                        [] {
                                                            ManifestEntry entry;
                                                            entry.dependencies = {
                                                                {"/usr/include/a.h", digestOf("a")},
                                                                {         "inc/b.h", digestOf("b")}
                                                            };
                                                            entry.imports = {
                                                                {   "std", digestOf("std"),  true},
                                                                {"m.part",   digestOf("m"), false}
                                                            };
                                                            entry.provides = {"m"};
                                                            ManifestEntry other;
                                                            other.dependencies = {
                                                                {"x.h", digestOf("")}
                                                            };
                                                            const auto decoded = decodeManifest(encodeManifest({entry, other}));

                                                            Assertions::require(decoded.size() == 2, "{} entries read back instead of 2", decoded.size());
                                                            Checks checks;
                                                            checks.expect(decoded[0] == entry, "first entry");
                                                            checks.expect(decoded[1] == other, "second entry");
                                                            checks.expect(decodeManifest("\x0a\x05zz").empty(), "corrupted manifest ignored");
                                                            checks.raise();
                                                        })
                                                  .Execute();
                                          }};

// The operator's name is split in each literal below, as in Store.cppm, so that scanning a source of
// this suite never finds a test of its own.
const speclab::Register headerProbes{"Storage: the headers a file tests for with __has_include", "unit,store,shadow", [] {
                                         return speclab::Test("STORE-006")
                                             .Then("literal names are collected, mentions are ignored and a macro operand is reported",
                                                   [] {
                                                       const auto probes       = scanHeaderProbes("#ifdef __has_"
                                                                                                  "include\n"
                                                                                                  "#if defined(__has_"
                                                                                                  "include) && __has_"
                                                                                                  "include(\"optional.h\")\n"
                                                                                                  "#endif\n"
                                                                                                  "#if __has_"
                                                                                                  "include( <sub/dir.h> ) || __has_"
                                                                                                  "include_next(<next.h>)\n"
                                                                                                  "#endif\n"
                                                                                                  "#if __has_"
                                                                                                  "include \\\n (\"optional.h\")\n"
                                                                                                  "#endif\n"
                                                                                                  "# define __has_"
                                                                                                  "include(x) 0\n");
                                                       const auto computed     = scanHeaderProbes("#define HAS(h) __has_"
                                                                                                  "include(h)\n");
                                                       const auto unterminated = scanHeaderProbes("#if __has_"
                                                                                                  "include(\"open\n");
                                                       const auto lookalike    = scanHeaderProbes("int my__has_"
                                                                                                  "include(int); int __has_"
                                                                                                  "includes(int);\n");
                                                       Checks     checks;
                                                       checks.expect(probes.names == std::vector<std::string>{"optional.h", "sub/dir.h", "next.h"},
                                                                     "the three names, each once, in order of appearance");
                                                       checks.expect(!probes.computed, "the fallback #define and the mentions test nothing");
                                                       checks.expect(computed.computed && computed.names.empty(), "a macro operand cannot be resolved");
                                                       checks.expect(unterminated.computed, "an unterminated name is treated as unknown");
                                                       checks.expect(lookalike.names.empty() && !lookalike.computed, "other identifiers are not the operator");
                                                       checks.raise();
                                                   })
                                             .Execute();
                                     }};

const speclab::Register probeForms{"Storage: a test the preprocessor still sees through comments and spliced lines", "unit,store,shadow", [] {
                                       return speclab::Test("STORE-008")
                                           .Then("comments count as spaces and lines are spliced before the operator is looked for",
                                                 [] {
                                                     const auto commented = scanHeaderProbes("#if __has_"
                                                                                             "include /**/ ( /* a\n b */ \"one.h\")\n"
                                                                                             "#endif\n");
                                                     const auto spliced   = scanHeaderProbes("#if __has_\\\n"
                                                                                             "include(<two.h>) || __has_\\  \r\n"
                                                                                             "include_next(\"thr\\\nee.h\")\n"
                                                                                             "#endif\n");
                                                     const auto lineEnd   = scanHeaderProbes("#if defined __has_"
                                                                                             "include // (\"not.h\")\n"
                                                                                             "#endif\n");
                                                     const auto open      = scanHeaderProbes("#if __has_"
                                                                                             "include /* (\"four.h\")\n");
                                                     Checks     checks;
                                                     checks.expect(commented.names == std::vector<std::string>{"one.h"} && !commented.computed,
                                                                   "a block comment, even over two lines, separates the operator from its operand");
                                                     checks.expect(spliced.names == std::vector<std::string>{"two.h", "three.h"} && !spliced.computed,
                                                                   "a backslash-newline inside the name, after spaces, or inside the operand, is spliced");
                                                     checks.expect(lineEnd.names.empty() && !lineEnd.computed, "a line comment ends the directive");
                                                     checks.expect(open.computed, "an unterminated block comment is treated as unknown");
                                                     checks.raise();
                                                 })
                                           .Execute();
                                   }};

const speclab::Register probeAliases{
    "Storage: another name of the operator is kept, to read its calls",
    "unit,store,shadow",
    [] {
        return speclab::Test("STORE-009")
            .Then("an alias is kept, its calls are read with it, and text that only names the operator tests nothing",
                  [] {
                      const auto                     alias   = scanHeaderProbes("#define HAS __has_"
                                                                                "include\n#if HAS(\"flag.h\")\n#endif\n");
                      const auto                     guarded = scanHeaderProbes("#ifndef __has_"
                                                                                "include\n#elif !defined __has_"
                                                                                "include || defined ( __has_"
                                                                                "include )\n#endif // __has_"
                                                                                "include\n/* __has_"
                                                                                "include argument */\n"
                                                                                "#error \"the __has_"
                                                                                "include check\"\n"
                                                                                "const char* raw = R\"x(\" __has_"
                                                                                "include )x\";\n"
                                                                                "int n = 1'000; char c = '\"'; // __has_"
                                                                                "include\n");
                      const auto                     after   = scanHeaderProbes("int n = 1'0; char q = '\\''; const char* s = \"/*\";\n#if __has_"
                                                                                "include(<after.h>)\n#endif\n");
                      Checks                         checks;
                      const std::vector<std::string> names{"HAS"};
                      checks.expect(!alias.computed && alias.aliases == names, "an alias is kept");
                      checks.expect(scanHeaderProbes("#if HAS(<flag.h>)\n#endif\n", names).names == std::vector<std::string>{"flag.h"},
                                    "a call of the alias is read");
                      checks.expect(scanHeaderProbes("#if HAS(NAME)\n#endif\n", names).computed, "a call with a macro is not followed");
                      checks.expect(guarded.names.empty() && !guarded.computed,
                                    "#ifndef, defined, comments, string, raw string and character literals test nothing");
                      checks.expect(after.names == std::vector<std::string>{"after.h"} && !after.computed,
                                    "digit separators, escaped quotes and a comment opener in a string do not hide what follows");
                      checks.raise();
                  })
            .Execute();
    }};

const speclab::Register probeTokens{
    "Storage: header names and token pasting, as the preprocessor reads them",
    "unit,store,shadow",
    [] {
        return speclab::Test("STORE-010")
            .Then("a header name is one token, and a paste that could spell the operator is reported",
                  [] {
                      const auto slashes = scanHeaderProbes("#if __has_"
                                                            "include(<a//b>) || __has_"
                                                            "include(\"c/*d\") || __has_"
                                                            "include(\"e\\\")\n"
                                                            "#include <f/*g>\n#if __has_"
                                                            "include(<h.h>)\n#endif\n");
                      const auto joiner  = scanHeaderProbes("#define JOIN(a, b) a ## b\n");
                      const auto offered = scanHeaderProbes("#if JOIN(__has_, include)(\"flag.h\")\n#endif\n");
                      const auto literal = scanHeaderProbes("#define HAS __has_ %:%: include\n");
                      const auto suffix  = scanHeaderProbes("#define CHK(f) __ ## f ## _chk\n#define S s\n");
                      Checks     checks;
                      checks.expect(slashes.names == std::vector<std::string>{"a//b", "c/*d", "e\\", "h.h"} && !slashes.computed,
                                    "// and /* inside a header name, and a backslash before its closing quote, are part of the name");
                      checks.expect(joiner.joins && joiner.pieces.empty(), "pasting two arguments can spell anything");
                      checks.expect(!offered.joins && offered.pieces == std::vector<std::string>{"__has_", "include"},
                                    "the pieces handed to it in a condition are recorded");
                      checks.expect(literal.computed, "a paste of written tokens that spells the operator, digraph included, is unknown");
                      checks.expect(!suffix.joins && suffix.pieces == std::vector<std::string>{"s"}, "a paste that cannot end as the operator joins nothing");
                      // Trying every split of the operator between the parameters would not end here.
                      std::string chain{"#define MANY(a) "};
                      for (int operand = 0; operand < 64; ++operand) {
                          chain += "a ## ";
                      }
                      const auto impossible = scanHeaderProbes(chain + "zz\n");
                      const auto possible   = scanHeaderProbes(chain + "include\n");
                      checks.expect(!impossible.joins, "a long chain of parameters that cannot end as the operator is answered at once");
                      checks.expect(possible.joins, "a long chain of parameters that can end as the operator joins");
                      checks.raise();
                  })
            .Execute();
    }};

const speclab::Register probesMemo{"Storage: the memoised digest keeps the probed headers", "unit,store,shadow", [] {
                                       return speclab::Test<Sandbox>("STORE-007")
                                           .Given("two files old enough to be memoised, one with a literal test and one with a macro operand",
                                                  [](Sandbox& sandbox) {
                                                      fs::create_directories(sandbox.root);
                                                      std::ofstream{sandbox.root / "literal.h", std::ios::binary} << "#if __has_"
                                                                                                                     "include(<a.h>) || __has_"
                                                                                                                     "include(\"b.h\")\n#endif\n";
                                                      std::ofstream{sandbox.root / "macro.h", std::ios::binary} << "#if __has_"
                                                                                                                   "include(NAME)\n#endif\n";
                                                      for (const char* name : {"literal.h", "macro.h"}) {
                                                          fs::last_write_time(sandbox.root / name, fs::file_time_type::clock::now() - std::chrono::hours{1});
                                                      }
                                                  })
                                           .Then("a second read, from the memo, reports what the first one found",
                                                 [](Sandbox& sandbox) {
                                                     const auto literal = sandbox.store.fileInfo(sandbox.root / "literal.h");
                                                     const auto memo    = sandbox.store.fileInfo(sandbox.root / "literal.h");
                                                     sandbox.store.fileInfo(sandbox.root / "macro.h");
                                                     const auto macro = sandbox.store.fileInfo(sandbox.root / "macro.h");
                                                     Checks     checks;
                                                     checks.expect(literal && literal->probedHeaders == std::vector<std::string>{"a.h", "b.h"}, "scanned");
                                                     checks.expect(memo && memo->probedHeaders == literal->probedHeaders && !memo->computedProbe
                                                                       && memo->digest == literal->digest,
                                                                   "memoised");
                                                     checks.expect(macro && macro->computedProbe && macro->probedHeaders.empty(), "macro operand memoised");
                                                     checks.raise();
                                                 })
                                           .Execute();
                                   }};

const speclab::Register embedNames{"Storage: the names of #embed directives are read and memoised", "unit,store,shadow", [] {
                                       return speclab::Test<Sandbox>("STORE-033")
                                           .Given("a file old enough to be memoised, with directives in the two forms and one given by a macro",
                                                  [](Sandbox& sandbox) {
                                                      fs::create_directories(sandbox.root);
                                                      std::ofstream{sandbox.root / "data.cpp", std::ios::binary}
                                                          << "#embed \"a.bin\" limit(4)\n  # embed <dir/b.bin>\n#embed NAME\n// #embed \"no.bin\"\n";
                                                      fs::last_write_time(sandbox.root / "data.cpp", fs::file_time_type::clock::now() - std::chrono::hours{1});
                                                  })
                                           .Then("the names are those of the directives, the second time from the memo",
                                                 [](Sandbox& sandbox) {
                                                     const std::vector<std::string> expected{"\"a.bin\"", "<dir/b.bin>"};
                                                     const auto                     first = sandbox.store.fileInfo(sandbox.root / "data.cpp");
                                                     const auto                     memo  = sandbox.store.fileInfo(sandbox.root / "data.cpp");
                                                     Checks                         checks;
                                                     checks.expect(first && first->embeds == expected, "scanned");
                                                     checks.expect(memo && memo->embeds == expected, "memoised");
                                                     checks.expect(first->untrackedEmbed && scanHeaderProbes("#if __has_embed(\"a\")\n#endif\n").untrackedEmbed
                                                                       && !scanHeaderProbes("#ifdef __has_embed\n#endif\n").untrackedEmbed,
                                                                   "a name given by a macro, and a call of __has_embed, are told from a question about it");
                                                     checks.expect(scanHeaderProbes("#define J(a, b) a ## b\n#if J(__has_, embed)(\"a\")\n#endif\n").joins
                                                                       && scanHeaderProbes("#define E __has_ ## embed\n").untrackedEmbed,
                                                                   "a pasted __has_embed is seen");
                                                     checks.raise();
                                                 })
                                           .Execute();
                                   }};

// The digest of a file is memoised by (path, size, modification time), and only for content read
// between two identical stamps of a file that has settled. Before that, a rewrite of the same size
// could keep the same time, and must still be seen.
const speclab::Register fileMemos{"Storage: a digest is memoised only for a settled, unchanged file", "unit,store", [] {
                                      return speclab::Test<Sandbox>("STORE-011")
                                          .Then("a fresh file is hashed again, a settled one is memoised, and a changed one is not",
                                                [](Sandbox& sandbox) {
                                                    fs::create_directories(sandbox.root);
                                                    const fs::path file = sandbox.root / "file.bmi";
                                                    std::ofstream{file, std::ios::binary} << "first";
                                                    // In the future: the file cannot have settled, however slow the machine.
                                                    const auto future = fs::file_time_type::clock::now() + std::chrono::seconds{30};
                                                    fs::last_write_time(file, future);
                                                    Checks checks;
                                                    checks.expect(sandbox.store.fileInfo(file).value().digest == digestOf("first"), "first content");
                                                    std::ofstream{file, std::ios::binary | std::ios::trunc} << "other";
                                                    fs::last_write_time(file, future);
                                                    checks.expect(sandbox.store.fileInfo(file).value().digest == digestOf("other"),
                                                                  "a fresh file is not memoised: a same-size rewrite with the same time is seen");

                                                    // A remembered digest is what fileInfo then reports, which shows the memo is
                                                    // used rather than the file read again. The time has a fraction of a second, as
                                                    // on file systems that record one.
                                                    FileInfo remembered;
                                                    remembered.digest = digestOf("remembered");
                                                    const auto past   = fs::file_time_type::clock::now() - std::chrono::seconds{10}
                                                                      + std::chrono::microseconds{123};
                                                    fs::last_write_time(file, past);
                                                    auto stamp = sandbox.store.fileStamp(file);
                                                    fs::last_write_time(file, past + std::chrono::milliseconds{1});
                                                    sandbox.store.rememberFile(stamp.value(), "other", remembered);
                                                    fs::last_write_time(file, past);
                                                    checks.expect(sandbox.store.fileInfo(file).value().digest == digestOf("other"),
                                                                  "nothing is remembered for a file that changed after its stamp was taken");
                                                    fs::last_write_time(file, past + std::chrono::milliseconds{3});
                                                    stamp = sandbox.store.fileStamp(file);
                                                    FileInfo wrong;
                                                    wrong.digest = digestOf("wrong");
                                                    sandbox.store.rememberFile(stamp.value(), "different size", wrong);
                                                    checks.expect(sandbox.store.fileInfo(file).value().digest == digestOf("other"),
                                                                  "content of another size than the file is not remembered");
                                                    fs::last_write_time(file, past + std::chrono::milliseconds{2});
                                                    stamp = sandbox.store.fileStamp(file);
                                                    sandbox.store.rememberFile(stamp.value(), "other", remembered);
                                                    checks.expect(sandbox.store.fileInfo(file).value().digest == remembered.digest,
                                                                  "a settled, unchanged file is remembered");
                                                    checks.raise();
                                                })
                                          .Execute();
                                  }};

// The date and time macros are found on tokens: a comment, a string literal or a longer identifier
// that contains one of their names does not use it, and must not keep the unit out of the cache.
// That this file and Store.cppm write those names in literals is itself part of the test.
const speclab::Register timeMacroTokens{"Storage: date and time macros are found on tokens, not on the text", "unit,store", [] {
                                            return speclab::Test("STORE-016")
                                                .Then("uses are found, mentions are not",
                                                      [] {
                                                          const auto uses = [](std::string_view content) {
                                                              return infoOf(content).timeMacros;
                                                          };
                                                          Checks checks;
                                                          checks.expect(uses("const char* d = __DATE__;\n"), "an expression");
                                                          checks.expect(uses("#define BUILT __TIME__\n"), "a macro body");
                                                          checks.expect(uses("auto t = __TIMESTAMP__;\n"), "the third macro");
                                                          checks.expect(uses("auto d = __DA\\\nTE__;\n"), "a name split by a line splice");
                                                          checks.expect(uses("#define D(x) __DA ## x\n"), "a paste that completes a name");
                                                          checks.expect(uses("#define C(a, b) a ## b\nauto d = C(__DA, TE__);\n"),
                                                                        "two pieces handed to a paste");
                                                          checks.expect(!uses("// built on __DATE__\nint x;\n"), "a line comment");
                                                          checks.expect(!uses("/* __TIME__ */ int x;\n"), "a block comment");
                                                          checks.expect(!uses("const char* s = \"__TIMESTAMP__\";\n"), "a string literal");
                                                          checks.expect(!uses("const char* s = R\"(__DATE__)\";\n"), "a raw string literal");
                                                          checks.expect(!uses("int my__DATE__x;\n"), "a longer identifier");
                                                          checks.expect(uses("#define D __D ## AT ## E__\n"), "a name pasted from short pieces in a body");
                                                          checks.expect(uses("auto s = R\"(a )\\\n\" b )\"; auto t = __TIME__;\n"),
                                                                        "a splice inside a raw string, which the compiler undoes");
                                                          checks.expect(!uses("#define __CONCAT(x, y) x ## y\n"), "a paste of parameters alone");
                                                          checks.expect(!uses("#define R(name) __ ## name\n"), "glibc's pastes of a double underscore");
                                                          checks.expect(!uses("#define _T(x) __T(x)\n#define __T(x) L ## x\n"),
                                                                        "Windows' __T is too short to be a piece");
                                                          checks.raise();
                                                      })
                                                .Execute();
                                        }};

// The directives by which the assembler reads another file, which no dependency report names.
const speclab::Register assemblerDirectives{"Storage: the assembler's .inc"
                                            "bin and .inc"
                                            "lude are found",
                                            "unit,store",
                                            [] {
                                                return speclab::Test("STORE-024")
                                                    .Then("they are found in a string literal and bare, and nowhere else",
                                                          [] {
                                                              const auto reads = [](std::string_view content) {
                                                                  return scanHeaderProbes(content).assemblerReads;
                                                              };
                                                              Checks checks;
                                                              checks.expect(reads("asm(\".section .rodata\\n.inc"
                                                                                  "bin \\\"blob\\\"\\n\");\n"),
                                                                            "inline assembly");
                                                              checks.expect(reads("asm(R\"(.INC"
                                                                                  "BIN \"blob\")\");\n"),
                                                                            "a raw string, in capitals");
                                                              checks.expect(reads("  .inc"
                                                                                  "bin \"blob\"\n"),
                                                                            "an assembly source");
                                                              checks.expect(reads(".inc"
                                                                                  "lude \"other.s\"\n"),
                                                                            "an included assembly source");
                                                              checks.expect(reads("asm(\".inc"
                                                                                  "lude \\\"other.s\\\"\");\n"),
                                                                            "an include in inline assembly");
                                                              checks.expect(reads("asm(\".inc"
                                                                                  "lude\\x20\\\"other.s\\\"\");\n"),
                                                                            "a space written as an escape");
                                                              checks.expect(reads("  .inc"
                                                                                  "lude PART\n"),
                                                                            "an include of a name that a macro gives");
                                                              checks.expect(reads("asm(\"\\x2e"
                                                                                  "incbin \\\"blob\\\"\");\n"),
                                                                            "a dot written in hexadecimal");
                                                              checks.expect(reads("asm(\"\\056inc\\u0062in \\\"blob\\\"\");\n"),
                                                                            "octal and universal character names");
                                                              checks.expect(reads("asm(\"\\x{2e}inc"
                                                                                  "lude\\040\\\"other.s\\\"\");\n"),
                                                                            "braced and numbered escapes");
                                                              checks.expect(reads("#define EMBED(f) asm(STRING(.inc"
                                                                                  "bin f))\n"),
                                                                            "a macro that makes a string of it");
                                                              checks.expect(!reads("// .inc"
                                                                                   "bin \"blob\"\n/* .inc"
                                                                                   "lude \"x\" */\n"),
                                                                            "comments");
                                                              checks.expect(!reads("#include \"a.h\"\nauto n = \"x.inc"
                                                                                   "lude\";\n"),
                                                                            "the preprocessor's include, and a file name");
                                                              checks.expect(!reads("auto x = list.inc"
                                                                                   "lude(1);\nauto y = set.inc"
                                                                                   "ludes;\n"),
                                                                            "members of a C++ object");
                                                              checks.raise();
                                                          })
                                                    .Execute();
                                            }};

// A compressed blob is stored under the digest of its content, checked from its frame before it is
// used, and by the checksum of the frame when it is restored.
const speclab::Register compressedBlobs{
    "Storage: compressed blobs",
    "unit,store",
    [] {
        return speclab::Test<Sandbox>("STORE-025")
            .Then("they read back and restore as their content, and a damaged one is refused",
                  [](Sandbox& sandbox) {
                      Store& store = sandbox.store;
                      store.compressBlobs(cppmcache::BlobCompression::zstd);
                      std::string text;
                      for (int line = 0; line < 2000; ++line) {
                          text += std::format("line {} of a compressible blob\n", line);
                      }
                      std::string noise(4096, '\0');
                      std::ranges::generate(noise, [random = std::mt19937{1}]() mutable {
                          return static_cast<char>(random() & 0xFF);
                      });
                      const Digest packed = store.casPut(text);
                      const Digest random = store.casPut(noise);
                      const Digest small  = store.casPut("small");
                      const auto   read   = [](const fs::path& path) {
                          std::ifstream input{path, std::ios::binary};
                          return std::string{std::istreambuf_iterator<char>{input}, {}};
                      };
                      const auto write = [](const fs::path& path, std::string_view content) {
                          std::ofstream{path, std::ios::binary | std::ios::trunc}.write(content.data(), static_cast<std::streamsize>(content.size()));
                      };
                      Checks checks;
                      checks.expect(fs::exists(store.compressedPath(packed)) && !fs::exists(store.casPath(packed)), "stored compressed");
                      checks.expect(fs::exists(store.casPath(random)) && !fs::exists(store.compressedPath(random)), "what does not shrink stays as it is");
                      checks.expect(fs::exists(store.casPath(small)), "so does a small blob");
                      checks.expect(store.casRead(packed) == text && store.casUsable(packed, true), "read back");
                      const fs::path restored = sandbox.root / "restored";
                      checks.expect(store.casRestore(packed, restored, true) && read(restored) == text, "restored");

                      std::string altered         = read(store.compressedPath(packed));
                      altered[altered.size() / 2] = static_cast<char>(altered[altered.size() / 2] ^ 1);
                      write(store.compressedPath(packed), altered);
                      checks.expect(!store.casRestore(packed, restored) && !store.casHas(packed), "an altered one is not restored, and is removed");

                      store.casPut(text);
                      const std::string whole = read(store.compressedPath(packed));
                      write(store.compressedPath(packed), std::string_view{whole}.substr(0, whole.size() - 1));
                      bool damaged = false;
                      checks.expect(!store.casUsable(packed, false, &damaged) && damaged, "a cut one is seen before it is used");

                      store.compressBlobs(cppmcache::BlobCompression::none);
                      store.casPut(text);
                      checks.expect(fs::exists(store.casPath(packed)), "without compression, stored as it is");

                      // A large blob is several frames, decompressed side by side.
                      store.compressBlobs(cppmcache::BlobCompression::zstd);
                      std::string large;
                      for (int line = 0; large.size() < std::size_t{10} << 20; ++line) {
                          large += std::format("line {} of a large blob\n", line);
                      }
                      const Digest big = store.casPut(large);
                      checks.expect(fs::exists(store.compressedPath(big)) && store.casUsable(big, true) && store.casRead(big) == large,
                                    "a large blob reads back");
                      checks.expect(store.casRestore(big, restored, true) && read(restored) == large, "and is restored");
                      // What the check read is what is restored, once: an eviction in between does not matter.
                      checks.expect(store.casUsable(big, false), "checked");
                      fs::remove(store.compressedPath(big));
                      checks.expect(store.casRestore(big, restored) && read(restored) == large, "restored from what the check read");
                      checks.expect(!store.casRestore(big, restored), "which is not kept");
                      store.casPut(large);
                      std::error_code unwritable;
                      checks.expect(!store.casRestore(big, restored / "below a file") && fs::exists(store.compressedPath(big), unwritable),
                                    "a blob that could not be written is not a damaged one");
                      std::string frames = read(store.compressedPath(big));
                      // The first four bytes of a frame: the last occurrence starts the last one.
                      const auto lastFrame = frames.rfind("\x28\xb5\x2f\xfd");
                      write(store.compressedPath(big), std::string_view{frames}.substr(0, lastFrame));
                      bool cut = false;
                      checks.expect(lastFrame > 0 && !store.casUsable(big, false, &cut) && cut, "one cut between two frames is refused");
                      store.casPut(large);
                      frames                    = read(store.compressedPath(big));
                      frames[frames.size() / 2] = static_cast<char>(frames[frames.size() / 2] ^ 1);
                      write(store.compressedPath(big), frames);
                      checks.expect(!store.casRestore(big, restored) && !store.casHas(big), "and so is one altered in a later frame");

                      // A replacement rewrites both forms, and one that fails keeps what is there.
                      store.compressBlobs(cppmcache::BlobCompression::zstd);
                      write(store.compressedPath(packed), "damaged");
                      store.replaceBlobs(true);
                      store.compressBlobs(cppmcache::BlobCompression::none);
                      store.casPut(text);
                      checks.expect(fs::exists(store.compressedPath(packed)) && read(store.compressedPath(packed)) != "damaged",
                                    "the other form is replaced too");
                      store.compressBlobs(cppmcache::BlobCompression::zstd);
                      fs::remove(store.compressedPath(packed));
                      fs::create_directories(store.compressedPath(packed) / "in-the-way");
                      store.casPut(text);
                      checks.expect(read(store.casPath(packed)) == text, "a write that fails keeps the other form");
                      fs::remove_all(store.compressedPath(packed));
                      store.replaceBlobs(false);

                      store.compressBlobs(cppmcache::BlobCompression::automatic);
                      const Digest other = store.casPut(text + "other");
                      checks.expect(fs::exists(store.casPath(other)) != fs::exists(store.compressedPath(other)), "left to the file system, one form");
                      checks.expect(store.casRead(other) == text + "other", "which reads back");
                      checks.raise();
                  })
            .Execute();
    }};

// Binary content is not tokenised: a BMI is never searched for tests, and the scan of one costs more
// than a hit saves. What a binary file tests is unknown, since a stray NUL byte does not stop a
// compiler from preprocessing a header.
const speclab::Register binaryProbes{"Storage: binary content is not scanned for __has_include", "unit,store,shadow", [] {
                                         return speclab::Test<Sandbox>("STORE-012")
                                             .Then("what a binary file tests is unknown, and a textual one is still scanned",
                                                   [](Sandbox& sandbox) {
                                                       fs::create_directories(sandbox.root);
                                                       const fs::path binary  = sandbox.root / "data.bin";
                                                       const fs::path textual = sandbox.root / "text.h";
                                                       std::string    binaryText{"BMI"};
                                                       binaryText.push_back('\0');
                                                       std::ofstream{binary, std::ios::binary} << binaryText;
                                                       std::ofstream{textual, std::ios::binary} << "#if __has_"
                                                                                                   "include(<a.h>)\n#endif\n";
                                                       const auto binaryInfo  = sandbox.store.fileInfo(binary);
                                                       const auto textualInfo = sandbox.store.fileInfo(textual);
                                                       Checks     checks;
                                                       checks.expect(binaryInfo && binaryInfo->binary && binaryInfo->computedProbe,
                                                                     "a binary file tests something unknown");
                                                       checks.expect(textualInfo && !textualInfo->binary && !textualInfo->computedProbe
                                                                         && textualInfo->probedHeaders == std::vector<std::string>{"a.h"},
                                                                     "a textual file is scanned");
                                                       checks.raise();
                                                   })
                                             .Execute();
                                     }};

// Counters are incremented by many compilations at once: no increment may be lost. Threads stand
// for processes here; on Windows, a stream in append mode lost increments between both.
const speclab::Register concurrentCounts{"Storage: concurrent increments of a counter all count", "unit,store", [] {
                                             return speclab::Test<Sandbox>("STORE-013")
                                                 .When("eight threads each count two hundred hits",
                                                       [](Sandbox& sandbox) {
                                                           std::vector<std::jthread> threads;
                                                           for (int thread = 0; thread < 8; ++thread) {
                                                               threads.emplace_back([&] {
                                                                   for (int event = 0; event < 200; ++event) {
                                                                       sandbox.store.count("hit");
                                                                   }
                                                               });
                                                           }
                                                       })
                                                 .Then("the counter is 1600",
                                                       [](Sandbox& sandbox) {
                                                           Assertions::assertEqual(std::uintmax_t{1600}, sandbox.store.counter("hit"));
                                                       })
                                                 .Execute();
                                         }};

// The statistics show why compilations were not cached. A reason holds characters that a file name
// cannot, such as `/` and `*`; they must come back as written, and the most frequent first.
const speclab::Register reasonCounts{"Storage: reasons are counted per outcome and read back as written", "unit,store", [] {
                                         return speclab::Test<Sandbox>("STORE-014")
                                             .When("passed-through compilations are counted under two reasons, and an uncacheable one",
                                                   [](Sandbox& sandbox) {
                                                       sandbox.store.countReason("passthrough", Reason{"unsupported option /Yu*", "/Yupch.h"});
                                                       sandbox.store.countReason("passthrough", Reason{"not a compilation (-c missing)"});
                                                       sandbox.store.countReason("passthrough", Reason{"unsupported option /Yu*", "/Yuother.h"});
                                                       sandbox.store.countReason("uncacheable", Reason{"unreadable BMI", "a.gcm"});
                                                       sandbox.store.countReason("passthrough", Reason{"unsupported option /ZI"});
                                                   })
                                             .Then("each outcome lists its reasons, the most frequent first",
                                                   [](Sandbox& sandbox) {
                                                       using Counts = std::vector<std::pair<std::string, std::uintmax_t>>;
                                                       Checks checks;
                                                       checks.expect(sandbox.store.reasons("passthrough")
                                                                         == Counts{{"unsupported option /Yu*", 2},
                                                                                   {"not a compilation (-c missing)", 1},
                                                                                   {"unsupported option /ZI", 1}},
                                                                     "passed-through reasons");
                                                       sandbox.store.countReason("passthrough", Reason{"unsupported option /Zi"});
                                                       checks.expect(sandbox.store.reasons("passthrough").size() == 4,
                                                                     "reasons that differ only in case are counted apart on every file system");
                                                       checks.expect(sandbox.store.reasons("uncacheable") == Counts{{"unreadable BMI", 1}}, "uncacheable reasons");
                                                       checks.expect(sandbox.store.reasons("failed").empty(), "an outcome without reasons");
                                                       sandbox.store.zeroCounters();
                                                       checks.expect(sandbox.store.reasons("passthrough").empty(), "zeroed with the counters");
                                                       checks.raise();
                                                   })
                                             .Execute();
                                     }};

// The counter of passed-through commands was named `bypass` before version 0.3. A cache kept across
// the upgrade must not lose that count.
const speclab::Register legacyPassthrough{"Storage: the former bypass counter counts as passthrough", "unit,store", [] {
                                              return speclab::Test<Sandbox>("STORE-015")
                                                  .When("a cache has two former bypass events and one passthrough",
                                                        [](Sandbox& sandbox) {
                                                            sandbox.store.count("bypass");
                                                            sandbox.store.count("bypass");
                                                            sandbox.store.count("passthrough");
                                                        })
                                                  .Then("passthrough counts three",
                                                        [](Sandbox& sandbox) {
                                                            Assertions::assertEqual(std::uintmax_t{3}, sandbox.store.counter("passthrough"));
                                                        })
                                                  .Execute();
                                          }};

const speclab::Register sizes{"Storage: sizes as CPPMCACHE_MAXSIZE takes them", "unit,store,eviction", [] {
                                  return speclab::Test("STORE-016")
                                      .Then("a number of bytes, or of KiB, MiB, GiB or TiB, is read; anything else is refused",
                                            [] {
                                                Checks checks;
                                                checks.expect(parseSize("0") == std::uintmax_t{0}, "zero");
                                                checks.expect(parseSize("1000") == std::uintmax_t{1000}, "bytes");
                                                checks.expect(parseSize("2k") == std::uintmax_t{2048}, "K");
                                                checks.expect(parseSize("512MiB") == std::uintmax_t{512} << 20, "MiB");
                                                checks.expect(parseSize("5G") == std::uintmax_t{5} << 30, "G");
                                                checks.expect(parseSize("1Ti") == std::uintmax_t{1} << 40, "Ti");
                                                checks.expect(!parseSize("1.5G"), "fraction");
                                                checks.expect(!parseSize("G"), "no number");
                                                checks.expect(!parseSize("5X"), "unknown unit");
                                                checks.expect(!parseSize("-1"), "negative");
                                                checks.expect(!parseSize("99999999999999999999T"), "overflow");
                                                checks.raise();
                                            })
                                      .Execute();
                              }};

// An ActionCache entry whose outputs are the given blobs, filed with its Action and Command as the
// cache files them, and dated `age` ago.
Digest storeEntry(Store& store, std::string_view name, const std::vector<Digest>& outputs, std::chrono::seconds age) {
    const Digest command = store.casPut(std::format("command of {}", name));
    const Digest action  = store.casPut(Action{command, digestOf(name), {}}.encode());
    ActionResult result;
    for (const auto& output : outputs) {
        result.outputFiles.push_back({std::format("out{}", result.outputFiles.size()), output});
    }
    store.actionPut(action, result.encode());
    const auto time = fs::file_time_type::clock::now() - age;
    for (const auto& path : {store.root() / "ac" / action.hash.substr(0, 2) / action.hash, store.casPath(command), store.casPath(action)}) {
        fs::last_write_time(path, time);
    }
    for (const auto& output : outputs) {
        fs::last_write_time(store.casPath(output), time);
    }
    return action;
}

struct EvictionSandbox : Sandbox {
    Digest   oldest, middle, newest;
    Digest   ownOldest, ownMiddle, ownNewest, shared, youngOrphan, oldOrphan;
    Eviction eviction;
};

const speclab::Register evictionOrder{
    "Storage: eviction keeps the entries used last, with the blobs they need",
    "unit,store,eviction",
    [] {
        return speclab::Test<EvictionSandbox>("STORE-017")
            .Given("three entries stored an hour apart, two of them sharing a blob, and two blobs no entry refers to",
                   [](EvictionSandbox& sandbox) {
                       auto&      store = sandbox.store;
                       const auto blob  = [&](char c) {
                           return store.casPut(std::string(1000, c));
                       };
                       sandbox.ownOldest   = blob('a');
                       sandbox.ownMiddle   = blob('b');
                       sandbox.ownNewest   = blob('c');
                       sandbox.shared      = blob('s');
                       sandbox.youngOrphan = blob('y');
                       sandbox.oldOrphan   = blob('o');
                       fs::last_write_time(store.casPath(sandbox.oldOrphan), fs::file_time_type::clock::now() - std::chrono::hours{2});
                       sandbox.oldest = storeEntry(store, "oldest", {sandbox.ownOldest, sandbox.shared}, std::chrono::hours{3});
                       sandbox.middle = storeEntry(store, "middle", {sandbox.ownMiddle}, std::chrono::hours{2});
                       sandbox.newest = storeEntry(store, "newest", {sandbox.ownNewest, sandbox.shared}, std::chrono::hours{1});
                   })
            .When("the oldest one is used, then the cache is cleaned up with room for one entry",
                  [](EvictionSandbox& sandbox) {
                      sandbox.store.actionUsed(sandbox.oldest);
                      sandbox.eviction = sandbox.store.cleanup(2800).value();
                  })
            .Then("the entry used last is kept with its blobs, the others and what only they used are gone",
                  [](EvictionSandbox& sandbox) {
                      auto&  store = sandbox.store;
                      Checks checks;
                      checks.expect(store.actionGet(sandbox.oldest).has_value(), "the entry used last is kept");
                      checks.expect(store.casHas(sandbox.ownOldest) && store.casHas(sandbox.shared), "with its outputs");
                      checks.expect(store.casHas(sandbox.oldest), "and its Action");
                      checks.expect(!store.actionGet(sandbox.middle) && !store.actionGet(sandbox.newest), "the others are evicted");
                      checks.expect(!store.casHas(sandbox.ownMiddle) && !store.casHas(sandbox.ownNewest), "with the outputs only they used");
                      checks.expect(!store.casHas(sandbox.newest) && !store.casHas(sandbox.middle), "and their Action");
                      checks.expect(!store.casHas(sandbox.youngOrphan) && !store.casHas(sandbox.oldOrphan), "blobs no entry refers to are removed");
                      checks.expect(sandbox.eviction.after <= 2800 && sandbox.eviction.before > 2800, "sizes reported");
                      checks.expect(sandbox.eviction.after == store.usage().first, "the size reported is the size left");
                      checks.expect(readFile(store.root() / "size" / "measured") == std::to_string(sandbox.eviction.after), "and it is recorded");
                      checks.raise();
                  })
            .Execute();
    }};

const speclab::Register shortcutsEvicted{"Storage: the memos of a match are compressed, and go before any result", "unit,store,eviction", [] {
                                             return speclab::Test<EvictionSandbox>("STORE-032")
                                                 .Given("an old result, and a memo used since",
                                                        [](EvictionSandbox& sandbox) {
                                                            auto& store         = sandbox.store;
                                                            sandbox.ownOldest   = store.casPut(std::string(1000, 'a'));
                                                            sandbox.oldest      = storeEntry(store, "oldest", {sandbox.ownOldest}, std::chrono::hours{3});
                                                            const std::string k = digestOf("key").hash;
                                                            std::string       places;
                                                            for (int i = 0; i < 200; ++i) {
                                                                places += std::format("a/a/directory/that/does/not/exist/{}\n", i);
                                                            }
                                                            const auto before = store.usage().first;
                                                            store.inputsPut(k, places);
                                                            Checks checks;
                                                            checks.expect(store.inputsGet(k) == places, "read back");
                                                            checks.expect((store.usage().first - before) * 4 < places.size(), "compressed");
                                                            // One that does not shrink, to take room.
                                                            std::string noise(1500, 'x');
                                                            std::ranges::generate(noise, [random = std::mt19937{1}]() mutable {
                                                                return static_cast<char>(random() & 0xFF);
                                                            });
                                                            store.inputsPut(digestOf("other").hash, noise);
                                                            checks.expect(store.inputsGet(digestOf("other").hash) == noise, "as it is");
                                                            checks.raise();
                                                        })
                                                 .When("there is room for the result only",
                                                       [](EvictionSandbox& sandbox) {
                                                           sandbox.eviction = sandbox.store.cleanup(sandbox.store.usage().first - 100).value();
                                                       })
                                                 .Then("the memo is gone",
                                                       [](EvictionSandbox& sandbox) {
                                                           Checks checks;
                                                           checks.expect(sandbox.store.actionGet(sandbox.oldest).has_value(), "the result is kept");
                                                           checks.expect(!sandbox.store.inputsGet(digestOf("other").hash), "the memo is not");
                                                           checks.raise();
                                                       })
                                                 .Execute();
                                         }};

const speclab::Register blobReused{"Storage: a blob stored again is touched, so that an eviction in progress spares it", "unit,store,eviction", [] {
                                       return speclab::Test<EvictionSandbox>("STORE-020")
                                           .Given("a blob stored an hour ago",
                                                  [](EvictionSandbox& sandbox) {
                                                      sandbox.shared = sandbox.store.casPut("blob");
                                                      fs::last_write_time(sandbox.store.casPath(sandbox.shared),
                                                                          fs::file_time_type::clock::now() - std::chrono::hours{1});
                                                  })
                                           .When("it is stored again",
                                                 [](EvictionSandbox& sandbox) {
                                                     sandbox.store.casPut("blob");
                                                 })
                                           .Then("its time is the current time",
                                                 [](EvictionSandbox& sandbox) {
                                                     const auto age = fs::file_time_type::clock::now()
                                                                      - fs::last_write_time(sandbox.store.casPath(sandbox.shared));
                                                     Assertions::assertTrue(age < std::chrono::minutes{1}, "time refreshed");
                                                 })
                                           .Execute();
                                   }};

const speclab::Register evictionLargeEntry{
    "Storage: an entry larger than the room left is evicted alone, older ones that fit are kept",
    "unit,store,eviction",
    [] {
        return speclab::Test<EvictionSandbox>("STORE-021")
            .Given("a small entry, then a large one used after it",
                   [](EvictionSandbox& sandbox) {
                       sandbox.ownOldest = sandbox.store.casPut(std::string(1000, 'a'));
                       sandbox.ownNewest = sandbox.store.casPut(std::string(10'000, 'c'));
                       // The small entry names its blob twice, which counts once.
                       sandbox.oldest = storeEntry(sandbox.store, "small", {sandbox.ownOldest, sandbox.ownOldest}, std::chrono::hours{2});
                       sandbox.newest = storeEntry(sandbox.store, "large", {sandbox.ownNewest}, std::chrono::hours{1});
                   })
            .When("the cache is cleaned up with room for the small one only",
                  [](EvictionSandbox& sandbox) {
                      sandbox.eviction = sandbox.store.cleanup(1700).value();
                  })
            .Then("the large entry is evicted and the small one kept",
                  [](EvictionSandbox& sandbox) {
                      Checks checks;
                      checks.expect(!sandbox.store.actionGet(sandbox.newest) && !sandbox.store.casHas(sandbox.ownNewest), "large entry evicted");
                      checks.expect(sandbox.store.actionGet(sandbox.oldest) && sandbox.store.casHas(sandbox.ownOldest), "small entry kept");
                      checks.raise();
                  })
            .Execute();
    }};

const speclab::Register evictionOnHit{"Storage: a limit lowered since the last measure applies to a call that stores nothing", "unit,store,eviction", [] {
                                          return speclab::Test<EvictionSandbox>("STORE-022")
                                              .Given("an entry of 600 KiB, accounted for under a limit of 1 MiB",
                                                     [](EvictionSandbox& sandbox) {
                                                         sandbox.oldest = digestOf("entry");
                                                         sandbox.store.actionPut(sandbox.oldest, std::string(std::size_t{600} * 1024, 'x'));
                                                         sandbox.store.enforceLimit(1 << 20);
                                                     })
                                              .When("a call that stores nothing ends under a limit of 100 KiB",
                                                    [](EvictionSandbox& sandbox) {
                                                        Store other{sandbox.store.root()};
                                                        other.enforceLimit(std::uintmax_t{100} * 1024);
                                                    })
                                              .Then("the entry is evicted",
                                                    [](EvictionSandbox& sandbox) {
                                                        Assertions::assertTrue(!sandbox.store.actionGet(sandbox.oldest), "entry evicted");
                                                    })
                                              .Execute();
                                      }};

const speclab::Register evictionLock{"Storage: one process evicts at a time, and a lock ends with its holder", "unit,store,eviction", [] {
                                         return speclab::Test<EvictionSandbox>("STORE-023")
                                             .Then(
                                                 "a cleanup while the lock is held does nothing, even after a clear, and the lock is free again once released",
                                                 [](EvictionSandbox& sandbox) {
                                                     const fs::path lockFile = sandbox.store.root() / "size" / "lock";
                                                     fs::create_directories(lockFile.parent_path());
                                                     Checks checks;
                                                     {
                                                         auto held = FileLock::tryAcquire(lockFile);
                                                         checks.expect(held.has_value(), "lock taken");
                                                         checks.expect(!FileLock::tryAcquire(lockFile), "a second holder is refused");
                                                         checks.expect(!sandbox.store.cleanup(1), "no cleanup meanwhile");
                                                         sandbox.store.clear();
                                                         checks.expect(!sandbox.store.cleanup(1), "nor after the cache is cleared");
                                                     }
                                                     checks.expect(sandbox.store.cleanup(1).has_value(), "cleanup once the lock is released");
                                                     checks.raise();
                                                 })
                                             .Execute();
                                     }};

const speclab::Register evictionNotDue{"Storage: a cache within its limit is left as it is", "unit,store,eviction", [] {
                                           return speclab::Test<EvictionSandbox>("STORE-018")
                                               .Given("an entry",
                                                      [](EvictionSandbox& sandbox) {
                                                          sandbox.ownOldest = sandbox.store.casPut(std::string(1000, 'a'));
                                                          sandbox.oldest    = storeEntry(sandbox.store, "entry", {sandbox.ownOldest}, std::chrono::hours{3});
                                                      })
                                               .When("the cache is cleaned up with a limit above its size, then with no limit",
                                                     [](EvictionSandbox& sandbox) {
                                                         sandbox.eviction = sandbox.store.cleanup(1 << 20).value();
                                                         sandbox.store.cleanup(0);
                                                     })
                                               .Then("nothing is removed",
                                                     [](EvictionSandbox& sandbox) {
                                                         Checks checks;
                                                         checks.expect(sandbox.eviction.removed == 0, "nothing removed");
                                                         checks.expect(sandbox.eviction.before == sandbox.eviction.after, "same size");
                                                         checks.expect(sandbox.store.actionGet(sandbox.oldest).has_value(), "entry kept");
                                                         checks.expect(sandbox.store.casHas(sandbox.ownOldest), "output kept");
                                                         checks.raise();
                                                     })
                                               .Execute();
                                       }};

const speclab::Register evictionTrigger{
    "Storage: storing past the limit evicts, without measuring the cache at every call",
    "unit,store,eviction",
    [] {
        return speclab::Test<EvictionSandbox>("STORE-019")
            .Given("a limit of 1 MiB and an entry of 600 KiB, stored and accounted for",
                   [](EvictionSandbox& sandbox) {
                       sandbox.oldest = digestOf("first");
                       sandbox.store.actionPut(sandbox.oldest, std::string(std::size_t{600} * 1024, 'x'));
                       sandbox.store.enforceLimit(1 << 20);
                       fs::last_write_time(sandbox.store.root() / "ac" / sandbox.oldest.hash.substr(0, 2) / sandbox.oldest.hash,
                                           fs::file_time_type::clock::now() - std::chrono::hours{1});
                   })
            .When("a small entry, then another one of 600 KiB, are stored",
                  [](EvictionSandbox& sandbox) {
                      sandbox.middle = digestOf("second");
                      sandbox.store.actionPut(sandbox.middle, std::string(std::size_t{10} * 1024, 'y'));
                      sandbox.store.enforceLimit(1 << 20);
                      sandbox.eviction.before = fs::file_size(sandbox.store.root() / "size" / "added");
                      sandbox.newest          = digestOf("third");
                      sandbox.store.actionPut(sandbox.newest, std::string(std::size_t{600} * 1024, 'z'));
                      sandbox.store.enforceLimit(1 << 20);
                  })
            .Then("the small one is only counted, the large one evicts the oldest entry",
                  [](EvictionSandbox& sandbox) {
                      auto&  store = sandbox.store;
                      Checks checks;
                      checks.expect(sandbox.eviction.before == 10, "10 KiB counted without measuring");
                      checks.expect(!store.actionGet(sandbox.oldest), "the oldest entry is evicted");
                      checks.expect(store.actionGet(sandbox.middle) && store.actionGet(sandbox.newest), "the others are kept");
                      checks.expect(store.usage().first <= (1 << 20), "the cache is within its limit");
                      checks.expect(!fs::exists(store.root() / "size" / "added"), "what was added is counted again from zero");
                      checks.raise();
                  })
            .Execute();
    }};

// A blob is damaged by cutting it, emptying it or changing one byte, as a failing disk or a copy
// that stopped halfway would.
void damage(const fs::path& blob, std::string_view how) {
    const std::string content = readFile(blob).value_or("");
    std::string       damaged = content;
    if (how == "truncated") {
        damaged.resize(content.size() / 2);
    } else if (how == "empty") {
        damaged.clear();
    } else {
        damaged[content.size() / 2] = static_cast<char>(damaged[content.size() / 2] ^ 0x01);
    }
    std::ofstream output{blob, std::ios::binary | std::ios::trunc};
    output << damaged;
}

const speclab::Register damagedBlobs{"Storage: a damaged blob is never served", "unit,store,robustness", [] {
                                         return speclab::Test<Sandbox>("STORE-009")
                                             .Then("a truncated and an empty blob are refused by the size alone, and removed",
                                                   [](Sandbox& sandbox) {
                                                       Checks checks;
                                                       for (const char* how : {"truncated", "empty"}) {
                                                           const Digest digest = sandbox.store.casPut(std::string(1000, 'a'));
                                                           damage(sandbox.store.casPath(digest), how);
                                                           bool damaged = false;
                                                           checks.expect(!sandbox.store.casUsable(digest, false, &damaged),
                                                                         std::format("{} blob is not usable", how));
                                                           checks.expect(damaged, std::format("{} blob is reported", how));
                                                           checks.expect(!sandbox.store.casHas(digest), std::format("{} blob is removed", how));
                                                           sandbox.store.casPut(std::string(1000, 'a'));
                                                       }
                                                       checks.raise();
                                                   })
                                             .Then("an altered blob is detected when the content is checked, and not by the size alone",
                                                   [](Sandbox& sandbox) {
                                                       Checks       checks;
                                                       const Digest digest = sandbox.store.casPut(std::string(1000, 'b'));
                                                       damage(sandbox.store.casPath(digest), "altered");
                                                       checks.expect(sandbox.store.casUsable(digest, false), "the size alone is not enough to see it");
                                                       bool damaged = false;
                                                       checks.expect(!sandbox.store.casUsable(digest, true, &damaged), "the content check refuses it");
                                                       checks.expect(damaged && !sandbox.store.casHas(digest), "and removes it");
                                                       checks.raise();
                                                   })
                                             .Then("a blob that is not whole is not restored, whatever was checked before",
                                                   [](Sandbox& sandbox) {
                                                       Checks         checks;
                                                       const Digest   digest   = sandbox.store.casPut(std::string(1000, 'c'));
                                                       const fs::path restored = sandbox.root / "out" / "file";
                                                       damage(sandbox.store.casPath(digest), "truncated");
                                                       checks.expect(!sandbox.store.casRestore(digest, restored), "truncated blob refused");
                                                       checks.expect(!fs::exists(restored), "nothing is put in place");
                                                       checks.expect(!sandbox.store.casHas(digest), "the blob is removed");
                                                       sandbox.store.casPut(std::string(1000, 'c'));
                                                       damage(sandbox.store.casPath(digest), "altered");
                                                       checks.expect(!sandbox.store.casRestore(digest, restored, true),
                                                                     "altered blob refused when the content is checked");
                                                       checks.raise();
                                                   })
                                             .Execute();
                                     }};

const speclab::Register damagedBlobRepair{"Storage: a blob of the wrong size is replaced, and one is always replaced on request", "unit,store,robustness", [] {
                                              return speclab::Test<Sandbox>("STORE-010")
                                                  .Then("casPut() replaces a blob of the wrong size, and keeps one that is right",
                                                        [](Sandbox& sandbox) {
                                                            Checks       checks;
                                                            const Digest digest = sandbox.store.casPut("content");
                                                            damage(sandbox.store.casPath(digest), "truncated");
                                                            sandbox.store.casPut("content");
                                                            checks.expect(readFile(sandbox.store.casPath(digest)).value_or("") == "content", "replaced");
                                                            checks.raise();
                                                        })
                                                  .Then("with replaceBlobs(), a blob of the right size and wrong content is replaced too",
                                                        [](Sandbox& sandbox) {
                                                            Checks       checks;
                                                            const Digest digest = sandbox.store.casPut("content");
                                                            damage(sandbox.store.casPath(digest), "altered");
                                                            sandbox.store.casPut("content");
                                                            checks.expect(readFile(sandbox.store.casPath(digest)).value_or("") != "content",
                                                                          "left alone by default");
                                                            sandbox.store.replaceBlobs(true);
                                                            sandbox.store.casPut("content");
                                                            checks.expect(readFile(sandbox.store.casPath(digest)).value_or("") == "content",
                                                                          "replaced on request");
                                                            checks.raise();
                                                        })
                                                  .Execute();
                                          }};

const speclab::Register cacheDirectoryCheck{"Storage: what the cache directory allows", "unit,store,robustness", [] {
                                                return speclab::Test<Sandbox>("STORE-011")
                                                    .Then("a directory that can be created is usable and holds the temporary files",
                                                          [](Sandbox& sandbox) {
                                                              Checks     checks;
                                                              const auto state = sandbox.store.check();
                                                              checks.expect(state.state == CacheState::usable, "usable");
                                                              checks.expect(sandbox.store.temporaryFile(".out").parent_path() == sandbox.root / "cache" / "tmp",
                                                                            "temporary files are in the cache directory");
                                                              checks.expect(!sandbox.store.readOnly(), "not read-only");
                                                              checks.raise();
                                                          })
                                                    .Then("a directory below a file is unusable, and the problem is the system's words",
                                                          [](Sandbox& sandbox) {
                                                              fs::create_directories(sandbox.root);
                                                              std::ofstream{sandbox.root / "file"} << "x";
                                                              Store      below{sandbox.root / "file" / "cache"};
                                                              Checks     checks;
                                                              const auto state = below.check();
                                                              checks.expect(state.state == CacheState::unusable, "unusable");
                                                              checks.expect(!state.problem.empty(), "the problem is said");
                                                              checks.raise();
                                                          })
                                                    .Then("a directory that is a file is unusable",
                                                          [](Sandbox& sandbox) {
                                                              fs::create_directories(sandbox.root);
                                                              std::ofstream{sandbox.root / "file"} << "x";
                                                              Store  file{sandbox.root / "file"};
                                                              Checks checks;
                                                              checks.expect(file.check().state == CacheState::unusable, "unusable");
                                                              checks.raise();
                                                          })
                                                    .Execute();
                                            }};

const speclab::Register switches{
    "Settings: switches and credentials in a URL",
    "unit,store,config",
    [] {
        return speclab::Test("CONFIG-001")
            .Then("0, false, no and off, in any case, are off, and any other value is on",
                  [] {
                      Checks checks;
                      for (const char* off : {"0", "false", "FALSE", "No", "off", "OFF"}) {
                          checks.expect(!isSwitchOn(off), off);
                      }
                      for (const char* on : {"1", "true", "yes", "on", "anything", "00"}) {
                          checks.expect(isSwitchOn(on), on);
                      }
                      checks.raise();
                  })
            .Then("a URL shows no credential",
                  [] {
                      Checks checks;
                      checks.expect(maskedUrl("https://user:secret@cache.example.com:8443/x") == "https://***@cache.example.com:8443/x", "user and password");
                      checks.expect(maskedUrl("grpc://token@host") == "grpc://***@host", "a token as user");
                      checks.expect(maskedUrl("http://host/path@here") == "http://host/path@here", "an @ in the path is not a credential");
                      checks.expect(maskedUrl("http://host") == "http://host", "none");
                      checks.expect(maskedUrl("https://user:secret?part@host/x") == "https://***@host/x", "a password with a question mark");
                      checks.expect(maskedUrl("https://user:pa#ss@host?token=t") == "https://***@host?***", "a hash in the password, a query");
                      checks.expect(maskedUrl("https://cache.example/?token=secret") == "https://cache.example/?***", "query");
                      checks.expect(maskedUrl("https://cache.example/x#secret") == "https://cache.example/x#***", "fragment");
                      checks.expect(maskedUrl("user:password@cache.example.com") == "***@cache.example.com", "no scheme");
                      checks.raise();
                  })
            .Execute();
    }};

const speclab::Register listings{
    "Storage: a series of questions about names answers as one question each does",
    "unit,store",
    [] {
        return speclab::Test<Sandbox>("STORE-034")
            .Then("present and absent names, however many are asked of a directory",
                  [](Sandbox& sandbox) {
                      fs::create_directories(sandbox.root / "include" / "sub");
                      std::ofstream{sandbox.root / "include" / "Present.h", std::ios::binary} << "int f();\n";
                      Listings   asked;
                      Checks     checks;
                      const auto base = (sandbox.root / "include").generic_string();
                      for (const std::string_view name : {"a.h", "b.h", "c.h", "d.h", "Present.h", "present.h", "sub", "e.h", "PRESEN~1.H", "Present.h."}) {
                          const auto path     = std::format("{}/{}", base, name);
                          const auto expected = pathState(path);
                          const auto found    = asked.state(path);
                          checks.expect(found.kind == expected.kind && found.size == expected.size && found.modified == expected.modified, path);
                      }
                      for (int i = 0; i < 6; ++i) {
                          checks.expect(asked.state(std::format("{}/absent/{}.h", base, i)).kind == PathState::Kind::absent, "a directory that is not there");
                      }
                      // A name beyond ASCII in a directory, which a volume could take for one in ASCII.
                      std::ofstream{sandbox.root / "include" / fs::path{u8"\u017f.h"}, std::ios::binary} << "\n";
                      Listings again;
                      for (const std::string_view name : {"x.h", "y.h", "z.h", "s.h", "s.h", "Present.h"}) {
                          const auto path = std::format("{}/{}", base, name);
                          checks.expect(again.state(path).kind == pathState(path).kind, path);
                      }
                      const auto state = pathState(std::format("{}/Present.h", base));
                      checks.expect(state.kind == PathState::Kind::regular && state.size == 9, "size");
#ifdef _WIN32
                      // The dates of the memos: those of fs::file_time_type.
                      const auto written = fs::last_write_time(sandbox.root / "include" / "Present.h").time_since_epoch();
                      checks.expect(state.modified == std::chrono::duration_cast<std::chrono::nanoseconds>(written).count(), "date");
#endif
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace

const speclab::Register buildBoundary{"Storage: the build in progress starts at the last mark of the past day, else an hour ago", "unit,store,eviction", [] {
                                          return speclab::Test<EvictionSandbox>("STORE-024")
                                              .Then("a mark is believed for a day, and replaced by the hour after that",
                                                    [](EvictionSandbox& sandbox) {
                                                        auto&      store = sandbox.store;
                                                        const auto age   = [&] {
                                                            return fs::file_time_type::clock::now() - store.buildStart();
                                                        };
                                                        const auto marked = [&](std::chrono::hours ago) {
                                                            store.markBuild();
                                                            fs::last_write_time(store.root() / "size" / "mark", fs::file_time_type::clock::now() - ago);
                                                            return age();
                                                        };
                                                        Checks checks;
                                                        checks.expect(age() >= std::chrono::minutes{59} && age() <= std::chrono::minutes{61},
                                                                      "no mark: an hour");
                                                        checks.expect(marked(std::chrono::hours{10}) >= std::chrono::hours{10}, "a long job keeps its mark");
                                                        checks.expect(marked(std::chrono::hours{30}) <= std::chrono::minutes{61},
                                                                      "a mark of yesterday is not believed");
                                                        checks.raise();
                                                    })
                                              .Execute();
                                      }};
