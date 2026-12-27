// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ambroise Leclerc
/**
 * @file Driver.cppm
 * @brief Compiler drivers: parsing of a command, module table, dependencies.
 */
export module cppmcache.driver;

import std;
import cppmcache.args;
import cppmcache.json;
import cppmcache.store;

namespace fs = std::filesystem;

export namespace cppmcache {

// clangCl is Clang behind MSVC's command line: its options are cl's, its dependency file is Clang's.
enum class CompilerKind { unknown, gcc, clang, msvc, clangCl };

// Whether a compiler takes MSVC's command line.
constexpr bool msvcSyntax(CompilerKind kind) {
    return kind == CompilerKind::msvc || kind == CompilerKind::clangCl;
}

// A scan for module dependencies, which preprocesses and writes what a unit provides and imports:
// GCC's `-E -fdeps-format=`, MSVC's `/scanDependencies`, or clang-scan-deps in front of a Clang
// command. clang-tidy in front of one is treated alike: it reads what the compilation reads, and writes
// what it finds on its standard output.
enum class Scan { none, gcc, clang, msvc, tidy };

// Recognises the compiler family from its name (g++, x86_64-linux-gnu-g++-16, clang++-21, cl.exe,
// clang-cl…).
CompilerKind detectCompiler(const fs::path& compiler) {
    std::string name = compiler.filename().string();
    // Windows file names are not case-sensitive: CL.EXE is cl.exe.
    std::string lower = name;
    std::ranges::transform(lower, lower.begin(), [](char c) {
        return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    });
    if (lower.ends_with(".exe")) {
        lower.resize(lower.size() - 4);
        name.resize(name.size() - 4);
    }
    if (lower == "cl") {
        return CompilerKind::msvc;
    }
    while (!name.empty() && (name.back() == '.' || (name.back() >= '0' && name.back() <= '9'))) {
        name.pop_back();
    }
    if (name.ends_with('-')) {
        name.pop_back();
    }
    std::string base = name;
    std::ranges::transform(base, base.begin(), [](char c) {
        return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    });
    if (base == "clang-cl" || base.ends_with("-clang-cl")) {
        return CompilerKind::clangCl;
    }
    if (name == "g++" || name == "gcc" || name.ends_with("-g++") || name.ends_with("-gcc")) {
        return CompilerKind::gcc;
    }
    if (name == "clang++" || name == "clang" || name.ends_with("-clang++") || name.ends_with("-clang")) {
        return CompilerKind::clang;
    }
    return CompilerKind::unknown;
}

// The directories Clang searches for its configuration files, as it lists them when asked for one
// that does not exist.
std::vector<std::string> clangConfigDirectories(std::string_view report) {
    constexpr std::string_view marker = "searched for in the directory: ";
    std::vector<std::string>   directories;
    for (const auto part : std::views::split(report, '\n')) {
        std::string_view line{part.begin(), part.end()};
        if (line.ends_with('\r')) {
            line.remove_suffix(1);
        }
        if (const auto found = line.find(marker); found != std::string_view::npos) {
            directories.emplace_back(line.substr(found + marker.size()));
        }
    }
    return directories;
}

// The options of a Clang configuration file: a line that starts with `#` is a comment, a backslash
// at the end of a line joins it to the next, and <CFGDIR> is the directory of the file. What starts
// with `$` is for the linker alone.
std::vector<std::string> clangConfigOptions(std::string_view text, std::string_view directory) {
    std::string options;
    bool        joined = false;
    for (const auto part : std::views::split(text, '\n')) {
        std::string_view line{part.begin(), part.end()};
        if (line.ends_with('\r')) {
            line.remove_suffix(1);
        }
        const auto first = line.find_first_not_of(" \t");
        if (!joined && first != std::string_view::npos && line[first] == '#') {
            continue;
        }
        joined = line.ends_with('\\');
        if (joined) {
            line.remove_suffix(1);
        }
        options += line;
        if (!joined) {
            options += '\n';
        }
    }
    std::vector<std::string> arguments;
    for (auto& argument : splitResponse(options)) {
        if (argument.starts_with('$')) {
            continue;
        }
        constexpr std::string_view placeholder = "<CFGDIR>";
        for (auto at = argument.find(placeholder); at != std::string::npos; at = argument.find(placeholder, at + directory.size())) {
            argument.replace(at, placeholder.size(), directory);
        }
        arguments.push_back(std::move(argument));
    }
    return arguments;
}

// Recognises the compiler family from what it prints when asked for its version, standard output
// and error together: for a compiler whose name says nothing, such as a `c++` that is a copy or a
// script rather than a link. GCC prints its copyright, Clang its version line, and MSVC its banner
// with an error about the option.
CompilerKind compilerFromVersion(std::string_view text) {
    if (text.contains("clang version")) {
        return CompilerKind::clang;
    }
    if (text.contains("Free Software Foundation") && !text.contains("clang")) {
        return CompilerKind::gcc;
    }
    if (text.contains("Microsoft (R) C/C++ Optimizing Compiler")) {
        return CompilerKind::msvc;
    }
    return CompilerKind::unknown;
}

// Whether a compiler goes by the conventional name of the system's compiler, `c++` or `cc`, which
// says nothing of its family. Only such a compiler is asked for its version: another program may
// not understand --version, and could do something else with it.
bool conventionalName(const fs::path& compiler) {
    std::string name = compiler.filename().string();
    std::ranges::transform(name, name.begin(), [](char c) {
        return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    });
    if (name.ends_with(".exe")) {
        name.resize(name.size() - 4);
    }
    // A version may follow, as in c++-14.
    if (const auto dash = name.find('-'); dash != std::string::npos && dash > 0 && std::ranges::all_of(name.substr(dash + 1), [](char c) {
                                              return (c >= '0' && c <= '9') || c == '.';
                                          })) {
        name.resize(dash);
    }
    return name == "c++" || name == "cc";
}

// Whether a file is a program of the machine (ELF, Mach-O or PE), not a script. A script that runs
// a compiler can change its options or the compiler it runs with its environment, which neither its
// file nor the compiler's version shows: it is passed through.
bool nativeExecutable(const fs::path& path) {
    std::ifstream       input{path, std::ios::binary};
    std::array<char, 4> magic{};
    if (!input.read(magic.data(), magic.size())) {
        return false;
    }
    const std::string_view                       head{magic.data(), magic.size()};
    static const std::array<std::string_view, 7> known{"\x7f"
                                                       "ELF",
                                                       "\xfe\xed\xfa\xce",
                                                       "\xfe\xed\xfa\xcf",
                                                       "\xce\xfa\xed\xfe",
                                                       "\xcf\xfa\xed\xfe",
                                                       "\xca\xfe\xba\xbe",
                                                       "MZ"};
    return std::ranges::any_of(known, [&](std::string_view prefix) {
        return head.starts_with(prefix);
    });
}

// Result of parsing a compilation command.
struct Invocation {
    std::vector<std::string>           keyArguments;  // arguments that go into the key, output paths removed
    std::string                        source;
    std::string                        object;
    std::string                        depfile;             // empty: the command does not request a dependency file
    std::string                        depTarget;           // targets of the dependency file, as written there
    std::string                        moduleMap;           // GCC: module name → BMI mapping file, empty if absent
    std::string                        moduleOutput;        // Clang, MSVC: BMI produced (-fmodule-output=, /ifcOutput), empty if absent
    std::map<std::string, std::string> moduleFiles;         // Clang, MSVC: -fmodule-file=name=path, /reference name=path
    std::vector<std::string>           includeDirectories;  // directories named by -I, -iquote, -isystem, -idirafter, /I…, in order
    std::vector<std::string>           macroDefinitions;    // values of -D and /D, as written: NAME, NAME=VALUE
    std::optional<Reason>              passthrough;         // why the command is passed to the compiler uncached, if it is
    // With -fdeps-format=, GCC no longer writes the `name.c++-module` rules in the dependency file.
    bool makeModuleRules = true;
    // MSVC: the command makes (/Yc) or uses (/Yu) the precompiled header that /Fp names.
    bool        createsMsvcPch = false;
    bool        usesMsvcPch    = false;
    std::string msvcPch;
    // -fmodule-header: the command compiles a header into a header unit, whose BMI it writes, and no
    // object file.
    bool headerUnit = false;
    // Clang: BMIs given with -fmodule-file=<path> and no name, as header units are. They are keyed
    // by their path.
    std::vector<std::string> unnamedModuleFiles;
    // GCC, -fmodule-only: the command writes the BMI of the module it provides and no object file.
    // CMake compiles that way the modules of an imported target, `std` among them.
    bool moduleOnly = false;
    // -MP: the dependency file has an empty rule for each prerequisite.
    bool phonyTargets = false;
    // Clang, --precompile: the first phase of a two-phase compilation, which writes the BMI as its
    // output and no object file.
    bool precompile = false;
    // Clang: the source is a BMI, which the second phase of a two-phase compilation turns into an
    // object. Clang writes no dependency file for it, and reads nothing but the BMIs of the command.
    bool sourceIsBmi = false;
    // Headers named by -include. GCC and Clang use a precompiled header in their place when one is
    // found beside them, and then name neither in the dependency file.
    std::vector<std::string> forcedIncludes;
    // The command writes a precompiled header (GCC or Clang).
    bool writesPrecompiledHeader = false;
    // Clang: precompiled headers named by -include-pch, which the dependency file does not name.
    std::vector<std::string> includedPrecompiledHeaders;
    // -MMD: the dependency file leaves out the headers of the system directories.
    bool systemHeadersOmitted = false;
    // Trigraphs are replaced: a file that holds one is not read by the scan as by the compiler.
    bool trigraphs = false;
    // Directories named by -I and -iquote, which hold the project's headers rather than the system's.
    std::vector<std::string> userIncludeDirectories;
    // -gsplit-dwarf: the debug information goes to a `.dwo` file named after the object, whose
    // name the object records.
    bool splitDwarf = false;
    // -gsplit-dwarf=single (Clang): the debug information stays in the object, which names itself
    // as its `.dwo` file.
    bool splitDwarfSingle = false;
    // --coverage, -ftest-coverage: the compiler writes a `.gcno` file named after the object.
    bool coverageNotes = false;
    // --coverage, -fprofile-arcs: the object records the absolute path of its `.gcda` file, which
    // is named after the object.
    bool coverageData = false;
    // A dependency scan. GCC's writes the preprocessed source as `object` and its report as
    // `scanOutput`; MSVC's writes its report there and no object; clang-scan-deps writes its report
    // on its standard output, and no object.
    Scan        scan = Scan::none;
    std::string scanOutput;
};

// Path of a file the compiler writes beside the object, named after it: `obj/a.cpp.o` gives
// `obj/a.cpp.dwo` and `obj/a.cpp.gcno`.
std::string besideObject(std::string_view object, std::string_view extension) {
    return fs::path{object}.replace_extension(extension).string();
}

// Whether an option turns on trigraph replacement, which happens before lines are spliced: `??/` at
// the end of a line then splices it, and the scan of `__has_include` tests, which does not replace
// trigraphs, would read a file that holds one differently from the compiler. The standard modes of
// GCC and Clang before C++17, and every standard C mode, replace them.
bool enablesTrigraphs(std::string_view argument) {
    if (argument == "-trigraphs" || argument == "--trigraphs" || argument == "-ftrigraphs" || argument == "-ansi" || argument == "/Zc:trigraphs"
        || argument == "-Zc:trigraphs") {
        return true;
    }
    for (const std::string_view prefix : {"-std=", "--std="}) {
        if (argument.starts_with(prefix)) {
            static const std::set<std::string_view> withoutTrigraphs{"c++17", "c++1z", "c++20", "c++2a", "c++23", "c++2b", "c++26", "c++2c"};
            const std::string_view                  standard = argument.substr(prefix.size());
            return !standard.starts_with("gnu") && !withoutTrigraphs.contains(standard);
        }
    }
    return false;
}

namespace detail {
std::string makeEscape(std::string_view text);
}  // namespace detail

// Parses a GCC or Clang command; their command lines are very similar.
Invocation parseCommand(CompilerKind kind, const std::vector<std::string>& arguments);

// GCC's dependency scan, read as the compilation it stands before: `-E` in place of `-c`, with the
// file of the report and the object it is for.
Invocation parseGccScan(const std::vector<std::string>& arguments) {
    constexpr std::string_view fileOption   = "-fdeps-file=";
    constexpr std::string_view targetOption = "-fdeps-target=";
    std::vector<std::string>   rest;
    std::string                file;
    std::string                target;
    bool                       output  = false;
    bool                       depfile = false;
    for (const auto& argument : arguments) {
        if (argument.starts_with(fileOption)) {
            file = argument.substr(fileOption.size());
        } else if (argument.starts_with(targetOption)) {
            target = argument.substr(targetOption.size());
        } else if (argument != "-E") {
            output  = output || argument.starts_with("-o");
            depfile = depfile || argument == "-MD" || argument == "-MMD";
            rest.push_back(argument);
        }
    }
    rest.emplace_back("-c");
    Invocation invocation = parseCommand(CompilerKind::gcc, rest);
    if (const auto added = std::ranges::find_last(invocation.keyArguments, std::string{"-c"}); !added.empty()) {
        invocation.keyArguments.erase(added.begin());
    }
    invocation.keyArguments.emplace_back("-E");
    invocation.keyArguments.push_back(std::string{targetOption} + target);
    invocation.scan       = Scan::gcc;
    invocation.scanOutput = file;
    if (!invocation.passthrough && (file.empty() || target.empty() || !output || !depfile)) {
        invocation.passthrough = Reason{"dependency scan without -fdeps-file, -fdeps-target, -o and -MD", {}};
    }
    return invocation;
}

Invocation parseCommand(CompilerKind kind, const std::vector<std::string>& arguments) {
    if (kind == CompilerKind::gcc && std::ranges::contains(arguments, std::string{"-E"}) && std::ranges::any_of(arguments, [](const std::string& argument) {
            return argument.starts_with("-fdeps-file=");
        })) {
        return parseGccScan(arguments);
    }
    const bool                              gcc   = kind == CompilerKind::gcc;
    const bool                              clang = kind == CompilerKind::clang;
    static const std::set<std::string_view> separateValue{"-I",           "-D",
                                                          "-U",           "-include",
                                                          "-isystem",     "-iquote",
                                                          "-idirafter",   "-imacros",
                                                          "-isysroot",    "-iprefix",
                                                          "-iwithprefix", "-iwithprefixbefore",
                                                          "-imultilib",   "-x",
                                                          "--param",      "-B",
                                                          "-L",           "-l",
                                                          "-u",           "-T",
                                                          "-Xassembler",  "-Xlinker",
                                                          "-A",           "-G",
                                                          "-aux-info",    "-z",
                                                          "-e",           "-target",
                                                          "-arch",        "-isystem-after",
                                                          "-iframework",  "-F",
                                                          "--sysroot",    "-gcc-toolchain",
                                                          "-mllvm",       "-resource-dir",
                                                          "--embed-dir"};
    // Clang-specific options that fall outside the model: implicit modules, additional outputs.
    static const std::set<std::string_view> clangBypassExact{"-fmodules",
                                                             "-fimplicit-modules",
                                                             "-fimplicit-module-maps",
                                                             "--serialize-diagnostics",
                                                             "-serialize-diagnostics",
                                                             "--analyze",
                                                             "-fsyntax-only",
                                                             "-working-directory",
                                                             "-fmodule-output",
                                                             "-ftime-trace"};
    // A configuration file (--config) supplies options the key would not see, and the other options
    // here name a file whose content would stay out of the key and out of the dependency file.
    static const std::array<std::string_view, 14> clangBypassPrefix{"-fprebuilt-module-path",
                                                                    "-fmodule-map-file",
                                                                    "-fmodules-cache-path",
                                                                    "-ftime-trace=",
                                                                    "-working-directory=",
                                                                    "-fthinlto-index",
                                                                    "--config",
                                                                    "-ivfsoverlay",
                                                                    "-vfsoverlay",
                                                                    "-frandomize-layout-seed-file=",
                                                                    "-fsanitize-coverage-allowlist=",
                                                                    "-fsanitize-coverage-ignorelist=",
                                                                    "-fbasic-block-sections=list=",
                                                                    "-fmemory-profile-use"};
    static const std::set<std::string_view>       bypassExact{"-E",
                                                        "-S",
                                                        "-M",
                                                        "-MM",
                                                        "-MG",
                                                        "-MJ",
                                                        "-fbranch-probabilities",
                                                        "-fstack-usage",
                                                        "-fcallgraph-info",
                                                        "-wrapper",
                                                        "-",
                                                        "-fcompare-debug",
                                                        "-dumpbase",
                                                        "-dumpbase-ext",
                                                        "-dumpdir"};
    static const std::array<std::string_view, 14> bypassPrefix{"-fprofile-",
                                                               "-fauto-profile",
                                                               "-fdump-",
                                                               "-save-temps",
                                                               "-fplugin",
                                                               "-specs",
                                                               "--specs",
                                                               "-fdeps-file=",
                                                               "-fdeps-target=",
                                                               "-fsave-optimization-record",
                                                               "-fdiagnostics-format=sarif-file",
                                                               "-fdiagnostics-add-output",
                                                               "-Wp,",
                                                               "-Wa,"};
    // Options that add a directory to the include search path, the longest first so that a joined
    // value is split at the right place.
    static const std::array<std::string_view, 4> includeOptions{"-idirafter", "-isystem", "-iquote", "-I"};
    static const std::set<std::string_view>
        sourceExtensions{".cpp", ".cc", ".cxx", ".c++", ".C", ".cppm", ".ccm", ".cxxm", ".c++m", ".ixx", ".mpp", ".mxx", ".c", ".i", ".ii"};

    Invocation  invocation;
    bool        compileOnly      = false;
    bool        wantsDepfile     = false;
    bool        explicitLanguage = false;
    std::string language;  // the value of -x
    // Clang: the command writes a precompiled header, and records the dates of its headers in it.
    bool                                    emitsPrecompiledHeader       = false;
    bool                                    timestampedPrecompiledHeader = true;
    std::vector<std::string>                sources;
    std::vector<std::string>                headers;  // header files named on the command line
    static const std::set<std::string_view> headerExtensions{".h", ".hh", ".hpp", ".hxx", ".h++", ".H", ".tcc"};

    const auto bypass = [&](std::string category, std::string detail = {}) {
        if (!invocation.passthrough) {
            invocation.passthrough = Reason{std::move(category), std::move(detail)};
        }
    };

    for (std::size_t i = 0; i < arguments.size(); ++i) {
        const std::string& argument = arguments[i];
        // Value of an option written "-o value" or "-ovalue".
        const auto value = [&](std::string_view option) -> std::optional<std::string> {
            if (argument == option) {
                if (i + 1 < arguments.size()) {
                    return arguments[++i];
                }
                bypass(std::format("option {} without a value", option));
                return std::string{};
            }
            if (argument.starts_with(option)) {
                return argument.substr(option.size());
            }
            return std::nullopt;
        };

        if (argument.empty()) {
            continue;
        }
        invocation.trigraphs = invocation.trigraphs || enablesTrigraphs(argument);
        // An option handed to the preprocessor unseen could define a macro or turn trigraphs on
        // where the scan of __has_include tests would not know it.
        if (argument == "-Xpreprocessor") {
            bypass("option forwarded with -Xpreprocessor");
            continue;
        }
        if (argument == "--define-macro" || argument.starts_with("--define-macro=")) {
            if (argument == "--define-macro") {
                invocation.keyArguments.push_back(argument);
                if (i + 1 < arguments.size()) {
                    invocation.macroDefinitions.push_back(arguments[i + 1]);
                    invocation.keyArguments.push_back(arguments[++i]);
                }
            } else {
                invocation.macroDefinitions.push_back(argument.substr(std::string_view{"--define-macro="}.size()));
                invocation.keyArguments.push_back(argument);
            }
            continue;
        }
        // Coverage and split debug information write files beside the object, which are cached with it.
        if (argument == "--coverage" || argument == "-coverage" || argument == "-ftest-coverage" || argument == "-fprofile-arcs") {
            invocation.coverageNotes = invocation.coverageNotes || argument != "-fprofile-arcs";
            invocation.coverageData  = invocation.coverageData || argument != "-ftest-coverage";
            invocation.keyArguments.push_back(argument);
            continue;
        }
        // Clang's source-based coverage instruments the object and writes nothing beside it: the program
        // writes the profile. The other options of the prefix may read one.
        if (clang && (argument == "-fprofile-instr-generate" || argument.starts_with("-fprofile-instr-generate="))) {
            invocation.keyArguments.push_back(argument);
            continue;
        }
        if (argument == "-gsplit-dwarf" || (clang && (argument == "-gsplit-dwarf=split" || argument == "-gsplit-dwarf=single"))) {
            invocation.splitDwarf       = argument != "-gsplit-dwarf=single";
            invocation.splitDwarfSingle = argument == "-gsplit-dwarf=single";
            invocation.keyArguments.push_back(argument);
            continue;
        }
        if (argument == "-MP") {
            invocation.phonyTargets = true;
            continue;
        }
        // Clang's precompiled headers, as CMake writes them: -Xclang hands the next argument to the
        // compiler itself, and only the options of precompiled headers are understood.
        if (clang && (argument == "-Xclang" || argument == "-include-pch" || argument == "-emit-pch")) {
            const bool        handed = argument == "-Xclang";
            const std::size_t at     = handed ? i + 1 : i;
            if (at >= arguments.size()) {
                bypass("option -Xclang without a value");
                continue;
            }
            const std::string& option = arguments[at];
            if (option == "-emit-pch" || option == "-fno-pch-timestamp") {
                invocation.keyArguments.insert(invocation.keyArguments.end(),
                                               arguments.begin() + static_cast<std::ptrdiff_t>(i),
                                               arguments.begin() + static_cast<std::ptrdiff_t>(at) + 1);
                emitsPrecompiledHeader       = emitsPrecompiledHeader || option == "-emit-pch";
                timestampedPrecompiledHeader = timestampedPrecompiledHeader && option != "-fno-pch-timestamp";
                i                            = at;
                continue;
            }
            if (option == "-include-pch" || option == "-include") {
                // The value follows, after another -Xclang when the option was handed over.
                const std::size_t valueAt = handed ? at + 2 : at + 1;
                if (valueAt >= arguments.size() || (handed && arguments[at + 1] != "-Xclang")) {
                    bypass(std::format("option {} without a value", option));
                    i = arguments.size();
                    continue;
                }
                (option == "-include-pch" ? invocation.includedPrecompiledHeaders : invocation.forcedIncludes).push_back(arguments[valueAt]);
                invocation.keyArguments.insert(invocation.keyArguments.end(),
                                               arguments.begin() + static_cast<std::ptrdiff_t>(i),
                                               arguments.begin() + static_cast<std::ptrdiff_t>(valueAt) + 1);
                i = valueAt;
                continue;
            }
            bypass(std::format("unsupported option -Xclang {}", option));
            i = at;
            continue;
        }
        if (argument == "-MMD") {
            wantsDepfile                    = true;
            invocation.systemHeadersOmitted = true;
            continue;
        }
        if (bypassExact.contains(argument) || (clang && clangBypassExact.contains(argument))) {
            bypass(std::format("unsupported option {}", argument));
            continue;
        }
        // An option recognised by its prefix is counted under the prefix: its value is often a path.
        const auto prefixed = [&](std::span<const std::string_view> prefixes) -> std::optional<std::string_view> {
            for (const auto prefix : prefixes) {
                if (argument.starts_with(prefix)) {
                    return prefix;
                }
            }
            return std::nullopt;
        };
        if (const auto found = prefixed(bypassPrefix)) {
            bypass(std::format("unsupported option {}*", *found), argument);
            continue;
        }
        if (const auto found = prefixed(clangBypassPrefix); clang && found) {
            bypass(std::format("unsupported option {}*", *found), argument);
            continue;
        }
        if (argument == "-c" || (clang && argument == "--precompile")) {
            compileOnly           = true;
            invocation.precompile = invocation.precompile || argument == "--precompile";
            invocation.keyArguments.push_back(argument);
        } else if (argument == "-MD") {
            wantsDepfile = true;
        } else if (const auto depfile = value("-MF")) {
            invocation.depfile = *depfile;
        } else if (const auto target = value("-MT")) {
            // Every -MT and -MQ adds a target; -MQ quotes the characters special to make.
            invocation.depTarget += (invocation.depTarget.empty() ? "" : " ") + *target;
        } else if (const auto quoted = value("-MQ")) {
            invocation.depTarget += (invocation.depTarget.empty() ? "" : " ") + detail::makeEscape(*quoted);
        } else if (const auto object = value("-o")) {
            invocation.object = *object;
        } else if (clang && argument.starts_with("-fmodule-output=")) {
            if (!invocation.moduleOutput.empty()) {
                bypass("several -fmodule-output");
            }
            invocation.moduleOutput = argument.substr(std::string_view{"-fmodule-output="}.size());
            invocation.keyArguments.emplace_back("-fmodule-output=<bmi>");
        } else if (clang && argument.starts_with("-fmodule-file=")) {
            // The named form designates a module by its name. Without a name, Clang loads the file
            // whatever it holds, as it does a header unit: it is designated by its path.
            const std::string_view value  = std::string_view{argument}.substr(std::string_view{"-fmodule-file="}.size());
            const auto             equals = value.find('=');
            if (equals == std::string_view::npos && !value.empty()) {
                invocation.moduleFiles[std::string{value}] = value;
                invocation.unnamedModuleFiles.emplace_back(value);
                invocation.keyArguments.push_back(argument);
                continue;
            }
            if (equals == std::string_view::npos || equals == 0 || equals + 1 == value.size()) {
                bypass("-fmodule-file without a module name");
                continue;
            }
            const std::string name{value.substr(0, equals)};
            invocation.moduleFiles[name] = value.substr(equals + 1);
            invocation.keyArguments.push_back(std::format("-fmodule-file={}=<bmi>", name));
        } else if (gcc && argument.starts_with("-fmodule-mapper=")) {
            if (!invocation.moduleMap.empty()) {
                bypass("several -fmodule-mapper");
            }
            invocation.moduleMap = argument.substr(std::string_view{"-fmodule-mapper="}.size());
            invocation.keyArguments.emplace_back("-fmodule-mapper=<modmap>");
        } else if ((gcc || clang) && (argument == "-fmodule-header" || argument.starts_with("-fmodule-header="))) {
            // Clang writes the BMI as the output of the command, as --precompile does; GCC writes
            // it where the module map says.
            invocation.headerUnit = true;
            invocation.moduleOnly = gcc;
            invocation.precompile = invocation.precompile || clang;
            compileOnly           = compileOnly || clang;
            invocation.keyArguments.push_back(argument);
        } else if (gcc && argument == "-fmodule-only") {
            invocation.moduleOnly = true;
            invocation.keyArguments.push_back(argument);
        } else if (gcc && argument.starts_with("-fdeps-format=")) {
            invocation.makeModuleRules = false;
            invocation.keyArguments.push_back(argument);
        } else if (separateValue.contains(argument)) {
            invocation.keyArguments.push_back(argument);
            if (i + 1 < arguments.size()) {
                if (argument == "-x") {
                    explicitLanguage = true;
                    language         = arguments[i + 1];
                }
                if (std::ranges::contains(includeOptions, std::string_view{argument})) {
                    invocation.includeDirectories.push_back(arguments[i + 1]);
                    if (argument == "-I" || argument == "-iquote") {
                        invocation.userIncludeDirectories.push_back(arguments[i + 1]);
                    }
                }
                if (argument == "-D") {
                    invocation.macroDefinitions.push_back(arguments[i + 1]);
                }
                if (argument == "-include") {
                    invocation.forcedIncludes.push_back(arguments[i + 1]);
                }
                invocation.keyArguments.push_back(arguments[++i]);
            }
        } else if (argument.front() == '-') {
            if (argument.starts_with("-D") && argument.size() > 2) {
                invocation.macroDefinitions.push_back(argument.substr(2));
            }
            // -Idir, -isystemdir…: the directory is joined to the option.
            for (const auto option : includeOptions) {
                if (argument.starts_with(option) && argument.size() > option.size()) {
                    invocation.includeDirectories.push_back(argument.substr(option.size()));
                    if (option == "-I" || option == "-iquote") {
                        invocation.userIncludeDirectories.push_back(argument.substr(option.size()));
                    }
                    break;
                }
            }
            invocation.keyArguments.push_back(argument);
        } else if (argument.front() == '@') {
            bypass("unreadable response file", argument);
        } else if (clang && fs::path{argument}.extension() == ".pcm") {
            sources.push_back(argument);
            invocation.sourceIsBmi = true;
            invocation.keyArguments.push_back(argument);
        } else if (explicitLanguage || sourceExtensions.contains(fs::path{argument}.extension().string())) {
            sources.push_back(argument);
            invocation.keyArguments.push_back(argument);
        } else if ((gcc || clang) && headerExtensions.contains(fs::path{argument}.extension().string())) {
            // A header is a source only for -fmodule-header, which may come later. It keeps its place
            // in the key: -x applies to the inputs that follow it.
            headers.push_back(argument);
            invocation.keyArguments.push_back(argument);
        } else {
            bypass("unrecognised argument", argument);
        }
    }
    if (invocation.headerUnit) {
        std::ranges::copy(headers, std::back_inserter(sources));
    } else if (!headers.empty()) {
        bypass("unrecognised argument", headers.front());
    }

    if (!compileOnly) {
        bypass("not a compilation (-c missing)");
    }
    // --precompile writes a BMI only for a module interface; for another source Clang prints the
    // preprocessed text, and writes nothing that could be cached.
    static const std::set<std::string_view> interfaceExtensions{".cppm", ".ccm", ".cxxm", ".c++m", ".ixx", ".mpp", ".mxx"};
    if (invocation.precompile && !invocation.headerUnit && sources.size() == 1 && language != "c++-module"
        && !interfaceExtensions.contains(fs::path{sources.front()}.extension().string())) {
        bypass("--precompile of a source that is not a module interface", sources.front());
    }
    // Clang writes no dependency file when it compiles a BMI, and leaves one that is there as it is.
    if (invocation.sourceIsBmi && wantsDepfile) {
        bypass("dependency file requested for a BMI, which Clang does not write");
    }
    // A Clang precompiled header records the dates of the headers it holds, and Clang refuses it
    // when they differ: restored from the cache into a new checkout, it would make every unit that
    // uses it fail. Only one made with -fno-pch-timestamp is cached.
    invocation.writesPrecompiledHeader = emitsPrecompiledHeader || (language.ends_with("-header") && !invocation.headerUnit);
    if (clang && invocation.writesPrecompiledHeader && timestampedPrecompiledHeader) {
        bypass("Clang precompiled header without -fno-pch-timestamp");
    }
    if (sources.size() != 1) {
        bypass(sources.empty() ? "no source file" : "several source files", std::format("{} source files", sources.size()));
    } else {
        invocation.source = sources.front();
    }
    if (!invocation.passthrough) {
        if (invocation.object.empty()) {
            invocation.object = fs::path{invocation.source}.filename().replace_extension(invocation.precompile ? ".pcm" : ".o").string();
        }
        if (wantsDepfile && invocation.depfile.empty()) {
            invocation.depfile = fs::path{invocation.object}.replace_extension(".d").string();
        }
        if (!wantsDepfile) {
            invocation.depfile.clear();
        }
        if (invocation.depTarget.empty()) {
            invocation.depTarget = detail::makeEscape(invocation.object);
        }
        // A program (`|`), the standard streams or other descriptors (`<`), a local socket (`=`), a
        // file with an identifier (`?`), or a TCP socket (`host:port`): docs/usage.md, "GCC module
        // mappers", says why only a plain file is read.
        const std::string_view mapper = invocation.moduleMap;
        const auto             colon  = mapper.rfind(':');
        const bool             tcp    = colon != std::string_view::npos && colon + 1 < mapper.size() && !mapper.substr(0, colon).contains('/')
                         && std::ranges::all_of(mapper.substr(colon + 1),
                                                [](char c) {
                                                    return c >= '0' && c <= '9';
                                                })
                         // GCC reads a port of 0 as part of a file name.
                         && mapper.substr(colon + 1).find_first_not_of('0') != std::string_view::npos;
        if (!mapper.empty() && (mapper.find_first_of("|<=?") != std::string_view::npos || tcp)) {
            bypass("-fmodule-mapper is not a file", invocation.moduleMap);
        }
    }
    return invocation;
}

// Parses an MSVC (cl.exe) command. Options start with `/` or `-`; both spellings give the same key.
// `clangCl`: the command is clang-cl's, which takes cl's options but has no modules of its own, no
// /sourceDependencies, and writes /Zi debug information in the object, as /Z7 does.
Invocation parseMsvc(const std::vector<std::string>& arguments, bool clangCl = false) {
    // Options whose value is the following argument.
    static const std::set<std::string_view> separateValue{"I", "D", "U", "FI", "external:I", "imsvc", "wd", "we", "wo"};
    // Options that add an output, change what is compiled, or look files up implicitly.
    static const std::set<std::string_view>
        bypassExact{"E", "EP", "P", "Zi", "ZI", "Zs", "link", "translateInclude", "ifcSearchDir", "showResolvedHeader", "?", "help", "HELP", "ifcOnly"};
    static const std::array<std::string_view, 12> bypassPrefix{"FA", "Fa", "FR", "Fr", "Fe", "Fm", "Fi", "doc", "sourceDependencies:", "analyze", "clr", "Fx"};

    Invocation               invocation;
    bool                     compileOnly = false;
    std::vector<std::string> sources;
    const bool               scans = std::ranges::any_of(arguments, [](const std::string& argument) {
        return argument == "/scanDependencies" || argument == "-scanDependencies";
    });

    const auto bypass = [&](std::string category, std::string detail = {}) {
        if (!invocation.passthrough) {
            invocation.passthrough = Reason{std::move(category), std::move(detail)};
        }
    };

    for (std::size_t i = 0; i < arguments.size(); ++i) {
        const std::string& argument = arguments[i];
        if (argument.empty()) {
            continue;
        }
        if (argument.front() == '@') {
            bypass("unreadable response file", argument);
            continue;
        }
        invocation.trigraphs = invocation.trigraphs || enablesTrigraphs(argument);
        if (argument.front() != '/' && argument.front() != '-') {
            sources.push_back(argument);
            invocation.keyArguments.push_back(argument);
            continue;
        }
        const std::string_view option = std::string_view{argument}.substr(1);
        const auto             next   = [&]() -> std::string {
            if (i + 1 < arguments.size()) {
                return arguments[++i];
            }
            bypass(std::format("option {} without a value", argument));
            return {};
        };
        // Value of an option written "/Fovalue", "/Fo:value" or "/Fo: value".
        const auto joined = [&](std::string_view name) -> std::string {
            std::string_view value = option.substr(name.size());
            if (value.starts_with(':')) {
                value.remove_prefix(1);
            }
            return value.empty() ? next() : std::string{value};
        };

        if (clangCl) {
            // clang-cl writes /Zi debug information in the object, as /Z7 does: there is no PDB
            // shared between compilations.
            if (option == "Zi") {
                invocation.keyArguments.emplace_back("/Zi");
                continue;
            }
            // Clang's own -f options can name files to read, such as a profile, which the key would
            // not follow; cl's /fp: and /favor: are the only ones of that letter kept.
            if (option.starts_with('f') && !option.starts_with("fp:") && !option.starts_with("favor:")) {
                bypass("unsupported option /f* for clang-cl", argument);
                continue;
            }
            if (option == "imsvc" && i + 1 < arguments.size()) {
                invocation.includeDirectories.push_back(arguments[i + 1]);
            }
            static const std::set<std::string_view> clangClBypass{"interface", "internalPartition", "ifcOutput", "reference", "sourceDependencies", "Xclang"};
            if (option.starts_with("Yc") || option.starts_with("Yu")) {
                bypass("unsupported option /Y* for clang-cl", argument);
                continue;
            }
            if (clangClBypass.contains(option) || option.starts_with("clang:")) {
                bypass(std::format("unsupported option /{}{} for clang-cl",
                                   option.starts_with("clang:") ? "clang:" : option,
                                   option.starts_with("clang:") ? "*" : ""),
                       argument);
                continue;
            }
        }
        const auto prefix = std::ranges::find_if(bypassPrefix, [&](std::string_view candidate) {
            return option.starts_with(candidate);
        });
        // A configuration file of Clang's supplies options the key would not see.
        if (clangCl && (argument.starts_with("--config") || argument.starts_with("/config"))) {
            bypass("unsupported option --config for clang-cl", argument);
            continue;
        }
        if (clangCl && (option.starts_with("vfsoverlay") || option.starts_with("ivfsoverlay"))) {
            bypass("unsupported option /vfsoverlay for clang-cl", argument);
            continue;
        }
        // /external:env:VAR adds the directories of an environment variable, which the key would not
        // follow.
        if (option.starts_with("external:env:")) {
            bypass("unsupported option /external:env:*", argument);
            continue;
        }
        // A scan writes no PDB: what CMake's Debug builds add changes only what it preprocesses.
        // It is then an option like any other, kept in the key.
        const bool harmless = scans && !clangCl && (option == "Zi" || option == "ZI");
        if (!harmless && bypassExact.contains(option)) {
            bypass(std::format("unsupported option /{}", option));
        } else if (prefix != bypassPrefix.end()) {
            bypass(std::format("unsupported option /{}*", *prefix), argument);
        } else if (option == "c") {
            compileOnly = true;
            invocation.keyArguments.emplace_back("/c");
        } else if (option.starts_with("MP") && std::ranges::all_of(option.substr(2), [](char c) {
                       return c >= '0' && c <= '9';
                   })) {
            // /MP compiles several sources in parallel, and changes nothing for a single one: a
            // command with several sources is passed through anyway. It stays in the key: with some
            // options, such as /showIncludes, MSVC warns that it ignores it.
            invocation.keyArguments.push_back(std::format("/{}", option));
        } else if (option == "sourceDependencies") {
            // The report the command asks for; cppmcache reads it, and writes it on a hit.
            invocation.depfile = next();
            if (invocation.depfile.ends_with('/') || invocation.depfile.ends_with('\\')) {
                bypass("/sourceDependencies naming a directory", invocation.depfile);
            }
        } else if (!clangCl && option == "scanDependencies") {
            // The scan of a unit, which compiles nothing and names the object it is for.
            invocation.scan       = Scan::msvc;
            invocation.scanOutput = next();
            invocation.keyArguments.emplace_back("/scanDependencies");
            if (invocation.scanOutput == "-" || invocation.scanOutput.ends_with('/') || invocation.scanOutput.ends_with('\\')) {
                bypass("/scanDependencies not naming a file", invocation.scanOutput);
            }
        } else if (option.starts_with("Fo")) {
            invocation.object = joined("Fo");
        } else if (!clangCl && (option.starts_with("Yc") || option.starts_with("Yu"))) {
            // A precompiled header, made (/Yc) or used (/Yu), in the file /Fp names.
            (option.starts_with("Yc") ? invocation.createsMsvcPch : invocation.usesMsvcPch) = true;
            invocation.keyArguments.push_back(std::format("/{}", option));
        } else if (!clangCl && option.starts_with("Fp")) {
            // An output with /Yc, an input with /Yu: its path stays out of the key.
            invocation.msvcPch = joined("Fp");
        } else if (option.starts_with("Fd")) {
            // The PDB name only matters with /Zi, which is not cached.
            static_cast<void>(joined("Fd"));
        } else if (option == "ifcOutput") {
            if (!invocation.moduleOutput.empty()) {
                bypass("several /ifcOutput");
            }
            invocation.moduleOutput = next();
            invocation.keyArguments.emplace_back("/ifcOutput=<bmi>");
        } else if (!clangCl && option == "exportHeader") {
            // The source is a header, compiled into a header unit whose BMI is the /ifcOutput.
            invocation.headerUnit = true;
            invocation.keyArguments.emplace_back("/exportHeader");
        } else if (!clangCl && (option == "headerUnit" || option == "headerUnit:quote" || option == "headerUnit:angle")) {
            // A header unit, given as header=BMI: designated by the header as written.
            const std::string value  = next();
            const auto        equals = value.rfind('=');
            if (equals == std::string::npos || equals == 0 || equals + 1 == value.size()) {
                bypass("/headerUnit without a header", value);
                continue;
            }
            const std::string name       = value.substr(0, equals);
            invocation.moduleFiles[name] = value.substr(equals + 1);
            invocation.unnamedModuleFiles.push_back(name);
            invocation.keyArguments.push_back(std::format("/{}={}=<bmi>", option, name));
        } else if (option == "reference") {
            // Only the named form is accepted: the key designates a module by its name.
            const std::string value  = next();
            const auto        equals = value.find('=');
            if (equals == std::string::npos || equals == 0 || equals + 1 == value.size()) {
                bypass("/reference without a module name");
                continue;
            }
            const std::string name       = value.substr(0, equals);
            invocation.moduleFiles[name] = value.substr(equals + 1);
            invocation.keyArguments.push_back(std::format("/reference={}=<bmi>", name));
        } else if (option == "Tp" || option == "Tc") {
            const std::string source = next();
            sources.push_back(source);
            invocation.keyArguments.push_back(std::format("/{}", option));
            invocation.keyArguments.push_back(source);
        } else if (separateValue.contains(option)) {
            const std::string value = next();
            if (option == "I" || option == "external:I") {
                invocation.includeDirectories.push_back(value);
            } else if (option == "D") {
                invocation.macroDefinitions.push_back(value);
            }
            invocation.keyArguments.push_back(std::format("/{}", option));
            invocation.keyArguments.push_back(value);
        } else {
            // /Idir and /external:Idir: the directory is joined to the option.
            if (option.starts_with("external:I") && option.size() > 10) {
                invocation.includeDirectories.emplace_back(option.substr(10));
            } else if (option.starts_with("I") && option.size() > 1) {
                invocation.includeDirectories.emplace_back(option.substr(1));
            } else if (option.starts_with("D") && option.size() > 1) {
                invocation.macroDefinitions.emplace_back(option.substr(1));
            }
            // clang-cl reads `-g` as Clang's option and `/g` as a file: its options keep the spelling
            // they were given, which the probe of the search path passes on.
            invocation.keyArguments.push_back(clangCl ? argument : std::format("/{}", option));
        }
    }

    if (!compileOnly && invocation.scan != Scan::msvc) {
        bypass("not a compilation (/c missing)");
    }
    // clang-cl has no such option: the scan would be taken for a compilation.
    if (clangCl && scans) {
        bypass("unsupported option /scanDependencies for clang-cl");
    }
    // Without /ifcOutput, MSVC writes the BMI of a header unit under a name of its own.
    if (invocation.headerUnit && invocation.moduleOutput.empty()) {
        bypass("/exportHeader without /ifcOutput");
    }
    if (invocation.createsMsvcPch && invocation.usesMsvcPch) {
        bypass("both /Yc and /Yu");
    }
    if ((invocation.createsMsvcPch || invocation.usesMsvcPch) && invocation.msvcPch.empty()) {
        bypass("precompiled header without /Fp");
    }
    if (invocation.msvcPch.ends_with('/') || invocation.msvcPch.ends_with('\\')) {
        bypass("/Fp naming a directory", invocation.msvcPch);
    }
    if (!invocation.createsMsvcPch && !invocation.usesMsvcPch) {
        invocation.msvcPch.clear();
    }
    if (sources.size() != 1) {
        bypass(sources.empty() ? "no source file" : "several source files", std::format("{} source files", sources.size()));
    } else {
        invocation.source = sources.front();
    }
    if (!invocation.passthrough) {
        // Both separators are valid on Windows; the name is taken apart by hand so that the result
        // does not depend on the platform cppmcache itself runs on.
        const auto  separator   = invocation.source.find_last_of("/\\");
        std::string defaultName = separator == std::string::npos ? invocation.source : invocation.source.substr(separator + 1);
        if (const auto dot = defaultName.rfind('.'); dot != std::string::npos && dot != 0) {
            defaultName.resize(dot);
        }
        defaultName += ".obj";
        if (invocation.object.empty()) {
            invocation.object = defaultName;
        } else if (invocation.object.ends_with('/') || invocation.object.ends_with('\\')) {
            // /Fo naming a directory: the object takes the name of the source.
            invocation.object += defaultName;
        }
    }
    return invocation;
}

// Module name → BMI path table, read from a GCC mapping file.
struct ModuleMap {
    std::map<std::string, std::string> files;
    bool                               headerUnits = false;
};

// Whether a module name in a GCC module map is a header unit's: the path of its header, which
// starts with `/` or `.`, or is quoted or bracketed.
bool isHeaderUnitName(std::string_view name) {
    return !name.empty() && (name.front() == '.' || name.front() == '<' || name.front() == '"' || name.contains('/') || name.contains('\\'));
}

// GCC format: one "name path" line per module; "$root directory" prefixes the relative paths.
ModuleMap parseGccModuleMap(std::string_view text) {
    ModuleMap map;
    fs::path  root;
    for (const auto lineRange : std::views::split(text, '\n')) {
        std::string_view line{lineRange.begin(), lineRange.end()};
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) {
            line.remove_suffix(1);
        }
        const auto space = line.find_first_of(" \t");
        if (line.empty() || space == std::string_view::npos) {
            continue;
        }
        const std::string_view name = line.substr(0, space);
        std::string_view       file = line.substr(space + 1);
        while (!file.empty() && (file.front() == ' ' || file.front() == '\t')) {
            file.remove_prefix(1);
        }
        if (name == "$root") {
            root = file;
            continue;
        }
        if (name.front() == '/' || name.front() == '.' || name.front() == '<' || name.front() == '"') {
            map.headerUnits = true;
        }
        const fs::path path{file};
        const fs::path resolved      = (path.is_absolute() || root.empty() || root == ".") ? path : root / path;
        map.files[std::string{name}] = resolved.generic_string();
    }
    return map;
}

