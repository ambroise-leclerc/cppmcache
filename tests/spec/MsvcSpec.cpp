// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ambroise Leclerc
/**
 * @file MsvcSpec.cpp
 * @brief Scenarios for the MSVC driver: response files, command parsing and dependency reports.
 */
import std;
import speclab;
import cppmcache.args;
import cppmcache.driver;
import cppmcache.json;

namespace {

using namespace cppmcache;
using speclab::core::Assertions;
using speclab::core::Checks;
using Arguments = std::vector<std::string>;

const speclab::Register windowsResponseFiles{
    "Arguments: splitting an MSVC response file",
    "unit,args,msvc",
    [] {
        return speclab::Test("ARGS-003")
            .Then("a backslash is an ordinary character unless it precedes a double quote",
                  [] {
                      Checks checks;
                      checks.expect(splitResponseWindows("-interface\n-ifcOutput CMakeFiles\\core.dir\\a.ifc\r\n-reference std=out\\std.ifc\n")
                                        == Arguments{"-interface", "-ifcOutput", "CMakeFiles\\core.dir\\a.ifc", "-reference", "std=out\\std.ifc"},
                                    "module map written by CMake");
                      checks.expect(splitResponseWindows("/I\"C:\\Program Files\\x\" /DNAME=\\\"q\\\" \"a b\"c")
                                        == Arguments{"/IC:\\Program Files\\x", "/DNAME=\"q\"", "a bc"},
                                    "quotes group, an escaped quote is literal");
                      checks.expect(splitResponseWindows("\"C:\\dir\\\\\" next") == Arguments{"C:\\dir\\", "next"},
                                    "two backslashes before a quote give one backslash");
                      checks.expect(splitResponseWindows("\xEF\xBB\xBF/c a.cpp") == Arguments{"/c", "a.cpp"}, "byte order mark ignored");
                      checks.expect(splitResponseWindows("\"\"") == Arguments{""}, "empty quoted argument");
                      checks.raise();
                  })
            .Execute();
    }};

const speclab::Register msvcDetection{"MSVC driver: compiler recognition", "unit,driver,msvc", [] {
                                          return speclab::Test("MSVC-001")
                                              .Then("cl is recognised whatever its case, and clang-cl apart from it",
                                                    [] {
                                                        Checks checks;
                                                        checks.expect(detectCompiler("cl.exe") == CompilerKind::msvc, "cl.exe");
                                                        checks.expect(detectCompiler("cl") == CompilerKind::msvc, "cl");
                                                        checks.expect(detectCompiler("C:/VS/bin/Hostx64/x64/CL.EXE") == CompilerKind::msvc,
                                                                      "CL.EXE with a path");
                                                        checks.expect(detectCompiler("clang-cl.exe") == CompilerKind::clangCl,
                                                                      "clang-cl, which takes cl's options");
                                                        checks.expect(detectCompiler("g++.exe") == CompilerKind::gcc, "g++.exe");
                                                        checks.raise();
                                                    })
                                              .Execute();
                                      }};

const speclab::Register msvcModuleCommand{"MSVC driver: module command written by CMake", "unit,driver,msvc", [] {
                                              return speclab::Test("MSVC-002")
                                                  .Then("output paths are extracted and BMIs are designated by name",
                                                        [] {
                                                            const Invocation invocation = parseMsvc({"/nologo",
                                                                                                     "/TP",
                                                                                                     "-DX=1",
                                                                                                     "-I",
                                                                                                     "inc",
                                                                                                     "/IC:\\sdk",
                                                                                                     "/std:c++latest",
                                                                                                     "/EHsc",
                                                                                                     "/showIncludes",
                                                                                                     "-interface",
                                                                                                     "-ifcOutput",
                                                                                                     "o\\a.ifc",
                                                                                                     "-reference",
                                                                                                     "std=o\\std.ifc",
                                                                                                     "/Foo\\a.obj",
                                                                                                     "/Fdo\\",
                                                                                                     "/FS",
                                                                                                     "-c",
                                                                                                     "C:\\src\\a.cppm"});
                                                            Checks           checks;
                                                            checks.expect(!invocation.passthrough, "cacheable command");
                                                            checks.expect(invocation.source == "C:\\src\\a.cppm", "source");
                                                            checks.expect(invocation.object == "o\\a.obj", "object");
                                                            checks.expect(invocation.moduleOutput == "o\\a.ifc", "BMI produced");
                                                            checks.expect(invocation.moduleFiles == std::map<std::string, std::string>{{"std", "o\\std.ifc"}}, "BMIs imported");
                                                            checks.expect(invocation.depfile.empty(), "no make-style dependency file");
                                                            checks.expect(invocation.keyArguments
                                                                              == Arguments{"/nologo",
                                                                                           "/TP",
                                                                                           "/DX=1",
                                                                                           "/I",
                                                                                           "inc",
                                                                                           "/IC:\\sdk",
                                                                                           "/std:c++latest",
                                                                                           "/EHsc",
                                                                                           "/showIncludes",
                                                                                           "/interface",
                                                                                           "/ifcOutput=<bmi>",
                                                                                           "/reference=std=<bmi>",
                                                                                           "/FS",
                                                                                           "/c",
                                                                                           "C:\\src\\a.cppm"},
                                                                          "key arguments: `-` and `/` spellings are the same, output paths are gone");
                                                            checks.raise();
                                                        })
                                                  .Execute();
                                          }};

const speclab::Register msvcOutputNames{"MSVC driver: object file names", "unit,driver,msvc", [] {
                                            return speclab::Test("MSVC-003")
                                                .Then("the object takes its name from /Fo or from the source",
                                                      [] {
                                                          Checks checks;
                                                          checks.expect(parseMsvc({"/c", "dir\\x.cpp"}).object == "x.obj", "default name");
                                                          checks.expect(parseMsvc({"/c", "x.cpp", "/Foout\\"}).object == "out\\x.obj",
                                                                        "/Fo naming a directory");
                                                          checks.expect(parseMsvc({"/c", "x.cpp", "/Fo:", "out/y.obj"}).object == "out/y.obj",
                                                                        "/Fo: with a separate value");
                                                          checks.expect(parseMsvc({"/c", "/Tp", "x.unknown"}).source == "x.unknown", "source given with /Tp");
                                                          checks.raise();
                                                      })
                                                .Execute();
                                        }};

const speclab::Register msvcUncacheable{
    "MSVC driver: commands passed through unchanged",
    "unit,driver,msvc",
    [] {
        return speclab::Test("MSVC-004")
            .Then("what is not a simple compilation is not cached",
                  [] {
                      const auto bypassed = [](Arguments arguments) {
                          return parseMsvc(arguments).passthrough.has_value();
                      };
                      Checks checks;
                      checks.expect(bypassed({"a.cpp", "/Fea.exe"}), "linking");
                      checks.expect(bypassed({"/c", "a.cpp", "b.cpp"}), "several sources");
                      checks.expect(bypassed({"/c", "a.cpp", "/Zi"}), "debug information in a shared PDB");
                      checks.expect(!bypassed({"/c", "a.cpp", "/Z7"}), "debug information embedded in the object is cacheable");
                      checks.expect(bypassed({"/c", "a.cpp", "/Yupch.h"}), "precompiled header without /Fp");
                      checks.expect(!bypassed({"/c", "a.cpp", "/Yupch.h", "/Fpx.pch"}), "precompiled header used");
                      checks.expect(!bypassed({"/c", "a.cpp", "/Ycpch.h", "/Fp:x.pch"}), "precompiled header made");
                      checks.expect(bypassed({"/c", "a.cpp", "/Ycpch.h", "/Yupch.h", "/Fpx.pch"}), "both");
                      checks.expect(parseMsvc({"/c", "a.cpp", "/Zc:trigraphs"}).trigraphs, "trigraphs requested");
                      checks.expect(!parseMsvc({"/c", "a.cpp", "/Zc:trigraphs-"}).trigraphs, "trigraphs turned off");
                      checks.expect(bypassed({"/E", "a.cpp"}), "preprocessing only");
                      checks.expect(!bypassed({"/c", "a.cpp", "/EHsc"}), "/EHsc is not /E");
                      checks.expect(!bypassed({"/c", "a.cpp", "/MP"}), "/MP with a single source changes nothing");
                      checks.expect(!bypassed({"/c", "a.cpp", "/MP4"}), "/MP with a number of processes");
                      checks.expect(bypassed({"/c", "a.cpp", "b.cpp", "/MP"}), "/MP with several sources");
                      checks.expect(!bypassed({"/c", "a.cpp", "/MD"}), "/MD is not /MP");
                      checks.expect(bypassed({"/c", "a.cpp", "/reference", "a.ifc"}), "/reference without a module name");
                      checks.expect(bypassed({"/c", "a.cpp", "/ifcSearchDir", "."}), "implicit BMI lookup");
                      checks.expect(!bypassed({"/c", "a.cpp", "/headerUnit:quote", "a.h=a.ifc"}), "a header unit given with its BMI");
                      checks.expect(bypassed({"/c", "a.cpp", "/headerUnit", "a.h"}), "a header unit without its BMI");
                      checks.expect(!bypassed({"/c", "/exportHeader", "/headerName:quote", "a.h", "/ifcOutput", "a.h.ifc"}),
                                    "a header compiled into a header unit");
                      checks.expect(bypassed({"/c", "/exportHeader", "/headerName:quote", "a.h"}), "a header unit without /ifcOutput");
                      checks.expect(!bypassed({"/c", "a.cpp", "/sourceDependencies", "d.json"})
                                        && parseMsvc({"/c", "a.cpp", "/sourceDependencies", "d.json"}).depfile == "d.json",
                                    "a report requested by the command is read, and written on a hit");
                      checks.expect(bypassed({"/c", "a.cpp", "/sourceDependencies:directives", "d.json"}), "a scan of the dependencies");
                      checks.expect(bypassed({"/c", "a.cpp", "@missing.rsp"}), "unreadable response file");
                      checks.raise();
                  })
            .Execute();
    }};

// The statistics count a reason, and -s shows the remedy for /Zi under it: both spellings of the
// option must give the same reason.
const speclab::Register msvcDebugReason{"MSVC driver: /Zi is counted under one reason, however it is spelt", "unit,driver,msvc", [] {
                                            return speclab::Test("MSVC-009")
                                                .Then("/Zi and -Zi give the reason that -s explains",
                                                      [] {
                                                          const auto reason = [](Arguments arguments) {
                                                              const auto invocation = parseMsvc(arguments);
                                                              return invocation.passthrough ? invocation.passthrough->category : std::string{};
                                                          };
                                                          Checks checks;
                                                          checks.expect(reason({"/c", "a.cpp", "/Zi"}) == "unsupported option /Zi", "slash");
                                                          checks.expect(reason({"-c", "a.cpp", "-Zi"}) == "unsupported option /Zi", "dash");
                                                          checks.expect(reason({"/c", "a.cpp", "/FAs"}) == "unsupported option /FA*",
                                                                        "an option known by its prefix is counted without its value");
                                                          checks.raise();
                                                      })
                                                .Execute();
                                        }};

// clang-cl takes cl's options, but has no modules of cl, no /sourceDependencies, and writes /Zi
// debug information in the object.
const speclab::Register clangClCommands{"MSVC driver: clang-cl's commands", "unit,driver,msvc", [] {
                                            return speclab::Test("MSVC-010")
                                                .Then("/Zi is cached, cl's module options and Clang's own options are not",
                                                      [] {
                                                          const auto cached = [](Arguments arguments) {
                                                              return !parseMsvc(arguments, true).passthrough.has_value();
                                                          };
                                                          Checks checks;
                                                          checks.expect(cached({"/c", "a.cpp", "/Zi", "/Fda.pdb"}), "/Zi");
                                                          checks.expect(!cached({"/c", "a.cppm", "/interface", "/ifcOutput", "a.ifc"}), "cl's modules");
                                                          checks.expect(!cached({"/c", "a.cpp", "/sourceDependencies", "a.json"}), "/sourceDependencies");
                                                          checks.expect(!cached({"/c", "a.cpp", "/clang:-MD"}), "an option handed to Clang");
                                                          checks.expect(!cached({"/c", "a.cpp", "-Xclang", "-ast-dump"}), "-Xclang");
                                                          checks.expect(!cached({"/c", "a.cpp", "-fprofile-instr-use=a.profdata"}),
                                                                        "a Clang option that reads a file");
                                                          checks.expect(!cached({"/c", "a.cpp", "/external:env:EXTRA"}),
                                                                        "directories from an environment variable");
                                                          checks.expect(!cached({"/c", "a.cpp", "--config=extra.cfg"}), "a configuration file of Clang's");
                                                          checks.expect(cached({"/c", "a.cpp", "/fp:fast", "-favor:AMD64"}), "cl's /fp: and /favor:");
                                                          checks.expect(!parseMsvc({"/c", "a.cpp", "/Zi"}).passthrough == false,
                                                                        "/Zi stays passed through with cl");
                                                          checks.raise();
                                                      })
                                                .Execute();
                                        }};

const speclab::Register jsonReader{"JSON: reading a document", "unit,json", [] {
                                       return speclab::Test("JSON-001")
                                           .Then("values, escapes and nesting are read; malformed input is refused",
                                                 [] {
                                                     const auto document = parseJson(
                                                         R"({"a": [1, -2.5e1, true, null], "s": "x\\y\"\u00e9\ud83d\ude00\n", "o": {}})");
                                                     Assertions::require(document.has_value(), "document not parsed");
                                                     const auto* array = document->find("a");
                                                     const auto* text  = document->find("s");
                                                     Assertions::require(array != nullptr && text != nullptr && array->items.size() == 4, "members missing");
                                                     Checks checks;
                                                     checks.expect(array->items[0].number == 1 && array->items[1].number == -25, "numbers");
                                                     checks.expect(array->items[2].kind == JsonValue::Kind::boolean && array->items[2].boolean, "boolean");
                                                     checks.expect(array->items[3].kind == JsonValue::Kind::null, "null");
                                                     checks.expect(text->text == "x\\y\"\xC3\xA9\xF0\x9F\x98\x80\n",
                                                                   "escapes, including a surrogate pair, become UTF-8");
                                                     checks.expect(document->find("o") != nullptr && document->find("missing") == nullptr, "member lookup");
                                                     checks.expect(!parseJson("{\"a\": }"), "missing value");
                                                     checks.expect(!parseJson("[1, 2"), "unterminated array");
                                                     checks.expect(!parseJson("{} trailing"), "trailing text");
                                                     checks.expect(!parseJson("\"\\ud83d\""), "lone surrogate");
                                                     checks.raise();
                                                 })
                                           .Execute();
                                   }};

