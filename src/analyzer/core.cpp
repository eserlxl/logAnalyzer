// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

#include "analyzer/core.h"
#include "core/log/parser.h"
#include "core/log/parser_utils.h"
#include "core/log/i_parser_factory.h"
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
#include <mutex>
#include <expected>
#include <string_view>
#include <span>

#include "config/core.h" // Renamed from config/Core.h
#include "export/json.h"
#include "export/csv.h"
#include "filter/expression.h"

namespace {

// Single source of truth for constructing the analyzer's parser from a settings
// snapshot. All LogAnalyzer parser-creation sites (both constructors and their
// fallback paths, setSettings, and setCustomLogLevelMapping) route through here so
// the DefaultLogParser::create argument list lives in exactly one place.
ErrorCode::Result<std::unique_ptr<ILogParser>> makeConfiguredParser(
    const LogAnalyzerSettings& settings,
    const std::map<std::string, LogLevel, LogAnalyzerInternal::CaseInsensitiveLess>& customLogLevelMapping) {
    return DefaultLogParser::create(
        settings.lineParsePattern,
        settings.fieldMappings,
        customLogLevelMapping,
        settings.logEntryStartPattern,
        settings.caseSensitiveParsing,
        settings.parserErrorAction.value_or(ParserErrorAction::Warn),
        settings.maxMultilineBufferSize.value_or(DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE),
        true,        // threadSafe: LogAnalyzer should use a thread-safe parser
        std::nullopt // errorHandler: default to internal logging
    );
}

} // namespace

LogAnalyzer::LogAnalyzer()
    : currentSettings_(),
      customLogLevelMapping_(currentSettings_.customLogLevelMappings), // Initialize with settings' mappings
      currentParser_(nullptr) // Initialize to nullptr, then assign in body
{
    auto parser_or_error = makeConfiguredParser(currentSettings_, customLogLevelMapping_);

    if (parser_or_error) {
        currentParser_ = std::move(*parser_or_error);
    } else {
        // Fallback to known-good defaults so construction remains no-throw for user input issues.
        std::cerr << "Warning: Failed to initialize parser with current settings in default constructor: "
                  << parser_or_error.error().message << ". Falling back to built-in defaults." << '\n';
        currentSettings_ = LogAnalyzerSettings{};
        customLogLevelMapping_ = currentSettings_.customLogLevelMappings;
        auto fallback_or_error = makeConfiguredParser(currentSettings_, customLogLevelMapping_);
        if (!fallback_or_error) {
            std::cerr << "Fatal Error: Failed to initialize fallback parser in default constructor: "
                      << fallback_or_error.error().message << '\n';
            // Keep object constructible; operational APIs return structured errors
            // when parser initialization is unavailable.
            currentParser_.reset();
            return;
        }
        currentParser_ = std::move(*fallback_or_error);
    }

    for (const auto& config : currentSettings_.statisticConfigs) {
        if (auto collector = createStatisticCollector(config)) {
            collectors_.push_back(collector);
        }
    }
}
LogAnalyzer::LogAnalyzer(const LogAnalyzerSettings& settings)
    : currentSettings_(settings), // Initialize currentSettings_ with provided settings
      customLogLevelMapping_(settings.customLogLevelMappings), // Initialize customLogLevelMapping_ from settings
      currentParser_(nullptr) // Initialize to nullptr, then assign in body
{
    auto parser_or_error = makeConfiguredParser(currentSettings_, customLogLevelMapping_);

    if (parser_or_error) {
        currentParser_ = std::move(*parser_or_error);
    } else {
        std::cerr << "Warning: Failed to initialize parser in settings constructor: "
                  << parser_or_error.error().message << ". Falling back to built-in defaults." << '\n';
        currentSettings_ = LogAnalyzerSettings{};
        customLogLevelMapping_ = currentSettings_.customLogLevelMappings;
        auto fallback_or_error = makeConfiguredParser(currentSettings_, customLogLevelMapping_);
        if (!fallback_or_error) {
            std::cerr << "Fatal Error: Failed to initialize fallback parser in settings constructor: "
                      << fallback_or_error.error().message << '\n';
            // Keep object constructible; operational APIs return structured errors
            // when parser initialization is unavailable.
            currentParser_.reset();
            return;
        }
        currentParser_ = std::move(*fallback_or_error);
    }

    for (const auto& config : currentSettings_.statisticConfigs) {
        if (auto collector = createStatisticCollector(config)) {
            collectors_.push_back(collector);
        }
    }
}

