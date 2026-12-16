// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ambroise Leclerc
/**
 * @file ExplainSpec.cpp
 * @brief The record of the key of an object, and the comparison of two commands.
 */
import std;
import speclab;
import cppmcache.explain;
import cppmcache.hash;

using namespace cppmcache;
using speclab::core::Checks;

namespace {

std::vector<NamedDigest> options(const std::vector<std::string>& arguments, bool msvc = false) {
    return namedOptions(arguments, msvc);
}

std::vector<std::string> names(const std::vector<NamedDigest>& found) {
    std::vector<std::string> result;
    for (const auto& [name, value] : found) {
        result.push_back(name);
    }
    return result;
}

const speclab::Register optionNames{
    "Explain: options are named without their values",
    "unit,explain",
    [] {
        return speclab::Test("EXPLAIN-001")
            .Then("macros keep their name, and other options lose their value",
                  [] {
                      const auto gnu  = options({"c++", "-c", "-DA=1", "-D", "B=2", "-UC", "-Iinclude", "-isystem", "/x", "-std=c++23", "unit.cpp"});
                      const auto msvc = options({"/c", "/DTOKEN=s3cr3t", "/D", "E#1", "/Ithere", "/std:c++latest"}, true);
                      Checks     checks;
                      checks.expect(names(gnu) == std::vector<std::string>{"-c", "-DA", "-DB", "-UC", "-I", "-isystem", "-std"}, "GCC and Clang");
                      checks.expect(names(msvc) == std::vector<std::string>{"/c", "/DTOKEN", "/DE", "/I", "/std:c++latest"}, "MSVC");
                      checks.raise();
                  })
            .Then("the first difference is named",
                  [] {
                      const auto base = options({"-c", "-DA=1", "-O2"});
                      const auto is   = [&](const std::vector<std::string>& after, std::string name, std::string how) {
                          const auto found = firstDifference(base, options(after));
                          return found && found->first == name && found->second == how;
                      };
                      Checks checks;
                      checks.expect(!firstDifference(base, base), "nothing differs");
                      checks.expect(is({"-c", "-DA=2", "-O2"}, "-DA", "value changed"), "changed");
                      checks.expect(is({"-c", "-DA=1", "-DB", "-O2"}, "-DB", "added"), "added");
                      checks.expect(is({"-c", "-O2"}, "-DA", "removed"), "removed");
                      checks.raise();
                  })
            .Execute();
    }};

const speclab::Register recordRoundTrip{
    "Explain: a record reads back as written, and anything else is refused",
    "unit,explain",
    [] {
        return speclab::Test("EXPLAIN-002")
            .Then("round trip, and a key that is not a digest refused",
                  [] {
                      KeyRecord  record{"compiler", "8", {{"env.LANG", "a"}}, {{"-c", "b"}}, "source", digestOf("key").hash, "entry"};
                      Checks     checks;
                      const auto read = decodeRecord(encodeRecord(record));
                      // Member by member: GCC 16.1 crashes on a defaulted operator== of the record.
                      checks.expect(read && read->compiler == record.compiler && read->format == record.format && read->platform == record.platform
                                        && read->options == record.options && read->source == record.source && read->manifestKey == record.manifestKey
                                        && read->entry == record.entry,
                                    "round trip");
                      record.manifestKey = "../../x";
                      checks.expect(!decodeRecord(encodeRecord(record)), "a path is refused");
                      checks.expect(!decodeRecord("\x0a\xff"), "cut short");
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
