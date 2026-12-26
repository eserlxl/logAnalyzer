# C++ API Reference

The `logAnalyzer` core functionality is exposed through a C++ API, allowing developers to integrate log analysis capabilities directly into their own applications.

## Configuration Class: `LogAnalyzerSettings`

The `LogAnalyzerSettings` class holds all configuration parameters for the analysis process. It provides a fluent API for easy configuration in C++ code.

### Header
```cpp
#include "config/settings.h"
```

### Fluent API Example

```cpp
LogAnalyzerSettings settings;
settings.setLineParsePattern(R"(^(\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}) ([A-Z]+): (.*)$)")
        .setCaseSensitiveParsing(false)
        .setLogEntryStartPattern(R"(^\d{4}-\d{2}-\d{2})")
        .addFieldMapping(LogEntryField::TIMESTAMP, 1, "%Y-%m-%d %H:%M:%S")
        .addFieldMapping(LogEntryField::LEVEL, 2)
        .addFieldMapping(LogEntryField::MESSAGE, 3)
        .addCustomLogLevelMapping("WRN", LogLevel::WARNING)
        .addFilterRule({LogEntryField::LEVEL, FilterOperator::EQUALS, "ERROR"})
        .setExportPath("errors.json")
        .setExportFormat(ExportFormat::JSON);
```

### Key Methods

- `setLineParsePattern(std::string pattern)`: Sets the regex for parsing lines.
- `setCaseSensitiveParsing(bool)`: Enables/disables case sensitivity for parsing.
- `setLogEntryStartPattern(std::optional<std::string> pattern)`: Sets the pattern for multi-line log entry starts.
- `addFieldMapping(LogEntryField field, int groupIndex, const std::string& format = "")`: Maps a regex group to a standard field.
- `addFieldMapping(const std::string& customFieldName, int groupIndex, const std::string& format = "")`: Maps a regex group to a custom field.
- `addCustomLogLevelMapping(std::string label, LogLevel level)`: Maps a string in the log to an internal log level.
- `addFilterRule(filter::FilterRule rule)`: Adds a simple filter rule.
- `setExportSettings(ExportSettings es)`: Sets the complete export configuration.
- `setExportPath(std::string path)`: Shortcut to set the export output path.
- `setExportFormat(ExportFormat format)`: Shortcut to set the export format.

## Core Class: `LogAnalyzer`

The `LogAnalyzer` class is the main entry point for the library. It manages log settings, parsing, filtering, statistics, and export.

### Header
```cpp
#include "analyzer/core.h"
```

### Initialization

```cpp
// Initialize with default settings
LogAnalyzer analyzer;

// Initialize with custom settings
LogAnalyzerSettings settings;
// ... configure settings ...
LogAnalyzer analyzer(settings);
```

### Settings and Parser Selection

`getSettings()` returns a copy of the analyzer's current settings. Use `auto`
to store the copy or `const auto&` to extend its lifetime. Code that binds the
result to `auto&` must change.

Register a factory with `registerParserFactory()` and activate it with
`selectParser()`. Settings and custom log level changes rebuild the selected
parser. A failed rebuild preserves the previous parser and settings.

### Loading Logs

#### Synchronous Load
Load a log file completely into memory.

```cpp
ErrorCode::Result<AnalysisReport> load(
    const std::string& filePath, 
    CLIConfig::ParserErrorAction errorAction = CLIConfig::ParserErrorAction::LOG,
    std::optional<CancellationToken*> cancellationToken = std::nullopt,
    std::optional<ProgressCallback> progressCallback = std::nullopt
);
```

#### Asynchronous Load
Load a log file asynchronously. The analyzer waits for in-flight loads during destruction.

```cpp
std::future<ErrorCode::Result<AnalysisReport>> loadAsync(
    const std::string& filePath, 
    CLIConfig::ParserErrorAction errorAction,
    std::shared_ptr<CancellationToken> cancellationToken = nullptr,
    std::optional<ProgressCallback> progressCallback = std::nullopt
);
```