LogAnalyzer::~LogAnalyzer() {
    std::unique_lock lock(pendingAsyncTasksMutex_);
    while (!pendingAsyncTasks_.empty()) {
        std::vector<std::future<void>> tasks;
        tasks.swap(pendingAsyncTasks_);
        lock.unlock();
        for (auto& task : tasks) {
            task.wait();
        }
        lock.lock();
    }
}

ErrorCode::Result<void> LogAnalyzer::setSettings(const LogAnalyzerSettings& settings) {
    auto newCustomLogLevelMapping = settings.customLogLevelMappings;
    std::vector<std::shared_ptr<IStatisticCollector>> newCollectors;
    newCollectors.reserve(settings.statisticConfigs.size());
    for (const auto& config : settings.statisticConfigs) {
        if (auto collector = createStatisticCollector(config)) {
            newCollectors.push_back(collector);
        }
    }

    auto parser_or_error = makeConfiguredParser(settings, newCustomLogLevelMapping);
    if (parser_or_error) {
        std::unique_lock<std::shared_mutex> lock(stateMutex_);
        currentSettings_ = settings;
        customLogLevelMapping_ = std::move(newCustomLogLevelMapping);
        collectors_ = std::move(newCollectors);
        currentParser_ = std::move(*parser_or_error);
        return {};
    } else {
        return std::unexpected(ErrorCode::Error(Code::InvalidRegex, "Failed to create parser with new settings: " + parser_or_error.error().message));
    }
}

const LogAnalyzerSettings& LogAnalyzer::getSettings() const {
    static thread_local LogAnalyzerSettings snapshot;
    std::shared_lock<std::shared_mutex> lock(stateMutex_);
    snapshot = currentSettings_;
    return snapshot;
}

void LogAnalyzer::clear() {
    std::unique_lock<std::shared_mutex> lock(stateMutex_);
    entries_.clear();
    levelCounts.clear();
    resetStatisticCollectors();
    lastReport = {};
}

void LogAnalyzer::setCustomLogLevelMapping(std::string_view levelString, LogLevel mappedLevel) {
    std::unique_lock<std::shared_mutex> lock(stateMutex_);
    auto previousMapping = customLogLevelMapping_;
    customLogLevelMapping_[std::string(levelString)] = mappedLevel;
    // Recreate the parser with the updated customLogLevelMapping_
    // This assumes that other settings (pattern, fieldMappings) are not changing,
    // and customLogLevelMapping_ is independent from currentSettings_.
    auto parser_or_error = makeConfiguredParser(currentSettings_, customLogLevelMapping_);

    if (parser_or_error) {
        currentParser_ = std::move(*parser_or_error);
    } else {
        customLogLevelMapping_ = std::move(previousMapping);
        std::cerr << "Warning: Failed to re-create parser after updating custom log levels: "
                  << parser_or_error.error().message << ". Keeping previous parser and mappings." << '\n';
    }
}



std::map<std::string, std::shared_ptr<ILogParserFactory>, LogAnalyzerInternal::CaseInsensitiveLess> LogAnalyzer::parserFactories;

ErrorCode::Result<void> LogAnalyzer::registerParserFactory(std::string_view formatIdentifier, std::shared_ptr<ILogParserFactory> factory) {
    if (!factory) {
        return std::unexpected(ErrorCode::Error::unexpected("Cannot register a null parser factory"));
    }
    parserFactories[std::string(formatIdentifier)] = std::move(factory);
    return {};
}

ErrorCode::Result<void> LogAnalyzer::selectParser(std::string_view formatIdentifier) {
    std::unique_lock<std::shared_mutex> lock(stateMutex_);
    auto it = parserFactories.find(std::string(formatIdentifier));
    if (it == parserFactories.end()) {
        return std::unexpected(ErrorCode::Error::unexpected("Parser factory not found for format: " + std::string(formatIdentifier)));
    }
    currentParserIdentifier_ = std::string(formatIdentifier);
    updateCurrentParser();
    return {};
}

std::string_view LogAnalyzer::getSelectedParserIdentifier() const {
    std::shared_lock<std::shared_mutex> lock(stateMutex_);
    return currentParserIdentifier_;
}

void LogAnalyzer::updateCurrentParser() {
    auto it = parserFactories.find(currentParserIdentifier_);
    if (it != parserFactories.end()) {
        currentParser_ = it->second->createParser(currentSettings_);
    }
}

ErrorCode::Result<void> LogAnalyzer::exportAsJson(
    std::ostream& out, 
    const filter::FilterExpression& expression, 
    bool includeSummary) const 
{
    auto result = getFilteredEntries(expression);
    if (!result.has_value()) {
        return std::unexpected(result.error());
    }

    nlohmann::json j;
    if (includeSummary) {
        j["summary"]["count"] = result.value().size();
    }
    j["entries"] = nlohmann::json::array();
    for (const auto& entry : result.value()) {
        j["entries"].push_back(entry.toJson());
    }

    out << dumpLogJson(j, 4);
    return {};
}