// Useful content of a make-format dependency file written by GCC.
struct DepInfo {
    std::vector<std::string> prerequisites;        // files read to produce the object, in order
    std::vector<std::string> provides;             // modules provided by the translation unit
    std::vector<std::string> imports;              // modules imported directly
    bool                     headerUnits = false;  // the unit imports header units that cannot be followed
    // MSVC: the header units imported, as (header, BMI) pairs, when the report says which BMI.
    std::vector<std::pair<std::string, std::string>> headerUnitImports;
};

namespace detail {

constexpr std::string_view moduleSuffix = ".c++-module";

std::vector<std::string> makeWords(std::string_view text) {
    std::vector<std::string> words;
    std::string              current;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '\\' && i + 1 < text.size() && (text[i + 1] == ' ' || text[i + 1] == '#' || text[i + 1] == '\\')) {
            current.push_back(text[++i]);
        } else if (c == '$' && i + 1 < text.size() && text[i + 1] == '$') {
            current.push_back('$');
            ++i;
        } else if (c == ' ' || c == '\t') {
            if (!current.empty()) {
                words.push_back(std::move(current));
                current.clear();
            }
        } else {
            current.push_back(c);
        }
    }
    if (!current.empty()) {
        words.push_back(std::move(current));
    }
    return words;
}

