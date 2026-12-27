// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ambroise Leclerc
/**
 * @file ShadowSpec.cpp
 * @brief Scenarios for the detection of a header that shadows a recorded one: the compiler's search
 *        path, and the places where a shadowing file would have to be.
 */
import std;
import speclab;
import cppmcache.driver;

namespace {

using namespace cppmcache;
using speclab::core::Assertions;
using speclab::core::Checks;
using Paths = std::vector<std::string>;

// Absolute paths have a different shape on each platform. On Windows candidates are reported in
// lower case, the form in which two spellings of a path compare equal.
#ifdef _WIN32
const std::string root = "c:/p";
const std::string sdk  = "c:/sdk/include";
#else
const std::string root = "/p";
const std::string sdk  = "/usr/include";
#endif
const std::filesystem::path cwd{root + "/build"};

bool contains(const Paths& paths, const std::string& path) {
    return std::ranges::contains(paths, path);
}

const speclab::Register searchPathEnglish{"Shadowing: reading the search path GCC prints", "unit,shadow,gcc", [] {
                                              return speclab::Test("SHADOW-001")
                                                  .Then("the quote and angle directories are read in order",
                                                        [] {
                                                            const auto path = parseSearchPath(
                                                                "Using built-in specs.\nignoring nonexistent directory \"/x\"\n"
                                                                "#include \"...\" search starts here:\n ../include/quoted\n"
                                                                "#include <...> search starts here:\n ../include\n /opt/gcc/include/c++/16.1.0\n /usr/include\n"
                                                                "End of search list.\n# 0 \"empty.cpp\"\n");
                                                            Assertions::require(path.has_value(), "search path not found");
                                                            Checks checks;
                                                            checks.expect(path->quote == Paths{"../include/quoted"}, "quote directories");
                                                            checks.expect(path->angle == Paths{"../include", "/opt/gcc/include/c++/16.1.0", "/usr/include"},
                                                                          "angle directories, in order");
                                                            checks.raise();
                                                        })
                                                  .Execute();
                                          }};

const speclab::Register searchPathOtherForms{
    "Shadowing: search path in another locale, from Clang, or missing",
    "unit,shadow",
    [] {
        return speclab::Test("SHADOW-002")
            .Then("the headings are recognised by the directive they quote, and a missing list is refused",
                  [] {
                      const auto french = parseSearchPath("la recherche pour #include \"...\" débute ici :\n"
                                                          "la recherche pour #include <...> débute ici:\n /usr/include\nFin de la liste de recherche.\n");
                      const auto clang  = parseSearchPath(
                          "#include \"...\" search starts here:\n#include <...> search starts here:\n"
                           " /opt/llvm/include/c++/v1\r\n /sdk/usr/include\n /sdk/System/Library/Frameworks (framework directory)\n"
                           "End of search list.\n");
                      Checks checks;
                      checks.expect(french && french->quote.empty() && french->angle == Paths{"/usr/include"}, "translated headings");
                      checks.expect(clang && clang->angle == Paths{"/opt/llvm/include/c++/v1", "/sdk/usr/include"},
                                    "framework directories and carriage returns left out");
                      checks.expect(!parseSearchPath("g++: fatal error: no input files\n"), "no list at all");
                      checks.expect(!parseSearchPath("#include \"...\" search starts here:\n /a\n"), "a list that stops before its end");
                      checks.raise();
                  })
            .Execute();
    }};

const speclab::Register msvcPath{
    "Shadowing: the search path of an MSVC command",
    "unit,shadow,msvc",
    [] {
        return speclab::Test("SHADOW-003")
            .Then("the /I directories come first, then those of INCLUDE",
                  [] {
                      const Invocation invocation = parseMsvc({"/c", "a.cpp", "/Iinclude", "-I", "gen", "/external:I", "third", "/external:Ivendor", "/DX=1"});
                      const SearchPath path       = msvcSearchPath(invocation.includeDirectories, "C:\\sdk\\include;;C:\\ucrt");
                      Checks           checks;
                      checks.expect(invocation.includeDirectories == Paths{"include", "gen", "third", "vendor"}, "directories named on the command line");
                      checks.expect(path.quote.empty() && path.angle == Paths{"include", "gen", "third", "vendor", "C:\\sdk\\include", "C:\\ucrt"},
                                    "search order");
                      checks.raise();
                  })
            .Execute();
    }};

const speclab::Register probeCommand{"Shadowing: the command that asks GCC or Clang for its search path", "unit,shadow", [] {
                                         return speclab::Test("SHADOW-004")
                                             .Then("the options are kept, the source, outputs and module options are not",
                                                   [] {
                                                       const Invocation invocation = parseCommand(CompilerKind::gcc,
                                                                                                  {"-Iinc",
                                                                                                   "-isystem",
                                                                                                   "sys",
                                                                                                   "-iquotequoted",
                                                                                                   "-idirafter",
                                                                                                   "after",
                                                                                                   "-DX=1",
                                                                                                   "-std=c++23",
                                                                                                   "-fmodules-ts",
                                                                                                   "-fmodule-mapper=a.modmap",
                                                                                                   "-fdeps-format=p1689r5",
                                                                                                   "-x",
                                                                                                   "c++",
                                                                                                   "-o",
                                                                                                   "a.o",
                                                                                                   "-c",
                                                                                                   "src/a.cppm"});
                                                       Checks           checks;
                                                       checks.expect(invocation.includeDirectories == Paths{"inc", "sys", "quoted", "after"},
                                                                     "directories named on the command line");
                                                       checks.expect(searchPathProbe(invocation, "empty.cpp")
                                                                         == Paths{"-Iinc",
                                                                                  "-isystem",
                                                                                  "sys",
                                                                                  "-iquotequoted",
                                                                                  "-idirafter",
                                                                                  "after",
                                                                                  "-DX=1",
                                                                                  "-std=c++23",
                                                                                  "-E",
                                                                                  "-v",
                                                                                  "-x",
                                                                                  "c++",
                                                                                  "empty.cpp"},
                                                                     "probe for a C++ unit");
                                                       const Invocation c = parseCommand(CompilerKind::gcc, {"-c", "a.c"});
                                                       checks.expect(searchPathProbe(c, "e.c") == Paths{"-E", "-v", "-x", "c", "e.c"},
                                                                     "a C source is probed as C");
                                                       checks.raise();
                                                   })
                                             .Execute();
                                     }};

const speclab::Register earlierDirectory{
    "Shadowing: a header found late in the search order",
    "unit,shadow",
    [] {
        return speclab::Test("SHADOW-005")
            .Then("the same name in every directory searched earlier is a candidate",
                  [] {
                      // The case that prompted this: the project's include directory precedes the SDK's.
                      const SearchPath path{
                          {},
                          {"../include", "../third", sdk}
                      };
                      const Paths candidates = shadowCandidates(path, {"../include", "../third"}, cwd, "../src/mdux.cpp", {sdk + "/vulkan/vulkan.h"});
                      Checks      checks;
                      checks.expect(contains(candidates, root + "/include/vulkan/vulkan.h"), "in the first directory");
                      checks.expect(contains(candidates, root + "/third/vulkan/vulkan.h"), "in the second directory");
                      checks.expect(contains(candidates, root + "/src/vulkan/vulkan.h"), "beside the source, for a quoted include");
                      checks.expect(!contains(candidates, sdk + "/vulkan/vulkan.h"), "the header itself is not its own shadow");
                      checks.expect(candidates.size() == 3, "and nowhere else");
                      checks.raise();
                  })
            .Execute();
    }};

const speclab::Register firstDirectory{
    "Shadowing: a header found first in the search order",
    "unit,shadow",
    [] {
        return speclab::Test("SHADOW-006")
            .Then("only a file beside an includer can shadow it",
                  [] {
                      const SearchPath path{
                          {},
                          {"../include", sdk}
                      };
                      const Paths candidates = shadowCandidates(path, {"../include"}, cwd, "../src/a.cpp", {"../include/mdux/config.h"});
                      Checks      checks;
                      checks.expect(contains(candidates, root + "/src/mdux/config.h"), "beside the source");
                      checks.expect(contains(candidates, root + "/include/mdux/mdux/config.h"), "beside the header's own directory, as an includer");
                      checks.expect(contains(candidates, root + "/include/config.h"), "a name relative to an includer's directory");
                      checks.raise();
                  })
            .Execute();
    }};

const speclab::Register nestedDirectories{
    "Shadowing: a header under two search directories",
    "unit,shadow",
    [] {
        return speclab::Test("SHADOW-007")
            .Then("each directory gives a hypothesis about the name used",
                  [] {
                      // -I a -I a/b: a/b/x.h may have been included as <b/x.h> or as <x.h>.
                      const SearchPath path{
                          {},
                          {"../a", "../a/b"}
                      };
                      const Paths candidates = shadowCandidates(path, {"../a", "../a/b"}, cwd, "../src/m.cpp", {"../a/b/x.h"});
                      Checks      checks;
                      checks.expect(contains(candidates, root + "/a/x.h"), "<x.h> found in the second directory would be shadowed in the first");
                      checks.expect(contains(candidates, root + "/src/b/x.h"), "\"b/x.h\" beside the source");
                      checks.expect(contains(candidates, root + "/src/x.h"), "\"x.h\" beside the source");
                      checks.raise();
                  })
            .Execute();
    }};

const speclab::Register toolchainHeaders{
    "Shadowing: headers of the toolchain are not includers of the project",
    "unit,shadow",
    [] {
        return speclab::Test("SHADOW-008")
            .Then("their directories are not searched for quoted includes, which keeps the candidates few",
                  [] {
                      const SearchPath path{
                          {},
                          {"../include", sdk}
                      };
                      const Paths candidates = shadowCandidates(path, {"../include"}, cwd, "../src/a.cpp", {sdk + "/stdio.h", sdk + "/bits/types.h"});
                      Checks      checks;
                      checks.expect(contains(candidates, root + "/include/stdio.h") && contains(candidates, root + "/include/bits/types.h"),
                                    "earlier directory");
                      checks.expect(contains(candidates, root + "/src/stdio.h") && contains(candidates, root + "/src/bits/types.h"), "beside the source");
                      checks.expect(candidates.size() == 4, "nothing beside the toolchain's own headers");
                      checks.expect(shadowCandidates(path, {"../include"}, cwd, "../src/a.cpp", {}).empty(), "no dependency, no candidate");
                      checks.raise();
                  })
            .Execute();
    }};

#ifdef _WIN32
const speclab::Register windowsSpelling{"Shadowing: MSVC spells the files it read differently from the command line", "unit,shadow,msvc", [] {
                                            return speclab::Test("SHADOW-009")
                                                .Then("case and separators do not hide a header from the search directory that contains it",
                                                      [] {
                                                          // /sourceDependencies reports lower-case paths with backslashes; the working directory
                                                          // and the /I directories keep the case they were written in.
                                                          const SearchPath path{
                                                              {},
                                                              {"first", "Second"}
                                                          };
                                                          const Paths candidates = shadowCandidates(path,
                                                                                                    {"first", "Second"},
                                                                                                    "D:/Work/Project",
                                                                                                    "src/main.cpp",
                                                                                                    {"d:\\work\\project\\second\\shadow\\config.h"});
                                                          Checks      checks;
                                                          checks.expect(contains(candidates, "d:/work/project/first/shadow/config.h"),
                                                                        "the earlier directory is a candidate");
                                                          checks.expect(contains(candidates, "d:/work/project/src/shadow/config.h"),
                                                                        "and so is the directory of the source");
                                                          checks.raise();
                                                      })
                                                .Execute();
                                        }};
#endif

const speclab::Register probedHeaders{
    "Shadowing: a header tested with __has_include and absent",
    "unit,shadow",
    [] {
        return speclab::Test("SHADOW-010")
            .Then("every place its name could resolve is a candidate, though no file was read for it",
                  [] {
                      const SearchPath path{
                          {"../quoted"},
                          {"../include", sdk}
                      };
                      const Paths candidates = shadowCandidates(path, {"../include"}, cwd, "../src/m.cpp", {}, {"opt/optional.h", root + "/abs/fixed.h"});
                      Checks      checks;
                      checks.expect(contains(candidates, root + "/quoted/opt/optional.h"), "in a quote directory");
                      checks.expect(contains(candidates, root + "/include/opt/optional.h"), "in a user directory");
                      checks.expect(contains(candidates, sdk + "/opt/optional.h"), "in a system directory");
                      checks.expect(contains(candidates, root + "/src/opt/optional.h"), "beside the source");
                      checks.expect(contains(candidates, root + "/abs/fixed.h"), "an absolute name is its own place");
                      checks.expect(candidates.size() == 5, "and nowhere else");
                      checks.raise();
                  })
            .Execute();
    }};

const speclab::Register probedBesideTester{
    "Shadowing: a header tested from inside a system directory",
    "unit,shadow",
    [] {
        return speclab::Test("SHADOW-011")
            .Then("a name tested in quotes is also a candidate beside every file read, where a macro could expand the test",
                  [] {
                      const SearchPath path{{}, {sdk}};
                      const Paths      candidates =
                          shadowCandidates(path, {}, cwd, "../src/m.cpp", {sdk + "/sub/a.h", sdk + "/other/b.h"}, {"flag.h", "angle.h"}, {"flag.h"});
                      Checks checks;
                      checks.expect(contains(candidates, sdk + "/sub/flag.h"), "beside the header that defines the test");
                      checks.expect(contains(candidates, sdk + "/other/flag.h"), "beside another header that could expand it");
                      checks.expect(contains(candidates, root + "/src/flag.h"), "beside the source");
                      checks.expect(contains(candidates, sdk + "/flag.h"), "in the search directory");
                      checks.expect(!contains(candidates, sdk + "/other/angle.h"), "a name tested in angle brackets does not look beside a file");
                      checks.raise();
                  })
            .Execute();
    }};

// What the function did before it told apart only the paths that differ: every pair of project directories.
Paths everyPair(const Paths& directories, const Paths& headers) {
    namespace fs = std::filesystem;
    std::set<std::string> places;
    for (const fs::path file : headers) {
        for (const fs::path origin : directories) {
            for (const fs::path directory : directories) {
                if (const auto place = (directory / file.lexically_relative(origin)).lexically_normal(); place != file) {
                    places.insert(place.generic_string());
                }
            }
        }
    }
    return {places.begin(), places.end()};
}

const speclab::Register everyRelativePath{
    "Shadowing: a header reached from any project directory by its path from another",
    "unit,shadow",
    [] {
        return speclab::Test("SHADOW-013")
            .Then("the places are those of every pair of directories, above the root included",
                  [] {
                      const std::string drive = root.substr(0, root.size() - 1);  // the root directory
                      const Paths       user{root + "/include", root, drive + "q/deep/er/include", drive.substr(0, drive.size())};
                      const Paths       headers{root + "/include/a.h",
                                          root + "/include/x/y/b.h",
                                          root + "/include/x/y/z/c.h",
                                          root + "/src/d.h",
                                          drive + "q/deep/er/include/e/f.h",
                                          drive + "q/g.h",
                                          drive + "top.h",
                                          root + "/src/.hidden/h.h"};
                      Paths             directories = user;
                      directories.push_back(root + "/src");
                      for (const std::filesystem::path header : headers) {
                          directories.push_back(header.parent_path().generic_string());
                      }
                      Checks checks;
                      checks.expect(shadowCandidates({}, user, cwd, "../src/m.cpp", headers) == everyPair(directories, headers), "the same places");
                      checks.raise();
                  })
            .Then("a path is compared in one form, whatever it was written as",
                  [] {
                      Checks     checks;
                      const auto form = [](const std::string& path) {
                          return comparablePath(path).generic_string();
                      };
                      checks.expect(form(root + "/a/b.h") == root + "/a/b.h", "already so");
                      checks.expect(form(root + "/a/../b.h") == root + "/b.h", "a climb");
                      checks.expect(form(root + "/./a//b.h") == root + "/a/b.h", "what says nothing");
                      checks.expect(form(root + "/.a/..b/c.h") == root + "/.a/..b/c.h", "names that start with a dot");
                      checks.expect(form("../a.h") == "../a.h" && form("./a.h") == "a.h" && form("..") == "..", "relative");
                      checks.expect(form(root + "/a/") == root + "/a/", "a separator at the end");
                      checks.raise();
                  })
            .Execute();
    }};

#ifndef _WIN32
// Creating a symbolic link needs a privilege on Windows: the scenario runs elsewhere.
const speclab::Register probedThroughLink{"Shadowing: a tested name that climbs out of a symbolic link", "unit,shadow", [] {
                                              return speclab::Test("SHADOW-012")
                                                  .Then("`..` after a link is also watched where the system resolves it, beside the target",
                                                        [] {
                                                            namespace fs       = std::filesystem;
                                                            const fs::path top = fs::temp_directory_path() / "cppmcache-shadow-012";
                                                            fs::remove_all(top);
                                                            fs::create_directories(top / "real" / "sub");
                                                            fs::create_directory_symlink(top / "real" / "sub", top / "link");
                                                            const SearchPath path{{}, {top.generic_string()}};
                                                            const Paths candidates = shadowCandidates(path, {}, cwd, "../src/m.cpp", {}, {"link/../flag.h"});
                                                            const bool  lexical    = contains(candidates, top.generic_string() + "/flag.h");
                                                            const bool  resolved   = contains(candidates,
                                                                                           fs::weakly_canonical(top / "real" / "flag.h").generic_string());
                                                            fs::remove_all(top);
                                                            Checks checks;
                                                            checks.expect(lexical, "where the name reads");
                                                            checks.expect(resolved, "where the link takes it");
                                                            checks.raise();
                                                        })
                                                  .Execute();
                                          }};
#endif

}  // namespace
