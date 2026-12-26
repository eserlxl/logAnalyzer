// SPDX-License-Identifier: GPL-3.0-only
// Copyright (c) 2026 Eser KUBALI

#ifndef LOG_ANALYZER_H
#define LOG_ANALYZER_H

#include "core/log/types.h"
#include "core/error.h"
#include "core/CaseInsensitiveLess.h"
#include <nlohmann/json_fwd.hpp>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <future>
#include <generator> // C++23 for std::generator
#include <shared_mutex>
#include <vector>
#include <string>
#include <string_view>
#include <map>
#include <optional>
#include <memory>
#include <functional>
#include <mutex>
#include <expected>
#include <span>
#include <iosfwd>
#include <utility>


// Forward declarations
class LogWriter;
class ILogParser;
class ILogParserFactory;
class IStatisticCollector;
struct StatisticConfig;

namespace filter {
class FilterExpression;
struct FilterCriteria;
enum class SortBy : uint8_t;
enum class SortOrder : uint8_t;
}

#include "config/core.h"

// New: Define a CancellationToken structure
struct CancellationToken {
    std::atomic<bool> cancelled = false;
    void cancel() { cancelled = true; }
    bool isCancelled() const { return cancelled.load(); }
};

// New: Define a ProgressCallback function type
using ProgressCallback = std::function<void(double progressPercentage, std::string_view message)>;

// New: Define a "LogView" concept or class that represents a pipeline stage.
// This could be an alias for a range, or a wrapper around a range.
// For now, a simple alias to a range of const LogEntry references.
// This will likely evolve as the ranges pipeline is built.
// The actual return type of range-based functions will be more complex, e.g., auto or specific range adaptors.
// For declarations, we'll use a placeholder or specify the underlying type.
// For now, let's represent it as a generator for simplicity in public APIs where lazy evaluation is key.
// Internally, it can be std::ranges::views::filter | std::ranges::views::transform etc.

// New: A dedicated structure/enum for specifying field projection.
struct FieldProjection {
    std::vector<std::string> fieldsToInclude; // Or a map for renaming
};

// New: FormattingOptions for Text-based output
struct TextOutputFormat {
    std::string entryDelimiter = "\n";
    std::string fieldDelimiter = " | ";
    std::string timestampFormat = "%Y-%m-%dT%H:%M:%S";
    std::vector<std::string> fieldsToOutput; // Order and selection
    bool includeHeader = true;
};

class LogAnalyzer {
    friend class LogWriter;

public:
    LogAnalyzer();
    virtual ~LogAnalyzer();
    explicit LogAnalyzer(const LogAnalyzerSettings& settings);
    ErrorCode::Result<void> setSettings(const LogAnalyzerSettings& settings);
    LogAnalyzerSettings getSettings() const;
    void clear();

    void replaceEntries(const std::vector<LogEntry>& newEntries);

    // New: Register a custom parser factory for a given format identifier
    // This allows users to extend parsing capabilities without modifying the core.
    static ErrorCode::Result<void> registerParserFactory(
        std::string_view formatIdentifier, 
        std::shared_ptr<ILogParserFactory> factory
    );

    // New: Select a parser by its identifier for subsequent loading operations.
    ErrorCode::Result<void> selectParser(std::string_view formatIdentifier);

    std::string getSelectedParserIdentifier() const;

    ErrorCode::Result<AnalysisReport> loadAndReplace(
        const std::string& filePath, 
        ParserErrorAction errorAction,
        std::optional<CancellationToken*> cancellationToken = std::nullopt,
        std::optional<ProgressCallback> progressCallback = std::nullopt
    );
    [[deprecated("Use loadAndReplace(const std::string& filePath, ParserErrorAction, std::optional<CancellationToken*>, std::optional<ProgressCallback>) instead.")]]
    ErrorCode::Result<AnalysisReport> loadAndReplace(const std::string& filePath, const std::string& pattern);
    