void appendUnique(std::vector<std::string>& values, std::string value) {
    if (!std::ranges::contains(values, value)) {
        values.push_back(std::move(value));
    }
}

std::string makeEscape(std::string_view text) {
    std::string escaped;
    for (const char c : text) {
        if (c == ' ' || c == '#') {
            escaped.push_back('\\');
        } else if (c == '$') {
            escaped.push_back('$');
        }
        escaped.push_back(c);
    }
    return escaped;
}

}  // namespace detail

DepInfo parseDepfile(std::string_view text) {
    // Joining of continuation lines.
    std::string joined;
    joined.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\\' && i + 1 < text.size() && text[i + 1] == '\n') {
            joined.push_back(' ');
            ++i;
        } else if (text[i] == '\\' && i + 2 < text.size() && text[i + 1] == '\r' && text[i + 2] == '\n') {
            joined.push_back(' ');
            i += 2;
        } else if (text[i] != '\r') {
            joined.push_back(text[i]);
        }
    }

    DepInfo info;
    for (const auto lineRange : std::views::split(std::string_view{joined}, '\n')) {
        const std::string_view line{lineRange.begin(), lineRange.end()};
        if (const auto assignment = line.find("+="); assignment != std::string_view::npos) {
            if (line.substr(0, assignment).contains("CXX_IMPORTS")) {
                for (auto& word : detail::makeWords(line.substr(assignment + 2))) {
                    if (word.ends_with(detail::moduleSuffix)) {
                        word.resize(word.size() - detail::moduleSuffix.size());
                        detail::appendUnique(info.imports, std::move(word));
                    }
                }
            }
            continue;
        }
        // The separator is the first ":" followed by whitespace, by "|" or by the end of the line; this
        // rules out the colon of a Windows drive letter.
        std::size_t separator = std::string_view::npos;
        for (std::size_t i = 0; i < line.size(); ++i) {
            if (line[i] == ':' && (i + 1 == line.size() || line[i + 1] == ' ' || line[i + 1] == '\t' || line[i + 1] == '|')) {
                separator = i;
                break;
            }
        }
        if (separator == std::string_view::npos) {
            continue;
        }
        const auto             targets = detail::makeWords(line.substr(0, separator));
        const std::string_view rest    = line.substr(separator + 1);
        if (targets.empty() || targets.front() == ".PHONY" || rest.starts_with('|')) {
            continue;
        }
        if (targets.front().ends_with(detail::moduleSuffix)) {
            std::string name = targets.front();
            name.resize(name.size() - detail::moduleSuffix.size());
            detail::appendUnique(info.provides, std::move(name));
            continue;
        }
        for (auto& word : detail::makeWords(rest)) {
            if (word.ends_with(detail::moduleSuffix)) {
                word.resize(word.size() - detail::moduleSuffix.size());
                detail::appendUnique(info.imports, std::move(word));
            } else {
                detail::appendUnique(info.prerequisites, std::move(word));
            }
        }
    }
    return info;
}

