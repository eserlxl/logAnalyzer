# Features

| Feature | Description |
| :--- | :--- |
| **Stream Processing** | Reads one entry at a time with `--stream`. Deduplication and some statistics [retain data across entries](why-loganalyzer.md#what-stays-in-memory). |
| **Multi-File Support** | Reads and analyzes multiple log files in a single run. |
| **Sorting** | Sorts batch-mode results by timestamp, log level, message, source, thread id, module, host, id, or line number in ascending or descending order. |
| **Structured Field Parsing** | Recognizes [common layouts](cli-reference.md#recognized-log-layouts) such as syslog, web server logs, logfmt and [one JSON object per line](usage-examples.md#reading-json-lines), and reads others with `--pattern` and `--field-map`. Extracts `key=value` pairs from messages. With `--input-format json`, `--field-map log=message` names [other JSON keys](cli-reference.md#other-json-keys). |
| **Multi-Line Entries** | Combines multi-line entries (such as stack traces) with `--multiline-start-pattern` and `--max-multiline-buffer`. |
| **Keyword & Regex Filtering** | Filters messages by log level (`--level`, `--min-level`, `--max-level`), custom level aliases (`--map-level`), keywords, and regular expressions (case-insensitive by default, or `--case-sensitive`). |
| **Field-Value Matching** | Matches standard and custom field values in `--expression` with case-sensitive or case-insensitive equality (`=`, `equals_i`), substring operators (`contains`, `starts_with`, `ends_with` and `_i` variants), and regular expressions (`regex`). |
| **Field Filtering** | Targets standard fields, message pairs, regex captures and top-level JSON keys. |
| **Advanced Data Types** | Compares fields as semantic versions (`X.Y.Z`) or IPv4/IPv6 addresses in `--expression` without explicit casts. |
| **Numeric & Bool Filtering** | Performs numeric (`<`, `>`, `<=`, `>=`, `=`, `!=`) and boolean (`true`, `false`) comparisons in `--expression`. |
| **Set-Based Filtering** | Checks whether a field value is `in (...)` or `not in (...)` a list of values (case-sensitive for text; case-insensitive for `level`). |
| **Time-Based Filtering** | Use local, ISO 8601, Unix or relative times with `--start` and `--end`. Use durations with `--since` and `--duration`. |
| **Field Presence Checks** | Filters entries where a field `is present` (`is not null`) or `is absent` (`is null`). |
| **Automatic Type Inference** | Infers semantic version, IP address, number, or boolean comparisons automatically from expression values (quote numbers or booleans with `=`/`!=` to force text comparison). |
| **Complex Filter Expressions** | Combines conditions with parenthesized `and`/`&&`, `or`/`\|\|`, and `not`/`!` logic. |
| **Filter JSON Roundtrip** | Serializes and deserializes `filter::FilterExpression` trees to/from JSON for config files and C++ API workflows. |
| **Export Formats** | Choose columns for CSV, keys for JSON or NDJSON, or a template for text. Select XML fields in [`exportSettings`](configuration.md#exportsettings). Streaming supports text, CSV, JSON and NDJSON. |
| **Statistical Analysis** | Computes entry rates, log level counts, unique/top messages, field value counts, top-N field values, time-bucket histograms, P50/P95/P99 (or custom) percentiles for `id`, `lineNumber`, or numeric custom fields, moving average rates, and gap detection in both modes. In streaming mode `--stats-interval N` emits cumulative reports. |
| **Deduplication** | `--dedup-field FIELD` keeps the first match per value in batch sort order or streaming input order. Batch mode can keep the last with `--dedup-keep-last`. |
| **Output & Exit Control** | After deduplication, `--offset` and `--limit` select a [page](cli-reference.md#processing-order). Only streaming stops reading when it fills. Statistics and `--count` cover that page. With `--exit-code`, a nonempty page returns `0`, an empty page `1` and an error `2`. |
