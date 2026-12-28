// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ambroise Leclerc
/**
 * @file CommentsSpec.cpp
 * @brief What is left of a header without the comments that end a line.
 */
import std;
import speclab;
import cppmcache.comments;

using namespace cppmcache;
using speclab::core::Checks;

namespace {

const speclab::Register leftOut{"Comments: those that end a line are left out, and no token moves", "unit,comments", [] {
                                    return speclab::Test("COMMENT-001")
                                        .Then("the code keeps its lines and columns",
                                              [] {
                                                  const auto is = [](std::string_view text, std::string_view code) {
                                                      return withoutTrailingComments(text) == code;
                                                  };
                                                  Checks checks;
                                                  checks.expect(is("int a;  // one\nint b;\n", "int a;\nint b;\n"), "after code");
                                                  checks.expect(is("// one\nint b;\n", "\nint b;\n"), "a line of its own");
                                                  checks.expect(is("/* one\n * two\n */\nint b;\n", "\n\n\nint b;\n"), "a block");
                                                  checks.expect(is("/* one\r\n two */\r\nint b;\r\n", "\r\n\r\nint b;\n"), "with carriage returns");
                                                  checks.expect(is("int a;\n// the end\n\n", "int a;\n"), "at the end of the file");
                                                  checks.expect(is("int a; // the end", "int a;"), "with no end of line");
                                                  checks.expect(is("int /* one */ a;\n", "int /* one */ a;\n"), "before code, it stays");
                                                  checks.expect(is("  /* one\n two */ int a;\n", "  /* one\n two */ int a;\n"), "a block before code too");
                                                  checks.raise();
                                              })
                                        .Then("what looks like a comment is not one",
                                              [] {
                                                  const auto same = [](std::string_view text) {
                                                      return withoutTrailingComments(text) == text;
                                                  };
                                                  Checks checks;
                                                  checks.expect(same("auto s = \"http://x\";\n"), "in a string");
                                                  checks.expect(same("auto s = \"\\\"//x\";\n"), "after an escaped quote");
                                                  checks.expect(same("auto c = '\"'; auto s = \"//\";\n"), "after a quote in a character");
                                                  checks.expect(same("auto s = R\"x(// \" )\" // )x\";\n"), "in a raw string");
                                                  checks.expect(same("auto s = u8R\"(\n// one\n)\";\n"), "in a raw string of several lines");
                                                  checks.expect(same("auto n = 1'000 + f(\"//\");\n"), "after a digit separator");
                                                  checks.expect(same("#include <a//b.h>\n"), "in the name of a header");
                                                  checks.expect(same("#if __has_include(<a//b.h>)\n#endif\n"), "in the name of a tested one");
                                                  checks.expect(same("int a; /* one\n two */ #include <a//b.h>\n"), "in one that follows a comment");
                                                  checks.expect(same("#error don't\nint a;\n"), "a message is no literal");
                                                  checks.raise();
                                              })
                                        .Then("a comment that a compiler listens to counts as code",
                                              [] {
                                                  const auto stays = [](std::string_view comment) {
                                                      const std::string text = std::format("f(); {}\n", comment);
                                                      return withoutTrailingComments(text) == text;
                                                  };
                                                  Checks checks;
                                                  checks.expect(stays("// Fall through") && stays("/* FALLTHRU */"), "it silences a warning");
                                                  checks.expect(stays("// a /* b"), "it causes one");
                                                  checks.expect(stays("// caf\xc3\xa9"), "it holds more than ASCII");
                                                  checks.raise();
                                              })
                                        .Then("what cannot be read for sure has no answer",
                                              [] {
                                                  const auto unknown = [](std::string_view text) {
                                                      return !withoutTrailingComments(text);
                                                  };
                                                  Checks checks;
                                                  checks.expect(unknown("int a; /* one\n"), "a comment that does not end");
                                                  checks.expect(unknown("int a; // one \\\nint b;\n"), "a spliced comment");
                                                  checks.expect(unknown("int a; // one ?\?/\nint b;\n"), "a trigraph");
                                                  checks.expect(unknown("#define A b \\ // one\nint b;\n"), "a backslash that would end the line");
                                                  checks.expect(unknown("int a; /\\\n/ one\n"), "a comment opened over two lines");
                                                  checks.expect(unknown("#if 0\nit's\n#endif\n"), "an apostrophe left open");
                                                  checks.expect(unknown("#include \"a.h\" /* one\n two */\n"), "a block opened after a header");
                                                  checks.expect(unknown("int a;\r// one\n"), "a carriage return alone");
                                                  checks.expect(!unknown("#define A(x) \\\n    f(x)\n"), "a spliced macro is read");
                                                  checks.raise();
                                              })
                                        .Execute();
                                }};

}  // namespace
