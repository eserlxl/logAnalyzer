// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#pragma once

#include "core/log/parser.h"
#include <fstream>
#include <iostream>
#include <new>
#include <utility>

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

// Opens a file, or standard input for "-". The text is the name of the input in messages.
ErrorCode::Result<std::pair<std::istream*, std::string>> openInputStream(const std::string& filePath, std::ifstream& file);

// Prints the first parse warnings of an input. However the run ends, the destructor tells how many followed.
class ParseWarnings {
public:
    ParseWarnings(ParserErrorAction action, const std::string& source)
        : enabled_(action == ParserErrorAction::Warn), source_(source) {}
    ParseWarnings(const ParseWarnings&) = delete;
    ParseWarnings& operator=(const ParseWarnings&) = delete;

    ~ParseWarnings() {
        if (count_ > limit) {
            std::cerr << "Warning: " << count_ - limit << " more parse warning(s) suppressed for " << source_ << ".\n";
        }
    }

    void add(std::size_t line, const std::string& message) {
        if (enabled_ && ++count_ <= limit) {
            std::cerr << "Warning: Failed to parse line " << line << " in " << source_ << ": " << message << '\n';
        }
    }

private:
    static constexpr std::size_t limit = 10;
    const bool enabled_;
    const std::string& source_;
    std::size_t count_ = 0;
};

} // namespace LogAnalyzerInternal