#### Stream Processing
Use `streamIn` to read entries into the analyzer, or `streamAnalyze` to yield entries as
they are parsed. With `ParserErrorAction::Throw`, iterating `streamAnalyze` throws
`ErrorCode::Error` at the failed line. `Warn` reports parse failures to standard error and
`Ignore` handles them silently. Both yield usable entries with field errors attached.
A missing or null cancellation token leaves parsing enabled.

Use `getEntriesSnapshot()` and `getLastReportSnapshot()` when another thread may
change the analyzer. `getEntries()`, `getEntriesView()` and `getLastReport()`
are for single-threaded use. The view and report reference are valid until the
next change. `replaceEntries()` sorts by timestamp, preserves the order of equal
timestamps and rebuilds statistics from the replacement entries.

```cpp
ErrorCode::Result<AnalysisReport> streamIn(
    std::istream& is, 
    const std::string& sourceIdentifier, 
    CLIConfig::ParserErrorAction errorAction,
    // ...
);
```

### Filtering

Retrieve log entries that match specific criteria. The filtered generator takes a
snapshot when iteration starts, so the analyzer can change while the generator is open.

```cpp
// Using the new FilterExpression system
ErrorCode::Result<std::vector<LogEntry>> getFilteredEntries(
    const filter::FilterExpression& expression
) const;

// Streaming filtered entries (C++23 generator)
std::generator<const LogEntry&> streamFilteredEntries(
    const filter::FilterExpression& expression
) const;
```

### Exporting

Export filtered logs to various formats.

```cpp
// Export to CSV
void exportAsCsv(
    std::ostream& out, 
    const filter::FilterExpression& expression, 
    char delimiter = ',', 
    std::string_view timestampFormat = "%Y-%m-%dT%H:%M:%S.%fZ"
) const;

// Export to JSON
void exportAsJson(
    std::ostream& out, 
    const filter::FilterExpression& expression, 
    bool prettyPrint, 
    std::string_view timestampFormat = "%Y-%m-%dT%H:%M:%S.%fZ"
) const;
```

### Statistics

Configure and retrieve statistics.

```cpp
// Add a collector
analyzer.addStatisticCollector(std::make_shared<TopMessagesCollector>(5));

// Process entries
analyzer.processEntriesForStatistics(analyzer.getEntriesView());

// Get reports
std::map<std::string, json> reports = analyzer.getAllStatisticReports();
```

## Data Structures

### `LogEntry`

Represents a single log line.

```cpp
struct LogEntry {
    std::string id;
    std::chrono::system_clock::time_point timestamp;
    LogLevel level;
    std::string message;
    std::string source; // Filename or identifier
    size_t lineNumber;
    std::map<std::string, std::string> customFields;
    // ...
};
```

### `AnalysisReport`

Contains summary information about a load operation.

```cpp
struct AnalysisReport {
    size_t totalLines;
    size_t processedLines;
    size_t skippedLines;
    size_t errorLines;
    std::chrono::milliseconds duration;
    // ...
};
```

## Error Handling

The API uses `ErrorCode::Result<T>` (aliased to `std::expected` or similar) to return results or errors.

```cpp
auto result = analyzer.load("app.log");
if (!result) {
    std::cerr << "Error: " << result.error().message << '\n';
}
```

### Error Boundary Policy

- Public operational APIs are designed to report recoverable failures via `ErrorCode::Result<T>` instead of throwing (for example: `load*`, `append`, `streamIn`, `analyzeStream`, `getFilteredEntries`, `setSettings`).
- Invalid user input (bad files, invalid regex/settings, malformed expression/config data) should surface as structured error codes/messages.
- Constructors may still throw only for unrecoverable initialization failures after fallback attempts.
- Deprecated legacy overloads returning `std::expected<void, LogParseError>` preserve their existing contract.
