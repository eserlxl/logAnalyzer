// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

#include "analyzer/core.h"
#include "core/log/json_parser.h"
#include "core/log/parser.h"
#include "core/log/parser_utils.h"
#include "core/log/i_parser_factory.h"
#include "filter/core.h"
#include "stats/core.h"
#include "export/core.h"
#include "utils/core.h"
#include "utils/dedup.h"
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
#include <variant>

#include "config/core.h" // Renamed from config/Core.h
#include "export/json.h"
#include "export/csv.h"
#include "filter/expression.h"

namespace {

std::mutex parserFactoriesMutex;

// Numbers sort before text, and entries without the field come last.
using CustomSortValue = std::variant<long double, std::string_view, std::monostate>;

CustomSortValue customSortValue(std::string_view text) {
    const auto number = filter::detail::parseFilterNumber(text);
    if (!number) return text;
    return std::visit([](auto value) { return CustomSortValue(static_cast<long double>(value)); }, *number);
}

ErrorCode::Result<std::unique_ptr<ILogParser>> makePatternParserFromSettings(const LogAnalyzerSettings& settings) {
    return DefaultLogParser::create(
        settings.lineParsePattern,
        settings.fieldMappings,
        settings.customLogLevelMappings,
        settings.logEntryStartPattern,
        settings.caseSensitiveParsing,
        settings.parserErrorAction.value_or(ParserErrorAction::Warn),
        settings.maxMultilineBufferSize.value_or(DefaultLogParser::DEFAULT_MAX_BUFFER_SIZE),
        true, // Preserve key-value extraction from messages with the built-in parser.
        std::nullopt,
        settings.exportSettings.usesRawText()
    );
}

ErrorCode::Result<void> writeExport(std::ostream& out, const char* failure, auto write) {
    try {
        write();
        out.flush();
    } catch (const std::exception& error) {
        return std::unexpected(ErrorCode::Error::unexpected(std::string(failure) + ": " + error.what()));
    }
    if (!out.good()) {
        return std::unexpected(ErrorCode::Error::unexpected(failure));
    }
    return {};
}

} // namespace