const speclab::Register sourceDependencies{
    "MSVC driver: reading a /sourceDependencies report",
    "unit,driver,msvc",
    [] {
        return speclab::Test("MSVC-005")
            .Then(
                "headers, the provided module and the imported modules are extracted",
                [] {
                    const auto info = parseSourceDependencies(R"({
                "Version": "1.2",
                "Data": {
                    "Source": "c:\\src\\c.cppm",
                    "ProvidedModule": "c",
                    "Includes": ["c:\\sdk\\include\\cstddef", "c:\\src\\detail.h"],
                    "ImportedModules": [{"Name": "a", "BMI": "c:\\build\\a.ifc"}, {"Name": "std", "BMI": "c:\\build\\std.ifc"}],
                    "ImportedHeaderUnits": []
                }
            })");
                    Assertions::require(info.has_value(), "report not understood");
                    Checks checks;
                    checks.expect(info->prerequisites == Arguments{"c:\\sdk\\include\\cstddef", "c:\\src\\detail.h"}, "headers");
                    checks.expect(info->provides == Arguments{"c"}, "module provided");
                    checks.expect(info->imports == Arguments{"a", "std"}, "modules imported");
                    checks.expect(!info->headerUnits, "no header unit");

                    const auto legacy = parseSourceDependencies(R"({"Data": {"Includes": [], "ImportedModules": ["m"], "ImportedHeaderUnits": ["h.h"]}})");
                    checks.expect(legacy && legacy->imports == Arguments{"m"} && legacy->headerUnits, "older report: bare names, header units flagged");
                    checks.expect(!parseSourceDependencies("{\"Version\": \"1.2\"}"), "a report without Data is refused");
                    checks.expect(!parseSourceDependencies("not json"), "malformed report refused");
                    const auto units = parseSourceDependencies(
                        R"({"Data": {"Includes": [], "ImportedModules": [], "ImportedHeaderUnits": [{"Header": "c:\\src\\a.h", "BMI": "c:\\build\\a.h.ifc"}]}})");
                    checks.expect(units && !units->headerUnits && units->headerUnitImports.size() == 1
                                      && units->headerUnitImports.front().second == "c:\\build\\a.h.ifc",
                                  "header units with their BMI are followed");
                    const auto rendered = parseSourceDependencies(renderSourceDependencies("c:\\src\\c.cppm",
                                                                                           {
                                                                                               "c:\\src\\a \"b\".h"
                    },
                                                                                           "c",
                                                                                           {{"a", "c:\\build\\a.ifc"}}));
                    checks.expect(rendered && rendered->prerequisites == Arguments{"c:\\src\\a \"b\".h"} && rendered->provides == Arguments{"c"}
                                      && rendered->imports == Arguments{"a"} && !rendered->headerUnits,
                                  "a report written for a hit reads back");
                    const auto empty = parseSourceDependencies(renderSourceDependencies("a.cpp", {}, "", {}));
                    checks.expect(empty && empty->prerequisites.empty() && empty->provides.empty() && empty->imports.empty(), "an empty report reads back");
                    checks.raise();
                })
            .Execute();
    }};

