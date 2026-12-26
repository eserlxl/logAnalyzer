// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

#include "analyzer/core.h"
#include "core/log/parser.h"
#include "utils/core.h"
#include <fstream>
#include <iostream>
#include <algorithm>
#include <chrono>
#include <utility>
#include <future>
#include <functional>
#include <iterator>
#include <filesystem>

namespace {
ErrorCode::Result<std::pair<std::istream*, std::string>> openInputStream(
    const std::string& filePath,
    std::ifstream& file)
{
    if (filePath == Utils::STDIN_FILE_PATH) {
        return std::make_pair(static_cast<std::istream*>(&std::cin), std::string("stdin"));
    }
    std::error_code ec;
    const bool exists = std::filesystem::exists(filePath, ec);
    if (!ec && !exists) {
        return std::unexpected(ErrorCode::Error::fileNotFound(filePath));
    }
    if (std::filesystem::is_directory(filePath, ec)) {
        return std::unexpected(ErrorCode::Error::fileNotReadable(filePath));
    }
    file.open(filePath);
    if (!file.is_open()) {
        return std::unexpected(ErrorCode::Error::fileNotReadable(filePath));
    }
    return std::make_pair(static_cast<std::istream*>(&file), filePath);
}
} // namespace

ErrorCode::Result<AnalysisReport> LogAnalyzer::loadAndReplace(
    const std::string& filePath,
    ParserErrorAction errorAction,
    std::optional<CancellationToken*> cancellationToken,
    std::optional<ProgressCallback> progressCallback
) {
    return loadAndReplaceWithParser(filePath, errorAction, cancellationToken, std::move(progressCallback), nullptr);
}

ErrorCode::Result<AnalysisReport> LogAnalyzer::loadAndReplaceWithParser(
    const std::string& filePath,
    ParserErrorAction errorAction,
    std::optional<CancellationToken*> cancellationToken,
    std::optional<ProgressCallback> progressCallback,
    ILogParser* parser
) {
    std::ifstream file;
    auto streamResult = openInputStream(filePath, file);
    if (!streamResult) {
        return std::unexpected(streamResult.error());
    }
    auto [input, sourceName] = *streamResult;

    auto [parsedEntries, report] = parseAndReportWithParser(
        *input, sourceName, errorAction, cancellationToken, std::move(progressCallback), parser);
    if (input->bad()) {
        return std::unexpected(ErrorCode::Error::fileNotReadable(sourceName));
    }

    std::stable_sort(parsedEntries.begin(), parsedEntries.end(), [](const LogEntry& a, const LogEntry& b) {
        return a.timestamp < b.timestamp;
    });

    {
        std::unique_lock<std::shared_mutex> lock(stateMutex_);
        entries_ = std::move(parsedEntries);
        resetStatisticCollectors();

        // Process statistics for all newly loaded entries
        for (const auto& entry : entries_) {
            processEntryForStatistics(entry);
        }

        lastReport = report;
    }

    return report;
}

ErrorCode::Result<AnalysisReport> LogAnalyzer::loadAndReplace(const std::string& filePath, const std::string& pattern) {
    return loadAndReplaceWithPattern(filePath, pattern);
}

ErrorCode::Result<AnalysisReport> LogAnalyzer::loadAndReplaceWithPattern(
    const std::string& filePath, const std::string& pattern) {
    auto parser = makePatternParser(pattern);
    if (!parser) {
        return std::unexpected(ErrorCode::Error(Code::InvalidArgument, parser.error().message));
    }
    return loadAndReplaceWithParser(filePath, ParserErrorAction::Warn, std::nullopt, std::nullopt, parser->get());
}

ErrorCode::Result<AnalysisReport> LogAnalyzer::load(
    const std::string& filePath,
    ParserErrorAction errorAction,
    std::optional<CancellationToken*> cancellationToken,
    std::optional<ProgressCallback> progressCallback
) {
    return loadAndReplace(filePath, errorAction, cancellationToken, std::move(progressCallback));
}