    ErrorCode::Result<AnalysisReport> load(
        const std::string& filePath, 
        ParserErrorAction errorAction,
        std::optional<CancellationToken*> cancellationToken = std::nullopt,
        std::optional<ProgressCallback> progressCallback = std::nullopt
    );
    [[deprecated("Use load(const std::string& filePath, ParserErrorAction, std::optional<CancellationToken*>, std::optional<ProgressCallback>) instead.")]]
    std::expected<void, LogParseError> load(const std::string& filePath, const std::string& pattern);
    
    std::future<ErrorCode::Result<AnalysisReport>> loadAsync(
        const std::string& filePath, 
        ParserErrorAction errorAction,
        std::shared_ptr<CancellationToken> cancellationToken = nullptr, // shared_ptr for async ownership
        std::optional<ProgressCallback> progressCallback = std::nullopt
    );
    [[deprecated("Use loadAsync(const std::string& filePath, ParserErrorAction, std::shared_ptr<CancellationToken>, std::optional<ProgressCallback>) instead.")]]
    std::future<ErrorCode::Result<AnalysisReport>> loadAsync(const std::string& filePath, const std::string& pattern);

    ErrorCode::Result<AnalysisReport> append(
        const std::string& filePath, 
        ParserErrorAction errorAction,
        std::optional<CancellationToken*> cancellationToken = std::nullopt,
        std::optional<ProgressCallback> progressCallback = std::nullopt
    );
    [[deprecated("Use append(const std::string&, ParserErrorAction, std::optional<CancellationToken*>, std::optional<ProgressCallback>) instead.")]]
    std::expected<void, LogParseError> append(const std::string& filePath, const std::string& pattern);

    // To bound memory, the report counts all lines and visited entries but keeps only the first rejection.
    ErrorCode::Result<AnalysisReport> visitFile(
        const std::string& filePath, ParserErrorAction errorAction,
        const std::function<void(LogEntry&&)>& visitor) const;
    
    ErrorCode::Result<AnalysisReport> streamIn(
        std::istream& is, 
        const std::string& sourceIdentifier, 
        ParserErrorAction errorAction,
        std::optional<CancellationToken*> cancellationToken = std::nullopt,
        std::optional<ProgressCallback> progressCallback = std::nullopt
    );
    ErrorCode::Result<void> analyzeStream(const std::vector<std::string>& filePaths, std::function<bool(const LogEntry&)> entryCallback, ParserErrorAction errorAction);
    [[deprecated("Use analyzeStream(const std::vector<std::string>&, std::function<bool(const LogEntry&)>, ParserErrorAction) instead.")]]
    std::expected<void, LogParseError> analyzeStream(const std::vector<std::string>& filePaths, std::function<bool(const LogEntry&)> entryCallback, const std::string& pattern);
    
    std::generator<const LogEntry&> streamFilteredEntries(filter::FilterExpression expression) const;

    std::generator<const LogEntry&> streamSortedFilteredEntries(
        filter::FilterExpression expression,
        filter::SortBy sortBy, 
        filter::SortOrder sortOrder
    ) const;

    // Iteration throws ErrorCode::Error on read failures for all actions and on parse failures with Throw.
    // The analyzer, input stream and any cancellation token must outlive iteration.
    std::generator<const LogEntry&> streamAnalyze(
        std::istream& is, 
        std::string_view sourceIdentifier,
        ParserErrorAction errorAction,
        std::optional<filter::FilterExpression> filter = std::nullopt,
        std::optional<std::function<LogEntry(LogEntry)>> transform = std::nullopt,
        std::optional<CancellationToken*> cancellationToken = std::nullopt,
        std::optional<ProgressCallback> progressCallback = std::nullopt
    ) const;

    // For single-threaded use. Use getEntriesSnapshot() for concurrent access.
    const std::vector<LogEntry>& getEntries() const;
    std::vector<LogEntry> getEntriesSnapshot() const;
    std::vector<LogEntry> takeEntries();
    // For single-threaded use. The view is valid until the next change.
    std::span<const LogEntry> getEntriesView() const;
    // For single-threaded use. The reference is valid until the next change.
    const AnalysisReport& getLastReport() const;
    AnalysisReport getLastReportSnapshot() const;
    