// Rewrites a dependency file in GCC's format, for the paths of the current command.
// `target` is the target list as it is written, escaped for make. `providedFiles` and `imports` are
// (module name, BMI path) pairs.
std::string renderDepfile(std::string_view                                        target,
                          const std::vector<std::string>&                         prerequisites,
                          const std::vector<std::pair<std::string, std::string>>& providedFiles,
                          const std::vector<std::string>&                         imports,
                          bool                                                    phonyTargets = false) {
    const std::string escapedTarget{target};
    // Like GCC, a unit that provides a module declares its BMIs as targets alongside the object.
    std::string out = escapedTarget;
    for (const auto& [name, file] : providedFiles) {
        out += " " + detail::makeEscape(file);
    }
    out += ":";
    for (const auto& prerequisite : prerequisites) {
        out += " \\\n " + detail::makeEscape(prerequisite);
    }
    out += "\n";
    for (const auto& [name, file] : providedFiles) {
        const std::string escapedFile = detail::makeEscape(file);
        out                          += std::format("{0}{1}: {2}\n.PHONY: {0}{1}\n{2}:| {3}\n", name, detail::moduleSuffix, escapedFile, escapedTarget);
    }
    for (const auto& name : imports) {
        out += std::format("{}: {}{}\n", escapedTarget, name, detail::moduleSuffix);
    }
    for (const auto& name : imports) {
        out += std::format("CXX_IMPORTS += {}{}\n", name, detail::moduleSuffix);
    }
    // -MP, as GCC writes it: an empty rule for every prerequisite but the first, the source, so
    // that a removed header does not stop make.
    if (phonyTargets) {
        for (const auto& prerequisite : prerequisites | std::views::drop(1)) {
            out += std::format("{}:\n", detail::makeEscape(prerequisite));
        }
    }
    return out;
}

