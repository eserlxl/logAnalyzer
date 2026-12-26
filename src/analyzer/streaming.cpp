// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

#include "analyzer/core.h"
#include "analyzer/log/reader.h"
#include "utils/string.h"
#include "core/log/parser.h"
#include "core/log/parser_utils.h"
#include "filter/core.h"
#include "stats/core.h"
#include "export/core.h"
#include "utils/core.h"
#include "core/error.h"
#include <fstream>
#include <iostream>
#include <algorithm>
#include <regex>
#include <iomanip>
#include <sstream>
#include <memory> 
#include <vector>
#include <utility>
#include <future>
#include <functional>
#include <iterator>
#include <map>
#include <filesystem>

ErrorCode::Result<AnalysisReport> LogAnalyzer::streamIn(
    std::istream& is, 
    const std::string& sourceIdentifier, 
    ParserErrorAction errorAction,
    std::optional<CancellationToken*> cancellationToken,
    std::optional<ProgressCallback> progressCallback
) {
    auto [newEntries, report] = parseAndReport(is, sourceIdentifier, errorAction, cancellationToken, progressCallback);
    if (is.bad()) {
        return std::unexpected(ErrorCode::Error::fileNotReadable(sourceIdentifier));
    }

    std::stable_sort(newEntries.begin(), newEntries.end(), [](const LogEntry& a, const LogEntry& b) {
        return a.timestamp < b.timestamp;
    });

    // H1: Check if newEntries is empty AFTER sorting, before acquiring locks.
    if (newEntries.empty()) {
        std::unique_lock<std::shared_mutex> uniqueLock(stateMutex_);
        lastReport = report;
        return report;
    }

    { // Scope for unique_lock to modify entries_ and process stats atomically
        std::unique_lock<std::shared_mutex> uniqueLock(stateMutex_);
        // Collect stats before ownership moves from newEntries.
        for (const auto& entry : newEntries) {
            processEntryForStatistics(entry);
        }

        if (entries_.empty()) {
            entries_ = std::move(newEntries);
        } else if (entries_.back().timestamp <= newEntries.front().timestamp) {
            entries_.reserve(entries_.size() + newEntries.size());
            entries_.insert(entries_.end(),
                            std::make_move_iterator(newEntries.begin()),
                            std::make_move_iterator(newEntries.end()));
        } else if (newEntries.back().timestamp < entries_.front().timestamp) {
            std::vector<LogEntry> mergedEntries;
            mergedEntries.reserve(entries_.size() + newEntries.size());
            mergedEntries.insert(mergedEntries.end(),
                                 std::make_move_iterator(newEntries.begin()),
                                 std::make_move_iterator(newEntries.end()));
            mergedEntries.insert(mergedEntries.end(),
                                 std::make_move_iterator(entries_.begin()),
                                 std::make_move_iterator(entries_.end()));
            entries_.swap(mergedEntries);
        } else {
            std::vector<LogEntry> mergedEntries;
            mergedEntries.reserve(entries_.size() + newEntries.size());
            std::merge(std::make_move_iterator(entries_.begin()), std::make_move_iterator(entries_.end()),
                       std::make_move_iterator(newEntries.begin()), std::make_move_iterator(newEntries.end()),
                       std::back_inserter(mergedEntries),
                       [](const LogEntry& a, const LogEntry& b) {
                           return a.timestamp < b.timestamp;
                       });
            entries_.swap(mergedEntries);
        }
        lastReport = report;
    } // unique_lock is released here

    return report;
}

