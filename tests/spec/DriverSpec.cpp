// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ambroise Leclerc
/**
 * @file DriverSpec.cpp
 * @brief Scenarios for the parsing of GCC and Clang commands and of dependency files.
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

const speclab::Register responseFiles{"Arguments: splitting a response file", "unit,args", [] {
                                          return speclab::Test("ARGS-001")
                                              .Then("quotes and backslashes follow the GCC rules",
                                                    [] {
                                                        Checks checks;
                                                        checks.expect(splitResponse("-DA=1  -I 'a b'\n\"c d\"e -DX=\\\"q\\\" f\\ g")
                                                                          == Arguments{"-DA=1", "-I", "a b", "c de", "-DX=\"q\"", "f g"},
                                                                      "splitting");
                                                        checks.expect(splitResponse("''") == Arguments{""}, "empty quoted argument");
                                                        checks.raise();
                                                    })
                                              .Execute();
                                      }};

const speclab::Register cacheSettings{"Arguments: ccache-style key=value settings", "unit,args", [] {
                                          return speclab::Test("ARGS-002")
                                              .Then("only genuine cache settings are recognised",
                                                    [] {
                                                        const auto setting = parseSetting("extra_files_to_hash=a:b");
                                                        Checks     checks;
                                                        checks.expect(setting && setting->first == "extra_files_to_hash" && setting->second == "a:b",
                                                                      "setting recognised");
                                                        checks.expect(!parseSetting("/usr/bin/g++"), "a compiler is not a setting");
                                                        checks.expect(!parseSetting("-DX=1"), "a compiler option is not a cache setting");
                                                        checks.expect(!parseSetting("./tools=1/g++"), "a path is not a setting");
                                                        checks.expect(parseSetting("BASEDIR=/src") && parseSetting("ignore-macros=A"),
                                                                      "a misspelt key is a setting, which is then unknown");
                                                        checks.raise();
                                                    })
                                              .Execute();
                                      }};

const speclab::Register compilerFamilies{
    "Driver: compiler recognition",
    "unit,driver",
    [] {
        return speclab::Test("DRIVER-001")
            .Then("the family is deduced from the executable name",
                  [] {
                      Checks checks;
                      checks.expect(detectCompiler("/usr/bin/g++") == CompilerKind::gcc, "g++");
                      checks.expect(detectCompiler("/opt/gcc-16.1.0/bin/g++-16.1") == CompilerKind::gcc, "g++-16.1");
                      checks.expect(detectCompiler("x86_64-linux-gnu-gcc-15") == CompilerKind::gcc, "prefixed gcc");
                      checks.expect(detectCompiler("/usr/lib/llvm-21/bin/clang++") == CompilerKind::clang, "clang++");
                      checks.expect(detectCompiler("/usr/bin/clang++-22") == CompilerKind::clang, "clang++-22");
                      checks.expect(detectCompiler("clang-cl") == CompilerKind::clangCl && detectCompiler("clang-cl-21") == CompilerKind::clangCl, "clang-cl");
                      checks.expect(detectCompiler("clang-scan-deps-21") == CompilerKind::unknown, "clang-scan-deps is not a compiler");
                      checks.raise();
                  })
            .Execute();
    }};

const speclab::Register gccModuleCommand{"GCC driver: module command written by CMake", "unit,driver,gcc", [] {
                                             return speclab::Test("DRIVER-002")
                                                 .Then("the output paths are extracted and removed from the key",
                                                       [] {
                                                           const Invocation invocation = parseCommand(CompilerKind::gcc,
                                                                                                      {"-DX=1",
                                                                                                       "-I",
                                                                                                       "inc",
                                                                                                       "-std=c++23",
                                                                                                       "-MD",
                                                                                                       "-MT",
                                                                                                       "o/a.o",
                                                                                                       "-MF",
                                                                                                       "o/a.o.d",
                                                                                                       "-fmodules-ts",
                                                                                                       "-fmodule-mapper=o/a.modmap",
                                                                                                       "-MD",
                                                                                                       "-fdeps-format=p1689r5",
                                                                                                       "-x",
                                                                                                       "c++",
                                                                                                       "-o",
                                                                                                       "o/a.o",
                                                                                                       "-c",
                                                                                                       "/src/a.cppm"});
                                                           Checks           checks;
                                                           checks.expect(!invocation.passthrough, "cacheable command");
                                                           checks.expect(invocation.source == "/src/a.cppm", "source");
                                                           checks.expect(invocation.object == "o/a.o", "object");
                                                           checks.expect(invocation.depfile == "o/a.o.d", "dependency file");
                                                           checks.expect(invocation.depTarget == "o/a.o", "dependency target");
                                                           checks.expect(invocation.moduleMap == "o/a.modmap", "module map");
                                                           checks.expect(!invocation.makeModuleRules, "-fdeps-format suppresses the make-format module rules");
                                                           checks.expect(invocation.keyArguments
                                                                             == Arguments{"-DX=1",
                                                                                          "-I",
                                                                                          "inc",
                                                                                          "-std=c++23",
                                                                                          "-fmodules-ts",
                                                                                          "-fmodule-mapper=<modmap>",
                                                                                          "-fdeps-format=p1689r5",
                                                                                          "-x",
                                                                                          "c++",
                                                                                          "-c",
                                                                                          "/src/a.cppm"},
                                                                         "key arguments");
                                                           checks.raise();
                                                       })
                                                 .Execute();
                                         }};

// CMake compiles the modules of an imported target, `std` with GCC among them, into a BMI alone.
const speclab::Register gccModuleOnly{"GCC driver: a BMI-only compilation", "unit,driver,gcc", [] {
                                          return speclab::Test("DRIVER-007")
                                              .Then("-fmodule-only is cacheable, kept in the key, and asks for no object",
                                                    [] {
                                                        const Invocation invocation = parseCommand(CompilerKind::gcc,
                                                                                                   {"-std=gnu++23",
                                                                                                    "-fmodule-only",
                                                                                                    "-MD",
                                                                                                    "-MT",
                                                                                                    "s/std.bmi",
                                                                                                    "-MF",
                                                                                                    "s/std.bmi.d",
                                                                                                    "-fmodules-ts",
                                                                                                    "-fmodule-mapper=s/std.bmi.modmap",
                                                                                                    "-fdeps-format=p1689r5",
                                                                                                    "-x",
                                                                                                    "c++",
                                                                                                    "-o",
                                                                                                    "s/std.bmi",
                                                                                                    "-c",
                                                                                                    "/gcc/include/bits/std.cc"});
                                                        Checks           checks;
                                                        checks.expect(!invocation.passthrough, "cacheable command");
                                                        checks.expect(invocation.moduleOnly, "BMI only");
                                                        checks.expect(std::ranges::contains(invocation.keyArguments, std::string{"-fmodule-only"}),
                                                                      "-fmodule-only is in the key");
                                                        checks.expect(!parseCommand(CompilerKind::clang, {"-fmodule-only", "-c", "a.cppm"}).moduleOnly,
                                                                      "a GCC option only");
                                                        checks.raise();
                                                    })
                                              .Execute();
                                      }};

const speclab::Register defaultOutputs{"Driver: default output names", "unit,driver", [] {
                                           return speclab::Test("DRIVER-003")
                                               .Then("the object and the dependency file take the name of the source",
                                                     [] {
                                                         const Invocation invocation = parseCommand(CompilerKind::gcc, {"-c", "dir/x.cpp", "-MD"});
                                                         Checks           checks;
                                                         checks.expect(invocation.object == "x.o", "object");
                                                         checks.expect(invocation.depfile == "x.d", "dependency file");
                                                         checks.expect(invocation.makeModuleRules, "module rules by default");
                                                         checks.raise();
                                                     })
                                               .Execute();
                                       }};

const speclab::Register uncacheableCommands{
    "Driver: commands passed through unchanged",
    "unit,driver",
    [] {
        return speclab::Test("DRIVER-004")
            .Then("anything that is not a plain compilation is not cached",
                  [] {
                      const auto bypassed = [](CompilerKind kind, Arguments arguments) {
                          return parseCommand(kind, arguments).passthrough.has_value();
                      };
                      Checks checks;
                      checks.expect(bypassed(CompilerKind::gcc, {"a.cpp", "-o", "a"}), "linking");
                      checks.expect(bypassed(CompilerKind::gcc, {"-c", "a.cpp", "b.cpp"}), "several sources");
                      checks.expect(bypassed(CompilerKind::gcc, {"-E", "a.cpp"}), "preprocessing only");
                      checks.expect(bypassed(CompilerKind::gcc, {"-c", "a.cpp", "@absent.rsp"}), "unreadable response file");
                      checks.expect(bypassed(CompilerKind::gcc, {"-c", "a.cpp", "-fmodule-mapper=|server"}), "mapper that is not a file");
                      for (const char* mapper : {"-fmodule-mapper=<>",
                                                 "-fmodule-mapper=<>3",
                                                 "-fmodule-mapper==/run/mapper.sock",
                                                 "-fmodule-mapper=localhost:4000",
                                                 "-fmodule-mapper=:4000",
                                                 "-fmodule-mapper=map.txt?build"}) {
                          checks.expect(parseCommand(CompilerKind::gcc, {"-c", "a.cpp", mapper}).passthrough->category == "-fmodule-mapper is not a file",
                                        mapper);
                      }
                      checks.expect(!parseCommand(CompilerKind::gcc, {"-c", "a.cpp", "-fmodule-mapper=out/a.o.modmap"}).passthrough, "a file mapper is cached");
                      checks.expect(!parseCommand(CompilerKind::gcc, {"-c", "a.cpp", "-fmodule-mapper=map:0"}).passthrough, "port 0 is a file name to GCC");
                      checks.expect(bypassed(CompilerKind::gcc, {"a.cppm", "--precompile", "-o", "a.pcm"}), "--precompile is Clang's");
                      checks.expect(bypassed(CompilerKind::clang, {"-c", "a.cpp", "-fmodules"}), "Clang implicit modules");
                      checks.expect(bypassed(CompilerKind::clang, {"-c", "a.cpp", "-fmodule-file=a="}), "-fmodule-file with a name and no file");
                      checks.expect(bypassed(CompilerKind::clang, {"-c", "a.cpp", "-fprebuilt-module-path=."}), "implicit BMI lookup");
                      checks.expect(bypassed(CompilerKind::clang, {"-c", "a.cpp", "-Xclang", "-emit-module-interface"}), "-Xclang");
                      checks.expect(parseCommand(CompilerKind::gcc, {"-c", "a.cpp", "-trigraphs"}).trigraphs, "trigraphs requested");
                      checks.expect(parseCommand(CompilerKind::gcc, {"-c", "a.cpp", "-std=c++14"}).trigraphs, "trigraphs of a standard mode before C++17");
                      checks.expect(parseCommand(CompilerKind::gcc, {"-c", "a.cpp", "-ansi"}).trigraphs, "trigraphs of -ansi");
                      checks.expect(parseCommand(CompilerKind::clang, {"-c", "a.c", "-std=c11"}).trigraphs, "trigraphs of a standard C mode");
                      checks.expect(parseCommand(CompilerKind::clang, {"-c", "a.cpp", "-ftrigraphs"}).trigraphs, "trigraphs requested from Clang");
                      checks.expect(parseCommand(CompilerKind::gcc, {"-c", "a.cpp", "--trigraphs"}).trigraphs, "trigraphs requested with the long option");
                      checks.expect(bypassed(CompilerKind::gcc, {"-c", "a.cpp", "-Xpreprocessor", "-DHAS=x"}), "an option forwarded to the preprocessor");
                      checks.expect(bypassed(CompilerKind::clang, {"-c", "a.cpp", "-Wp,-DHAS=x"}), "an option forwarded with -Wp");
                      checks.expect(
                          parseCommand(CompilerKind::gcc, {"-c", "a.cpp", "--define-macro", "A=1", "--define-macro=B", "-DC", "-D", "D=2"}).macroDefinitions
                              == std::vector<std::string>{"A=1", "B", "C", "D=2"},
                          "every spelling of a macro definition is read");
                      checks.expect(!bypassed(CompilerKind::gcc, {"-c", "a.cpp", "--embed-dir", "data"}), "the value of --embed-dir is not a source");
                      checks.expect(!parseCommand(CompilerKind::gcc, {"-c", "a.cpp", "-std=gnu++14"}).trigraphs, "no trigraphs in a GNU mode");
                      checks.expect(!parseCommand(CompilerKind::gcc, {"-c", "a.cpp", "-std=c++17"}).trigraphs, "no trigraphs from C++17");
                      checks.raise();
                  })
            .Execute();
    }};

const speclab::Register clangModuleCommand{"Clang driver: module command written by CMake", "unit,driver,clang", [] {
                                               return speclab::Test("DRIVER-005")
                                                   .Then("the BMIs are designated by name and their paths removed from the key",
                                                         [] {
                                                             const Invocation invocation = parseCommand(CompilerKind::clang,
                                                                                                        {"-stdlib=libc++",
                                                                                                         "-std=c++23",
                                                                                                         "-MD",
                                                                                                         "-MT",
                                                                                                         "o/c.o",
                                                                                                         "-MF",
                                                                                                         "o/c.o.d",
                                                                                                         "-x",
                                                                                                         "c++-module",
                                                                                                         "-fmodule-output=o/c.pcm",
                                                                                                         "-fmodule-file=a=o/a.pcm",
                                                                                                         "-fmodule-file=std=o/std.pcm",
                                                                                                         "-o",
                                                                                                         "o/c.o",
                                                                                                         "-c",
                                                                                                         "/src/c.cppm"});
                                                             Checks           checks;
                                                             checks.expect(!invocation.passthrough, "cacheable command");
                                                             checks.expect(invocation.moduleOutput == "o/c.pcm", "produced BMI");
                                                             checks.expect(invocation.moduleFiles == std::map<std::string, std::string>{{"a", "o/a.pcm"}, {"std", "o/std.pcm"}},
                          "imported BMIs");
                                                             checks.expect(invocation.moduleMap.empty(), "no GCC-format module map");
                                                             checks.expect(invocation.keyArguments
                                                                               == Arguments{"-stdlib=libc++",
                                                                                            "-std=c++23",
                                                                                            "-x",
                                                                                            "c++-module",
                                                                                            "-fmodule-output=<bmi>",
                                                                                            "-fmodule-file=a=<bmi>",
                                                                                            "-fmodule-file=std=<bmi>",
                                                                                            "-c",
                                                                                            "/src/c.cppm"},
                                                                           "key arguments");
                                                             checks.raise();
                                                         })
                                                   .Execute();
                                           }};

const speclab::Register gccModuleMap{"GCC driver: module map", "unit,driver,gcc", [] {
                                         return speclab::Test("DRIVER-006")
                                             .Then("the names lead to the BMI paths",
                                                   [] {
                                                       const ModuleMap map = parseGccModuleMap(
                                                           "$root .\nstd CMakeFiles/std.bmi\nmdux.core.units CMakeFiles/core.dir/units.gcm\n");
                                                       Assertions::require(map.files.contains("mdux.core.units"), "module missing from the map");
                                                       Checks checks;
                                                       checks.expect(map.files.size() == 2, "two modules");
                                                       checks.expect(map.files.at("mdux.core.units") == "CMakeFiles/core.dir/units.gcm", "BMI path");
                                                       checks.expect(!map.headerUnits, "no header unit");
                                                       checks.expect(parseGccModuleMap("$root /b\nm x.gcm\n").files.at("m") == "/b/x.gcm", "root applied");
                                                       checks.expect(parseGccModuleMap("./a.h a.gcm\n").headerUnits, "header unit detected");
                                                       checks.raise();
                                                   })
                                             .Execute();
                                     }};

const std::string providerDepfile = "out/a.o out/a.gcm: a.cppm /usr/include/stdc-predef.h a.modmap \\\n"
                                    " /usr/include/with\\ space.h out/std.bmi\n"
                                    "a.c++-module: out/a.gcm\n"
                                    ".PHONY: a.c++-module\n"
                                    "out/a.gcm:| out/a.o\n"
                                    "out/a.o: std.c++-module\n"
                                    "CXX_IMPORTS += std.c++-module\n";

const speclab::Register depfileParsing{
    "Dependencies: reading a file written by GCC",
    "unit,driver,gcc",
    [] {
        return speclab::Test("DEPFILE-001")
            .Then("prerequisites, provided module and imported modules are separated",
                  [] {
                      const DepInfo info = parseDepfile(providerDepfile);
                      Checks        checks;
                      checks.expect(info.prerequisites
                                        == Arguments{"a.cppm", "/usr/include/stdc-predef.h", "a.modmap", "/usr/include/with space.h", "out/std.bmi"},
                                    "prerequisites");
                      checks.expect(info.provides == Arguments{"a"}, "provided module");
                      checks.expect(info.imports == Arguments{"std"}, "imported module");
                      checks.raise();
                  })
            .Execute();
    }};

const speclab::Register depfileRoundTrip{"Dependencies: rewriting for the current command", "unit,driver", [] {
                                             return speclab::Test("DEPFILE-002")
                                                 .Then("the rewritten file reads back identically",
                                                       [] {
                                                           const DepInfo     info     = parseDepfile(providerDepfile);
                                                           const std::string rendered = renderDepfile("out/a.o",
                                                                                                      info.prerequisites,
                                                                                                      {
                                                                                                          {"a", "out/a.gcm"}
                                                           },
                                                                                                      {"std"});
                                                           const DepInfo     again    = parseDepfile(rendered);
                                                           Checks            checks;
                                                           checks.expect(again.prerequisites == info.prerequisites, "prerequisites");
                                                           checks.expect(again.provides == info.provides, "provided module");
                                                           checks.expect(again.imports == info.imports, "imported module");
                                                           checks.expect(rendered.starts_with("out/a.o out/a.gcm:"),
                                                                         "the provided BMI is a target, as with GCC");
                                                           checks.raise();
                                                       })
                                                 .Execute();
                                         }};

const speclab::Register depfileDriveLetters{"Dependencies: Windows drive letters", "unit,driver", [] {
                                                return speclab::Test("DEPFILE-003")
                                                    .Then("the colon of a drive is not a rule separator",
                                                          [] {
                                                              const DepInfo info = parseDepfile("o\\a.obj: C:\\src\\a.cpp C:/inc/b.h\n");
                                                              Assertions::assertTrue(info.prerequisites == Arguments{"C:\\src\\a.cpp", "C:/inc/b.h"},
                                                                                     "prerequisites");
                                                          })
                                                    .Execute();
                                            }};

// Coverage and split debug information write a file beside the object, which is cached with it.
// -MP only changes the dependency file, which cppmcache writes on a hit.
const speclab::Register besideObject{
    "Driver: coverage, split debug information and -MP are cached",
    "unit,driver",
    [] {
        return speclab::Test("DRIVER-008")
            .Then("each is recognised, and the file beside the object is named after it",
                  [] {
                      const auto parse = [](CompilerKind kind, Arguments arguments) {
                          return parseCommand(kind, arguments);
                      };
                      const auto coverage  = parse(CompilerKind::gcc, {"-c", "a.cpp", "-o", "obj/a.cpp.o", "--coverage"});
                      const auto notes     = parse(CompilerKind::gcc, {"-c", "a.cpp", "-ftest-coverage"});
                      const auto arcs      = parse(CompilerKind::clang, {"-c", "a.cpp", "-fprofile-arcs"});
                      const auto split     = parse(CompilerKind::gcc, {"-c", "a.cpp", "-g", "-gsplit-dwarf"});
                      const auto single    = parse(CompilerKind::clang, {"-c", "a.cpp", "-g", "-gsplit-dwarf=single"});
                      const auto phony     = parse(CompilerKind::gcc, {"-c", "a.cpp", "-MD", "-MP"});
                      const auto generated = parse(CompilerKind::gcc, {"-c", "a.cpp", "-fprofile-generate"});
                      Checks     checks;
                      checks.expect(!coverage.passthrough && coverage.coverageNotes && coverage.coverageData, "--coverage");
                      checks.expect(!notes.passthrough && notes.coverageNotes && !notes.coverageData, "-ftest-coverage");
                      checks.expect(!arcs.passthrough && !arcs.coverageNotes && arcs.coverageData, "-fprofile-arcs");
                      checks.expect(!split.passthrough && split.splitDwarf, "-gsplit-dwarf");
                      checks.expect(!single.passthrough && !single.splitDwarf && single.splitDwarfSingle, "Clang's single-file form writes no .dwo");
                      checks.expect(!phony.passthrough && phony.phonyTargets, "-MP");
                      const auto user = parse(CompilerKind::gcc, {"-c", "a.cpp", "-MMD", "-Iinc", "-isystem", "sys", "-iquote", "q"});
                      checks.expect(!user.passthrough && user.systemHeadersOmitted && user.depfile == "a.d",
                                    "-MMD requests a dependency file without system headers");
                      checks.expect(user.userIncludeDirectories == Arguments{"inc", "q"}, "-I and -iquote name the project's directories");
                      checks.expect(parse(CompilerKind::gcc, {"-c", "a.cpp", "-MD", "-MT", "x y", "-MQ", "$z w"}).depTarget == "x y $$z\\ w",
                                    "every -MT and -MQ is a target, -MQ quoted for make");
                      checks.expect(parse(CompilerKind::gcc, {"-c", "a.cpp", "-MD", "-MG"}).passthrough.has_value(),
                                    "-MG, valid only with -M or -MM, is passed through");
                      checks.expect(generated.passthrough.has_value(), "other profiling options are still passed through");
                      checks.expect(std::ranges::contains(coverage.keyArguments, std::string{"--coverage"}), "coverage in the key");
                      const Arguments source{"-c", "a.cpp", "-fprofile-instr-generate=%p.profraw", "-fcoverage-mapping", "-fcoverage-mcdc"};
                      const auto      mapped = parse(CompilerKind::clang, source);
                      checks.expect(!mapped.passthrough && mapped.keyArguments == source,
                                    "Clang's source-based coverage, with the name of the profile in the key");
                      checks.expect(!parse(CompilerKind::clang, {"-c", "a.cpp", "-fprofile-instr-generate"}).passthrough, "without a name");
                      checks.expect(parse(CompilerKind::gcc, {"-c", "a.cpp", "-fprofile-instr-generate"}).passthrough.has_value(), "not an option of GCC");
                      for (const std::string consumer : {"-fprofile-instr-use=a.profdata", "-fprofile-use=a.profdata", "-fprofile-sample-use=a.prof"}) {
                          checks.expect(parse(CompilerKind::clang, {"-c", "a.cpp", consumer}).passthrough.has_value(), consumer);
                      }
                      checks.expect(!std::ranges::contains(phony.keyArguments, std::string{"-MP"}), "-MP is not in the key");
                      checks.expect(cppmcache::besideObject("obj/a.cpp.o", ".gcno") == std::filesystem::path{"obj/a.cpp.gcno"}.string(),
                                    "notes named after the object");
                      checks.expect(cppmcache::besideObject("obj/c", ".dwo") == std::filesystem::path{"obj/c.dwo"}.string(), "an object without extension");
                      const std::string rendered = renderDepfile("a.o", {"a.cpp", "a.h", "b.h"}, {}, {}, true);
                      checks.expect(rendered.ends_with("\na.h:\nb.h:\n") && !rendered.contains("a.cpp:\n"),
                                    "-MP: an empty rule per header, none for the source");
                      checks.raise();
                  })
            .Execute();
    }};

// A compiler whose name says nothing is recognised by what it prints when asked for its version.
const speclab::Register versionProbe{
    "Driver: the family of a compiler from its version output",
    "unit,driver",
    [] {
        return speclab::Test("DRIVER-009")
            .Then(
                "GCC, Clang and MSVC are recognised, anything else is not",
                [] {
                    Checks checks;
                    checks.expect(compilerFromVersion("c++ (Ubuntu 13.2.0-23ubuntu4) 13.2.0\nCopyright (C) 2023 Free Software "
                                                      "Foundation, Inc.\n")
                                      == CompilerKind::gcc,
                                  "GCC under a distribution's name");
                    checks.expect(compilerFromVersion("Ubuntu clang version 21.1.8\nTarget: x86_64-pc-linux-gnu\n") == CompilerKind::clang, "Clang");
                    checks.expect(compilerFromVersion("Apple clang version 17.0.0 (clang-1700.0.13.5)\n") == CompilerKind::clang, "Apple's Clang");
                    checks.expect(compilerFromVersion("Microsoft (R) C/C++ Optimizing Compiler Version 19.52 for x64\ncl : Command "
                                                      "line warning D9002 : ignoring unknown option '--version'\n")
                                      == CompilerKind::msvc,
                                  "MSVC");
                    checks.expect(compilerFromVersion("ccache version 4.10\n") == CompilerKind::unknown, "another launcher");
                    checks.expect(compilerFromVersion("") == CompilerKind::unknown, "nothing printed");
                    const auto directory = std::filesystem::temp_directory_path() / std::format("cppmcache-spec-{}", std::random_device{}());
                    std::filesystem::create_directories(directory);
                    std::ofstream{directory / "script", std::ios::binary} << "#!/bin/sh\nexec g++ \"$@\"\n";
                    std::ofstream{directory / "elf", std::ios::binary} << "\x7f"
                                                                          "ELF\x02\x01";
                    std::ofstream{directory / "pe", std::ios::binary} << "MZ\x90\x01";
                    checks.expect(!nativeExecutable(directory / "script"), "a script is not run to be recognised");
                    checks.expect(nativeExecutable(directory / "elf") && nativeExecutable(directory / "pe"), "ELF and PE programs are");
                    checks.expect(!nativeExecutable(directory / "absent"), "nor is a missing file");
                    checks.expect(conventionalName("/usr/bin/c++") && conventionalName("cc") && conventionalName("C:/bin/CC.EXE") && conventionalName("c++-14"),
                                  "c++ and cc are asked for their version");
                    checks.expect(!conventionalName("/usr/bin/distcc") && !conventionalName("icpx") && !conventionalName("c++filt"), "other programs are not");
                    std::filesystem::remove_all(directory);
                    checks.raise();
                })
            .Execute();
    }};

// Clang lists the sources of a BMI with -module-file-info; with debug information an importer
// depends on them.
const speclab::Register bmiInputs{"Driver: the sources of a Clang BMI, and debug information", "unit,driver", [] {
                                      return speclab::Test("DRIVER-010")
                                          .Then("the input files are read from Clang's listing, and -g is told apart from -g0",
                                                [] {
                                                    const auto inputs = parseModuleFileInputs("Information for module file 'a.pcm':\n"
                                                                                              "  Input file: /src/a.cppm\n"
                                                                                              "  Input file: /usr/include/c++/v1/cstddef [System]\n"
                                                                                              "  Input file: /src/a.cppm\n"
                                                                                              "  Language options:\n");
                                                    Checks     checks;
                                                    checks.expect(inputs == Arguments{"/src/a.cppm", "/usr/include/c++/v1/cstddef"},
                                                                  "each input once, system ones included");
                                                    checks.expect(parseModuleFileInputs("error: unable to load PCH file\n").empty(), "nothing listed");
                                                    checks.expect(requestsDebugInformation({"-O2", "-g"}), "-g");
                                                    checks.expect(requestsDebugInformation({"-gline-tables-only"}), "-gline-tables-only");
                                                    checks.expect(!requestsDebugInformation({"-g", "-g0"}), "-g0 after -g");
                                                    checks.expect(!requestsDebugInformation({"-gcc-toolchain", "/usr"}), "-gcc-toolchain");
                                                    checks.raise();
                                                })
                                          .Execute();
                                  }};

// Clang's two-phase compilation: --precompile writes the BMI as its output, then the BMI is
// compiled to an object.
const speclab::Register twoPhase{
    "Driver: Clang's two-phase compilation",
    "unit,driver",
    [] {
        return speclab::Test("DRIVER-011")
            .Then("both phases are recognised, with their default outputs",
                  [] {
                      const auto first  = parseCommand(CompilerKind::clang, {"--precompile", "-std=c++23", "src/a.cppm"});
                      const auto second = parseCommand(CompilerKind::clang, {"-c", "a.pcm", "-fmodule-file=b=b.pcm"});
                      Checks     checks;
                      checks.expect(!first.passthrough && first.precompile && first.object == "a.pcm", "first phase, BMI named after the source");
                      checks.expect(!second.passthrough && second.sourceIsBmi && second.source == "a.pcm" && second.object == "a.o",
                                    "second phase, the BMI as the source");
                      checks.expect(parseCommand(CompilerKind::gcc, {"-c", "a.pcm"}).passthrough.has_value(), "a .pcm source is Clang's");
                      checks.expect(parseCommand(CompilerKind::clang, {"--precompile", "a.cpp"}).passthrough.has_value(), "--precompile of an ordinary source");
                      checks.expect(!parseCommand(CompilerKind::clang, {"--precompile", "-x", "c++-module", "a.cpp"}).passthrough,
                                    "--precompile of a module named as such");
                      checks.expect(parseCommand(CompilerKind::clang, {"-c", "a.pcm", "-MD"}).passthrough.has_value(),
                                    "a dependency file asked of the second phase");
                      checks.raise();
                  })
            .Execute();
    }};

// Precompiled headers as CMake asks for them: GCC finds one beside a header named by -include,
// Clang is handed one with -Xclang -include-pch.
const speclab::Register precompiledHeaders{
    "Driver: precompiled headers",
    "unit,driver",
    [] {
        return speclab::Test("DRIVER-012")
            .Then("the headers and precompiled headers a command names are recorded",
                  [] {
                      const auto gcc      = parseCommand(CompilerKind::gcc, {"-include", "p.h", "-c", "a.cpp"});
                      const auto consumer = parseCommand(
                          CompilerKind::clang,
                          {"-Xclang", "-include-pch", "-Xclang", "p.h.pch", "-Xclang", "-include", "-Xclang", "p.h", "-c", "a.cpp"});
                      const auto producer = parseCommand(
                          CompilerKind::clang,
                          {"-Xclang", "-emit-pch", "-Xclang", "-fno-pch-timestamp", "-x", "c++-header", "-c", "p.h.cxx", "-o", "p.h.pch"});
                      const auto dated = parseCommand(CompilerKind::clang, {"-Xclang", "-emit-pch", "-x", "c++-header", "-c", "p.h.cxx", "-o", "p.h.pch"});
                      Checks     checks;
                      checks.expect(!gcc.passthrough && gcc.forcedIncludes == Arguments{"p.h"}, "-include");
                      checks.expect(!consumer.passthrough && consumer.includedPrecompiledHeaders == Arguments{"p.h.pch"}
                                        && consumer.forcedIncludes == Arguments{"p.h"},
                                    "-Xclang -include-pch and -Xclang -include");
                      checks.expect(std::ranges::contains(consumer.keyArguments, std::string{"p.h.pch"}), "in the key");
                      checks.expect(!producer.passthrough, "a Clang precompiled header without timestamps is cached");
                      checks.expect(dated.passthrough && dated.passthrough->category == "Clang precompiled header without -fno-pch-timestamp",
                                    "one with timestamps is not");
                      checks.expect(parseCommand(CompilerKind::clang, {"-Xclang", "-ast-dump", "-c", "a.cpp"}).passthrough.has_value(),
                                    "another -Xclang option is passed through");
                      checks.raise();
                  })
            .Execute();
    }};

// GCC's header units: -fmodule-header compiles a header into a BMI, named in the module map by the
// header's path, which is not a module name.
const speclab::Register headerUnits{
    "Driver: header units",
    "unit,driver",
    [] {
        return speclab::Test("DRIVER-013")
            .Then("a header is compiled into a header unit, and header unit names are told apart",
                  [] {
                      const auto unit = parseCommand(CompilerKind::gcc, {"-std=c++23", "-fmodules", "-fmodule-mapper=map", "-fmodule-header", "-c", "foo.h"});
                      Checks     checks;
                      checks.expect(!unit.passthrough && unit.headerUnit && unit.moduleOnly && unit.source == "foo.h", "-fmodule-header");
                      checks.expect(parseCommand(CompilerKind::gcc, {"-c", "foo.h"}).passthrough.has_value(),
                                    "a header compiled otherwise, into a precompiled header");
                      const auto clangUnit = parseCommand(CompilerKind::clang, {"-std=c++23", "-fmodule-header=user", "foo.h", "-o", "foo.pcm"});
                      checks.expect(!clangUnit.passthrough && clangUnit.headerUnit && clangUnit.precompile && clangUnit.object == "foo.pcm",
                                    "Clang's header unit, written as the output");
                      const auto clangImporter = parseCommand(CompilerKind::clang, {"-fmodule-file=units/foo.pcm", "-c", "m.cpp"});
                      checks.expect(!clangImporter.passthrough && clangImporter.unnamedModuleFiles == Arguments{"units/foo.pcm"}
                                        && clangImporter.moduleFiles.contains("units/foo.pcm"),
                                    "a BMI given by its path is keyed by it");
                      checks.expect(parseModuleFileImports("  Module name: ./b.h\n  Imports module './a.h': /build/a.pcm\n  Input file: /src/b.h\n")
                                        == Arguments{"/build/a.pcm"},
                                    "the BMIs a BMI imports");
                      checks.expect(isHeaderUnitName("./foo.h") && isHeaderUnitName("/usr/include/c++/16/vector") && isHeaderUnitName("C:/inc/a.h"),
                                    "header unit names");
                      checks.expect(!isHeaderUnitName("api") && !isHeaderUnitName("mdux.core") && !isHeaderUnitName("api:part"), "module names");
                      checks.raise();
                  })
            .Execute();
    }};

// What `-###` prints, shortened.
const std::string gccReport   = "Using built-in specs.\nCOLLECT_GCC_OPTIONS='-march=native' '-c'\n"
                                " /opt/gcc/libexec/gcc/x86_64/16.1.0/cc1plus -quiet -D_GNU_SOURCE e.cpp \"-march=znver2\" -mmmx -mavx2 -mno-avx512f"
                                " --param \"l1-cache-size=32\" --param \"l2-cache-size=512\" \"-mtune=znver2\" -quiet \n"
                                " as -v -o e.o /tmp/ccXXXX.s\n";
const std::string clangReport = "Ubuntu clang version 20.1.8\n (in-process)\n \"/usr/lib/llvm-20/bin/clang\" \"-cc1\" \"-triple\" \"x86_64-pc-linux-gnu\""
                                " \"-mrelocation-model\" \"pic\" \"-target-cpu\" \"znver2\" \"-target-feature\" \"+avx\" \"-target-feature\" \"-xop\""
                                " \"-tune-cpu\" \"generic\" \"-main-file-name\" \"e.cpp\"\n";

const speclab::Register nativeProcessor{
    "Driver: what a native processor option stands for",
    "unit,driver,robustness",
    [] {
        return speclab::Test("DRIVER-NATIVE-001")
            .Then("the options that ask for the processor of the machine are recognised",
                  [] {
                      Checks checks;
                      for (const char* option : {"-march=native", "-mtune=native", "-mcpu=native"}) {
                          checks.expect(namesNativeProcessor(option), option);
                      }
                      for (const char* option : {"-march=znver2", "-mtune=generic", "-mavx2", "-march=native2", "-mno-native"}) {
                          checks.expect(!namesNativeProcessor(option), option);
                      }
                      checks.raise();
                  })
            .Then("GCC's report gives the processor, the features and the cache sizes, and nothing else",
                  [] {
                      const auto text = nativeProcessorOf(gccReport);
                      Checks     checks;
                      checks.expect(text.has_value(), "understood");
                      if (text) {
                          checks.expect(text->contains("-march=znver2\n") && text->contains("-mtune=znver2\n"), "processor");
                          checks.expect(text->contains("-mno-avx512f\n") && text->contains("--param l1-cache-size=32\n"), "features and caches");
                          checks.expect(!text->contains("-quiet") && !text->contains("e.cpp") && !text->contains("COLLECT"), "no path, no other option");
                      }
                      checks.raise();
                  })
            .Then("Clang's report gives the target CPU, the tuning and the features",
                  [] {
                      const auto text = nativeProcessorOf(clangReport);
                      Checks     checks;
                      checks.expect(text.has_value(), "understood");
                      if (text) {
                          checks.expect(text->contains("-target-cpu znver2\n") && text->contains("-tune-cpu generic\n"), "processor");
                          checks.expect(text->contains("-target-feature +avx\n") && text->contains("-target-feature -xop\n"), "features");
                          checks.expect(!text->contains("e.cpp") && !text->contains("pic"), "nothing else");
                      }
                      checks.raise();
                  })
            .Then("two processors give two texts, and a report without a processor gives none",
                  [] {
                      std::string other = gccReport;
                      other.replace(other.find("znver2"), 6, "skylake");
                      Checks checks;
                      checks.expect(nativeProcessorOf(gccReport) != nativeProcessorOf(other), "the texts differ");
                      checks.expect(!nativeProcessorOf(""), "empty report");
                      checks.expect(!nativeProcessorOf("error: unrecognised command-line option '-march=native'\n"), "error");
                      checks.raise();
                  })
            .Execute();
    }};

const speclab::Register clangConfigurationFiles{
    "Driver: Clang's configuration files",
    "unit,driver",
    [] {
        return speclab::Test("DRIVER-014")
            .Then("their directories are those Clang lists, and their options are read as Clang reads them",
                  [] {
                      Checks     checks;
                      const auto directories = clangConfigDirectories("clang: error: configuration file 'x.cfg' cannot be found\n"
                                                                      "clang: note: was searched for in the directory: /home/u/.config/clang\r\n"
                                                                      "clang: note: was searched for in the directory: /usr/lib/llvm/bin\n");
                      checks.expect(directories == std::vector<std::string>{"/home/u/.config/clang", "/usr/lib/llvm/bin"}, "directories");
                      const auto options = clangConfigOptions("# -DCOMMENT\n-O2 -D\\\n NAME\n  # another\n-I<CFGDIR>/include $-Wl,x\n", "/etc/clang");
                      checks.expect(options == std::vector<std::string>{"-O2", "-D", "NAME", "-I/etc/clang/include"}, "options");
                      checks.raise();
                  })
            .Then("a command that names one, or another file the key would not follow, is passed through",
                  [] {
                      const auto passes = [](std::vector<std::string> arguments) {
                          arguments.insert(arguments.end(), {"-c", "a.cpp"});
                          return parseCommand(CompilerKind::clang, arguments).passthrough.has_value();
                      };
                      Checks checks;
                      checks.expect(passes({"--config=a.cfg"}), "--config=");
                      checks.expect(passes({"--config", "a.cfg"}), "--config");
                      checks.expect(passes({"--config-user-dir=d"}), "--config-user-dir");
                      checks.expect(passes({"--config-system-dir=d"}), "--config-system-dir");
                      checks.expect(passes({"-fauto-profile=p"}), "-fauto-profile");
                      checks.expect(passes({"-ivfsoverlay", "v.yaml"}), "-ivfsoverlay");
                      checks.expect(passes({"-vfsoverlay", "v.yaml"}), "-vfsoverlay");
                      checks.expect(!passes({"--no-default-config"}), "--no-default-config");
                      checks.expect(parseCommand(CompilerKind::gcc, {"-fauto-profile=p", "-c", "a.cpp"}).passthrough.has_value(), "GCC's -fauto-profile");
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
