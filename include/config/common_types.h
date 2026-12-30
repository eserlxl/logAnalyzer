// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#ifndef CONFIG_COMMON_TYPES_H
#define CONFIG_COMMON_TYPES_H

#include "core/log/types.h" // For LogLevel
#include "filter/types.h"  // For SortBy, SortOrder, FilterLogicalOperator
#include "core/CaseInsensitiveLess.h" // For LogAnalyzerInternal::CaseInsensitiveLess

#include <map>
#include <string>

namespace Config {

    enum class ColorOption {
        ALWAYS, AUTO, NEVER
    };

    // File-scope callers can need a table before the public maps are initialized.

    // Case-insensitive map for LogLevel strings
    inline const auto& logLevelMap() {
        static const std::map<std::string, LogLevel, LogAnalyzerInternal::CaseInsensitiveLess> values = {
            {"TRACE", LogLevel::TRACE}, {"DEBUG", LogLevel::DEBUG}, {"INFO", LogLevel::INFO},
            {"WARN", LogLevel::WARNING}, {"WARNING", LogLevel::WARNING}, {"ERROR", LogLevel::ERROR},
            {"FATAL", LogLevel::FATAL},
            {"CRITICAL", LogLevel::CRITICAL},
            {"UNKNOWN", LogLevel::UNKNOWN}
        };
        return values;
    }
    inline const auto LogLevelMap = logLevelMap();

    // Case-insensitive map for filter expression logic strings
    inline const auto& filterLogicMap() {
        static const std::map<std::string, filter::FilterLogicalOperator, LogAnalyzerInternal::CaseInsensitiveLess> values = {
            {"AND", filter::FilterLogicalOperator::AND}, {"OR", filter::FilterLogicalOperator::OR}
        };
        return values;
    }
    inline const auto FilterLogicMap = filterLogicMap();

    // Case-insensitive map for SortBy strings
    inline const auto& sortByMap() {
        static const std::map<std::string, filter::SortBy, LogAnalyzerInternal::CaseInsensitiveLess> values = {
            {"time", filter::SortBy::TIMESTAMP}, {"timestamp", filter::SortBy::TIMESTAMP}, 
            {"level", filter::SortBy::LEVEL}, {"msg", filter::SortBy::MESSAGE}, {"message", filter::SortBy::MESSAGE},
            {"source", filter::SortBy::SOURCE}, {"source_file", filter::SortBy::SOURCE}, {"sourcefile", filter::SortBy::SOURCE},
            {"thread", filter::SortBy::THREAD_ID}, {"thread_id", filter::SortBy::THREAD_ID}, {"threadid", filter::SortBy::THREAD_ID},
            {"module", filter::SortBy::MODULE},
            {"host", filter::SortBy::HOST},
            {"id", filter::SortBy::ID},
            {"line", filter::SortBy::LINE_NUMBER}, {"line_number", filter::SortBy::LINE_NUMBER}, {"linenumber", filter::SortBy::LINE_NUMBER}
        };
        return values;
    }
    inline const auto SortByMap = sortByMap();

    // Case-insensitive map for SortOrder strings
    inline const auto& sortOrderMap() {
        static const std::map<std::string, filter::SortOrder, LogAnalyzerInternal::CaseInsensitiveLess> values = {
            {"asc", filter::SortOrder::ASCENDING}, {"ascending", filter::SortOrder::ASCENDING},
            {"desc", filter::SortOrder::DESCENDING}, {"descending", filter::SortOrder::DESCENDING}
        };
        return values;
    }
    inline const auto SortOrderMap = sortOrderMap();

    // Case-insensitive map for ColorOption strings
    inline const auto& colorOptionMap() {
        static const std::map<std::string, ColorOption, LogAnalyzerInternal::CaseInsensitiveLess> values = {
            {"always", ColorOption::ALWAYS}, {"auto", ColorOption::AUTO}, {"never", ColorOption::NEVER}
        };
        return values;
    }
    inline const auto ColorOptionMap = colorOptionMap();

    // Case-insensitive map for ParserErrorAction strings
    inline const auto& parserErrorActionMap() {
        static const std::map<std::string, ParserErrorAction, LogAnalyzerInternal::CaseInsensitiveLess> values = {
            {"ignore", ParserErrorAction::Ignore}, {"skip", ParserErrorAction::Ignore}, // Alias 'skip' to 'ignore' as per CLI help text
            {"warn", ParserErrorAction::Warn}, {"log", ParserErrorAction::Warn}, // Alias 'log' to 'warn'
            {"throw", ParserErrorAction::Throw}, {"fail", ParserErrorAction::Throw} // Alias 'fail' to 'throw'
        };
        return values;
    }
    inline const auto ParserErrorActionMap = parserErrorActionMap();

} // namespace Config

#endif // CONFIG_COMMON_TYPES_H
