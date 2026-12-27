// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

#include "analyzer/core.h"
#include "parser_calls.h"
#include "core/log/parser.h"
#include "core/log/parser_utils.h"
#include "filter/core.h"
#include "utils/core.h"
#include "utils/dedup.h"
#include "core/error.h"
#include <nlohmann/json.hpp>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <utility>
#include <vector>

ErrorCode::Result<AnalysisReport> LogAnalyzer::streamIn(
    std::istream& is, 
    const std::string& sourceIdentifier, 
    ParserErrorAction errorAction,
    std::optional<CancellationToken*> cancellationToken,
    std::optional<ProgressCallback> progressCallback
) {
    return appendStream(is, sourceIdentifier, errorAction, cancellationToken, std::move(progressCallback), nullptr);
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
    if (!entryCallback) return std::unexpected(ErrorCode::Error::invalidArgument("entryCallback"));
    // The default parser sets the source before applying captures, which can be empty.
    const bool useSourceFallback = dynamic_cast<DefaultLogParser*>(&parser) == nullptr;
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

        std::string line;
        size_t lineNumber = 0;
        bool shouldContinue = true;
        auto deliver = [&](ErrorCode::Result<LogEntry>& result) -> ErrorCode::Result<void> {
            const ErrorCode::Error* error = result ? nullptr : &result.error();
            if (result && result->hasParsingErrors()) error = &result->parsingErrors.front();
            if (error) {
                const size_t errLine = Utils::extractErrorLineNumber(*error, lineNumber);
                const std::string reason = result ? result->getParsingErrorsAsString() : error->message;
                if (errorAction == ParserErrorAction::Throw) {
                    return std::unexpected(ErrorCode::Error(
                        error->code, displaySource + " line " + std::to_string(errLine) + ": " + reason, std::to_string(errLine)));
                }
                emitWarning(errLine, reason);
            }
            if (result) {
                if (useSourceFallback && result->sourceFile.empty()) result->sourceFile = displaySource;
                shouldContinue = entryCallback(*result);
            }
            return {};
        };
        while (shouldContinue && Utils::readLogLine(*input, line, lineNumber == 0)) {
            lineNumber++;
            if (auto result = LogAnalyzerInternal::processLine(parser, line, lineNumber, displaySource)) {
                if (auto delivered = deliver(*result); !delivered) return delivered;
            }
        }

        if (input->bad()) {
            return std::unexpected(ErrorCode::Error::fileNotReadable(displaySource));
        }

        if (shouldContinue) {
            for (auto& result : LogAnalyzerInternal::flushRemaining(parser)) {
                if (auto delivered = deliver(result); !delivered) return delivered;
                if (!shouldContinue) break;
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

std::generator<const LogEntry&> LogAnalyzer::streamFilteredEntries(filter::FilterExpression expression) const {
    if (!expression.validate()) co_return;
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
    filter::FilterExpression expression,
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
    if (cancelled() || (filter && !filter->validate())) co_return;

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
        if (transform && *transform) {
            *result = (*transform)(std::move(*result));
        }
        return true;
    };

    std::string line;
    while (!cancelled() && Utils::readLogLine(is, line, lineNumber == 0)) {
        if (cancelled()) co_return;
        ++lineNumber;
        auto result = LogAnalyzerInternal::processLine(*parser, line, lineNumber, sourceIdentifier);
        reportParseProgress(is, totalSize, lineNumber, progressCallback);
        if (result && !cancelled() && prepareEntry(*result) && !cancelled()) {
            co_yield **result;
        }
    }
    if (cancelled()) co_return;
    if (is.bad()) {
        throw ErrorCode::Error::fileNotReadable(sourceIdentifier);
    }

    for (auto& result : LogAnalyzerInternal::flushRemaining(*parser)) {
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

std::generator<const LogEntry&> LogAnalyzer::filter(std::generator<const LogEntry&> input, filter::FilterExpression expression) const {
    if (!expression.validate()) co_return;
    for (const auto& entry : input) {
        auto evalResult = expression.evaluate(entry);
        if (evalResult && *evalResult) {
            co_yield entry;
        }
    }
}

std::generator<LogEntry> LogAnalyzer::transform(std::generator<const LogEntry&> input, std::function<LogEntry(LogEntry)> transformer) const {
    for (const auto& entry : input) {
        co_yield transformer ? transformer(entry) : entry;
    }
}

std::generator<nlohmann::json> LogAnalyzer::project(std::generator<const LogEntry&> input, FieldProjection projection) const {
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
             } else if (const auto it = Utils::findCustomField(entry, fieldName); it != entry.customFields.end()) {
                 j[fieldName] = it->second;
             }
        }
        co_yield j;
    }
}