ErrorCode::Result<void> LogAnalyzer::analyzeStream(const std::vector<std::string>& filePaths, std::function<bool(const LogEntry&)> entryCallback, ParserErrorAction errorAction) {
    std::unique_ptr<ILogParser> streamParser;
    {
        std::shared_lock<std::shared_mutex> lock(stateMutex_);
        if (!currentParser_) {
            return std::unexpected(ErrorCode::Error::unexpected("Parser is not initialized"));
        }
        streamParser = currentParser_->clone();
    }
    if (!streamParser) {
        return std::unexpected(ErrorCode::Error::unexpected("Failed to clone parser for stream analysis"));
    }

    for (const auto& filePath : filePaths) {
        std::istream* input;
        std::ifstream file;
        if (filePath == Utils::STDIN_FILE_PATH) {
            input = &std::cin;
        } else {
            std::error_code ec;
            if (std::filesystem::is_directory(filePath, ec)) {
                return std::unexpected(ErrorCode::Error::fileNotReadable(filePath));
            }
            file.open(filePath);
            if (!file.is_open()) {
                 return std::unexpected(ErrorCode::Error::fileNotReadable(filePath));
            }
            input = &file;
        }

        const std::string displaySource = (filePath == Utils::STDIN_FILE_PATH ? "stdin" : filePath);
        constexpr size_t MAX_WARNINGS_PER_INPUT = 10;
        size_t warningCount = 0;
        size_t suppressedWarnings = 0;
        auto emitWarning = [&](size_t errLine, const std::string& message) {
            if (errorAction != ParserErrorAction::Warn) {
                return;
            }
            if (warningCount < MAX_WARNINGS_PER_INPUT) {
                std::cerr << "Warning: Failed to parse line " << errLine
                          << " in " << displaySource << ": " << message << '\n';
                ++warningCount;
            } else {
                ++suppressedWarnings;
            }
        };

        auto makeStreamParseError = [&](Code code, size_t errLine, const std::string& reason) {
            return ErrorCode::Error(
                code,
                displaySource + " line " + std::to_string(errLine) + ": " + reason,
                std::to_string(errLine));
        };

        std::string line;
        size_t lineNumber = 0;
        bool shouldContinue = true;
        while (Utils::readLogLine(*input, line, lineNumber == 0)) {
            lineNumber++;
            std::optional<ErrorCode::Result<LogEntry>> parseResultOpt;
            try {
                parseResultOpt = streamParser->processLine(line, lineNumber, displaySource);
            } catch (const std::exception& e) {
                if (errorAction == ParserErrorAction::Throw) {
                    return std::unexpected(makeStreamParseError(Code::Unexpected, lineNumber, e.what()));
                }
                emitWarning(lineNumber, e.what());
                continue;
            }

            if (parseResultOpt) {
                const auto& result = *parseResultOpt;
                if (result) {
                    LogEntry entry = *result;
                    if (entry.sourceFile.empty()) {
                        entry.sourceFile = displaySource;
                    }
                    if (entry.hasParsingErrors()) {
                        const size_t errLine = Utils::extractErrorLineNumber(entry.parsingErrors.front(), lineNumber);
                        const std::string errSummary = entry.getParsingErrorsAsString();
                        if (errorAction == ParserErrorAction::Throw) {
                            return std::unexpected(makeStreamParseError(
                                entry.parsingErrors.front().code, errLine, errSummary));
                        }
                        emitWarning(errLine, errSummary);
                    }
                    if (!entryCallback(entry)) {
                        shouldContinue = false;
                        break;
                    }
                } else {
                    const size_t errLine = Utils::extractErrorLineNumber(result.error(), lineNumber);
                    if (errorAction == ParserErrorAction::Throw) {
                        return std::unexpected(makeStreamParseError(
                            result.error().code, errLine, result.error().message));
                    }
                    emitWarning(errLine, result.error().message);
                }
            }
        }

        if (input->bad()) {
            return std::unexpected(ErrorCode::Error::fileNotReadable(displaySource));
        }

        if (shouldContinue) {
            std::vector<ErrorCode::Result<LogEntry>> flushResults;
            try {
                flushResults = streamParser->flushRemaining();
            } catch (const std::exception& e) {
                if (errorAction == ParserErrorAction::Throw) {
                    return std::unexpected(makeStreamParseError(Code::Unexpected, lineNumber, e.what()));
                }
                emitWarning(lineNumber, e.what());
                flushResults.clear();
            }
            for (const auto& result : flushResults) {
                if (result) {
                    LogEntry entry = *result;
                    if (entry.sourceFile.empty()) {
                        entry.sourceFile = displaySource;
                    }
                    if (entry.hasParsingErrors()) {
                        const size_t errLine = Utils::extractErrorLineNumber(entry.parsingErrors.front(), lineNumber);
                        const std::string errSummary = entry.getParsingErrorsAsString();
                        if (errorAction == ParserErrorAction::Throw) {
                            return std::unexpected(makeStreamParseError(
                                entry.parsingErrors.front().code, errLine, errSummary));
                        }
                        emitWarning(errLine, errSummary);
                    }
                    if (!entryCallback(entry)) {
                        shouldContinue = false;
                        break;
                    }
                } else {
                    const size_t errLine = Utils::extractErrorLineNumber(result.error(), lineNumber);
                    if (errorAction == ParserErrorAction::Throw) {
                        return std::unexpected(makeStreamParseError(
                            result.error().code, errLine, result.error().message));
                    }
                    emitWarning(errLine, result.error().message);
                }
            }
        }

        if (suppressedWarnings > 0) {
            std::cerr << "Warning: " << suppressedWarnings
                      << " more parse warning(s) suppressed for " << displaySource << ".\n";
        }

        if (!shouldContinue) break;
    }
    return {};
}