ErrorCode::Result<void> LogAnalyzer::exportAsCsv(
    std::ostream& out, 
    const filter::FilterExpression& expression, 
    bool includeHeader) const 
{
    auto result = getFilteredEntries(expression);
    if (!result.has_value()) {
        return std::unexpected(result.error());
    }

    if (includeHeader) {
        out << "id,timestamp,level,message,source_file\n";
    }
    for (const auto& entry : result.value()) {
        out << entry.id.value_or(0) << ",";
        if (entry.timestamp) {
            out << Utils::formatTimestamp(*entry.timestamp) << ",";
        } else {
            out << "N/A,";
        }
        out << Utils::logLevelToString(entry.level) << ",";
        
        std::string escapedMessage = entry.message;
        Utils::replaceAll(escapedMessage, "\"", "\"\"");
        out << "\"" << escapedMessage << "\","
            << entry.sourceFile << "\n";
    }

    return {};
}

std::vector<LogEntry> LogAnalyzer::getEntriesSnapshot() const {
    std::shared_lock<std::shared_mutex> lock(stateMutex_);
    return entries_;
}

std::unique_ptr<ILogParser> LogAnalyzer::cloneParser() const {
    std::shared_lock lock(stateMutex_);
    return currentParser_ ? currentParser_->clone() : nullptr;
}

ErrorCode::Result<std::unique_ptr<ILogParser>> LogAnalyzer::makePatternParser(const std::string& pattern) {
    std::shared_lock lock(stateMutex_);
    auto settings = currentSettings_;
    settings.customLogLevelMappings = customLogLevelMapping_;
    lock.unlock();

    settings.lineParsePattern = pattern;
    if (pattern == DEFAULT_LOG_REGEX_PATTERN_SV) {
        setDefaultFieldMappings(settings);
    }
    return makeConfiguredParser(settings, settings.customLogLevelMappings);
}

std::streampos LogAnalyzer::startParseProgress(
    std::istream& is, const std::optional<ProgressCallback>& callback) {
    if (!callback || !*callback || !is) {
        return 0;
    }

    auto* buffer = is.rdbuf();
    const auto start = buffer->pubseekoff(0, std::ios::cur, std::ios::in);
    if (start == std::streampos(-1)) {
        return 0;
    }
    const auto end = buffer->pubseekoff(0, std::ios::end, std::ios::in);
    buffer->pubseekpos(start, std::ios::in);
    if (end > 0) {
        (*callback)(0.0, "Starting");
    }
    return end > 0 ? end : std::streampos(0);
}

void LogAnalyzer::reportParseProgress(
    std::istream& is, std::streampos totalSize, size_t lineNumber,
    const std::optional<ProgressCallback>& callback) {
    if (!callback || !*callback) {
        return;
    }
    if (totalSize > 0) {
        const auto currentPos = is.tellg();
        if (currentPos != std::streampos(-1)) {
            double progress = (static_cast<double>(currentPos) / static_cast<double>(totalSize)) * 100.0;
            (*callback)(std::clamp(progress, 0.0, 100.0), "Parsing line " + std::to_string(lineNumber));
        }
    } else if (lineNumber % 1000 == 0) {
        (*callback)(0.0, "Parsing line " + std::to_string(lineNumber));
    }
}

std::pair<std::vector<LogEntry>, AnalysisReport> LogAnalyzer::parseAndReport(
    std::istream& is, const std::string& sourceIdentifier, ParserErrorAction errorAction,
    std::optional<CancellationToken*> cancellationToken,
    std::optional<ProgressCallback> progressCallback) {
    return parseAndReportWithParser(is, sourceIdentifier, errorAction,
                          cancellationToken, std::move(progressCallback), nullptr);
}

