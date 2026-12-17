// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ambroise Leclerc
/**
 * @file RelocationSpec.cpp
 * @brief Scenarios for relocation: which paths are rewritten, in which options, and when the
 *        working directory has to stay in the key.
 */
import std;
import speclab;
import cppmcache.args;
import cppmcache.driver;

namespace {

using namespace cppmcache;
using speclab::core::Assertions;
using speclab::core::Checks;
using Arguments = std::vector<std::string>;

// Absolute paths have a different shape on each platform; the scenarios are written once with these.
#ifdef _WIN32
const std::string root    = "C:/work/project";
const std::string outside = "C:/sdk/include";
#else
const std::string root    = "/work/project";
const std::string outside = "/usr/include";
#endif
const std::filesystem::path base{root};
const std::filesystem::path cwd{root + "/build"};

const speclab::Register relocatablePaths{
    "Relocation: which paths are relocatable",
    "unit,relocation",
    [] {
        return speclab::Test("RELOC-001")
            .Then("an absolute path under the base becomes relative to the working directory",
                  [] {
                      Checks checks;
                      checks.expect(relocatablePath(root + "/src/a.cpp", cwd, base) == "../src/a.cpp", "source beside the build directory");
                      checks.expect(relocatablePath(root + "/build/gen/x.h", cwd, base) == "gen/x.h", "file inside the build directory");
                      checks.expect(relocatablePath(root + "/build", cwd, base) == ".", "the working directory itself");
                      checks.expect(relocatablePath(root + "/src/../include/a.h", cwd, base) == "../include/a.h", "the path is normalised first");
                      checks.expect(!relocatablePath(outside + "/stdio.h", cwd, base), "a path outside the base is left alone");
                      checks.expect(!relocatablePath(root + "-other/a.cpp", cwd, base), "a sibling whose name starts like the base is outside it");
                      checks.expect(!relocatablePath("src/a.cpp", cwd, base), "a relative path is already relocatable");
                      checks.expect(!relocatablePath(root + "/src/a.cpp", cwd, {}), "no base directory: relocation is off");
                      checks.expect(relocatablePath(root + "/Src/CamelCase.cpp", cwd, base) == "../Src/CamelCase.cpp", "the spelling is kept");
#ifdef _WIN32
                      std::string shouting = root;
                      std::ranges::transform(shouting, shouting.begin(), [](char c) {
                          return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
                      });
                      checks.expect(relocatablePath(shouting + "/Src/CamelCase.cpp", cwd, base) == "../Src/CamelCase.cpp",
                                    "a base written in another case still holds the path, whose spelling is kept");
                      checks.expect(relocatablePath(root + "/BUILD/Gen/X.h", cwd, base) == "Gen/X.h", "so does a working directory written in another case");
#endif
                      checks.raise();
                  })
            .Execute();
    }};

const speclab::Register gnuArguments{"Relocation: rewriting a GCC or Clang command", "unit,relocation", [] {
                                         return speclab::Test("RELOC-002")
                                             .Then("input paths are rewritten; outputs, definitions and outside paths are not",
                                                   [] {
                                                       bool            changed = false;
                                                       const Arguments result  = relocateArguments(CompilerKind::gcc,
                                                                                                   {"-I" + root + "/include",
                                                                                                    "-isystem",
                                                                                                    root + "/third_party",
                                                                                                    "-I",
                                                                                                    outside,
                                                                                                    "-DROOT=\"" + root + "\"",
                                                                                                    "-include",
                                                                                                    root + "/src/pch.h",
                                                                                                    "-o",
                                                                                                    root + "/build/a.o",
                                                                                                    "-MF",
                                                                                                    root + "/build/a.o.d",
                                                                                                    "-std=c++23",
                                                                                                    "-c",
                                                                                                    root + "/src/a.cpp"},
                                                                                                  cwd,
                                                                                                  base,
                                                                                                  changed);
                                                       Checks          checks;
                                                       checks.expect(changed, "something was rewritten");
                                                       checks.expect(result
                                                                         == Arguments{"-I../include",
                                                                                      "-isystem",
                                                                                      "../third_party",
                                                                                      "-I",
                                                                                      outside,
                                                                                      "-DROOT=\"" + root + "\"",
                                                                                      "-include",
                                                                                      "../src/pch.h",
                                                                                      "-o",
                                                                                      "a.o",
                                                                                      "-MF",
                                                                                      "a.o.d",
                                                                                      "-std=c++23",
                                                                                      "-c",
                                                                                      "../src/a.cpp"},
                                                                     "rewritten command");
                                                       checks.raise();
                                                   })
                                             .Execute();
                                     }};

const speclab::Register untouchedCommand{"Relocation: a command with nothing to rewrite", "unit,relocation", [] {
                                             return speclab::Test("RELOC-003")
                                                 .Then("it is returned unchanged and reported as such",
                                                       [] {
                                                           bool            changed = true;
                                                           const Arguments input{"-I", outside, "-Iinclude", "-c", "../src/a.cpp", "-o", "a.o"};
                                                           const Arguments result = relocateArguments(CompilerKind::clang, input, cwd, base, changed);
                                                           Assertions::assertTrue(result == input && !changed,
                                                                                  "relative and outside paths are left as they are");
                                                       })
                                                 .Execute();
                                         }};

#ifdef _WIN32
const speclab::Register msvcArguments{"Relocation: rewriting an MSVC command", "unit,relocation,msvc", [] {
                                          return speclab::Test("RELOC-004")
                                              .Then("both option spellings are understood and case does not matter",
                                                    [] {
                                                        bool            changed = false;
                                                        const Arguments result  = relocateArguments(CompilerKind::msvc,
                                                                                                    {"/IC:/work/project/include",
                                                                                                     "-I",
                                                                                                     "c:\\WORK\\Project\\gen",
                                                                                                     "/external:I",
                                                                                                     "C:/sdk/include",
                                                                                                     "/FIC:/work/project/src/pch.h",
                                                                                                     "/DX=C:/work/project",
                                                                                                     "/c",
                                                                                                     "C:\\work\\project\\src\\a.cpp"},
                                                                                                   cwd,
                                                                                                   base,
                                                                                                   changed);
                                                        Checks          checks;
                                                        checks.expect(changed, "something was rewritten");
                                                        checks.expect(result
                                                                          == Arguments{"/I../include",
                                                                                       "-I",
                                                                                       "../gen",
                                                                                       "/external:I",
                                                                                       "C:/sdk/include",
                                                                                       "/FI../src/pch.h",
                                                                                       "/DX=C:/work/project",
                                                                                       "/c",
                                                                                       "../src/a.cpp"},
                                                                      "rewritten command");
                                                        checks.raise();
                                                    })
                                              .Execute();
                                      }};
#endif

const speclab::Register workingDirectory{
    "Relocation: when the working directory stays in the key",
    "unit,relocation",
    [] {
        return speclab::Test("RELOC-005")
            .Then("only debug information that records it keeps it there",
                  [] {
                      Checks checks;
                      checks.expect(!embedsWorkingDirectory(CompilerKind::gcc, {"-O2", "-c", "a.cpp"}), "no debug information");
                      checks.expect(embedsWorkingDirectory(CompilerKind::gcc, {"-g", "-c", "a.cpp"}), "-g");
                      checks.expect(embedsWorkingDirectory(CompilerKind::clang, {"-ggdb3", "-c", "a.cpp"}), "-ggdb3");
                      checks.expect(!embedsWorkingDirectory(CompilerKind::gcc, {"-g0", "-c", "a.cpp"}), "-g0 disables it");
                      checks.expect(!embedsWorkingDirectory(CompilerKind::gcc, {"-g", "-fdebug-prefix-map=" + root + "=.", "-c", "a.cpp"}, cwd),
                                    "a prefix map of a directory that contains it removes it");
                      checks.expect(!embedsWorkingDirectory(CompilerKind::gcc, {"-g", "-ffile-prefix-map=" + root + "/build=.", "-c", "a.cpp"}, cwd),
                                    "a prefix map of the working directory itself removes it");
                      checks.expect(embedsWorkingDirectory(CompilerKind::gcc, {"-g", "-fdebug-prefix-map=" + root + "/src=src", "-c", "a.cpp"}, cwd),
                                    "a prefix map of the sources alone leaves it");
                      checks.expect(embedsWorkingDirectory(CompilerKind::gcc, {"-g", "-fmacro-prefix-map=" + root + "=.", "-c", "a.cpp"}, cwd),
                                    "a map of __FILE__ alone leaves it");
                      checks.expect(!embedsWorkingDirectory(CompilerKind::clang, {"-g", "-fdebug-compilation-dir=.", "-c", "a.cpp"}, cwd),
                                    "a relative compilation directory removes it");
                      checks.expect(embedsWorkingDirectory(CompilerKind::clang, {"-g", "-fcoverage-prefix-map=" + root + "=.", "-c", "a.cpp"}, cwd),
                                    "a coverage map does not rewrite the debug information");
                      const Arguments mapping{"-fprofile-instr-generate", "-fcoverage-mapping", "-c", "a.cpp"};
                      const auto      with = [&](std::initializer_list<std::string> more) {
                          Arguments all = mapping;
                          all.insert(all.end(), more);
                          return embedsWorkingDirectory(CompilerKind::clang, all, cwd);
                      };
                      checks.expect(with({}), "a coverage mapping records the working directory");
                      checks.expect(!with({"-fcoverage-compilation-dir=."}), "unless it is given another one");
                      checks.expect(!with({"-ffile-compilation-dir=."}), "by either option");
                      checks.expect(with({"-fcoverage-compilation-dir="}), "which is not empty");
                      checks.expect(with({"-fcoverage-compilation-dir=.", "-fcoverage-compilation-dir=" + root}), "the last one counts");
                      checks.expect(with({"-fcoverage-prefix-map=" + root + "=."}), "a map is not relied on");
                      checks.expect(!with({"-fno-coverage-mapping"}), "a mapping turned off again");
                      checks.expect(!embedsWorkingDirectory(CompilerKind::clang, {"-fprofile-instr-generate", "-c", "a.cpp"}, cwd),
                                    "instrumentation alone records no directory");
                      checks.expect(embedsWorkingDirectory(CompilerKind::gcc, {"-g", "-ffile-prefix-map=" + root + "/bui=.", "-c", "a.cpp"}, cwd),
                                    "a map that ends inside a component of the working directory leaves it");
                      checks.expect(embedsWorkingDirectory(CompilerKind::gcc, {"-g", "-fdebug-prefix-map=" + root + "=foo=bar", "-c", "a.cpp"}, cwd),
                                    "a map with two '=', which GCC and Clang split differently, leaves it");
                      checks.expect(embedsWorkingDirectory(CompilerKind::gcc,
                                                           {"-g", "-fdebug-prefix-map=" + root + "=.", "-fdebug-prefix-map=" + outside + "=x", "-c", "a.cpp"},
                                                           cwd),
                                    "several maps, of which another may apply, leave it");
                      checks.expect(!embedsWorkingDirectory(CompilerKind::clang, {"-gcc-toolchain", "/usr", "-c", "a.cpp"}),
                                    "-gcc-toolchain is not a debug option");
                      checks.expect(embedsWorkingDirectory(CompilerKind::msvc, {"/Z7", "/c", "a.cpp"}), "/Z7");
                      checks.expect(!embedsWorkingDirectory(CompilerKind::msvc, {"/O2", "/c", "a.cpp"}), "MSVC without debug information");
                      checks.raise();
                  })
            .Execute();
    }};

const speclab::Register prefixMaps{"Relocation: prefix maps in the key", "unit,relocation", [] {
                                       return speclab::Test("RELOC-007")
                                           .Then("a directory under the base that a map replaces is written relative to the working directory",
                                                 [] {
                                                     const Arguments relocated = relocatePrefixMaps({"-g",
                                                                                                     "-fdebug-prefix-map=" + root + "=.",
                                                                                                     "-ffile-prefix-map=" + root + "/src=src",
                                                                                                     "-fmacro-prefix-map=" + outside + "=sdk",
                                                                                                     "-fprofile-prefix-map=" + root + "=a=b",
                                                                                                     "-ffile-prefix-map=" + root + "/=.",
                                                                                                     "-ffile-prefix-map=" + root + "/build/../src=src",
                                                                                                     "-ffile-prefix-map=noequals",
                                                                                                     "-ffile-prefix-map=..=.",
                                                                                                     "-I" + root + "/include"},
                                                                                                    cwd,
                                                                                                    base);
                                                     const Arguments expected{"-g",
                                                                              "-fdebug-prefix-map=<cwd>/..=.",
                                                                              "-ffile-prefix-map=<cwd>/../src=src",
                                                                              "-fmacro-prefix-map=" + outside + "=sdk",
                                                                              "-fprofile-prefix-map=" + root + "=a=b",
                                                                              "-ffile-prefix-map=<cwd>/../=.",
                                                                              "-ffile-prefix-map=" + root + "/build/../src=src",
                                                                              "-ffile-prefix-map=noequals",
                                                                              "-ffile-prefix-map=..=.",
                                                                              "-I" + root + "/include"};
                                                     Assertions::assertTrue(relocated == expected,
                                                                            "prefix maps relocated, other options and outside directories unchanged");
                                                 })
                                           .Execute();
                                   }};

const speclab::Register mapsBeyond{
    "Relocation: a prefix map rewrites the paths its text begins",
    "unit,relocation",
    [] {
        return speclab::Test("RELOC-008")
            .Then("a path outside the directory whose text begins with it is told apart",
                  [] {
                      std::vector<std::string> relocated;
                      static_cast<void>(
                          relocatePrefixMaps({"-ffile-prefix-map=" + root + "=.", "-ffile-prefix-map=" + outside + "=sdk"}, cwd, base, &relocated));
                      Checks checks;
                      checks.expect(relocated == std::vector<std::string>{root}, "only the map under the base is listed");
                      checks.expect(mapsOutside(root, root + "-other/x.h"), "a sibling whose name extends the directory");
                      checks.expect(!mapsOutside(root, root + "/src/x.h"), "a path under the directory");
                      checks.expect(!mapsOutside(root, root), "the directory itself");
                      checks.expect(!mapsOutside(root + "/", root + "-other/x.h"), "a map with a trailing separator");
                      checks.expect(!mapsOutside(root, outside + "/x.h"), "an unrelated path");
                      checks.raise();
                  })
            .Execute();
    }};

const speclab::Register responseQuoting{"Arguments: writing an MSVC response file", "unit,args,msvc", [] {
                                            return speclab::Test("ARGS-004")
                                                .Then("every argument is read back unchanged",
                                                      [] {
                                                          const Arguments arguments{"/c",
                                                                                    "plain",
                                                                                    "with space",
                                                                                    "",
                                                                                    "quote\"inside",
                                                                                    "C:\\dir\\",
                                                                                    "C:\\Program Files\\x\\",
                                                                                    "back\\\\\"both",
                                                                                    "tab\there",
                                                                                    "/DNAME=\"a b\""};
                                                          std::string     content;
                                                          for (const auto& argument : arguments) {
                                                              content += quoteResponseWindows(argument) + "\n";
                                                          }
                                                          Checks checks;
                                                          checks.expect(splitResponseWindows(content) == arguments, "round trip through a response file");
                                                          checks.expect(quoteResponseWindows("plain") == "plain",
                                                                        "an argument without special characters is not quoted");
                                                          checks.raise();
                                                      })
                                                .Execute();
                                        }};

}  // namespace