std::expected<void, LogParseError> LogAnalyzer::analyzeStream(const std::vector<std::string>& filePaths, std::function<bool(const LogEntry&)> entryCallback, const std::string& pattern) {
    LogAnalyzerSettings oldSettings = getSettings();
    LogAnalyzerSettings tempSettings = oldSettings;
    tempSettings.lineParsePattern = pattern;
    if (pattern == DEFAULT_LOG_REGEX_PATTERN_SV) {
        tempSettings.fieldMappings.clear();
        tempSettings.fieldMappings.emplace_back(LogEntryField::TIMESTAMP, std::make_optional<size_t>(1), std::vector<std::string>{"%Y-%m-%d %H:%M:%S"});
        tempSettings.fieldMappings.emplace_back(LogEntryField::LEVEL, std::make_optional<size_t>(2));
        tempSettings.fieldMappings.emplace_back(LogEntryField::MESSAGE, std::make_optional<size_t>(3));
    } else {
        tempSettings.fieldMappings.clear();
    }
    
    if (auto res = setSettings(tempSettings); !res) {
        return std::unexpected(LogParseError{ParseError::INVALID_REGEX_PATTERN, res.error().message, 0});
    }

    auto result = analyzeStream(filePaths, entryCallback, ParserErrorAction::Warn);

    if (auto res = setSettings(oldSettings); !res) {
        std::cerr << "Error restoring settings: " << res.error().message << '\n';
    }
    
    if(!result) {
        return std::unexpected(LogParseError{ParseError::UNKNOWN_ERROR, result.error().message, 0});
    }
    return {};
}

std::generator<const LogEntry&> LogAnalyzer::streamFilteredEntries(const filter::FilterExpression& expression) const {
    std::shared_lock<std::shared_mutex> lock(stateMutex_);
    for (const auto& entry : entries_) {
        auto evalResult = expression.evaluate(entry);
        if (evalResult && *evalResult) {
            co_yield entry;
        }
    }
}

std::generator<const LogEntry&> LogAnalyzer::streamSortedFilteredEntries(
    const filter::FilterExpression& expression, 
    filter::SortBy sortBy, 
    filter::SortOrder sortOrder
) const {
    auto filtered = getSortedFilteredEntries(expression, sortBy, sortOrder);
    if (filtered) {
        for (const auto& entry : *filtered) {
            co_yield entry;
        }
    }
}

