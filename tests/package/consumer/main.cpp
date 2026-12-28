// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "analyzer/core.h"
#include "config/cli.h"

#include <iostream>
#include <sstream>

int main() {
#ifdef CLI11_COMPILE
    std::cerr << "CLI11 compile definitions leaked into the consumer\n";
    return 1;
#endif
    const char* args[] = {"consumer", "--version"};
    const auto parsed = CLIConfig::parseCLI(2, args);
    if (!parsed || !parsed->second.exitAfterParse) {
        std::cerr << "version parsing failed\n";
        return 1;
    }

    LogAnalyzer analyzer;
    std::istringstream input("2026-01-01 10:00:00 ERROR: consumer smoke test\n");
    auto res = analyzer.streamIn(input, "consumer.log", ParserErrorAction::Throw);
    if (!res) {
        std::cerr << "streamIn failed: " << res.error().toString() << '\n';
        return 1;
    }

    const auto entries = analyzer.getEntriesSnapshot();
    if (entries.size() != 1) {
        std::cerr << "expected 1 entry, got " << entries.size() << '\n';
        return 1;
    }
    if (entries[0].level != LogLevel::ERROR || entries[0].message != "consumer smoke test") {
        std::cerr << "unexpected entry content\n";
        return 1;
    }
    return 0;
}
