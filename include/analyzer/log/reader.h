// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#ifndef ANALYZER_LOG_READER_H
#define ANALYZER_LOG_READER_H

#include "core/log/types.h"
#include "core/error.h"
#include "config/core.h"
#include <string>
#include <vector>
#include <functional>
#include <future>
#include <expected>
#include <iosfwd>

// Forward declarations
class LogAnalyzer;

class LogReader {
public:
    explicit LogReader(LogAnalyzer& analyzer);

    ErrorCode::Result<AnalysisReport> loadAndReplace(const std::string& filePath, ParserErrorAction errorAction);
    ErrorCode::Result<AnalysisReport> loadAndReplace(const std::string& filePath, const std::string& pattern);

    ErrorCode::Result<AnalysisReport> load(const std::string& filePath, ParserErrorAction errorAction);
    std::expected<void, LogParseError> load(const std::string& filePath, const std::string& pattern);

    std::future<ErrorCode::Result<AnalysisReport>> loadAsync(const std::string& filePath, ParserErrorAction errorAction);
    std::future<ErrorCode::Result<AnalysisReport>> loadAsync(const std::string& filePath, const std::string& pattern);

    ErrorCode::Result<AnalysisReport> append(const std::string& filePath, ParserErrorAction errorAction);
    std::expected<void, LogParseError> append(const std::string& filePath, const std::string& pattern);

    ErrorCode::Result<AnalysisReport> streamIn(std::istream& is, const std::string& sourceIdentifier, ParserErrorAction errorAction);

    ErrorCode::Result<void> analyzeStream(const std::vector<std::string>& filePaths, std::function<bool(const LogEntry&)> entryCallback, ParserErrorAction errorAction);
    std::expected<void, LogParseError> analyzeStream(const std::vector<std::string>& filePaths, std::function<bool(const LogEntry&)> entryCallback, const std::string& pattern);

private:
    LogAnalyzer& analyzer_;
};

#endif // ANALYZER_LOG_READER_H
