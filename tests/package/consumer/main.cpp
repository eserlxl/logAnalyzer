// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

#include "analyzer/core.h"

#include <iostream>
#include <sstream>

int main() {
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
