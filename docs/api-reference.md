# C++ API Reference

The `logAnalyzer` library exposes configuration, parsing, filtering, statistics, and export classes for C++23 applications.

Results do not depend on the global locale of your program: names of months and days are English,
a dot stands before decimals, and case-insensitive patterns pair ASCII letters only.
The one exception is the Pashto locale: its decimal mark takes two bytes, and the JSON library then
cannot read a number with a fraction.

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

### Recognizing common layouts

`LogAnalyzerSettings::recognizeFormats` is a `bool` that defaults to `false` in the library.
Set `settings.recognizeFormats = true` before constructing `LogAnalyzer` or passing the settings to
`RegexLogParserFactory` or `DefaultLogParser::create(settings)`. With the built-in pattern, a line
that misses it is then tried against the [recognized log layouts](cli-reference.md#recognized-log-layouts).
A custom pattern always runs alone. The CLI enables recognition by default. The flag is available
only in C++ and has no JSON configuration key.

### Key Methods

- `static LogAnalyzerSettings createDefault()` returns the same defaults as `LogAnalyzerSettings{}`. When you construct settings with a different pattern, supply the field mappings too.
- `static std::expected<LogAnalyzerSettings, std::vector<std::string>> fromFile(const std::filesystem::path& filePath, bool expandEnv = true, std::vector<std::string>* loadedFiles = nullptr, std::set<std::string>* unsetVariables = nullptr)` resolves [includes](configuration.md#configuration-includes) relative to each file, optionally expands environment variables, and validates the merged settings. Pass a vector to record the canonical paths of the main file and its includes, and a set to learn which variables in values are not set.
- `static std::expected<LogAnalyzerSettings, std::vector<std::string>> fromJson(const std::string& jsonContent)` parses and validates a JSON string. It rejects a non-empty `includes` list because the string has no file path. Use `fromFile` to load includes.
- `void merge(const LogAnalyzerSettings& other)` keeps the current parsing pattern and field mappings when the corresponding values in `other` match the built-in defaults. A different mapping list updates matching fields and adds new ones. A mapping with only a `key` leaves those with only a `groupIndex` alone, and the other way round.
- `std::string toJson() const`: Serializes settings to JSON (excluding C++-only flags such as `recognizeFormats`, `exportSettings.keepRecognizedText`, and `exportSettings.logControls`).
- `std::vector<std::string> validate() const`: Returns a list of errors, empty for valid settings. The version must not be blank. An empty level key is valid and maps entries without a level, a key of blanks only is not.
- `setLineParsePattern(std::string p)`: Sets the regex for [single or multi-line entries](cli-reference.md#parsing).
- `setCaseSensitiveParsing(bool b)`: Enables or disables case sensitivity for parsing.
- `setLogEntryStartPattern(std::optional<std::string> p)`: Sets the regex for multi-line entry starts (`""` clears it).
- `addFieldMapping(LogEntryField f, int gi, const std::string& fmt = "")`: Maps a 1-based capture group to a standard field.
- `addFieldMapping(const std::string& customFieldName, int gi, const std::string& fmt = "")`: Maps a 1-based capture group to a custom field.
- Both overloads update an existing mapping for the same field. Use `clearFieldMappings()` before defining a new layout.
- `addCustomLogLevelMapping(std::string s, LogLevel l)`: Maps a log level string to an internal `LogLevel`.
- `addFilterRule(filter::FilterRule r)`: Adds a filter rule.
- `setExportSettings(ExportSettings es)`: Sets the complete export configuration.
- `setExportPath(std::string p)`: Sets the export output path.
- `setExportFormat(ExportFormat f)`: Sets the export format.
- `setExportFieldsToExport(std::vector<ExportFieldMapping> fields)` replaces the export list.
- `addStatisticConfig(StatisticConfig sc)`: Adds a statistic configuration.
- `clearCustomLogLevelMappings()`, `clearFilterRules()` and `clearStatisticConfigs()` empty the corresponding collections.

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

`getSettings()` returns a copy. Edit the copy and pass it to `setSettings()` to
replace the parser and statistic collectors. A successful update leaves loaded
entries in place. The new collectors start empty.
The analyzer does not apply `filterRules`, `rootFilterExpression` and `exportSettings` itself.
[Filter](#filtering) the entries and pass the settings to the [`Exporter`](#exporting) in your own code.
`filter::createFilterRuleCondition(rule)` from `include/filter/legacy.h` makes a condition from one of the `filterRules`.
Use `setDefaultFieldMappings(settings)` to restore the three built-in capture mappings on the copy.

Register a factory with `registerParserFactory()` and activate it with
`selectParser()`. Both `setSettings()` and `setCustomLogLevelMapping()` rebuild
the selected parser. A failed rebuild preserves the previous parser and settings.
An exception from your `createParser()` reaches the caller. The analyzer is locked while your
`createParser()` and `clone()` run, so they must not call it.
`getSelectedParserIdentifier()` returns a `std::string` copy that remains valid
across concurrent parser changes. It is empty before the first selection.

The built-in regex parser and `RegexLogParserFactory` extract `key=value` pairs
from text and logfmt messages into `customFields`. Explicit named captures take
precedence over those pairs. JSON messages and web requests supply no pairs.

For both regex and JSON, `parseLine` and `processLine` keep successfully
parsed fields and attach field errors to `parsingErrors` under `Ignore` and `Warn`.
`Warn` also sends one warning to the configured logger or standard error.
`Throw` returns the first error in `std::unexpected`. When the entire line
fails to parse, `processLine` returns the error for all actions, or nothing for a blank line. Direct
`parseLine` calls under `Ignore` or `Warn` return an `UNKNOWN` entry containing
the original line and the error. Analyzer ingestion methods apply their own
per-call action and warning limit. When feeding lines yourself, call `flushRemaining()`
at EOF to retrieve the last multi-line entry. Use `getCurrentBufferedContent()`
and `getCurrentBufferedLineCount()` to inspect the pending entry. The default
source for `ILogParser::processStream` is `stream`. A source capture overrides it.
If reading fails, `processStream` passes a `FileNotReadable` error to the callback and drops the pending entry.

`JsonLogParser` reads one JSON object per line. Register `JsonLogParserFactory`
from `core/log/json_parser_factory.h` and call `selectParser("json")` to use
it with `LogAnalyzer`. It uses the [same keys and aliases as the CLI](cli-reference.md#parsing).
The name that the NDJSON export writes, such as `TIMESTAMP`, comes before the other keys of its field, even with `null`.
Otherwise only the first key for a field whose value is not null is consumed, even if the value has the wrong type.
An object or array under an optional key such as `host` is a custom field instead.
A mapping in `fieldMappings` with a [`key`](configuration.md#fieldmappings) names another key for its field.
Numeric timestamps are Unix seconds or, with exactly 13, 16 or 19 digits, milliseconds, microseconds or nanoseconds.
Seconds and milliseconds can have a fraction.
Numeric levels use their decimal text for lookup in `customLogLevelMappings` before
the default Pino mappings.

`JsonLogParser::processLine` and `processStream` skip blank lines while preserving
physical line numbers. In `LogEntry::customFields`, strings contain the decoded
text, null values are absent, and numbers, booleans, objects and arrays use
compact JSON text. For example, `"request_id":"abc-123"` matches
`request_id = 'abc-123'`. When the input omits `structuredData` and `STRUCTURED_FIELD`, the parser
also keeps the extra fields there with their original JSON types, including null.
In both places, an integer beyond 64 bits is text with all its digits, up to 308.

### Loading Logs

#### Synchronous Load

Use `load` or `loadAndReplace` to replace the stored entries, or `append` to add another file.
These methods parse the whole input. Check the returned report for rejected entries,
even with `Throw`. Apply filters separately with [a query](#filtering).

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
Use `parseAndReport` to get a vector and report from a stream without replacing the stored entries.

For many files with overlapping timestamps, collect all visited entries in one vector and call
`sortByTimestamp` once. Repeated calls to `append` move earlier entries in the overlap each time.
`sortByTimestamp` returns `false` for chronological input. Otherwise
it sorts and returns `true`. Missing timestamps come first, and equal timestamps
keep file and line order.

#### Asynchronous Load

Load a log file asynchronously. The analyzer waits for in-flight loads during destruction, so a progress callback must
not release the last `std::shared_ptr` to it while it runs.

```cpp
std::future<ErrorCode::Result<AnalysisReport>> loadAsync(
    const std::string& filePath,
    ParserErrorAction errorAction,
    std::shared_ptr<CancellationToken> cancellationToken = nullptr,
    std::optional<ProgressCallback> progressCallback = std::nullopt
);
```

#### Stream Processing

`streamIn` appends entries from a stream just as `append` does for a file. They merge
entries in timestamp order, keeping existing entries first on ties, and update
statistics and the last report together. A read error returns `Code::FileNotReadable`
for every parser action and leaves all three unchanged.

Both `streamIn` and `streamAnalyze` treat an unopened file stream or a failed read
before EOF as a read error. Empty input and a final line without a newline are valid.

Use `analyzeStream(paths, callback, action, cancellationToken)` to visit files in order. Return
`false` from the callback to stop. With `Throw`, the first parse error ends the call.
A missing or null cancellation token leaves parsing enabled. Cancellation is checked after each
line that was read: cancelling `analyzeStream` drops the line just read, stops reading without
opening further files, delivers any pending multi-line entry, and returns success even when an
interrupted read failed.
Use `streamAnalyze` to yield entries from an input stream as they are parsed.
With `ParserErrorAction::Throw`, iterating `streamAnalyze` throws
`ErrorCode::Error` at the failed line. `Warn` reports parse failures to standard error and
`Ignore` handles them silently. Both yield usable entries with field errors attached.
If a read fails, the next attempt to advance the generator throws `ErrorCode::Error`
with `Code::FileNotReadable` for every parser action. The generator discards any
incomplete entry and skips the `Complete` progress notification.
Cancellation in `streamAnalyze` is checked between lines and ends iteration without reporting a read error.
A cancelled load waiting on a pipe can finish when the next line arrives or the pipe closes.
Its report has the status `CANCELLED`. The entries read so far are stored, and `load` replaces the
earlier entries with them.

#### Stored entries and reports

Use `getEntriesSnapshot()` and `getLastReportSnapshot()` when another thread may
change the analyzer. `getEntries()`, `getEntriesView()`, `getLastReport()` and
`getCurrentParser()` are for single-threaded use. The view and report reference
are valid until the next change. The parser pointer expires when a selection,
settings update or custom level mapping replaces the parser.
`replaceEntries()` sorts by timestamp, preserves the order of equal
timestamps and rebuilds statistics from the replacement entries.
`takeEntries()` moves the entries out without a copy and leaves the analyzer empty,
with its statistics and last report reset. Use `clear()` to discard the entries instead.

#### Stream method signatures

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
ErrorCode::Result<void> analyzeStream(
    const std::vector<std::string>& filePaths,
    std::function<bool(const LogEntry&)> entryCallback,
    ParserErrorAction errorAction,
    std::optional<CancellationToken*> cancellationToken = std::nullopt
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

Use `filter::parseQuery` from `filter/parser.h` for a [CLI expression](cli-reference.md#expression-filter-reference).
For a [JSON filter tree](configuration.md#rootfilterexpression), call `filter::from_json(json, expression)`
and check the result. Save the tree with `nlohmann::json saved = expression`.
To build a tree in C++, combine `filter::FilterExpression::makeCondition` leaves with
`makeAnd`, `makeOr` and `makeNot` of the same class. For existing `FilterCriteria`,
use `createFilterExpressionFromCriteria()`.

`FilterCondition::validate()` rejects `LogEntryField::UNKNOWN` and `FilterValueType::UNKNOWN`,
including in presence tests and lists. Use `FilterCondition::createCustomString("UNKNOWN", ...)` for a custom
field named `UNKNOWN`. The level `LogLevel::UNKNOWN` remains valid.

The query generators own their filters and projections from the time of the call.
You can pass temporaries or change the original arguments before iteration.
Keep the analyzer alive during iteration. The filtered generators take a snapshot
of the matching stored entries when iteration starts, so the analyzer can then change.
`filter`, `transform` and `project` process the supplied generator one entry at a time.
Pass the names to include in `FieldProjection::fieldsToInclude`. Use `lineNumber` for
`LogEntry::sourceLineNumber` and `structured_field` for `LogEntry::structuredData`.
Missing fields are omitted.

The sorted queries reorder only the matching entries in their own result. Equal keys retain
their input order in both directions. Use `LogAnalyzer::lessByField` for the same ascending
comparison in your own sort.

If the filter cannot compare an entry, such as `n=x` with an `INT` condition, `getFilteredEntries` and
`getSortedFilteredEntries` return the error and `streamSortedFilteredEntries` yields no entries.
`streamFilteredEntries`, `filter` and `streamAnalyze` leave out only that entry. An invalid filter, such as an `AND`
without operands, makes every generator yield nothing.

```cpp
virtual ErrorCode::Result<std::vector<LogEntry>> getFilteredEntries(const filter::FilterExpression& expression) const;
std::generator<const LogEntry&> streamFilteredEntries(filter::FilterExpression expression) const;
ErrorCode::Result<std::vector<LogEntry>> getSortedFilteredEntries(
    const filter::FilterExpression& expression, filter::SortBy sortBy, filter::SortOrder sortOrder) const;
std::generator<const LogEntry&> streamSortedFilteredEntries(
    filter::FilterExpression expression, filter::SortBy sortBy, filter::SortOrder sortOrder) const;
std::generator<const LogEntry&> filter(
    std::generator<const LogEntry&> input, filter::FilterExpression expression) const;
std::generator<LogEntry> transform(
    std::generator<const LogEntry&> input, std::function<LogEntry(LogEntry)> transformer) const;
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

The analyzer's JSON uses `LogEntry::toJson()`. Its CSV columns are `id,timestamp,level,message,source_file`,
with `0` for a missing ID and `N/A` for a missing time.
`Exporter::exportLogEntries(out, entries, settings)` writes entries to the supplied stream in their original order.
For text, CSV or NDJSON, use `exportLogEntry` for a single entry. `Exporter::JsonDocument` writes a JSON document
entry by entry: call `write` for each entry and `end` once. For single CSV rows, set `fieldsToExport`
and call `exportCsvHeader` once with the same fields, separator and `logControls`. Without `fieldsToExport`
it writes no header, and each row holds the custom fields of its own entry.
The CLI opens `outputPath` in either mode and applies `sortBy` and `sortOrder` before batch export.

`LogAnalyzerSettings::validate()` rejects `ExportFormat::UNKNOWN` and empty or NUL-containing
output paths. Leave `outputPath` unset for standard output. A tab is a valid CSV separator.
Double quotes, CR, LF and NUL are invalid separators. Only a `TIMESTAMP` field accepts
`datetimeFormat`, and a supplied format must contain a nonblank character.

| Output | `ExportSettings` members |
| :--- | :--- |
| Format and field selection | `format` selects the output format. Use `fieldsToExport` for CSV, JSON, NDJSON and XML. Each `ExportFieldMapping` can supply a `customHeader` and a timestamp format. |
| Text | `textFormatString` sets the template (`{timestamp} [{level}] {message}` if unset) and `useAnsiColors` controls level colors. |
| CSV | `separator` sets the delimiter and `includeHeader` controls the header row. |
| JSON | `jsonIndent` sets the indentation width. Leave it unset or use `-1` in C++ for compact output. `includeSummary` controls the entry count summary. |
| Terminal output | `logControls` defaults to `LogControls::Keep`. `LogControls::Show` makes controls visible, using escapes in JSON and NDJSON. `LogControls::ShowExceptColors` also lets ANSI colors through in text and CSV. |

`ExportSettings::merge` applies supplied optional values, including `false`, and replaces the field list
when the incoming list is nonempty. It can enable `keepRecognizedText`. To disable it, set it to `false`
on the destination. The merge leaves `logControls` unchanged. Both `keepRecognizedText` and `logControls`
are for C++ callers only; `toJson()` does not save them, and a configuration file cannot set them.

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
update the collectors as part of ingestion. Read the reports afterwards. Their keys are the
[report names](configuration.md#statisticconfigs); a second report with the same name gets `_2`.
Your own collector must not call the analyzer, which is locked while the collector runs.
For entries received in a callback, use `processEntryForStatistics`.
`resetStatisticCollectors()` clears the counts and samples. To stop collecting,
use `removeStatisticCollector` or `clearStatisticCollectors()`.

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

`Utils::parse_utc` in `utils/time.h` matches literal letters without regard to case.
A space in the format matches zero or more whitespace characters. Leading and trailing whitespace is allowed.
The default `%Y-%m-%d %H:%M:%S UTC` requires the time and the `UTC` suffix. Both
`2026-01-01 12:00:00 UTC` and `2026-01-01 12:00:00utc` are valid.
A missing field or literal, an invalid date, extra text or an out-of-range timestamp throws
`std::runtime_error`. Use `Utils::parse_utc("2026-01-01", "%Y-%m-%d")` for midnight UTC on that date.

Elsewhere, a time without a zone is local time. If your program changes the variable `TZ` while it runs, it must call
`tzset()`. Otherwise the library can go on with the former zone.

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
    std::optional<std::string> raw;

    bool hasParsingErrors() const;
    std::string getParsingErrorsAsString() const;
    bool operator==(const LogEntry& other) const = default;
    nlohmann::json toJson() const;
};
```

To retain `raw`, set a [text template containing `{raw}`](configuration.md#exportsettings)
or add `LogEntryField::RAW` to `fieldsToExport` for another format before loading. Direct parser users can pass `retainRaw = true`.
With `exportSettings.keepRecognizedText = true`, text output prints every entry with `raw` as it was read,
even when a text template is set. With recognition enabled, this flag also retains `raw` for access logs
and other text headers outside the built-in pattern. This flag is for C++ callers only and is not saved by
`toJson()` or loaded from JSON. The CLI sets the flag for
[default text output](cli-reference.md#recognized-log-layouts).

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
- The settings loaders return a list of messages on failure. Check `validate()` when building settings by hand.
- If the `LogAnalyzer` constructor cannot create the requested parser, it warns and tries the built-in defaults. Use `setSettings()` to handle a parser setup error explicitly.
- Deprecated legacy overloads returning `std::expected<void, LogParseError>` preserve their existing contract.
