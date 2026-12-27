// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

#pragma once

#include "core/log/parser.h"
#include <new>

// A registered parser can be the program's own. What it throws counts as an error of the present line,
// so that every mode treats it alike. Running out of memory is no property of a line.
namespace LogAnalyzerInternal {

inline std::optional<ErrorCode::Result<LogEntry>> processLine(ILogParser& parser, std::string_view line,
                                                              std::size_t lineNumber, const std::string& source) {
    try {
        return parser.processLine(line, lineNumber, source);
    } catch (const std::bad_alloc&) {
        throw;
    } catch (const std::exception& e) {
        return std::unexpected(ErrorCode::Error(Code::Unexpected, e.what()));
    }
}

inline std::vector<ErrorCode::Result<LogEntry>> flushRemaining(ILogParser& parser) {
    try {
        return parser.flushRemaining();
    } catch (const std::bad_alloc&) {
        throw;
    } catch (const std::exception& e) {
        std::vector<ErrorCode::Result<LogEntry>> failed;
        failed.emplace_back(std::unexpect, Code::Unexpected, e.what());
        return failed;
    }
}

} // namespace LogAnalyzerInternal