const speclab::Register utf16ResponseFiles{
    "Arguments: an MSVC response file in UTF-16 is read in UTF-8, one outside ASCII without a mark is left alone",
    "unit,args,msvc,unicode",
    [] {
        return speclab::Test("ARGS-005")
            .Then("UTF-16 in either byte order is decoded, surrogate pairs included, and UTF-8 goes back to the same UTF-16",
                  [] {
                      using namespace std::string_literals;
                      // "/I模块" then U+1F600, a character outside the basic plane.
                      const std::string utf8         = "/I\xE6\xA8\xA1\xE5\x9D\x97 \xF0\x9F\x98\x80";
                      const std::string littleEndian = "\xFF\xFE/\0I\0\x21\x6A\x57\x57 \0\x3D\xD8\x00\xDE"s;
                      const std::string bigEndian    = "\xFE\xFF\0/\0I\x6A\x21\x57\x57\0 \xD8\x3D\xDE\x00"s;
                      Checks            checks;
                      checks.expect(responseFileText(littleEndian, ResponseStyle::windows) == utf8, "UTF-16LE");
                      checks.expect(responseFileText(bigEndian, ResponseStyle::windows) == utf8, "UTF-16BE");
                      checks.expect(utf8ToUtf16Le(utf8) == littleEndian, "UTF-8 to UTF-16LE, with its mark");
                      checks.expect(!responseFileText(utf8, ResponseStyle::windows), "non-ASCII without a mark: cl reads it in its code page");
                      checks.expect(responseFileText("/c a.cpp", ResponseStyle::windows) == "/c a.cpp", "ASCII without a mark is read as it is");
                      checks.expect(!responseFileText("/I\xE9t\xE9", ResponseStyle::windows), "Windows-1252 without a mark: unknown");
                      checks.expect(responseFileText("/I\xE9t\xE9", ResponseStyle::gnu) == "/I\xE9t\xE9", "GCC reads bytes");
                      checks.expect(!responseFileText(littleEndian, ResponseStyle::gnu), "GCC does not read UTF-16");
                      checks.expect(!responseFileText("\xFF\xFE\x3D\xD8"s, ResponseStyle::windows), "lone surrogate");
                      checks.expect(!responseFileText("\xFF\xFE/"s, ResponseStyle::windows), "odd number of bytes");
                      checks.expect(!utf8ToUtf16Le("\xC0\xAF"), "overlong UTF-8 refused");
                      checks.expect(!validUtf8("\xED\xA0\x80") && validUtf8("plain"), "surrogates are not UTF-8");
                      checks.raise();
                  })
            .Execute();
    }};