std::pair<std::vector<LogEntry>, AnalysisReport> LogAnalyzer::parseAndReportWithParser(
    std::istream& is, const std::string& sourceIdentifier, ParserErrorAction errorAction,
    std::optional<CancellationToken*> cancellationToken,
    std::optional<ProgressCallback> progressCallback, ILogParser* parser) {
    std::vector<LogEntry> parsedEntries;
    AnalysisReport report;
    report.status = ParseError::SUCCESS;

    std::unique_ptr<ILogParser> ownedParser;
    if (!parser) {
        ownedParser = cloneParser();
        parser = ownedParser.get();
    }
    if (!parser) {
        report.status = ParseError::UNKNOWN_ERROR;
        report.parseErrors.emplace_back(ParseError::UNKNOWN_ERROR, "No parser initialized", 0);
        return {parsedEntries, report};
    }

    const auto* token = cancellationToken.value_or(nullptr);
    auto cancelled = [token] { return token && token->isCancelled(); };
    const auto totalSize = cancelled() ? std::streampos(0) : startParseProgress(is, progressCallback);

    constexpr size_t MAX_WARNINGS_PER_INPUT = 10;
    size_t warningCount = 0;
    size_t suppressedWarnings = 0;
    auto emitWarning = [&](size_t errLine, const std::string& message) {
        if (errorAction != ParserErrorAction::Warn) {
            return;
        }
        if (warningCount < MAX_WARNINGS_PER_INPUT) {
            std::cerr << "Warning: Failed to parse line " << errLine
                      << " in " << sourceIdentifier << ": " << message << '\n';
            ++warningCount;
        } else {
            ++suppressedWarnings;
        }
    };
    auto recordParseError = [&](const ErrorCode::Error& err, size_t fallbackLine) {
        const size_t errLine = Utils::extractErrorLineNumber(err, fallbackLine);
        emitWarning(errLine, err.message);
        report.parseErrors.emplace_back(ParseError::PARTIAL_FAILURE, err.message, errLine, err);
    };
    auto handleParsedEntry = [&](LogEntry&& entry, size_t fallbackLine) {
        if (entry.hasParsingErrors()) {
            const size_t errLine = Utils::extractErrorLineNumber(entry.parsingErrors.front(), fallbackLine);
            const std::string errSummary = entry.getParsingErrorsAsString();
            if (errorAction == ParserErrorAction::Throw) {
                report.parseErrors.emplace_back(
                    ParseError::PARTIAL_FAILURE,
                    errSummary,
                    errLine,
                    entry.parsingErrors.front());
                return;
            }
            emitWarning(errLine, errSummary);
        }
        parsedEntries.push_back(std::move(entry));
        report.successfulParses++;
    };

    std::string line;
    size_t lineNumber = 0;
    while (!cancelled() && Utils::readLogLine(is, line, lineNumber == 0) && !cancelled()) {
        ++lineNumber;
        ++report.linesProcessed;

        auto resOpt = parser->processLine(line, lineNumber, sourceIdentifier);
        if (cancelled()) break;
        if (resOpt) {
            if (resOpt->has_value()) {
                handleParsedEntry(std::move(**resOpt), lineNumber);
            } else {
                recordParseError(resOpt->error(), lineNumber);
            }
        }

        reportParseProgress(is, totalSize, lineNumber, progressCallback);
    }

    if (is.bad()) {
        report.status = ParseError::FILE_ERROR;
        report.parseErrors.emplace_back(
            ErrorCode::Error::fileNotReadable(sourceIdentifier), lineNumber);
        return {parsedEntries, report};
    }

    if (!cancelled()) {
        auto flushResults = parser->flushRemaining();
        for (auto& result : flushResults) {
            if (cancelled()) break;
            if (result.has_value()) {
                handleParsedEntry(std::move(*result), lineNumber);
            } else {
                recordParseError(result.error(), lineNumber);
            }
        }
    }
    if (cancelled()) {
        report.status = ParseError::CANCELLED;
    } else if (totalSize > 0) {
        (*progressCallback)(100.0, "Complete");
    }

    if (suppressedWarnings > 0) {
        std::cerr << "Warning: " << suppressedWarnings
                  << " more parse warning(s) suppressed for " << sourceIdentifier << ".\n";
    }

    if (!report.parseErrors.empty() && report.status == ParseError::SUCCESS) {
        report.status = ParseError::PARTIAL_FAILURE;
    }
    
    return {parsedEntries, report};
}

void LogAnalyzer::setDefaultFieldMappings(LogAnalyzerSettings& settings)
{
    settings.fieldMappings.clear();
    settings.fieldMappings.emplace_back(LogEntryField::TIMESTAMP, std::make_optional<size_t>(1), std::vector<std::string>{"%Y-%m-%d %H:%M:%S"});
    settings.fieldMappings.emplace_back(LogEntryField::LEVEL, std::make_optional<size_t>(2));
    settings.fieldMappings.emplace_back(LogEntryField::MESSAGE, std::make_optional<size_t>(3));
}

AnalysisReport LogAnalyzer::getLastReportSnapshot() const
{
    std::shared_lock<std::shared_mutex> lock(stateMutex_);
    return lastReport;
}

const std::vector<LogEntry>& LogAnalyzer::getEntries() const
{
    return entries_;
}