// A path in the form two spellings of the same file compare equal in. Windows file names are not
// case-sensitive, and MSVC reports the files it read in lower case, with backslashes.
fs::path comparablePath(const fs::path& original) {
    // Most paths are in that form already, and making one normal costs more than telling so: a unit asks it of
    // tens of thousands. A component that starts with a dot is left to the full treatment.
    const auto& written = original.native();
    bool        settled = !written.empty();
    for (std::size_t i = 0; settled && i < written.size(); ++i) {
        const auto c = written[i];
        settled      = c != '\\' && (c != '/' || (i + 1 < written.size() && written[i + 1] != '/' && written[i + 1] != '.'));
#ifdef _WIN32
        settled = settled && !(c >= 'A' && c <= 'Z');
#endif
    }
    if (settled && written[0] != '.') {
        return original;
    }
#ifdef _WIN32
    std::string text = original.lexically_normal().generic_string();
    std::ranges::transform(text, text.begin(), [](char c) {
        return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    });
    return fs::path{text};
#else
    return original.lexically_normal();
#endif
}

// Header shadowing. A recorded header can be hidden by a file created later, earlier in the search
// order: `#include <vulkan/vulkan.h>` then finds the new file, although every file the previous
// compilation read is unchanged. The functions below work out where such a file would have to be,
// so that a manifest entry can be refused when one has appeared.

// The directories searched for included files, in order: for `#include "…"` first, then for both forms.
struct SearchPath {
    std::vector<std::string> quote;
    std::vector<std::string> angle;
};

