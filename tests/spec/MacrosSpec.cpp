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

}  // namespace
