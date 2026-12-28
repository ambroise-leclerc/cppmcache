// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ambroise Leclerc
/**
 * @file MacrosSpec.cpp
 * @brief The macros left out of a key: which names, and which files use them.
 */
import std;
import speclab;
import cppmcache.macros;

using namespace cppmcache;
using speclab::core::Checks;

namespace {

const speclab::Register usedNames{"Macros: a name is used where it, or a part that a paste could take, is written", "unit,macros", [] {
                                      return speclab::Test("MACRO-001")
                                          .Then("whole names, spliced ones and pasted parts are seen, longer words are not",
                                                [] {
                                                    const auto uses = [](std::string_view content) {
                                                        return mentionsMacro(content, "BUILD_STAMP");
                                                    };
                                                    Checks checks;
                                                    checks.expect(uses("int x = BUILD_STAMP;"), "the name");
                                                    checks.expect(uses("// see BUILD_STAMP\n"), "in a comment");
                                                    checks.expect(uses("BUILD_\\\nSTAMP"), "spliced");
                                                    checks.expect(uses("#define F(x) BUILD_##x\n"), "pasted to a beginning");
                                                    checks.expect(uses("#define F(x) x ## STAMP\n"), "pasted to an end");
                                                    checks.expect(uses("CAT(BUILD_, STAMP)"), "parts handed to a macro");
                                                    checks.expect(!uses("int MY_BUILD_STAMPS = 0;"), "a longer word");
                                                    checks.expect(!uses("#define F(x) other_##x\nint build = STAMPEDE;"), "nothing of it");
                                                    checks.raise();
                                                })
                                          .Then("reserved names cannot be listed, and definitions are removed in every form",
                                                [] {
                                                    Checks checks;
                                                    checks.expect(ignorableName("BUILD_SHA") && ignorableName("x1"), "identifiers");
                                                    checks.expect(!ignorableName("NDEBUG") && !ignorableName("__X") && !ignorableName("_X")
                                                                      && !ignorableName("A-B") && !ignorableName("1A") && !ignorableName(""),
                                                                  "others");
                                                    const std::vector<std::string> names{"S"};
                                                    const std::vector<std::string> gnu{"-DS=1", "-D", "S=2", "-DSS=3", "-c", "--define-macro=S"};
                                                    const std::vector<std::string> msvc{"/DS#1", "/D", "S", "/Dother", "/c"};
                                                    checks.expect(withoutDefinitions(gnu, names, false) == std::vector<std::string>{"-DSS=3", "-c"}, "GCC");
                                                    checks.expect(withoutDefinitions(msvc, names, true) == std::vector<std::string>{"/Dother", "/c"}, "MSVC");
                                                    checks.raise();
                                                })
                                          .Execute();
                                  }};

const speclab::Register heldPaths{
    "Macros: one that holds a path of the project may leave the key",
    "unit,macros",
    [] {
        return speclab::Test("MACRO-002")
            .Then("a path at or under the base is seen in every spelling, a neighbour is not",
                  [] {
                      Checks checks;
                      checks.expect(holdsPathUnder("R=/src/app", "/src/app", false), "the base");
                      checks.expect(holdsPathUnder("R=\"/src/app/data\"", "/src/app", false), "under it, in a string");
                      checks.expect(holdsPathUnder("R=\"x:/src/app/data\"", "/src/app/", false), "in a list");
                      checks.expect(holdsPathUnder(R"(R="c:\\Src\\app\\x")", "C:/src/app", true), "escaped backslashes and case");
                      checks.expect(!holdsPathUnder("R=/src/application", "/src/app", false), "a longer name");
                      checks.expect(!holdsPathUnder("R=/usr/src/app", "/src/app", false), "the end of another path");
                      checks.expect(!holdsPathUnder("R=/Src/App", "/src/app", false), "another case");
                      checks.expect(!holdsPathUnder("R=/usr/share", "/", false), "the root says nothing");
                      checks.expect(!holdsPathUnder("/src/app", "/src/app", false), "no value");
                      checks.raise();
                  })
            .Then("a name is built from the words a paste can take, not from letters alone",
                  [] {
                      Checks     checks;
                      const auto built = [&](std::string_view content) {
                          NamePieces pieces;
                          collectPieces(content, "SOURCE_DIR", pieces);
                          const bool spelled = spelledByPieces("SOURCE_DIR", pieces);
                          // The same from the text that is filed for a file.
                          const std::array                             names{std::string{"SOURCE_DIR"}};
                          std::map<std::string, MacroUse, std::less<>> uses;
                          const bool                                   whole = addMacroUses(describeMacroUses(content, names, {}), uses);
                          const auto&                                  use   = uses["SOURCE_DIR"];
                          checks.expect(
                              whole && (use.mentioned || spelledByPieces("SOURCE_DIR", use.pieces)) == (spelled || mentionsMacro(content, "SOURCE_DIR")),
                              std::format("filed: {}", content));
                          return spelled;
                      };
                      checks.expect(built("CAT(SOURCE, DIR)"), "two words and an underscore");
                      checks.expect(built("JOIN(SOU\\\nRCE, _DIR)"), "a spliced one");
                      checks.expect(built("CAT(S, O, U, R, C, E, _, D, I, R)"), "the letters of a call");
                      checks.expect(built("CAT(R, I, D, E, C, R, U, O, S)"), "in another order");
                      checks.expect(built("CAT(S, CAT(OU, \")\", CAT(R, CAT(CE_, CAT(D, ';', IR)))));"), "nested");
                      checks.expect(built("F(S, O, U)\n(R, C, E, D, I)"), "of a call that ends in another");
                      checks.expect(built("#define A S\n#define B(x) O##U\n # define C R C\n#define D E\\\n D, I\n"), "the letters of several macros");
                      checks.expect(built("#define A S,O,U\nCAT(A, R, C, E, D, I)"), "of a macro and a call");
                      checks.expect(built("\xef\xbb\xbf#define A SO, U\n#define B R, C, E, D, I\n"), "after a byte order mark");
                      checks.expect(built("#define A SO, U /* one\n two */ R, C, E\n#define B D, I\n"), "over a comment");
                      checks.expect(built("int a; /* one\n two */ #define A SO, U, R\n#define B C, E, D, I\n"), "after one");
                      checks.expect(built("#/**/define A SO, U, R\n# /* x */ define/**/B C, E, D, I\n"), "comments within a directive");
                      checks.expect(built("#define A(/* S, O */ x) S, O, U\n#define B(x /* ) */) R, C, E, D, I\n"), "one among the parameters");
                      checks.expect(built("F(S, O, U) /* x */ // y\n(R, C, E, D, I)"), "one between two calls");
                      checks.expect(built("f(R\"(\")\"); CAT(S, O, U, R, C, E, D, I); g(\"\")"), "after a raw string that holds a quote");
                      checks.expect(built("f(u8R\"x()\")x\", S, O, U, R, C, E, D, I)"), "after one with a delimiter");
                      checks.expect(built("f(0xA'B'C, S, O, U, R, C, E, D, I, 'x')"), "after a number with separators");
                      checks.expect(built("f(u8'(', S, O, U, R, C, E, D, I)"), "after a character with a prefix");
                      checks.expect(!built("template <class S, class O, class U, class R, class C, class E, class D, class I>"),
                                    "the parameters of a template");
                      checks.expect(!built("f(S, O, U); g(R, C, E, D, I);"), "the letters of two calls");
                      checks.expect(!built("#define A(S, O, U, R, C, E, D, I) S O U R C E D I\n"), "the parameters of a macro");
                      checks.expect(!built("SOURCE DIRECTORY"), "a longer word");
                      checks.raise();
                  })
            .Then("what is filed for two files adds up, and a text that is cut is refused",
                  [] {
                      Checks                                       checks;
                      const std::array                             pasted{std::string{"SOURCE_DIR"}, std::string{"ROOT"}};
                      const std::array                             listed{std::string{"STAMP"}};
                      std::map<std::string, MacroUse, std::less<>> uses;
                      const std::string                            first = describeMacroUses("#define A SOURCE\nint STAMP;", pasted, listed);
                      checks.expect(addMacroUses(first, uses) && uses["STAMP"].mentioned, "a macro of the list");
                      checks.expect(!spelledByPieces("SOURCE_DIR", uses["SOURCE_DIR"].pieces), "half of the name");
                      checks.expect(addMacroUses(describeMacroUses("f(DIR)", pasted, listed), uses), "a second file");
                      checks.expect(spelledByPieces("SOURCE_DIR", uses["SOURCE_DIR"].pieces), "both halves");
                      checks.expect(!uses["ROOT"].mentioned && !spelledByPieces("ROOT", uses["ROOT"].pieces), "another macro");
                      checks.expect(!addMacroUses(std::string_view{first}.substr(0, first.size() - 2), uses), "a text that is cut");
                      checks.expect(!addMacroUses("", uses), "an empty one");
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