// Reads the search path GCC and Clang print with -v. The two headings contain `#include "..."` and
// `#include <...>` in every locale; each directory is on a line of its own, after one space.
std::optional<SearchPath> parseSearchPath(std::string_view verboseOutput) {
    enum class Section { before, quote, angle, done };
    SearchPath path;
    Section    section = Section::before;
    for (const auto lineRange : std::views::split(verboseOutput, '\n')) {
        std::string_view line{lineRange.begin(), lineRange.end()};
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        if (section == Section::before) {
            if (line.contains("#include \"...\"")) {
                section = Section::quote;
            }
        } else if (section == Section::quote && line.contains("#include <...>")) {
            section = Section::angle;
        } else if (section == Section::quote || section == Section::angle) {
            if (!line.starts_with(' ')) {
                if (section == Section::angle) {
                    section = Section::done;
                    break;
                }
                continue;
            }
            line.remove_prefix(1);
            // macOS frameworks are searched differently and are listed with a remark.
            if (line.ends_with(')')) {
                continue;
            }
            (section == Section::quote ? path.quote : path.angle).emplace_back(line);
        }
    }
    if (section != Section::done) {
        return std::nullopt;
    }
    return path;
}

// MSVC searches the /I directories in order, then those of the INCLUDE environment variable.
SearchPath msvcSearchPath(const std::vector<std::string>& includeDirectories, std::string_view includeVariable) {
    SearchPath path;
    path.angle = includeDirectories;
    for (const auto part : std::views::split(includeVariable, ';')) {
        if (!part.empty()) {
            path.angle.emplace_back(part.begin(), part.end());
        }
    }
    return path;
}

// Arguments of the command that asks GCC or Clang for its search path: the options of the
// compilation, without its source, its outputs and its module options, preprocessing `emptySource`.
std::vector<std::string> searchPathProbe(const Invocation& invocation, const std::string& emptySource, bool clangCl = false) {
    std::vector<std::string> probe;
    // C++ unless the source is plainly C; an explicit -x overrides the guess.
    bool cplusplus = fs::path{invocation.source}.extension() != ".c";
    if (clangCl) {
        // clang-cl takes cl's options and Clang's -v. /TP and /Tp make any source C++, /TC and /Tc C.
        for (const auto& argument : invocation.keyArguments) {
            if (argument == "/TP" || argument == "/Tp") {
                cplusplus = true;
            } else if (argument == "/TC" || argument == "/Tc") {
                cplusplus = false;
            }
        }
        for (const auto& argument : invocation.keyArguments) {
            if (argument != "/c" && argument != invocation.source && argument != "/Tp" && argument != "/Tc") {
                probe.push_back(argument);
            }
        }
        // `--` ends the options: on macOS, the temporary file's path starts with /Users, which
        // clang-cl would read as /U.
        probe.insert(probe.end(), {"/E", "-v", cplusplus ? "/TP" : "/TC", "--", emptySource});
        return probe;
    }
    for (std::size_t i = 0; i < invocation.keyArguments.size(); ++i) {
        const std::string& argument = invocation.keyArguments[i];
        if (argument == "-x" && i + 1 < invocation.keyArguments.size()) {
            cplusplus = invocation.keyArguments[++i].starts_with("c++");
            continue;
        }
        if (argument == "-c" || argument == "-E" || argument == "--precompile" || argument == invocation.source || argument.starts_with("-fmodule")
            || argument.starts_with("-fdeps-")) {
            continue;
        }
        probe.push_back(argument);
    }
    probe.insert(probe.end(), {"-E", "-v", "-x", cplusplus ? "c++" : "c", emptySource});
    return probe;
}

// Whether an option asks for the processor of the machine that compiles. The key holds the text of
// the options, which says nothing of that processor.
bool namesNativeProcessor(std::string_view argument) {
    return argument == "-march=native" || argument == "-mtune=native" || argument == "-mcpu=native";
}

// Arguments of the command that asks GCC or Clang what the native options of a compilation stand
// for: its machine options, which `-###` expands without running the compiler proper.
std::vector<std::string> nativeProcessorProbe(const Invocation& invocation, const std::string& emptySource) {
    std::vector<std::string> probe;
    for (const auto& argument : invocation.keyArguments) {
        // -mllvm takes a value that this command would not pass on.
        if (argument.starts_with("-m") && argument != "-mllvm") {
            probe.push_back(argument);
        }
    }
    probe.insert(probe.end(), {"-###", "-x", "c++", "-c", emptySource});
    return probe;
}

// What the report of `-###` says about the machine options the compiler passes to its compiler
// proper: for GCC the `-m` options and `--param`s of the `cc1plus` line, for Clang the target CPU,
// the tuning and the features of the `-cc1` line. They are sorted, so that the same processor
// always gives the same text. Nothing if the report holds no processor, which a compiler that is
// not what it seems to be, or a driver that does not know the option, would give.
std::optional<std::string> nativeProcessorOf(std::string_view report) {
    std::set<std::string> found;
    bool                  processor = false;
    for (const auto line : std::views::split(report, '\n')) {
        const auto tokens = splitResponse(std::string_view{line.begin(), line.end()});
        const bool clang  = std::ranges::contains(tokens, "-cc1");
        const bool gcc    = std::ranges::any_of(tokens, [](const std::string& token) {
            const std::string name = fs::path{token}.stem().string();
            return name == "cc1plus" || name == "cc1";
        });
        if (!clang && !gcc) {
            continue;
        }
        for (std::size_t i = 0; i < tokens.size(); ++i) {
            const std::string& token = tokens[i];
            if (clang && (token == "-target-cpu" || token == "-tune-cpu" || token == "-target-feature" || token == "-target-abi") && i + 1 < tokens.size()) {
                found.insert(token + " " + tokens[++i]);
                processor = processor || token == "-target-cpu";
            } else if (gcc && token == "--param" && i + 1 < tokens.size()) {
                found.insert(token + " " + tokens[++i]);
            } else if (gcc && token.starts_with("-m")) {
                found.insert(token);
                processor = processor || token.starts_with("-march=") || token.starts_with("-mcpu=") || token.starts_with("-mtune=");
            }
        }
    }
    if (!processor) {
        return std::nullopt;
    }
    std::string text;
    for (const auto& item : found) {
        text += item + "\n";
    }
    return text;
}

// Where a file would have to be created to be found in place of one of `dependencies`. For each
// dependency and each search directory that contains it, the name it was presumably included by is
// its path relative to that directory; the same name in a directory searched earlier, or beside a
// file of the project that may include it with quotes, would shadow it.
//
// The name an include directive used is not known, so every directory that contains the file gives
// a hypothesis. A candidate that already exists and did not win is harmless: the caller records
// which ones existed when the entry was made, and only a new one invalidates it.
//
// `probedNames` are the header names tested with `__has_include` or `__has_include_next`. A test that
// failed read no file, so nothing among `dependencies` says where its header would be: it would be
// found wherever its name resolves in any searched or project directory, and every such place is a
// candidate. That is wider than the compiler's own lookup for the form written, never narrower.
std::vector<std::string> shadowCandidates(const SearchPath&               searchPath,
                                          const std::vector<std::string>& userDirectories,
                                          const fs::path&                 cwd,
                                          const std::string&              source,
                                          const std::vector<std::string>& dependencies,
                                          const std::vector<std::string>& probedNames    = {},
                                          const std::vector<std::string>& quotedNames    = {},
                                          std::set<std::string>*          testedPlaces   = nullptr,
                                          bool*                           resolvedOnDisk = nullptr) {
    // Every path is made comparable first: on Windows the compiler's report and the command line
    // do not spell a directory the same way.
    const auto absolute = [&](const std::string& path) {
        const fs::path candidate{path};
        return comparablePath(candidate.is_absolute() ? candidate : cwd / candidate);
    };
    // Path of `file` relative to `directory`, if it lies under it. Both are normal, so the text of
    // the directory must begin the file's: that cheap test rules out most pairs, of which there are
    // thousands with a large project.
    const auto under = [](const fs::path& file, const fs::path& directory) -> std::optional<fs::path> {
        if (!file.native().starts_with(directory.native())) {
            return std::nullopt;
        }
        const fs::path relative = file.lexically_relative(directory);
        if (relative.empty() || relative == "." || *relative.begin() == "..") {
            return std::nullopt;
        }
        return relative;
    };

    std::vector<fs::path> ordered;
    for (const auto& directory : searchPath.quote) {
        ordered.push_back(absolute(directory));
    }
    for (const auto& directory : searchPath.angle) {
        ordered.push_back(absolute(directory));
    }
    std::vector<fs::path> user;
    for (const auto& directory : userDirectories) {
        user.push_back(absolute(directory));
    }
    const auto inUserDirectory = [&](const fs::path& file) {
        return std::ranges::any_of(user, [&](const fs::path& directory) {
            return under(file, directory).has_value();
        });
    };

    // Directories of the project's own files: a quoted include is looked up beside its includer
    // before anywhere else. A header of the toolchain is not a file of the project.
    std::vector<fs::path> includerDirectories{absolute(source).parent_path()};
    std::vector<fs::path> files;
    for (const auto& dependency : dependencies) {
        const fs::path file = absolute(dependency);
        files.push_back(file);
        const bool searched = std::ranges::any_of(ordered, [&](const fs::path& directory) {
            return under(file, directory).has_value();
        });
        if ((!searched || inUserDirectory(file)) && !std::ranges::contains(includerDirectories, file.parent_path())) {
            includerDirectories.push_back(file.parent_path());
        }
    }

    auto projectDirectories = user;
    for (const auto& directory : includerDirectories) {
        if (!std::ranges::contains(projectDirectories, directory)) {
            projectDirectories.push_back(directory);
        }
    }
    // The candidates beside the headers are tens of thousands: they are joined as text, which is what
    // `directory / name` gives for a normal directory and a name below it, at a fraction of the cost.
    const auto withSeparator = [](const fs::path& directory) {
        std::string text = directory.generic_string();
        if (!text.empty() && text.back() != '/') {
            text += '/';
        }
        return text;
    };
    std::vector<std::string> orderedText;
    for (const auto& directory : ordered) {
        orderedText.push_back(withSeparator(directory));
    }
    std::vector<std::string> includerText;
    for (const auto& directory : includerDirectories) {
        includerText.push_back(withSeparator(directory));
    }
    // Where a file of `parent` would be sought, if it was included from any project directory by its path
    // relative to any other: `<directory>/<path>`, made normal, with a separator at the end. Such a path climbs a number of
    // directories, then goes down: of thousands of pairs, few differ in both, and few directories in what
    // is left of them once climbed. The files of one directory have the same answer.
    std::map<std::string, std::set<std::string>> spelled;
    std::map<std::size_t, std::set<std::string>> climbed;  // the project directories without their last components
    const auto                                   above = [&](std::size_t levels) -> const std::set<std::string>& {
        const auto [known, fresh] = climbed.try_emplace(levels);
        if (fresh) {
            for (const auto& directory : projectDirectories) {
                std::string       text = withSeparator(directory);
                const std::size_t root = directory.root_path().generic_string().size();
                for (std::size_t level = 0; level < levels && text.size() > root; ++level) {
                    text.resize(std::max(root, text.rfind('/', text.size() - 2) + 1));  // nothing is above the root
                }
                known->second.insert(std::move(text));
            }
        }
        return known->second;
    };
    const auto spelledFrom = [&](const fs::path& parent) -> const std::set<std::string>& {
        const auto [known, fresh] = spelled.try_emplace(parent.generic_string());
        if (fresh) {
            std::set<std::pair<std::size_t, std::string>> paths;
            for (const auto& origin : projectDirectories) {
                const fs::path path = parent.lexically_relative(origin);
                if (path.empty() || path.is_absolute()) {
                    continue;  // on another drive
                }
                std::size_t levels = 0;
                std::string down;
                for (const auto& part : path) {
                    if (part == "..") {
                        ++levels;
                    } else if (part != ".") {
                        down += part.generic_string() + '/';
                    }
                }
                paths.emplace(levels, std::move(down));
            }
            for (const auto& [levels, down] : paths) {
                for (const auto& directory : above(levels)) {
                    known->second.insert(directory + down);
                }
            }
        }
        return known->second;
    };
    std::set<std::string> candidates;
    for (const auto& file : files) {
        const std::string fileText             = file.generic_string();
        bool              foundUnderSearchPath = false;
        for (std::size_t k = 0; k < ordered.size(); ++k) {
            const auto name = under(file, ordered[k]);
            if (!name) {
                continue;
            }
            foundUnderSearchPath = true;
            // `name` lies strictly under a directory, so it holds no `.` or `..`: joined to a normal
            // directory, it gives a normal path.
            const std::string nameText = name->generic_string();
            const auto        add      = [&](const std::string& directory) {
                if (std::string candidate = directory + nameText; candidate != fileText) {
                    candidates.insert(std::move(candidate));
                }
            };
            std::ranges::for_each(orderedText | std::views::take(k), add);
            std::ranges::for_each(includerText, add);
        }
        // A name containing `..` can resolve outside every search directory. Consider its
        // spelling relative to each project directory, including directories of includers.
        if (!foundUnderSearchPath || inUserDirectory(file)) {
            const auto        separator = fileText.rfind('/') + 1;
            const std::string name      = fileText.substr(separator);
            for (const auto& directory : spelledFrom(file.parent_path())) {
                if (std::string candidate = directory + name; candidate != fileText) {
                    candidates.insert(std::move(candidate));
                }
            }
        }
    }
    // A quoted test looks first beside the file where it is evaluated, which a macro defined
    // elsewhere can make any file read, and MSVC also beside each file that includes that one,
    // toolchain headers as much as project ones: a name tested in quotes is watched beside the
    // source and every recorded header.
    // The place a tested name designates. `..` after a symbolic link leads where the operating system
    // takes it, beside the link's target, which lexical normalisation does not: such a name is also
    // watched where the existing directories resolve it.
    const auto addPlace = [&](const fs::path& path) {
        const std::string place = comparablePath(path).generic_string();
        candidates.insert(place);
        if (testedPlaces != nullptr) {
            testedPlaces->insert(place);
        }
    };
    const auto addProbe = [&](const fs::path& path) {
        addPlace(path);
        if (std::ranges::contains(path, fs::path{".."})) {
            if (resolvedOnDisk != nullptr) {
                *resolvedOnDisk = true;
            }
            std::error_code error;
            if (const fs::path resolved = fs::weakly_canonical(path, error); !error) {
                addPlace(resolved);
            }
        }
    };
    std::vector<fs::path> readDirectories{absolute(source).parent_path()};
    for (const auto& file : files) {
        if (!std::ranges::contains(readDirectories, file.parent_path())) {
            readDirectories.push_back(file.parent_path());
        }
    }
    for (const auto& quoted : quotedNames) {
        if (const fs::path name{quoted}; !name.is_absolute()) {
            for (const auto& directory : readDirectories) {
                addProbe(directory / name);
            }
        }
    }
    for (const auto& probed : probedNames) {
        const fs::path name{probed};
        if (name.is_absolute()) {
            addProbe(name);
            continue;
        }
        for (const auto& directories : {std::cref(ordered), std::cref(projectDirectories)}) {
            for (const auto& directory : directories.get()) {
                addProbe(directory / name);
            }
        }
    }
    return {candidates.begin(), candidates.end()};
}

