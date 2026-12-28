// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "analyzer/log/reader.h"
#include "analyzer/core.h"
#include <utility>

LogReader::LogReader(LogAnalyzer& analyzer) : analyzer_(analyzer) {}

ErrorCode::Result<AnalysisReport> LogReader::loadAndReplace(const std::string& filePath, ParserErrorAction errorAction) {
    return analyzer_.loadAndReplace(filePath, errorAction);
}

ErrorCode::Result<AnalysisReport> LogReader::loadAndReplace(const std::string& filePath, const std::string& pattern) {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
    return analyzer_.loadAndReplace(filePath, pattern);
#pragma GCC diagnostic pop
}

ErrorCode::Result<AnalysisReport> LogReader::load(const std::string& filePath, ParserErrorAction errorAction) {
    return analyzer_.load(filePath, errorAction);
}

std::expected<void, LogParseError> LogReader::load(const std::string& filePath, const std::string& pattern) {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
    return analyzer_.load(filePath, pattern);
#pragma GCC diagnostic pop
}

std::future<ErrorCode::Result<AnalysisReport>> LogReader::loadAsync(const std::string& filePath, ParserErrorAction errorAction) {
    return analyzer_.loadAsync(filePath, errorAction);
}

std::future<ErrorCode::Result<AnalysisReport>> LogReader::loadAsync(const std::string& filePath, const std::string& pattern) {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
    return analyzer_.loadAsync(filePath, pattern);
#pragma GCC diagnostic pop
}

ErrorCode::Result<AnalysisReport> LogReader::append(const std::string& filePath, ParserErrorAction errorAction) {
    return analyzer_.append(filePath, errorAction);
}

std::expected<void, LogParseError> LogReader::append(const std::string& filePath, const std::string& pattern) {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
    return analyzer_.append(filePath, pattern);
#pragma GCC diagnostic pop
}

ErrorCode::Result<AnalysisReport> LogReader::streamIn(std::istream& is, const std::string& sourceIdentifier, ParserErrorAction errorAction) {
    return analyzer_.streamIn(is, sourceIdentifier, errorAction);
}

ErrorCode::Result<void> LogReader::analyzeStream(const std::vector<std::string>& filePaths, std::function<bool(const LogEntry&)> entryCallback, ParserErrorAction errorAction) {
    return analyzer_.analyzeStream(filePaths, std::move(entryCallback), errorAction);
}

std::expected<void, LogParseError> LogReader::analyzeStream(const std::vector<std::string>& filePaths, std::function<bool(const LogEntry&)> entryCallback, const std::string& pattern) {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
    return analyzer_.analyzeStream(filePaths, std::move(entryCallback), pattern);
#pragma GCC diagnostic pop
}