LogAnalyzer::LogAnalyzer() {
    auto parser_or_error = makePatternParserFromSettings(currentSettings_);

    if (parser_or_error) {
        currentParser_ = std::move(*parser_or_error);
    } else {
        // Fallback to known-good defaults so construction remains no-throw for user input issues.
        std::cerr << "Warning: Failed to initialize parser with current settings in default constructor: "
                  << parser_or_error.error().message << ". Falling back to built-in defaults." << '\n';
        currentSettings_ = LogAnalyzerSettings{};
        auto fallback_or_error = makePatternParserFromSettings(currentSettings_);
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
    : currentSettings_(settings)
{
    auto parser_or_error = makePatternParserFromSettings(currentSettings_);

    if (parser_or_error) {
        currentParser_ = std::move(*parser_or_error);
    } else {
        std::cerr << "Warning: Failed to initialize parser in settings constructor: "
                  << parser_or_error.error().message << ". Falling back to built-in defaults." << '\n';
        currentSettings_ = LogAnalyzerSettings{};
        auto fallback_or_error = makePatternParserFromSettings(currentSettings_);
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
    auto newSettings = settings;
    std::vector<std::shared_ptr<IStatisticCollector>> newCollectors;
    newCollectors.reserve(newSettings.statisticConfigs.size());
    for (const auto& config : newSettings.statisticConfigs) {
        if (auto collector = createStatisticCollector(config)) {
            newCollectors.push_back(collector);
        }
    }

    std::unique_lock lock(stateMutex_);
    auto parser = makeConfiguredParser(newSettings, currentParserIdentifier_);
    if (!parser) {
        return std::unexpected(ErrorCode::Error(
            parser.error().code, "Failed to create parser with new settings: " + parser.error().message));
    }
    currentSettings_ = std::move(newSettings);
    collectors_ = std::move(newCollectors);
    currentParser_ = std::move(*parser);
    return {};
}

LogAnalyzerSettings LogAnalyzer::getSettings() const {
    std::shared_lock lock(stateMutex_);
    return currentSettings_;
}

void LogAnalyzer::clear() {
    std::unique_lock<std::shared_mutex> lock(stateMutex_);
    entries_.clear();
    resetStatisticCollectors_NoLock();
    lastReport = {};
}

void LogAnalyzer::replaceEntries(const std::vector<LogEntry>& newEntries) {
    replaceEntriesWithReport(newEntries, {});
}

bool LogAnalyzer::sortByTimestamp(std::span<LogEntry> entries) {
    if (std::ranges::is_sorted(entries, {}, &LogEntry::timestamp)) return false;
    std::ranges::stable_sort(entries, {}, &LogEntry::timestamp);
    return true;
}

void LogAnalyzer::sortByCustomField(std::span<LogEntry> entries, const std::string& key, filter::SortOrder order) {
    struct Key {
        CustomSortValue value;
        std::size_t source;
    };
    const auto prefixed = "custom." + key;
    // Parse each field just once and leave the text in place until comparisons finish.
    std::vector<Key> keys;
    keys.reserve(entries.size());
    for (auto& entry : entries) {
        const auto it = Utils::findCustomField(entry, prefixed, key);
        keys.push_back({it == entry.customFields.end() ? std::monostate{} : customSortValue(it->second), keys.size()});
    }
    std::ranges::stable_sort(keys, [order](const CustomSortValue& lhs, const CustomSortValue& rhs) {
        if (lhs.index() != rhs.index()) return lhs.index() < rhs.index();
        return order == filter::SortOrder::ASCENDING ? lhs < rhs : rhs < lhs;
    }, &Key::value);

    // Follow each permutation cycle once to avoid allocating another batch of entries.
    for (std::size_t i = 0; i < keys.size(); ++i) {
        auto dest = i;
        while (keys[dest].source != i) {
            const auto source = std::exchange(keys[dest].source, dest);
            std::swap(entries[dest], entries[source]);
            dest = source;
        }
        keys[dest].source = dest;
    }
}

void LogAnalyzer::replaceEntriesWithReport(std::vector<LogEntry> newEntries, AnalysisReport report) {
    sortByTimestamp(newEntries);

    std::unique_lock lock(stateMutex_);
    entries_ = std::move(newEntries);
    resetStatisticCollectors_NoLock();
    processEntriesForStatistics_NoLock(entries_);
    lastReport = std::move(report);
}

void LogAnalyzer::setCustomLogLevelMapping(std::string_view levelString, LogLevel mappedLevel) {
    std::unique_lock lock(stateMutex_);
    auto settings = currentSettings_;
    settings.customLogLevelMappings[std::string(levelString)] = mappedLevel;
    auto parser = makeConfiguredParser(settings, currentParserIdentifier_);
    if (!parser) {
        std::cerr << "Warning: Failed to re-create parser after updating custom log levels: "
                  << parser.error().message << ". Keeping previous parser and mappings." << '\n';
        return;
    }
    currentSettings_.customLogLevelMappings = std::move(settings.customLogLevelMappings);
    currentParser_ = std::move(*parser);
}

std::map<std::string, std::shared_ptr<ILogParserFactory>, LogAnalyzerInternal::CaseInsensitiveLess> LogAnalyzer::parserFactories;

ErrorCode::Result<void> LogAnalyzer::registerParserFactory(std::string_view formatIdentifier, std::shared_ptr<ILogParserFactory> factory) {
    if (!factory) {
        return std::unexpected(ErrorCode::Error::unexpected("Cannot register a null parser factory"));
    }
    std::lock_guard lock(parserFactoriesMutex);
    parserFactories[std::string(formatIdentifier)].swap(factory);
    return {};
}

ErrorCode::Result<void> LogAnalyzer::selectParser(std::string_view formatIdentifier) {
    std::unique_lock lock(stateMutex_);
    std::optional<std::string> identifier(std::in_place, formatIdentifier);
    auto parser = makeConfiguredParser(currentSettings_, identifier);
    if (!parser) {
        return std::unexpected(parser.error());
    }
    currentParser_ = std::move(*parser);
    currentParserIdentifier_ = std::move(identifier);
    return {};
}

std::string LogAnalyzer::getSelectedParserIdentifier() const {
    std::shared_lock lock(stateMutex_);
    return currentParserIdentifier_.value_or("");
}

ErrorCode::Result<std::unique_ptr<ILogParser>> LogAnalyzer::makeConfiguredParser(
    const LogAnalyzerSettings& settings, const std::optional<std::string>& identifier) {
    if (!identifier) {
        return makePatternParserFromSettings(settings);
    }

    std::shared_ptr<ILogParserFactory> factory;
    {
        std::lock_guard lock(parserFactoriesMutex);
        auto it = parserFactories.find(*identifier);
        if (it == parserFactories.end()) {
            return std::unexpected(ErrorCode::Error::unexpected("Parser factory not found for format: " + *identifier));
        }
        factory = it->second;
    }
    auto parser = factory->createParser(settings);
    if (!parser) {
        return std::unexpected(ErrorCode::Error::unexpected("Parser factory failed to create a parser for format: " + *identifier));
    }
    return parser;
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

    return writeExport(out, "Failed to write JSON output", [&] { out << dumpLogJson(j, 4); });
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

    constexpr char separator = ',';
    return writeExport(out, "Failed to write CSV output", [&] {
        if (includeHeader) {
            out << "id,timestamp,level,message,source_file\n";
        }
        for (const auto& entry : *result) {
            const auto timestamp = entry.timestamp ? Utils::formatTimestamp(*entry.timestamp) : "N/A";
            out << Exporter::formatCsvField(std::to_string(entry.id.value_or(0)), separator) << separator
                << Exporter::formatCsvField(timestamp, separator) << separator
                << Exporter::formatCsvField(Utils::logLevelToString(entry.level), separator) << separator
                << Exporter::formatCsvField(entry.message, separator) << separator
                << Exporter::formatCsvField(entry.sourceFile, separator) << '\n';
        }
    });
}

std::vector<LogEntry> LogAnalyzer::getEntriesSnapshot() const {
    std::shared_lock<std::shared_mutex> lock(stateMutex_);
    return entries_;
}

std::vector<LogEntry> LogAnalyzer::takeEntries() {
    std::unique_lock<std::shared_mutex> lock(stateMutex_);
    resetStatisticCollectors_NoLock(); // First, because a collector may throw.
    lastReport = {};
    return std::exchange(entries_, {});
}

std::unique_ptr<ILogParser> LogAnalyzer::cloneParser() const {
    std::shared_lock lock(stateMutex_);
    auto parser = currentParser_ ? currentParser_->clone() : nullptr;
    // Ingestion applies the call's error action and warning limit to each partial entry.
    if (auto* regex = dynamic_cast<DefaultLogParser*>(parser.get())) {
        regex->_parserErrorAction = ParserErrorAction::Ignore;
    } else if (auto* json = dynamic_cast<JsonLogParser*>(parser.get())) {
        json->parserErrorAction_ = ParserErrorAction::Ignore;
    }
    return parser;
}

ErrorCode::Result<std::unique_ptr<ILogParser>> LogAnalyzer::makePatternParser(const std::string& pattern) {
    auto settings = getSettings();
    settings.lineParsePattern = pattern;
    settings.parserErrorAction = ParserErrorAction::Ignore;
    if (pattern == DEFAULT_LOG_REGEX_PATTERN_SV) {
        setDefaultFieldMappings(settings);
    }
    return makePatternParserFromSettings(settings);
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
        const auto currentPos = is.rdbuf()->pubseekoff(0, std::ios::cur, std::ios::in);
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
    auto report = visitStream(is, sourceIdentifier, errorAction,
        [&](LogEntry&& entry) { parsedEntries.push_back(std::move(entry)); },
        cancellationToken, progressCallback, parser, ErrorRetention::All);
    return {std::move(parsedEntries), std::move(report)};
}

AnalysisReport LogAnalyzer::visitStream(
    std::istream& is, const std::string& sourceIdentifier, ParserErrorAction errorAction,
    const std::function<void(LogEntry&&)>& visitor, std::optional<CancellationToken*> cancellationToken,
    const std::optional<ProgressCallback>& progressCallback, ILogParser* parser, ErrorRetention retention) const {
    AnalysisReport report;

    std::unique_ptr<ILogParser> ownedParser;
    if (!parser) {
        ownedParser = cloneParser();
        parser = ownedParser.get();
    }
    if (!parser) {
        report.status = ParseError::UNKNOWN_ERROR;
        report.parseErrors.emplace_back(ParseError::UNKNOWN_ERROR, "No parser initialized", 0);
        return report;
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
    auto recordRejection = [&](size_t errLine, const std::string& message, const ErrorCode::Error& err) {
        report.status = ParseError::PARTIAL_FAILURE;
        if (retention == ErrorRetention::All || report.parseErrors.empty()) {
            report.parseErrors.emplace_back(report.status, message, errLine, err);
        }
    };
    auto handleParseError = [&](const ErrorCode::Error& err, size_t fallbackLine) {
        const size_t errLine = Utils::extractErrorLineNumber(err, fallbackLine);
        emitWarning(errLine, err.message);
        recordRejection(errLine, err.message, err);
    };
    auto handleParsedEntry = [&](LogEntry&& entry, size_t fallbackLine) {
        if (entry.hasParsingErrors()) {
            const size_t errLine = Utils::extractErrorLineNumber(entry.parsingErrors.front(), fallbackLine);
            const std::string errSummary = entry.getParsingErrorsAsString();
            if (errorAction == ParserErrorAction::Throw) {
                recordRejection(errLine, errSummary, entry.parsingErrors.front());
                return;
            }
            emitWarning(errLine, errSummary);
        }
        visitor(std::move(entry));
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
                handleParseError(resOpt->error(), lineNumber);
            }
        }

        reportParseProgress(is, totalSize, lineNumber, progressCallback);
    }

    if (is.bad()) {
        report.status = ParseError::FILE_ERROR;
        report.parseErrors.emplace_back(
            ErrorCode::Error::fileNotReadable(sourceIdentifier), lineNumber);
        return report;
    }

    if (!cancelled()) {
        auto flushResults = parser->flushRemaining();
        for (auto& result : flushResults) {
            if (cancelled()) break;
            if (result.has_value()) {
                handleParsedEntry(std::move(*result), lineNumber);
            } else {
                handleParseError(result.error(), lineNumber);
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

    return report;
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

std::span<const LogEntry> LogAnalyzer::getEntriesView() const {
    return entries_;
}

const AnalysisReport& LogAnalyzer::getLastReport() const {
    return lastReport;
}