// Relocation: under a base directory, absolute paths are replaced with paths relative to the working
// directory, so that the same project checked out elsewhere, or on another machine, produces the
// same keys. This is ccache's `base_dir`.

// `path` relative to `cwd`, if `path` is absolute and lies under `base`; nothing otherwise. The
// paths are compared folded, and the result keeps the spelling of `path`: the compiler records it,
// in `__FILE__` and `std::source_location` among other places.
std::optional<std::string> relocatablePath(std::string_view path, const fs::path& cwd, const fs::path& base) {
    if (base.empty() || path.empty()) {
        return std::nullopt;
    }
    const auto fold = [](const fs::path& original) {
        return comparablePath(original);
    };
    const fs::path candidate{path};
    if (!candidate.is_absolute()) {
        return std::nullopt;
    }
    const fs::path folded    = fold(candidate);
    const fs::path underBase = folded.lexically_relative(fold(base));
    if (underBase.empty() || *underBase.begin() == "..") {
        return std::nullopt;
    }
    // The folded form says how far up to go and how many of the last components to keep; those
    // are then taken from the path as it was written.
    const fs::path down = folded.lexically_relative(fold(cwd));
    if (down.empty() || down == ".") {
        return std::string{"."};
    }
    const fs::path              normal = candidate.lexically_normal();
    const std::vector<fs::path> spelt{normal.begin(), normal.end()};
    const auto                  kept = static_cast<std::size_t>(std::ranges::count_if(down, [](const fs::path& part) {
        return part != "..";
    }));
    fs::path                    relative;
    for (const auto& part : down) {
        if (part == "..") {
            relative /= part;
        }
    }
    for (std::size_t i = spelt.size() - std::min(kept, spelt.size()); i < spelt.size(); ++i) {
        relative /= spelt[i];
    }
    return relative.generic_string();
}

// Rewrites the input paths of a command that lie under `base`: source files and the values of the
// options that name a directory or a file to read. Output paths are left alone, and so are macro
// definitions: a path inside a -D is part of the program. Sets `changed` if anything was rewritten.
std::vector<std::string>
relocateArguments(CompilerKind kind, const std::vector<std::string>& arguments, const fs::path& cwd, const fs::path& base, bool& changed) {
    static const std::array<std::string_view, 11>
        gnuOptions{"-I", "-isystem", "-iquote", "-idirafter", "-include", "-imacros", "-isysroot", "-isystem-after", "-iframework", "-F", "-B"};
    static const std::array<std::string_view, 5> msvcOptions{"I", "FI", "external:I", "Tp", "Tc"};
    const bool                                   msvc = msvcSyntax(kind);

    changed = false;
    std::vector<std::string> relocated;
    relocated.reserve(arguments.size());
    const auto rewrite = [&](std::string_view path) -> std::optional<std::string> {
        auto relative = relocatablePath(path, cwd, base);
        changed       = changed || relative.has_value();
        return relative;
    };
    for (std::size_t i = 0; i < arguments.size(); ++i) {
        const std::string& argument = arguments[i];
        const bool         option   = !argument.empty() && (argument.front() == '-' || (msvc && argument.front() == '/'));
        if (!option) {
            relocated.push_back(rewrite(argument).value_or(argument));
            continue;
        }
        // The option name without its leading character for MSVC, where `/I` and `-I` are the same.
        const std::string_view name = msvc ? std::string_view{argument}.substr(1) : std::string_view{argument};
        std::string_view       matched;
        for (const auto candidate : msvc ? std::span<const std::string_view>{msvcOptions} : std::span<const std::string_view>{gnuOptions}) {
            if (name.starts_with(candidate) && candidate.size() > matched.size()) {
                matched = candidate;
            }
        }
        if (!matched.empty() && name.size() == matched.size()) {
            // Value in the following argument.
            relocated.push_back(argument);
            if (i + 1 < arguments.size()) {
                ++i;
                relocated.push_back(rewrite(arguments[i]).value_or(arguments[i]));
            }
            continue;
        }
        const auto relative = matched.empty() ? std::nullopt : rewrite(name.substr(matched.size()));
        relocated.push_back(relative ? argument.substr(0, argument.size() - (name.size() - matched.size())) + *relative : argument);
    }
    return relocated;
}

// Options whose value, `old=new`, makes the outputs record `new` where a path begins with `old`.
// GCC and Clang split the value at its first `=`.
constexpr std::array<std::string_view, 5>
    prefixMapOptions{"-fdebug-prefix-map=", "-ffile-prefix-map=", "-fmacro-prefix-map=", "-fprofile-prefix-map=", "-fcoverage-prefix-map="};

// The option of `argument` among the prefix maps, if it is one.
std::optional<std::string_view> prefixMapOption(std::string_view argument) {
    for (const auto option : prefixMapOptions) {
        if (argument.starts_with(option)) {
            return option;
        }
    }
    return std::nullopt;
}

// Whether a prefix map of `directory` would rewrite `path` although `path` does not lie under it:
// the compiler compares the text, and `/src/a` begins `/src/ab/x.h`.
bool mapsOutside(std::string_view directory, std::string_view path) {
    if (!path.starts_with(directory) || directory.ends_with('/')) {
        return false;
    }
    return path.size() > directory.size() && path[directory.size()] != '/';
}

// Whether a GCC or Clang command produces debug information.
bool requestsDebugInformation(const std::vector<std::string>& keyArguments) {
    bool debug = false;
    for (const auto& argument : keyArguments) {
        if (argument == "-g0") {
            debug = false;
        } else if (argument.starts_with("-g") && !argument.starts_with("-gcc-toolchain")) {
            debug = true;
        }
    }
    return debug;
}

// Whether a Clang command writes a coverage mapping, which holds the paths of the sources as the command
// spells them: llvm-cov reports those.
bool writesCoverageMapping(const std::vector<std::string>& arguments) {
    bool mapping = false;
    for (const auto& argument : arguments) {
        if (argument == "-fcoverage-mapping" || argument == "-fno-coverage-mapping") {
            mapping = argument == "-fcoverage-mapping";
        }
    }
    return mapping;
}

// Whether that mapping records the working directory: it does unless the command gives another
// compilation directory, relative to where the program is examined.
bool coverageRecordsDirectory(const std::vector<std::string>& arguments) {
    bool relative = false;
    for (const auto& argument : arguments) {
        for (const std::string_view option : {"-fcoverage-compilation-dir=", "-ffile-compilation-dir="}) {
            if (argument.starts_with(option)) {
                // Given nothing, Clang records the working directory.
                const fs::path directory{argument.substr(option.size())};
                relative = !directory.empty() && !directory.is_absolute();
            }
        }
    }
    return writesCoverageMapping(arguments) && !relative;
}

