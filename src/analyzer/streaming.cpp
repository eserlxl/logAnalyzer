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
        processEntriesForStatistics_NoLock(newEntries);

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
    auto parser = cloneParser();
    if (!parser) {
        return std::unexpected(ErrorCode::Error::unexpected("Failed to clone parser for stream analysis"));
    }
    return analyzeStreamWithParser(filePaths, entryCallback, errorAction, *parser);
}

ErrorCode::Result<void> LogAnalyzer::analyzeStreamWithParser(
    const std::vector<std::string>& filePaths, const std::function<bool(const LogEntry&)>& entryCallback,
    ParserErrorAction errorAction, ILogParser& parser) {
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
                parseResultOpt = parser.processLine(line, lineNumber, displaySource);
            } catch (const std::exception& e) {
                if (errorAction == ParserErrorAction::Throw) {
                    return std::unexpected(makeStreamParseError(Code::Unexpected, lineNumber, e.what()));
                }
                emitWarning(lineNumber, e.what());
                continue;
            }

            if (parseResultOpt) {
                auto& result = *parseResultOpt;
                if (result) {
                    LogEntry entry = std::move(*result);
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
                flushResults = parser.flushRemaining();
            } catch (const std::exception& e) {
                if (errorAction == ParserErrorAction::Throw) {
                    return std::unexpected(makeStreamParseError(Code::Unexpected, lineNumber, e.what()));
                }
                emitWarning(lineNumber, e.what());
                flushResults.clear();
            }
            for (auto& result : flushResults) {
                if (result) {
                    LogEntry entry = std::move(*result);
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
    auto parser = makePatternParser(pattern);
    if (!parser) {
        return std::unexpected(LogParseError{ParseError::INVALID_REGEX_PATTERN, parser.error().message, 0});
    }

    auto result = analyzeStreamWithParser(filePaths, entryCallback, ParserErrorAction::Warn, **parser);
    if (!result) {
        return std::unexpected(LogParseError{ParseError::UNKNOWN_ERROR, result.error().message, 0});
    }
    return {};
}

std::generator<const LogEntry&> LogAnalyzer::streamFilteredEntries(const filter::FilterExpression& expression) const {
    std::vector<LogEntry> matching;
    {
        std::shared_lock lock(stateMutex_);
        for (const auto& entry : entries_) {
            auto evalResult = expression.evaluate(entry);
            if (evalResult && *evalResult) {
                matching.push_back(entry);
            }
        }
    }
    for (const auto& entry : matching) {
        co_yield entry;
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
    std::istream& is, std::string_view sourceIdentifier, ParserErrorAction errorAction,
    std::optional<filter::FilterExpression> filter,
    std::optional<std::function<LogEntry(LogEntry)>> transform,
    std::optional<CancellationToken*> cancellationToken,
    std::optional<ProgressCallback> progressCallback) const {
    return streamAnalyzeOwned(is, std::string(sourceIdentifier), errorAction, std::move(filter),
                              std::move(transform), cancellationToken, std::move(progressCallback));
}

std::generator<const LogEntry&> LogAnalyzer::streamAnalyzeOwned(
    std::istream& is, std::string sourceIdentifier, ParserErrorAction errorAction,
    std::optional<filter::FilterExpression> filter,
    std::optional<std::function<LogEntry(LogEntry)>> transform,
    std::optional<CancellationToken*> cancellationToken,
    std::optional<ProgressCallback> progressCallback) const {
    const auto* token = cancellationToken.value_or(nullptr);
    auto cancelled = [token] { return token && token->isCancelled(); };
    if (cancelled()) co_return;

    auto parser = cloneParser();
    if (!parser) co_return;

    const auto totalSize = startParseProgress(is, progressCallback);
    constexpr size_t MAX_WARNINGS_PER_INPUT = 10;
    size_t warningCount = 0;
    size_t lineNumber = 0;
    auto handleError = [&](Code code, size_t errLine, const std::string& message) {
        if (errorAction == ParserErrorAction::Throw) {
            throw ErrorCode::Error(code, sourceIdentifier + " line " + std::to_string(errLine) +
                                   ": " + message, std::to_string(errLine));
        }
        if (errorAction == ParserErrorAction::Warn) {
            if (warningCount < MAX_WARNINGS_PER_INPUT) {
                std::cerr << "Warning: Failed to parse line " << errLine
                          << " in " << sourceIdentifier << ": " << message << '\n';
            }
            ++warningCount;
        }
    };
    auto prepareEntry = [&](ErrorCode::Result<LogEntry>& result) {
        if (!result) {
            const auto& error = result.error();
            handleError(error.code, Utils::extractErrorLineNumber(error, lineNumber), error.message);
            return false;
        }
        if (result->hasParsingErrors()) {
            const auto& error = result->parsingErrors.front();
            handleError(error.code, Utils::extractErrorLineNumber(error, lineNumber),
                        result->getParsingErrorsAsString());
        }
        if (filter) {
            auto eval = filter->evaluate(*result);
            if (!eval || !*eval) return false;
        }
        if (transform) {
            *result = (*transform)(std::move(*result));
        }
        return true;
    };

    std::string line;
    while (!cancelled()) {
        try {
            if (!Utils::readLogLine(is, line, lineNumber == 0)) break;
        } catch (...) {
            // With badbit exceptions enabled the stream can rethrow the buffer's exception.
            if (!is.bad()) throw;
            break;
        }
        if (cancelled()) co_return;
        ++lineNumber;
        std::optional<ErrorCode::Result<LogEntry>> result;
        try {
            result = parser->processLine(line, lineNumber, sourceIdentifier);
        } catch (const std::exception& e) {
            handleError(Code::Unexpected, lineNumber, e.what());
        }
        reportParseProgress(is, totalSize, lineNumber, progressCallback);
        if (result && !cancelled() && prepareEntry(*result) && !cancelled()) {
            co_yield **result;
        }
    }
    if (cancelled()) co_return;
    if (is.bad()) {
        throw ErrorCode::Error::fileNotReadable(sourceIdentifier);
    }

    std::vector<ErrorCode::Result<LogEntry>> remaining;
    try {
        remaining = parser->flushRemaining();
    } catch (const std::exception& e) {
        handleError(Code::Unexpected, lineNumber, e.what());
    }
    for (auto& result : remaining) {
        if (cancelled()) co_return;
        if (prepareEntry(result) && !cancelled()) {
            co_yield *result;
        }
    }

    if (warningCount > MAX_WARNINGS_PER_INPUT) {
        std::cerr << "Warning: " << warningCount - MAX_WARNINGS_PER_INPUT
                  << " more parse warning(s) suppressed for " << sourceIdentifier << ".\n";
    }
    if (!cancelled() && totalSize > 0) {
        (*progressCallback)(100.0, "Complete");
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
        auto j = nlohmann::json::object();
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
                     case LogEntryField::STRUCTURED_FIELD: if (entry.structuredData) j[fieldName] = *entry.structuredData; break;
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
