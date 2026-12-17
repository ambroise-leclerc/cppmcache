// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ambroise Leclerc
/**
 * @file TidySpec.cpp
 * @brief The command line of clang-tidy, and where its configuration and its libraries are sought.
 */
import std;
import speclab;
import cppmcache.tidy;

using namespace cppmcache;
using speclab::core::Checks;

namespace {

using Arguments = std::vector<std::string>;

const speclab::Register tidyNames{"Tidy: the name of the tool", "unit,tidy", [] {
                                      return speclab::Test("TIDY-001")
                                          .Then("clang-tidy is recognised with its version, and nothing else that begins like it",
                                                [] {
                                                    Checks checks;
                                                    for (const std::string name :
                                                         {"clang-tidy", "/usr/bin/clang-tidy-20", "clang-tidy-21.1", "clang-tidy.exe"}) {
                                                        checks.expect(namesClangTidy(name), name);
                                                    }
                                                    for (const std::string name : {"clang-tidy-diff.py", "run-clang-tidy", "clang-tidy-", "clang++"}) {
                                                        checks.expect(!namesClangTidy(name), name);
                                                    }
                                                    checks.raise();
                                                })
                                          .Execute();
                                  }};

const speclab::Register tidyCommands{
    "Tidy: the command is split into its options, its source and the compilation",
    "unit,tidy",
    [] {
        return speclab::Test("TIDY-002")
            .Then("the arguments that the options add take their place in the compilation",
                  [] {
                      const Arguments arguments{"--checks=-*,a",
                                                "-header-filter",
                                                ".*",
                                                "--config-file=c.yaml",
                                                "a.cpp",
                                                "--extra-arg-before=--driver-mode=g++",
                                                "--extra-arg=-DLAST",
                                                "--quiet",
                                                "--",
                                                "g++",
                                                "-c",
                                                "a.cpp"};
                      const auto      command = parseTidy(arguments);
                      Checks          checks;
                      checks.expect(!command.passthrough, "understood");
                      checks.expect(command.source == "a.cpp", "source");
                      checks.expect(command.compilation == Arguments{"g++", "--driver-mode=g++", "-c", "a.cpp", "-DLAST"}, "compilation");
                      checks.expect(command.files == Arguments{"c.yaml"}, "files named");
                      checks.raise();
                  })
            .Then("what could write or read another file is passed through",
                  [] {
                      const auto passed = [](Arguments options) {
                          options.insert(options.end(), {"a.cpp", "--", "clang++", "-c", "a.cpp"});
                          return parseTidy(options).passthrough.has_value();
                      };
                      Checks checks;
                      checks.expect(!passed({"--use-color=false", "--warnings-as-errors=*"}), "options that only print");
                      for (const std::string option :
                           {"--fix", "-fix-errors", "--export-fixes=f", "--store-check-profile=p", "--vfsoverlay=v", "-p", "--unheard-of", "@options"}) {
                          checks.expect(passed({option}), option);
                      }
                      checks.expect(passed({"--config={ExtraArgs: [-DX]}"}), "a configuration that adds arguments");
                      checks.expect(passed({"b.cpp"}), "two sources");
                      checks.expect(parseTidy(Arguments{"a.cpp"}).passthrough.has_value(), "no compilation");
                      checks.expect(parseTidy(Arguments{"a.cpp", "--"}).passthrough.has_value(), "an empty one");
                      checks.raise();
                  })
            .Execute();
    }};

const speclab::Register tidyPlaces{
    "Tidy: where a configuration counts",
    "unit,tidy",
    [] {
        return speclab::Test("TIDY-003")
            .Then("every directory from a file upwards is one, as it is written too",
                  [] {
#ifdef _WIN32
                      const std::filesystem::path root{"C:/"};
#else
                      const std::filesystem::path root{"/"};
#endif
                      const Arguments       files{"../src/a.cpp", (root / "p/inc/h.h").string()};
                      const auto            places = tidyConfigurationPlaces(root / "p/build", files);
                      Checks                checks;
                      std::set<std::string> found;
                      for (const auto& place : places) {
                          checks.expect(found.insert(place.lexically_relative(root).generic_string()).second, "each once");
                      }
                      checks.expect(
                          found == std::set<std::string>{".clang-tidy", "p/.clang-tidy", "p/build/.clang-tidy", "p/inc/.clang-tidy", "p/src/.clang-tidy"},
                          "the directories");
                      checks.raise();
                  })
            .Execute();
    }};

const speclab::Register tidyLibraries{"Tidy: the libraries of LLVM that the tool loads", "unit,tidy", [] {
                                          return speclab::Test("TIDY-004")
                                              .Then("a name that stands alone in the executable is one, and text is not",
                                                    [] {
                                                        using namespace std::string_view_literals;
                                                        constexpr auto executable = "\x7f"
                                                                                    "ELF\0libc.so.6\0libclang-cpp.so.20.1\0libLLVM.so.20.1\0libLLVM.so.20.1\0"
                                                                                    "cannot load libLLVM.so now\0@rpath/libLLVM.dylib\0libLLVM\0"sv;
                                                        Checks         checks;
                                                        checks.expect(llvmLibraries(executable)
                                                                          == Arguments{"libLLVM.dylib", "libLLVM.so.20.1", "libclang-cpp.so.20.1"},
                                                                      "names");
                                                        checks.expect(llvmLibraries("a static one\0"sv).empty(), "none");
                                                        checks.raise();
                                                    })
                                              .Execute();
                                      }};

}  // namespace