// The source files a Clang BMI was compiled from, as `clang -module-file-info` lists them: one
// `Input file: <path>` line each, with ` [System]` after a system header.
std::vector<std::string> parseModuleFileInputs(std::string_view text) {
    constexpr std::string_view prefix = "Input file: ";
    constexpr std::string_view system = " [System]";
    std::vector<std::string>   inputs;
    for (const auto lineRange : std::views::split(text, '\n')) {
        std::string_view line{lineRange.begin(), lineRange.end()};
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) {
            line.remove_suffix(1);
        }
        while (!line.empty() && line.front() == ' ') {
            line.remove_prefix(1);
        }
        if (!line.starts_with(prefix)) {
            continue;
        }
        line.remove_prefix(prefix.size());
        if (line.ends_with(system)) {
            line.remove_suffix(system.size());
        }
        if (!line.empty() && !std::ranges::contains(inputs, line)) {
            inputs.emplace_back(line);
        }
    }
    return inputs;
}

// The BMIs a Clang BMI imports, as `clang -module-file-info` lists them: one
// `Imports module '<name>': <path>` line each.
std::vector<std::string> parseModuleFileImports(std::string_view text) {
    constexpr std::string_view prefix = "Imports module '";
    std::vector<std::string>   paths;
    for (const auto lineRange : std::views::split(text, '\n')) {
        std::string_view line{lineRange.begin(), lineRange.end()};
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) {
            line.remove_suffix(1);
        }
        while (!line.empty() && line.front() == ' ') {
            line.remove_prefix(1);
        }
        if (!line.starts_with(prefix)) {
            continue;
        }
        const auto separator = line.find("': ", prefix.size());
        if (separator != std::string_view::npos && separator + 3 < line.size()) {
            paths.emplace_back(line.substr(separator + 3));
        }
    }
    return paths;
}

// Whether the outputs of a command embed the working directory, which then has to stay in the key
// even when the paths of the command are relocatable: debug information records it, unless a prefix
// map rewrites it or Clang is told another compilation directory, and so does a coverage mapping.
bool embedsWorkingDirectory(CompilerKind kind, const std::vector<std::string>& keyArguments, const fs::path& cwd = {}) {
    if (msvcSyntax(kind)) {
        // clang-cl also takes Clang's -g, which writes CodeView as /Z7 does.
        return std::ranges::any_of(keyArguments,
                                   [](const std::string& argument) {
                                       return argument == "/Z7" || argument == "-Z7" || argument == "/Zi" || argument == "/FC" || argument == "-FC";
                                   })
               || (kind == CompilerKind::clangCl && requestsDebugInformation(keyArguments));
    }
    if (kind == CompilerKind::clang && coverageRecordsDirectory(keyArguments)) {
        return true;
    }
    bool        debugInformation = false;
    bool        rewritten        = false;
    std::size_t directoryMaps    = 0;
    for (const auto& argument : keyArguments) {
        if (argument.starts_with("-g") && argument != "-g0" && !argument.starts_with("-gcc-toolchain")) {
            debugInformation = true;
        }
        // Only the debug and file maps rewrite the recorded working directory, and only one whose
        // old directory contains it. The compiler compares the text: the old directory must begin
        // the working directory's path, and end where one of its components does. With several
        // maps, which one applies depends on the compiler's rules of precedence; and GCC splits a
        // value at its last `=` where Clang splits it at its first. Only a single map with a single
        // `=` is read, which both compilers read alike.
        if (const auto option = prefixMapOption(argument); option == "-fdebug-prefix-map=" || option == "-ffile-prefix-map=") {
            ++directoryMaps;
            const std::string_view value     = std::string_view{argument}.substr(option->size());
            const std::string_view old       = value.substr(0, value.find('='));
            const std::string      directory = cwd.generic_string();
            if (std::ranges::count(value, '=') == 1 && !old.empty() && fs::path{old}.is_absolute() && directory.starts_with(old)
                && (directory.size() == old.size() || old.ends_with('/') || directory[old.size()] == '/')) {
                rewritten = true;
            }
        }
        for (const std::string_view option : {"-fdebug-compilation-dir=", "-ffile-compilation-dir="}) {
            if (argument.starts_with(option) && !fs::path{argument.substr(option.size())}.is_absolute()) {
                rewritten = true;
            }
        }
    }
    return debugInformation && !(rewritten && directoryMaps <= 1);
}

// The form of the prefix maps in the key. The command keeps them as written, since the compiler
// must match them against the absolute paths it records; in the key, a directory under `base` that
// a map replaces is written relative to the working directory, so that two checkouts with the same
// layout share their entries. ccache leaves these options out of its hash in the same case.
//
// The compiler matches the old directory as text, so a map also rewrites a path outside the
// directory whose text begins with it: a map of `/src/a` rewrites `/src/ab/x.h`. Such a path would
// be rewritten in one checkout and not in another, so the old directories relocated are listed in
// `relocated`, for the caller to refuse a compilation that reads such a path.
std::vector<std::string>
relocatePrefixMaps(std::vector<std::string> keyArguments, const fs::path& cwd, const fs::path& base, std::vector<std::string>* relocated = nullptr) {
    for (auto& argument : keyArguments) {
        const auto option = prefixMapOption(argument);
        if (!option) {
            continue;
        }
        // GCC and Clang split a value with several `=` differently: such a map is left as written.
        const std::string_view value  = std::string_view{argument}.substr(option->size());
        const auto             equals = value.find('=');
        if (equals == std::string_view::npos || std::ranges::count(value, '=') != 1) {
            continue;
        }
        // The compiler matches the text of the old directory, so two spellings of one directory map
        // differently: only a spelling that normalisation leaves unchanged is relocated, and a
        // trailing separator is kept.
        std::string_view old      = value.substr(0, equals);
        const bool       trailing = old.size() > 1 && old.ends_with('/');
        if (trailing) {
            old.remove_suffix(1);
        }
        if (fs::path{old}.lexically_normal().generic_string() != old) {
            continue;
        }
        // The compiler still receives the absolute directory: `<cwd>` keeps the key apart from a
        // map that names a relative directory, which matches other paths.
        if (const auto relative = relocatablePath(old, cwd, base)) {
            if (relocated != nullptr) {
                relocated->emplace_back(value.substr(0, equals));
            }
            argument = std::format("{}<cwd>/{}{}{}", *option, *relative, trailing ? "/" : "", value.substr(equals));
        }
    }
    return keyArguments;
}

namespace detail {

std::string jsonString(std::string_view text) {
    std::string quoted{'"'};
    for (const char c : text) {
        if (c == '"' || c == '\\') {
            quoted.push_back('\\');
            quoted.push_back(c);
        } else if (static_cast<unsigned char>(c) < 0x20) {
            quoted += std::format("\\u{:04x}", static_cast<unsigned>(c));
        } else {
            quoted.push_back(c);
        }
    }
    quoted.push_back('"');
    return quoted;
}

}  // namespace detail

// Writes a report in the form of MSVC's /sourceDependencies, for a hit: the paths are absolute, as
// MSVC writes them. `imports` are (module name, BMI path) pairs.
std::string renderSourceDependencies(std::string_view                                        source,
                                     const std::vector<std::string>&                         includes,
                                     std::string_view                                        providedModule,
                                     const std::vector<std::pair<std::string, std::string>>& imports,
                                     const std::vector<std::pair<std::string, std::string>>& headerUnits = {}) {
    std::string out = std::format(
        "{{\n    \"Version\": \"1.2\",\n    \"Data\": {{\n        \"Source\": {},\n        \"ProvidedModule\": {},\n        \"Includes\": [",
        detail::jsonString(source),
        detail::jsonString(providedModule));
    for (std::size_t i = 0; i < includes.size(); ++i) {
        out += std::format("{}\n            {}", i == 0 ? "" : ",", detail::jsonString(includes[i]));
    }
    out += includes.empty() ? "],\n        \"ImportedModules\": [" : "\n        ],\n        \"ImportedModules\": [";
    for (std::size_t i = 0; i < imports.size(); ++i) {
        out += std::format("{}\n            {{\n                \"Name\": {},\n                \"BMI\": {}\n            }}",
                           i == 0 ? "" : ",",
                           detail::jsonString(imports[i].first),
                           detail::jsonString(imports[i].second));
    }
    out += imports.empty() ? "],\n" : "\n        ],\n";
    out += "        \"ImportedHeaderUnits\": [";
    for (std::size_t i = 0; i < headerUnits.size(); ++i) {
        out += std::format("{}\n            {{\n                \"Header\": {},\n                \"BMI\": {}\n            }}",
                           i == 0 ? "" : ",",
                           detail::jsonString(headerUnits[i].first),
                           detail::jsonString(headerUnits[i].second));
    }
    out += headerUnits.empty() ? "]\n    }\n}\n" : "\n        ]\n    }\n}\n";
    return out;
}

// Reads the report MSVC writes with /sourceDependencies: the headers included, the module
// provided and the modules imported. Returns nothing if the report cannot be understood.
std::optional<DepInfo> parseSourceDependencies(std::string_view text) {
    const auto  document = parseJson(text);
    const auto* data     = document ? document->find("Data") : nullptr;
    if (data == nullptr || data->kind != JsonValue::Kind::object) {
        return std::nullopt;
    }
    DepInfo info;
    if (const auto* includes = data->find("Includes"); includes != nullptr) {
        for (const auto& include : includes->items) {
            if (include.kind != JsonValue::Kind::string) {
                return std::nullopt;
            }
            detail::appendUnique(info.prerequisites, include.text);
        }
    }
    if (const auto* provided = data->find("ProvidedModule"); provided != nullptr && !provided->text.empty()) {
        info.provides.push_back(provided->text);
    }
    if (const auto* imported = data->find("ImportedModules"); imported != nullptr) {
        for (const auto& module : imported->items) {
            // Recent toolsets write objects {"Name", "BMI"}; older ones wrote the names alone.
            const auto* name = module.kind == JsonValue::Kind::object ? module.find("Name") : &module;
            if (name == nullptr || name->kind != JsonValue::Kind::string) {
                return std::nullopt;
            }
            detail::appendUnique(info.imports, name->text);
        }
    }
    if (const auto* units = data->find("ImportedHeaderUnits"); units != nullptr) {
        // Recent toolsets write objects {"Header", "BMI"}; older ones wrote the headers alone, which
        // do not say which BMI was read: `headerUnits` then says that some cannot be followed.
        for (const auto& unit : units->items) {
            const auto* header = unit.kind == JsonValue::Kind::object ? unit.find("Header") : nullptr;
            const auto* bmi    = unit.kind == JsonValue::Kind::object ? unit.find("BMI") : nullptr;
            if (header != nullptr && bmi != nullptr && header->kind == JsonValue::Kind::string && bmi->kind == JsonValue::Kind::string) {
                info.headerUnitImports.emplace_back(header->text, bmi->text);
            } else {
                info.headerUnits = true;
            }
        }
    }
    return info;
}

}  // namespace cppmcache