const speclab::Register utf16Expansion{"Arguments: a UTF-16 response file is expanded like any other", "unit,args,msvc,unicode", [] {
                                           return speclab::Test("ARGS-006")
                                               .Then("its arguments replace it, in UTF-8",
                                                     [] {
                                                         using namespace std::string_literals;
                                                         const auto directory = std::filesystem::temp_directory_path()
                                                                                / std::format("cppmcache-spec-{}", std::random_device{}());
                                                         std::filesystem::create_directories(directory);
                                                         std::ofstream{directory / "args.rsp", std::ios::binary} << "\xFF\xFE/\0c\0 \0a\0.\0c\0p\0p\0"s;
                                                         const auto expanded = expandResponseFiles({"/nologo", "@args.rsp"}, directory, ResponseStyle::windows);
                                                         std::error_code error;
                                                         std::filesystem::remove_all(directory, error);
                                                         Assertions::assertTrue(expanded == Arguments{"/nologo", "/c", "a.cpp"}, "expanded");
                                                     })
                                               .Execute();
                                       }};

const speclab::Register msvcScan{"MSVC driver: a scan for module dependencies", "unit,driver,msvc", [] {
                                     return speclab::Test("MSVC-SCAN-001")
                                         .Then("it needs no /c, names its report, and clang-cl has none",
                                               [] {
                                                   const Arguments command{"/nologo", "-TP", "a.cppm", "-scanDependencies", "a.ddi", "-Foa.obj"};
                                                   const auto      scan = parseMsvc(command);
                                                   Checks          checks;
                                                   checks.expect(!scan.passthrough, "cached");
                                                   checks.expect(scan.scan == Scan::msvc && scan.scanOutput == "a.ddi" && scan.object == "a.obj", "outputs");
                                                   checks.expect(parseMsvc(command, true).passthrough.has_value(), "clang-cl");
                                                   const Arguments debug{"/Zi", "-scanDependencies", "a.ddi", "a.cppm"};
                                                   checks.expect(!parseMsvc(debug).passthrough, "/Zi writes no PDB in a scan");
                                                   checks.raise();
                                               })
                                         .Execute();
                                 }};

}  // namespace