std::generator<const LogEntry&> LogAnalyzer::streamAnalyze(
    std::istream& is, 
    std::string_view sourceIdentifier,
    ParserErrorAction /*errorAction*/,
    std::optional<filter::FilterExpression> filter,
    std::optional<std::function<LogEntry(LogEntry)>> transform,
    std::optional<CancellationToken*> cancellationToken,
    std::optional<ProgressCallback> /*progressCallback*/
) const {
    std::unique_ptr<ILogParser> parser;
    {
        std::shared_lock<std::shared_mutex> lock(stateMutex_);
        if (currentParser_) {
            parser = currentParser_->clone();
        }
    }

    if (!parser) co_return;

    std::string line;
    size_t lineNumber = 0;
    while (Utils::readLogLine(is, line, lineNumber == 0)) {
        if (cancellationToken && (*cancellationToken)->isCancelled()) break;
        lineNumber++;
        
        auto res = parser->processLine(line, lineNumber, std::string(sourceIdentifier));
        if (res && *res) {
            LogEntry entry = std::move(**res);
            if (filter) {
                auto eval = filter->evaluate(entry);
                if (!eval || !*eval) continue;
            }
            if (transform) {
                entry = (*transform)(std::move(entry));
            }
            co_yield entry;
        }
    }
    
    for (auto& res : parser->flushRemaining()) {
        if (res) {
            LogEntry entry = std::move(*res);
             if (filter) {
                auto eval = filter->evaluate(entry);
                if (!eval || !*eval) continue;
            }
            if (transform) {
                entry = (*transform)(std::move(entry));
            }
            co_yield entry;
        }
    }
}

std::generator<const LogEntry&> LogAnalyzer::filter(std::generator<const LogEntry&> input, const filter::FilterExpression& expression) const {
    for (const auto& entry : input) {
        auto evalResult = expression.evaluate(entry);
        if (evalResult && *evalResult) {
            co_yield entry;
        }
    }
}

std::generator<LogEntry> LogAnalyzer::transform(std::generator<const LogEntry&> input, std::function<LogEntry(LogEntry)> transformer) const {
    for (const auto& entry : input) {
        co_yield transformer(entry);
    }
}

std::generator<nlohmann::json> LogAnalyzer::project(std::generator<const LogEntry&> input, const FieldProjection& projection) const {
    for (const auto& entry : input) {
        nlohmann::json j;
        for (const auto& fieldName : projection.fieldsToInclude) {
             LogEntryField fieldEnum = Utils::stringToLogEntryField(fieldName);
             if (fieldEnum != LogEntryField::UNKNOWN) {
                 switch (fieldEnum) {
                     case LogEntryField::ID: if (entry.id) j[fieldName] = *entry.id; break;
                     case LogEntryField::TIMESTAMP: if (entry.timestamp) j[fieldName] = Utils::formatTimestamp(*entry.timestamp); break;
                     case LogEntryField::LEVEL: j[fieldName] = Utils::logLevelToString(entry.level); break;
                     case LogEntryField::MESSAGE: j[fieldName] = entry.message; break;
                     case LogEntryField::SOURCE_FILE: j[fieldName] = entry.sourceFile; break;
                     case LogEntryField::LINE_NUMBER: if (entry.sourceLineNumber) j[fieldName] = *entry.sourceLineNumber; break;
                     case LogEntryField::THREAD_ID: if (entry.threadId) j[fieldName] = *entry.threadId; break;
                     case LogEntryField::MODULE: if (entry.module) j[fieldName] = *entry.module; break;
                     case LogEntryField::HOST: if (entry.host) j[fieldName] = *entry.host; break;
                     default: break;
                 }
             } else {
                 if (entry.customFields.count(fieldName)) {
                     j[fieldName] = entry.customFields.at(fieldName);
                 }
             }
        }
        co_yield j;
    }
}

std::generator<const LogEntry&> LogAnalyzer::filterEntriesInternal(const filter::FilterExpression& expression) const {
    return streamFilteredEntries(expression);
}

std::generator<const LogEntry&> LogAnalyzer::sortEntriesInternal(std::generator<const LogEntry&> input, filter::SortBy sortBy, filter::SortOrder sortOrder) const {
    std::vector<LogEntry> entries;
    for (const auto& entry : input) {
        entries.push_back(entry);
    }
    
    auto sortLambda = [&](const LogEntry& a, const LogEntry& b) {
        if (sortOrder == filter::SortOrder::ASCENDING) {
            return lessByField(a, b, sortBy);
        }
        return lessByField(b, a, sortBy);
    };
    std::sort(entries.begin(), entries.end(), sortLambda);
    
    for (const auto& entry : entries) {
        co_yield entry;
    }
}
