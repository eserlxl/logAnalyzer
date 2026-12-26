# C++ API Reference

The `logAnalyzer` library exposes configuration, parsing, filtering, statistics, and export classes for C++23 applications.

## Configuration Class: `LogAnalyzerSettings`

`LogAnalyzerSettings` holds parsing, filtering, statistics, and export settings, and provides a fluent API and JSON loaders.

### Header

```cpp
#include "config/settings.h"
```

### Fluent API Example

```cpp
#include "config/settings.h"

LogAnalyzerSettings makeSettings() {
    LogAnalyzerSettings settings;
    settings.setLineParsePattern(R"(^(\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}) ([A-Z]+): (.*)$)")
            .setCaseSensitiveParsing(false)
            .setLogEntryStartPattern(R"(^\d{4}-\d{2}-\d{2})")
            .addFieldMapping(LogEntryField::TIMESTAMP, 1, "%Y-%m-%d %H:%M:%S")
            .addFieldMapping(LogEntryField::LEVEL, 2)
            .addFieldMapping(LogEntryField::MESSAGE, 3)
            .addCustomLogLevelMapping("WRN", LogLevel::WARNING)
            .addFilterRule({LogEntryField::LEVEL, filter::FilterOperator::EQUALS, "ERROR"})
            .setExportPath("errors.json")
            .setExportFormat(ExportFormat::JSON);
    return settings;
}
```

### Key Methods