    void setCustomLogLevelMapping(std::string_view levelString, LogLevel mappedLevel);
    
    [[deprecated("Use getFilteredEntries(const filter::FilterExpression&) instead.")]]
    virtual ErrorCode::Result<std::vector<LogEntry>> getFilteredEntries(const filter::FilterCriteria& criteria) const;
    virtual ErrorCode::Result<std::vector<LogEntry>> getFilteredEntries(const filter::FilterExpression& expression) const;

    ErrorCode::Result<std::vector<LogEntry>> getSortedFilteredEntries(const filter::FilterCriteria& criteria, filter::SortBy sortBy, filter::SortOrder sortOrder) const;
    ErrorCode::Result<std::vector<LogEntry>> getSortedFilteredEntries(const filter::FilterExpression& expression, filter::SortBy sortBy, filter::SortOrder sortOrder) const;

    // Exporting
    ErrorCode::Result<void> exportAsJson(
        std::ostream& out, 
        const filter::FilterExpression& expression, 
        bool includeSummary = true
    ) const;

    ErrorCode::Result<void> exportAsCsv(
        std::ostream& out, 
        const filter::FilterExpression& expression, 
        bool includeHeader = true
    ) const;

    // New: Apply a filter, returning a new view (generator)
    std::generator<const LogEntry&> filter(std::generator<const LogEntry&> input, filter::FilterExpression expression) const;

    // New: Apply a transformation, returning a new view (generator)
    std::generator<LogEntry> transform(std::generator<const LogEntry&> input, std::function<LogEntry(LogEntry)> transformer) const; 
    
    // New: Apply a projection (select specific fields), returning a new view of a simplified structure
    std::generator<nlohmann::json> project(std::generator<const LogEntry&> input, FieldProjection projection) const;

    // Statistics Refactoring
    void addStatisticCollector(std::shared_ptr<IStatisticCollector> collector);
    void processEntryForStatistics(const LogEntry& entry);
    // New: Remove a specific statistic collector
    void removeStatisticCollector(const std::shared_ptr<IStatisticCollector>& collector);
    // New: Clear all statistic collectors
    void clearStatisticCollectors();
    // New: Reset all active collectors (clear their accumulated data)
    void resetStatisticCollectors();
    // New: Process a range of entries for statistics
    void processEntriesForStatistics(std::span<const LogEntry> entries); 
    void processEntriesForStatistics(std::generator<const LogEntry&> entries);
    std::map<std::string, nlohmann::json> getAllStatisticReports() const;

    // For single-threaded use. The pointer expires when the parser is replaced.
    ILogParser* getCurrentParser() const { return currentParser_.get(); }

    static bool lessByField(const LogEntry& lhs, const LogEntry& rhs, filter::SortBy key);
    static bool sortByTimestamp(std::span<LogEntry> entries);
    static void sortByCustomField(std::span<LogEntry> entries, const std::string& key, filter::SortOrder order);

    // Helper methods used by IO.cpp
    void setDefaultFieldMappings(LogAnalyzerSettings& settings);
    std::pair<std::vector<LogEntry>, AnalysisReport> parseAndReport(
        std::istream& is, 
        const std::string& sourceIdentifier, 
        ParserErrorAction errorAction,
        std::optional<CancellationToken*> cancellationToken = std::nullopt,
        std::optional<ProgressCallback> progressCallback = std::nullopt
    );
    virtual ErrorCode::Result<filter::FilterExpression> createFilterExpressionFromCriteria(const filter::FilterCriteria& criteria) const;

private:
    std::unique_ptr<ILogParser> cloneParser() const;
    ErrorCode::Result<std::unique_ptr<ILogParser>> makePatternParser(const std::string& pattern);

