// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ambroise Leclerc
/**
 * @file SpecMain.cpp
 * @brief Entry point of the SpecLab scenario executable.
 */
import std;
import speclab;

// An exception escaping SpecLab is a crash, which CTest reports as a failure: that is wanted.
int main(int argc, char** argv) {  // NOLINT(bugprone-exception-escape)
    return speclab::runMain(argc, argv, "cppmcache");
}