- `static std::expected<LogAnalyzerSettings, std::vector<std::string>> fromFile(const std::filesystem::path& filePath, bool expandEnv = true, std::vector<std::string>* loadedFiles = nullptr)` resolves [includes](configuration.md#configuration-includes) relative to each file, optionally expands environment variables, and validates the merged settings. It appends the canonical path of every file that it reads to `loadedFiles`.
- `static std::expected<LogAnalyzerSettings, std::vector<std::string>> fromJson(const std::string& jsonContent)` parses and validates a JSON string. It rejects `includes` because the string has no file path. Use `fromFile` to load includes.
- `void merge(const LogAnalyzerSettings& other)` keeps the current parsing pattern and field mappings when the corresponding values in `other` match the built-in defaults. A different mapping list updates matching fields and adds new ones.
- `std::string toJson() const`: Serializes settings to JSON.
- `std::vector<std::string> validate() const`: Returns validation error messages (empty when valid).
- `setLineParsePattern(std::string p)`: Sets the regex for parsing lines.
- `setCaseSensitiveParsing(bool b)`: Enables or disables case sensitivity for parsing.
- `setLogEntryStartPattern(std::optional<std::string> p)`: Sets the regex for multi-line entry starts (`""` clears it).
- `addFieldMapping(LogEntryField f, int gi, const std::string& fmt = "")`: Maps a 1-based capture group to a standard field.
- `addFieldMapping(const std::string& customFieldName, int gi, const std::string& fmt = "")`: Maps a 1-based capture group to a custom field.
- `addCustomLogLevelMapping(std::string s, LogLevel l)`: Maps a log level string to an internal `LogLevel`.
- `addFilterRule(filter::FilterRule r)`: Adds a filter rule.
- `setExportSettings(ExportSettings es)`: Sets the complete export configuration.
- `setExportPath(std::string p)`: Sets the export output path.
- `setExportFormat(ExportFormat f)`: Sets the export format.
- `addStatisticConfig(StatisticConfig sc)`: Adds a statistic configuration.

## Core Class: `LogAnalyzer`

`LogAnalyzer` manages settings, parser selection, log loading, filtering, statistics, and export.

### Header

```cpp
#include "analyzer/core.h"
```

### Initialization

```cpp
#include "analyzer/core.h"

void initAnalyzers() {
    // Initialize with default settings
    LogAnalyzer defaultAnalyzer;

    // Initialize with custom settings
    LogAnalyzerSettings settings;
    settings.setCaseSensitiveParsing(false);
    LogAnalyzer customAnalyzer(settings);
}
```

### Settings and Parser Selection

`getSettings()` returns a copy of the analyzer's current settings. Use `auto`
to store the copy or `const auto&` to extend its lifetime. Code that binds the
result to `auto&` must change.

Register a factory with `registerParserFactory()` and activate it with
`selectParser()`. Settings and custom log level changes rebuild the selected
parser. A failed rebuild preserves the previous parser and settings.
`getSelectedParserIdentifier()` returns a `std::string` copy that remains valid
across concurrent parser changes. It is empty before the first selection.

The built-in regex parser and `RegexLogParserFactory` both extract `key=value`
pairs from the message into `customFields`. Explicit named captures take
precedence over those pairs.

For both regex and JSON, `parseLine` and `processLine` keep successfully
parsed fields and attach field errors to `parsingErrors` under `Ignore` and `Warn`.
`Warn` also sends one warning to the configured logger or standard error.
`Throw` returns the first error in `std::unexpected`. When the entire line
fails to parse, `processLine` returns the error for all actions. Direct
`parseLine` calls under `Ignore` or `Warn` return an `UNKNOWN` entry containing
the original line and the error. Analyzer ingestion methods apply their own
per-call action and warning limit.

`JsonLogParser` reads one JSON object per line. Register `JsonLogParserFactory`
from `core/log/json_parser_factory.h` and call `selectParser("json")` to use
it with `LogAnalyzer`. It uses the [same keys and aliases as the CLI](cli-reference.md#parsing).
Only the first present key for a field is consumed, even if its value has the wrong type.
Numeric timestamps are Unix seconds with an optional fraction or 13-digit milliseconds.
Numeric levels use their decimal text for lookup in `customLogLevelMappings` before
the default Pino mappings.

`JsonLogParser::processLine` and `processStream` skip blank lines while preserving
physical line numbers. In `LogEntry::customFields`, strings contain the decoded
text, null values are absent, and numbers, booleans, objects and arrays use
compact JSON text. For example, `"request_id":"abc-123"` matches
`request_id = 'abc-123'`. When the input omits `structuredData`, the parser
also keeps the extra fields there with their original JSON types, including null.

### Loading Logs

#### Synchronous Load

Load a log file into memory. It replaces the entries of the analyzer, like `loadAndReplace`;
use `append` to add the entries of another file.

```cpp
ErrorCode::Result<AnalysisReport> load(
    const std::string& filePath,
    ParserErrorAction errorAction,
    std::optional<CancellationToken*> cancellationToken = std::nullopt,
    std::optional<ProgressCallback> progressCallback = std::nullopt
);
```

#### Visiting Files

`visitFile` calls the visitor synchronously for each usable entry in input order,
including the final buffered entry. Move the entry into your own storage to keep
it after the callback returns. The analyzer keeps no reference to the visitor
and leaves its entries, statistics and last report unchanged.

```cpp
ErrorCode::Result<AnalysisReport> visitFile(
    const std::string& filePath, ParserErrorAction errorAction,
    const std::function<void(LogEntry&&)>& visitor) const;
static bool sortByTimestamp(std::span<LogEntry> entries);
```

Use `-` for standard input. An empty visitor returns `Code::InvalidArgument`.
Open or read failures return an error. Entries already moved into the caller's
storage stay there. Visitor exceptions propagate.

`visitFile` counts all physical lines and all entries delivered to the visitor.
Its per-file report keeps only the first rejected entry's error in `parseErrors`.
Any rejection sets the status to `PARTIAL_FAILURE`. Even with `Throw`, parsing
continues past bad entries. `Warn` still prints up to ten warnings per input
and the number suppressed. The reports from `parseAndReport`, `load`,
`loadAndReplace`, `append`, and `streamIn` keep every rejection.

To combine files, append each visited entry to one vector and call
`sortByTimestamp` once. It returns `false` for chronological input. Otherwise
it sorts and returns `true`. Missing timestamps come first, and equal timestamps
keep file and line order.

#### Asynchronous Load

Load a log file asynchronously. The analyzer waits for in-flight loads during destruction.

```cpp
std::future<ErrorCode::Result<AnalysisReport>> loadAsync(
    const std::string& filePath,
    ParserErrorAction errorAction,
    std::shared_ptr<CancellationToken> cancellationToken = nullptr,
    std::optional<ProgressCallback> progressCallback = std::nullopt
);
```

#### Stream Processing

`streamIn` appends entries from a stream just as `append` does for a file.
Both take the progress callback by value and forward it by move. They merge
entries in timestamp order, keeping existing entries first on ties, and update
statistics and the last report together. A read error leaves all three unchanged.

Use `streamAnalyze` to yield entries as they are parsed.
With `ParserErrorAction::Throw`, iterating `streamAnalyze` throws
`ErrorCode::Error` at the failed line. `Warn` reports parse failures to standard error and
`Ignore` handles them silently. Both yield usable entries with field errors attached.
If a read fails, the next attempt to advance the generator throws `ErrorCode::Error`
with `Code::FileNotReadable` for every parser action. The generator discards any
incomplete entry and skips the `Complete` progress notification.
A missing or null cancellation token leaves parsing enabled. Cancellation is checked between
lines. Cancelling `streamAnalyze` ends iteration without reporting a read error.
A load that waits for a pipe ends when the next line arrives or the pipe closes.

Use `getEntriesSnapshot()` and `getLastReportSnapshot()` when another thread may
change the analyzer. `getEntries()`, `getEntriesView()`, `getLastReport()` and
`getCurrentParser()` are for single-threaded use. The view and report reference
are valid until the next change. The parser pointer expires when a selection,
settings update or custom level mapping replaces the parser.
`replaceEntries()` sorts by timestamp, preserves the order of equal
timestamps and rebuilds statistics from the replacement entries.
`takeEntries()` moves the entries out without a copy and leaves the analyzer empty,
with its statistics and last report reset.

```cpp
ErrorCode::Result<AnalysisReport> streamIn(
    std::istream& is,
    const std::string& sourceIdentifier,
    ParserErrorAction errorAction,
    std::optional<CancellationToken*> cancellationToken = std::nullopt,
    std::optional<ProgressCallback> progressCallback = std::nullopt
);
```

```cpp
std::generator<const LogEntry&> streamAnalyze(
    std::istream& is,
    std::string_view sourceIdentifier,
    ParserErrorAction errorAction,
    std::optional<filter::FilterExpression> filter = std::nullopt,
    std::optional<std::function<LogEntry(LogEntry)>> transform = std::nullopt,
    std::optional<CancellationToken*> cancellationToken = std::nullopt,
    std::optional<ProgressCallback> progressCallback = std::nullopt
) const;
```

### Filtering

The query generators own their filters and projections from the time of the call.
You can pass temporaries or change the original arguments before iteration.
Keep the analyzer alive during iteration. The filtered generators take a snapshot
of the matching entries when iteration starts, so the analyzer can then change.

The sorted queries reorder only the matching entries in their own result. Equal keys retain
their input order in both directions. If filtering fails, `getSortedFilteredEntries` returns
the filter error and `streamSortedFilteredEntries` yields no entries.

```cpp
virtual ErrorCode::Result<std::vector<LogEntry>> getFilteredEntries(const filter::FilterExpression& expression) const;
std::generator<const LogEntry&> streamFilteredEntries(filter::FilterExpression expression) const;
ErrorCode::Result<std::vector<LogEntry>> getSortedFilteredEntries(
    const filter::FilterExpression& expression, filter::SortBy sortBy, filter::SortOrder sortOrder) const;
std::generator<const LogEntry&> streamSortedFilteredEntries(
    filter::FilterExpression expression, filter::SortBy sortBy, filter::SortOrder sortOrder) const;
std::generator<const LogEntry&> filter(
    std::generator<const LogEntry&> input, filter::FilterExpression expression) const;
std::generator<nlohmann::json> project(
    std::generator<const LogEntry&> input, FieldProjection projection) const;
```

Example:

```cpp
#include "analyzer/core.h"
#include "filter/condition.h"
#include "filter/expression.h"

ErrorCode::Result<std::vector<LogEntry>> filterErrors(const LogAnalyzer& analyzer) {
    auto cond = filter::FilterCondition::createTyped(
        LogEntryField::LEVEL,
        filter::FilterOperator::EQUALS,
        "ERROR",
        filter::FilterValueType::LOG_LEVEL
    );
    if (!cond) {
        return std::unexpected(cond.error());
    }
    const auto expr = filter::FilterExpression::makeCondition(*cond);
    return analyzer.getFilteredEntries(expr);
}
```

### Exporting

Export filtered logs directly from `LogAnalyzer` as JSON or CSV. For `PLAINTEXT`, `NDJSON`, `XML`, custom delimiters, or field selection, use `Exporter` from `include/export/core.h`.

`Exporter::exportLogEntries(out, entries, settings)` writes entries to the supplied stream in their original order.
The CLI opens `outputPath` in either mode and applies `sortBy` and `sortOrder` before batch export.

| Output | `ExportSettings` members |
| :--- | :--- |
| Format and field selection | `format` selects the output format. Use `fieldsToExport` for CSV, JSON, NDJSON and XML. Each `ExportFieldMapping` can supply a `customHeader` and a timestamp format. |
| Text | `textFormatString` sets the template and `useAnsiColors` controls level colors. |
| CSV | `separator` sets the delimiter and `includeHeader` controls the header row. |
| JSON | `jsonIndent` sets the indentation width. Leave it unset or use `-1` in C++ for compact output. `includeSummary` controls the entry count summary. |

`ExportSettings::merge` applies each supplied value, including `false`, and replaces the field list when the incoming list is nonempty.
The CLI keeps its separate CSV and JSON lists in `CLIConfig::CLIOptions` until it knows the output format.

Both `exportAsJson` and `exportAsCsv` return a `Code::Unexpected` error if the
output stream rejects a write or throws a write exception.

```cpp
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
```

Example:

```cpp
#include "analyzer/core.h"
#include "filter/expression.h"
#include <ostream>

ErrorCode::Result<void> exportAllAsJson(const LogAnalyzer& analyzer, std::ostream& out) {
    const auto allEntries = filter::FilterExpression::makeEmpty();
    return analyzer.exportAsJson(out, allEntries, true);
}
```

### Statistics

Register collectors before calling `load`, `append` or `streamIn`. These operations
update the collectors as part of ingestion. Read the reports afterwards.

```cpp
#include "analyzer/core.h"
#include "stats/core.h"
#include <memory>
#include <string>

ErrorCode::Result<nlohmann::json> countLevels(const std::string& path) {
    LogAnalyzer analyzer;
    analyzer.addStatisticCollector(std::make_shared<LogLevelCountCollector>());
    auto loaded = analyzer.load(path, ParserErrorAction::Warn);
    if (!loaded) {
        return std::unexpected(loaded.error());
    }
    return analyzer.getAllStatisticReports().at("log_level_count");
}
```

For a new statistic on entries already loaded, use a local collector on a snapshot.
`processEntriesForStatistics` feeds **every** registered collector, so replaying
the entries would double the level counts. Each call below reports up to five
messages and leaves the analyzer's reports unchanged.

```cpp
#include "analyzer/core.h"
#include "stats/core.h"
#include <map>
#include <string>

std::map<std::string, nlohmann::json> collectTopMessages(const LogAnalyzer& analyzer) {
    TopMessagesCollector top(5);
    for (const auto& entry : analyzer.getEntriesSnapshot()) {
        top.collect(entry);
    }
    return {{top.getName(), top.generateReport()}};
}
```

## Parsing UTC timestamps

`Utils::parse_utc` in `utils/time.h` requires every field and literal in the supplied format.
The default `%Y-%m-%d %H:%M:%S UTC` accepts `2026-01-01 12:00:00 UTC` with optional trailing whitespace.
A missing time field or `UTC` suffix, an invalid date, extra text or an out-of-range timestamp throws
`std::runtime_error`. Use `Utils::parse_utc("2026-01-01", "%Y-%m-%d")` for midnight UTC on that date.

## Data Structures

Defined in `include/core/log/types.h`.

### `ParserErrorAction`

```cpp
enum class ParserErrorAction {
    Ignore,
    Warn,
    Throw
};
```

### `LogEntry`

Represents a single parsed log entry.

```cpp
struct LogEntry {
    std::optional<size_t> id;
    std::string sourceFile;
    std::optional<size_t> sourceLineNumber;
    std::optional<std::chrono::system_clock::time_point> timestamp;
    LogLevel level = LogLevel::UNKNOWN;
    std::string message;
    std::optional<std::string> threadId;
    std::optional<std::string> module;
    std::optional<std::string> host;
    std::map<std::string, std::string> customFields;
    std::optional<std::string> structuredData;
    std::vector<ErrorCode::Error> parsingErrors;
    std::optional<std::string> raw; // The lines as read, when the parser was created with retainRaw = true.

    bool hasParsingErrors() const;
    std::string getParsingErrorsAsString() const;
    bool operator==(const LogEntry& other) const = default;
    nlohmann::json toJson() const;
};
```

### `AnalysisReport`

Summary returned by load and stream ingestion operations.

```cpp
struct AnalysisReport {
    size_t linesProcessed = 0;
    size_t successfulParses = 0;
    std::vector<LogParseError> parseErrors;
    ParseError status = ParseError::SUCCESS;
};
```

## Error Handling

The API uses `ErrorCode::Result<T>` (`std::expected<T, ErrorCode::Error>`) to return results or errors.

```cpp
#include "analyzer/core.h"
#include <iostream>

void loadOrReport(LogAnalyzer& analyzer) {
    auto result = analyzer.load("app.log", ParserErrorAction::Warn);
    if (!result) {
        std::cerr << "Error: " << result.error().message << '\n';
    }
}
```

### Error Boundary Policy

- `load`, `loadAndReplace`, `append`, `streamIn`, `analyzeStream`, `getFilteredEntries` and `setSettings` report recoverable failures via `ErrorCode::Result<T>`. The `streamAnalyze` generator reports failures during iteration as described under Stream Processing.
- Invalid user input (bad files, invalid regex/settings, malformed expression/config data) surfaces as structured error codes and messages.
- Constructors may throw only for unrecoverable initialization failures after fallback attempts.
- Deprecated legacy overloads returning `std::expected<void, LogParseError>` preserve their existing contract.