std::expected<void, LogParseError> LogAnalyzer::load(const std::string& filePath, const std::string& pattern) {
    auto result = loadAndReplaceWithPattern(filePath, pattern);
    if (!result) {
        const auto status = result.error().code == Code::InvalidArgument
            ? ParseError::INVALID_REGEX_PATTERN : ParseError::UNKNOWN_ERROR;
        return std::unexpected(LogParseError{status, result.error().message, 0});
    }

    const auto& report = *result;
    if (report.status != ParseError::SUCCESS && report.status != ParseError::PARTIAL_FAILURE) {
        return std::unexpected(LogParseError{report.status, report.parseErrors.empty() ? "" : report.parseErrors[0].message, 0});
    }
    
    return {};
}

std::future<ErrorCode::Result<AnalysisReport>> LogAnalyzer::loadAsync(
    const std::string& filePath,
    ParserErrorAction errorAction,
    std::shared_ptr<CancellationToken> cancellationToken,
    std::optional<ProgressCallback> progressCallback
) {
    return launchLoad([this, filePath, errorAction, cancellationToken = std::move(cancellationToken),
                       progressCallback = std::move(progressCallback)]() mutable {
        return load(filePath, errorAction, cancellationToken.get(), std::move(progressCallback));
    });
}

std::future<ErrorCode::Result<AnalysisReport>> LogAnalyzer::loadAsync(const std::string& filePath, const std::string& pattern) {
    return launchLoad([this, filePath, pattern] {
        return loadAndReplaceWithPattern(filePath, pattern);
    });
}

std::future<ErrorCode::Result<AnalysisReport>> LogAnalyzer::launchLoad(
    std::function<ErrorCode::Result<AnalysisReport>()> task) {
    std::promise<void> done;
    std::lock_guard lock(pendingAsyncTasksMutex_);
    std::erase_if(pendingAsyncTasks_, [](const auto& future) {
        return future.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
    });
    pendingAsyncTasks_.push_back(done.get_future());
    return std::async(std::launch::async, [task = std::move(task), done = std::move(done)]() mutable {
        done.set_value_at_thread_exit();
        return task();
    });
}

ErrorCode::Result<AnalysisReport> LogAnalyzer::append(
    const std::string& filePath,
    ParserErrorAction errorAction,
    std::optional<CancellationToken*> cancellationToken,
    std::optional<ProgressCallback> progressCallback
) {
    return appendWithParser(filePath, errorAction, cancellationToken, std::move(progressCallback), nullptr);
}

ErrorCode::Result<AnalysisReport> LogAnalyzer::appendWithParser(
    const std::string& filePath,
    ParserErrorAction errorAction,
    std::optional<CancellationToken*> cancellationToken,
    std::optional<ProgressCallback> progressCallback,
    ILogParser* parser
) {
    std::ifstream file;
    auto streamResult = openInputStream(filePath, file);
    if (!streamResult) {
        return std::unexpected(streamResult.error());
    }
    auto [input, sourceName] = *streamResult;

    auto [newEntries, report] = parseAndReportWithParser(
        *input, sourceName, errorAction, cancellationToken, std::move(progressCallback), parser);
    if (input->bad()) {
        return std::unexpected(ErrorCode::Error::fileNotReadable(sourceName));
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

std::expected<void, LogParseError> LogAnalyzer::append(const std::string& filePath, const std::string& pattern) {
    auto parser = makePatternParser(pattern);
    if (!parser) {
        return std::unexpected(LogParseError{ParseError::INVALID_REGEX_PATTERN, parser.error().message, 0});
    }

    auto result = appendWithParser(filePath, ParserErrorAction::Warn, std::nullopt, std::nullopt, parser->get());
    if (!result) {
        return std::unexpected(LogParseError{ParseError::UNKNOWN_ERROR, result.error().message, 0});
    }
    return {};
}