    ErrorCode::Result<AnalysisReport> loadAndReplaceWithParser(
        const std::string& filePath, ParserErrorAction errorAction,
        std::optional<CancellationToken*> cancellationToken,
        std::optional<ProgressCallback> progressCallback, ILogParser* parser);
    ErrorCode::Result<AnalysisReport> loadAndReplaceWithPattern(
        const std::string& filePath, const std::string& pattern);
    ErrorCode::Result<AnalysisReport> appendWithParser(
        const std::string& filePath, ParserErrorAction errorAction,
        std::optional<CancellationToken*> cancellationToken,
        std::optional<ProgressCallback> progressCallback, ILogParser* parser);
    ErrorCode::Result<AnalysisReport> appendStream(
        std::istream& input, const std::string& sourceName, ParserErrorAction errorAction,
        std::optional<CancellationToken*> cancellationToken,
        std::optional<ProgressCallback> progressCallback, ILogParser* parser);
    static ErrorCode::Result<void> analyzeStreamWithParser(
        const std::vector<std::string>& filePaths, const std::function<bool(const LogEntry&)>& entryCallback,
        ParserErrorAction errorAction, ILogParser& parser);
    std::future<ErrorCode::Result<AnalysisReport>> launchLoad(
        std::function<ErrorCode::Result<AnalysisReport>()> task);

    std::pair<std::vector<LogEntry>, AnalysisReport> parseAndReportWithParser(
        std::istream& is, const std::string& sourceIdentifier, ParserErrorAction errorAction,
        std::optional<CancellationToken*> cancellationToken,
        std::optional<ProgressCallback> progressCallback, ILogParser* parser);
    enum class ErrorRetention { First, All };
    AnalysisReport visitStream(
        std::istream& is, const std::string& sourceIdentifier, ParserErrorAction errorAction,
        const std::function<void(LogEntry&&)>& visitor, std::optional<CancellationToken*> cancellationToken,
        const std::optional<ProgressCallback>& progressCallback, ILogParser* parser, ErrorRetention retention) const;
    static std::streampos startParseProgress(
        std::istream& is, const std::optional<ProgressCallback>& callback);
    static void reportParseProgress(
        std::istream& is, std::streampos totalSize, size_t lineNumber,
        const std::optional<ProgressCallback>& callback);

    std::generator<const LogEntry&> streamAnalyzeOwned(
        std::istream& is, std::string sourceIdentifier, ParserErrorAction errorAction,
        std::optional<filter::FilterExpression> filter,
        std::optional<std::function<LogEntry(LogEntry)>> transform,
        std::optional<CancellationToken*> cancellationToken,
        std::optional<ProgressCallback> progressCallback) const;

    static ErrorCode::Result<std::unique_ptr<ILogParser>> makeConfiguredParser(
        const LogAnalyzerSettings& settings, const std::optional<std::string>& identifier);
    void replaceEntriesWithReport(std::vector<LogEntry> newEntries, AnalysisReport report);

    mutable std::shared_mutex stateMutex_;

    std::vector<LogEntry> entries_;
    AnalysisReport lastReport;
    LogAnalyzerSettings currentSettings_;
    std::unique_ptr<ILogParser> currentParser_;
    std::vector<std::shared_ptr<IStatisticCollector>> collectors_;

    std::vector<std::future<void>> pendingAsyncTasks_;
    std::mutex pendingAsyncTasksMutex_;

    // Internal map to store registered parser factories
    static std::map<std::string, std::shared_ptr<ILogParserFactory>, LogAnalyzerInternal::CaseInsensitiveLess> parserFactories;
    std::optional<std::string> currentParserIdentifier_;

    ErrorCode::Result<std::vector<LogEntry>> getFilteredEntries_NoLock(const filter::FilterExpression& expression) const;
    
    static std::shared_ptr<IStatisticCollector> createStatisticCollector(const StatisticConfig& config);
    void resetStatisticCollectors_NoLock();
    void processEntryForStatistics_NoLock(const LogEntry& entry);
    void processEntriesForStatistics_NoLock(std::span<const LogEntry> entries);
};

#endif // LOG_ANALYZER_H
