## Configuration

Pass a JSON configuration file with `--config <path>`. Unknown keys are errors in configuration files and their includes. The file with its includes must be valid before [command-line overrides](#precedence-and-cli-merging) apply. The program checks the result again before reading logs.

### Minimal `config.json`

The smallest useful configuration keeps the default log format and sets only what you want to change:

```json
{
  "filterRules": [
    { "field": "level", "op": "EQUALS", "value": "ERROR" }
  ],
  "exportSettings": {
    "format": "json",
    "outputPath": "errors.json"
  }
}
```

### Complete `config.json`

This configuration parses a custom log format with a custom `session` field, maps custom level names, keeps only `ERROR` lines whose message matches a regex, exports selected fields to formatted JSON, and enables three statistics collectors:

```json
{
  "lineParsePattern": "^(\\d{4}-\\d{2}-\\d{2} \\d{2}:\\d{2}:\\d{2}) \\[(\\w+)\\] \\(tid:(\\d+)\\) (.*) session=([a-f0-9-]+)$",
  "fieldMappings": [
    { "field": "timestamp", "groupIndex": 1, "formats": ["%Y-%m-%d %H:%M:%S"] },
    { "field": "level", "groupIndex": 2 },
    { "field": "threadId", "groupIndex": 3 },
    { "field": "message", "groupIndex": 4 },
    { "field": "session", "groupIndex": 5 }
  ],
  "customLogLevelMappings": {
    "db_trace": "TRACE",
    "warn": "WARNING"
  },
  "filterRules": [
    { "field": "level", "op": "EQUALS", "value": "ERROR" },
    { "field": "message", "op": "REGEX", "value": "database connection failed" }
  ],
  "exportSettings": {
    "format": "json",
    "outputPath": "error_report.json",
    "jsonIndent": 2,
    "fieldsToExport": [
      { "field": "timestamp" },
      { "field": "level" },
      { "field": "message" },
      { "field": "session" }
    ]
  },
  "statisticConfigs": [
    {
      "type": "TOP_MESSAGES",
      "params": { "top_n": "5" }
    },
    {
      "type": "TOP_N_FIELD_VALUES",
      "params": {
        "target_field": "customFields",
        "custom_field_key": "session",
        "top_n": "10"
      }
    },
    {
      "type": "FIELD_VALUE_COUNT",
      "params": { "target_field": "level" }
    }
  ]
}
```

### Top-Level Keys

| Key | Type | Default | Description |
| :--- | :--- | :--- | :--- |
| `version` | string | `"1.0"` | Configuration schema version (non-empty after trimming). |
| `includes` | array of strings | none | Other JSON configuration files to load and merge before this file. An empty array lists no files. |
| `lineParsePattern` | string | `^(\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}) ([A-Z]+): (.*)$` | Regular expression for single or multi-line entries. See [`--pattern`](cli-reference.md#parsing). |
| `fieldMappings` | array of objects | `TIMESTAMP` (1), `LEVEL` (2), `MESSAGE` (3) | Maps capture groups in `lineParsePattern`, or keys of JSON input, to entry fields. Replaces defaults when specified. Must not be empty. |
| `customLogLevelMappings` | object | `{}` | Maps custom level strings to internal log levels. |
| `logEntryStartPattern` | string or `null` | `null` | Regular expression matching the first line of a multi-line entry. |
| `maxMultilineBufferSize` | non-negative integer, size string, or `null` | unset (CLI default: 10 MiB) | Maximum bytes buffered for one multi-line entry. Accepts integers in bytes or size strings (`B`, `BYTES`, `K`, `KB`, `M`, `MB`, `G`, `GB`, `T`, `TB`). |
| `caseSensitiveParsing` | boolean | unset (case-sensitive) | Controls case sensitivity for `lineParsePattern` and `logEntryStartPattern`. |
| `parserErrorAction` | string | unset (CLI default: `warn`) | Handling for unparseable lines: `ignore` (`skip`), `warn` (`log`), or `throw` (`fail`), case-insensitive. |
| `filterRules` | array of objects | `[]` | List of rules that must all match an entry. |
| `rootFilterExpression` | object or `null` | `null` | Filter expression tree applied alongside `filterRules`. |
| `exportSettings` | object | `{}` | Output destination, format, sorting, and field selection. |
| `statisticConfigs` | array of objects or `null` | `[]` | Statistics collectors to run on matched entries. |

The CLI defaults to [`--input-format auto`](cli-reference.md#recognized-log-layouts).
A different `lineParsePattern` limits it to that pattern. The input format has no configuration key.
For a mapping list with keys only, pass [`--input-format json`](cli-reference.md#json-input).
With `auto`, keep at least one capture group mapping, as in `{"groupIndex": 3, "key": "body", "field": "message"}`.
Keys then apply to recognized JSON and logfmt lines.

### Configuration Sections

#### `fieldMappings`

Maps 1-based capture groups from `lineParsePattern`, or the keys of JSON input, to standard or custom log entry fields.
Text input uses the mappings with a `groupIndex` and JSON input those with a `key`, so one file can hold both.

| Key | Type | Required | Description |
| :--- | :--- | :--- | :--- |
| `field` | string | yes | Target field name (non-empty after trimming). Standard names are case-insensitive; any other name creates a custom field in `customFields`. `"CUSTOM"` is reserved and rejected. |
| `groupIndex` | positive integer | unless `key` is set | 1-based capture group index (`>= 1`). Group `0` fails validation, and so does `null` without a `key`. |
| `key` | string or `null` | no | The key that supplies the field in JSON or logfmt, as in [`--field-map KEY=FIELD`](cli-reference.md#other-json-keys): `{"key": "log", "field": "message"}`. |
| `formats` | array of strings or `null` | no | Timestamp formats for `TIMESTAMP` or key-value regex patterns for `STRUCTURED_FIELD`. |
| `customFieldType` | string or `null` | no | Optional type hint (non-empty after trimming) for programs that use the library. The CLI does not read it. Allowed only on custom fields; rejected on standard fields. |

Without `formats`, a timestamp capture accepts the same times as `--start`, including `2026-01-01 10` and `2026-01-01 10:30`.
Timestamp `formats` are tried in order. The first match within the system clock's range wins.
For example, `["%Y-%m-%d", "%y-%m-%d"]` reads both `2026-12-25` and `26-12-25` as 25 December 2026.
If a match is out of range and no later format succeeds, the parser reports the first range error.
If none match, it tries the standard `--start` formats.

A month without a year selects the most recent valid occurrence no more than 24 hours ahead.
This uses the zone in the timestamp or the local zone if none is specified.
Use `%z` for numeric UTC offsets with or without a colon, such as `+03:00` or `-0530`.

The text parser extracts `key=value` pairs from `MESSAGE`. An unquoted value ends at a comma, a space, a tab or
the bracket that closes one opened before the pair. A semicolon at its end is left out, and so is a double quote that
closes one opened before the pair, with any signs behind it: `(max=10, now=0)` gives `10` and `0`, and
`"failed code=503".` gives `503`, while `f()` and `[0;1)` stay whole. The signs `->`, `=>` and `>=` contain no bracket,
and entities such as `&gt;` and `&uuml;` keep their semicolon.
Unicode whitespace, including narrow no-break spaces, separates keys from preceding text. Repeated keys take the last value, so
`user=alice user=bob` sets `user` to `bob`. A pair from a `STRUCTURED_FIELD` with that key takes precedence,
and so does a capture group mapped to it.

For `STRUCTURED_FIELD`, omit `formats` or set it to `null` to keep the captured text
without extracting keys. A `formats` array must contain at least one nonblank regex.
Blank strings are skipped and every other pattern must be valid. For each capture, the parser tries
the patterns in order. Group 1 supplies the key, and the first participating group
after it supplies the value. The parser keeps all pairs from the first pattern
that produces any, even if a pair replaces an existing key. For example,
`["(a)=(.)", "(a):(.)"]` reads both `a=1` and `a:2`. In `a=1 a:2` the first pattern
succeeds, so `a` is `1`.

Accepted standard field names (case-insensitive):
- `ID` (`PID`)
- `TIMESTAMP` (`TIME`)
- `LEVEL` (`LVL`, `SEVERITY`)
- `MESSAGE` (`MSG`, `TEXT`)
- `SOURCE_FILE` (`SOURCE`, `SOURCEFILE`, `FILE`, `FILENAME`)
- `LINE_NUMBER` (`LINE`, `LINENUMBER`, `LINE_NO`, `LINENO`)
- `THREAD_ID` (`THREAD`, `THREADID`, `TID`, `THREAD-ID`)
- `MODULE`
- `HOST`
- `STRUCTURED_FIELD`

To extract a custom field named `session` from capture group 5, set `"field": "session"` directly: `{ "field": "session", "groupIndex": 5 }`.

A matching `SOURCE_FILE` capture replaces the input path or `stdin` in both CLI modes.
To keep both names, map the captured
path to `{ "field": "origin", "groupIndex": 1 }` and use
`"{sourceFile} {custom.origin}"` as the `textFormatString`.

#### `customLogLevelMappings`

Maps log level strings found in input logs to internal log levels. Keys and values are trimmed; matching is case-insensitive.
The empty key `""` sets the level of entries that have none. A key of blanks is an error.

Supported internal levels: `TRACE`, `DEBUG`, `INFO`, `WARNING` (alias `WARN`), `ERROR`, `CRITICAL`, `FATAL`, `UNKNOWN`.

#### Multi-line Parsing and Parse Errors

When `logEntryStartPattern` is unset or empty, each line is parsed on its own with no buffering. When set, lines are buffered until the next start line. The start line is always kept whole.

Each continuation uses one byte for the separating newline, even for a blank line.
At `maxMultilineBufferSize`, the parser keeps as much as fits without splitting a
valid UTF-8 character. It ignores further continuations until the next start line.
In `warn` mode, truncation reports the entry's start line.

In both batch and streaming modes, lines that fail to parse are never emitted as entries:
- `ignore` / `skip`: drops unparseable lines silently.
- `warn` / `log`: drops unparseable lines and writes up to 10 warnings per input (plus one summary line) to stderr.
- `throw` / `fail`: reports the first failure and exits with an error status.

If only a field fails, `ignore` and `warn` keep the entry. The warning limit also
applies to these errors. Use `throw` to reject them.

#### `filterRules`

All rules in `filterRules` must match. They are combined with `AND` alongside `rootFilterExpression` and CLI filters.

| Key | Type | Required | Description |
| :--- | :--- | :--- | :--- |
| `field` | string | yes | Standard log entry field name. Custom fields are not accepted here; use `rootFilterExpression`. |
| `op` | string | yes | Comparison operator (case-insensitive). |
| `value` | string or array | conditional | Required except for `IS_PRESENT`, `IS_ABSENT`, `IS_NULL`, `IS_NOT_NULL`, which take no value and refuse `"false"`. For `IN` and `NOT_IN`, a JSON array such as `["ERROR","FATAL"]` or a string that contains one. For other operators a string, which must be an integer such as `"100"` for relational operators on `ID` and `LINE_NUMBER`. |
| `caseSensitive` | boolean or `null` | no | Omit this key or use `null` for the default (`false`). String and regex comparisons then ignore case. |

In both `filterRules` and `rootFilterExpression`, inferred text is ordered lexicographically by byte. By default (`caseSensitive: false`), equality and ordering fold ASCII uppercase letters to lowercase, so `A` and `a` compare equal. With `caseSensitive: true`, `A` precedes `a`.

Relational rules on `TIMESTAMP` accept the same times as `--start`. A local date (`YYYY-MM-DD`) starts at midnight.
You can append a space and `HH`, `HH:MM` or `HH:MM:SS`. Omitted minutes and seconds default to zero.
ISO 8601 times require hours and minutes. Seconds default to zero, so `2026-01-01T10:30` means
10:30:00 local time and `2026-01-01T10:30+03:00` means `2026-01-01T07:30Z`.
You can also use a [Unix time](cli-reference.md#filtering), or a relative time such as `today`, `yesterday`, `tomorrow`, `30m ago` or `in 1h`.

For `LEVEL` rules, relational operators, `EQUALS_I` and `NOT_EQUALS_I` require a recognized log level.
The same applies to every member of an `IN` or `NOT_IN` array. The program checks names before reading
input and accepts `warn` as an alias for `WARNING` regardless of case.

Supported `op` values (case-insensitive):
- **Relational**: `EQUALS`, `NOT_EQUALS`, `LESS_THAN`, `GREATER_THAN`, `LESS_THAN_OR_EQUAL` (`LTE`, `LESS_THAN_OR_EQUALS`), `GREATER_THAN_OR_EQUAL` (`GTE`, `GREATER_THAN_OR_EQUALS`)
- **String**: `CONTAINS`, `NOT_CONTAINS`, `STARTS_WITH`, `ENDS_WITH`, `REGEX` (`REGEX_MATCH`)
- **Case-insensitive string**: `EQUALS_I`, `NOT_EQUALS_I`, `CONTAINS_I`, `NOT_CONTAINS_I`, `STARTS_WITH_I`, `ENDS_WITH_I`
- **Set**: `IN`, `NOT_IN`
- **Presence**: `IS_PRESENT`, `IS_ABSENT`, `IS_NULL`, `IS_NOT_NULL`

#### `rootFilterExpression`

Defines a nested `AND` / `OR` / negated filter tree (maximum depth 50). It applies in addition to `filterRules`. Passing `--expression` on the command line overrides `rootFilterExpression`. Unknown keys inside expression nodes are rejected.

**Expression node keys:**

| Key | Type | Required | Description |
| :--- | :--- | :--- | :--- |
| `condition` | object | no | Leaf condition object. Cannot be combined with `operator` or `operands`. |
| `operator` | string | no | Logical operator: `AND` or `OR` (case-insensitive). Requires non-empty `operands`. |
| `operands` | array of expressions | no | Non-empty array of child expression nodes. Requires `operator`. |
| `negated` | boolean | no | Negates the node result. Defaults to `false`. |

An empty object `{}` or `null` matches all entries; `{ "negated": true }` matches no entries.

An `OR` matches as soon as any operand matches, and an `AND` does not match as soon as any
operand does not match, even if an earlier comparison failed. For example, an `ERROR` entry
with `status=-` matches `status >= 500 OR level = ERROR` without a warning even when `status`
is typed as `INT`. If no operand decides the group, it reports the first evaluation error,
if any. Negation preserves errors.

**Condition object keys:**

| Key | Type | Required | Description |
| :--- | :--- | :--- | :--- |
| `field` | string | yes | Standard field name, custom field name, or `"CUSTOM"` with `customField`. |
| `customField` | string | no | Non-empty custom field name (use when a custom field collides with a standard field name). `field` must then be `"CUSTOM"` or the same name. |
| `op` | string | yes | Any operator listed under `filterRules`. |
| `value` | string, number, boolean, or array | conditional | Required except for `IS_PRESENT`, `IS_ABSENT`, `IS_NULL`, `IS_NOT_NULL`, which take no value and refuse `false`. Must be a JSON array for `IN` and `NOT_IN`. |
| `value_type` | string, integer or `null` | no | `AUTO` (omitted or `null`), `STRING`, `INT`, `DOUBLE` (`FLOAT`), `BOOL`, `DATETIME`, `VERSION`, `IP_ADDRESS`, `REGEX`, `LOG_LEVEL`. |
| `caseSensitive` | boolean or `null` | no | As in [`filterRules`](#filterrules), omitted or `null` means `false`. |
| `datetimeFormat` | string or `null` | conditional | `null` counts as omitted. A `DATETIME` comparison requires a nonempty format. A format with `AUTO` selects `DATETIME`. |

In a JSON filter condition, `"field": "custom.x"` matches only the literal key `custom.x`.
The equivalent [CLI expression](cli-reference.md#expression-filter-reference) uses `custom.custom.x`.

Relational `TIMESTAMP` conditions with `AUTO` or no `value_type` compare instants. The loader resolves the same local dates and times, ISO 8601 timestamps and relative times as `--start`. Unix times can be JSON strings or integers. Use `DATETIME` with `datetimeFormat` for a custom format.

When saving a filter, the library writes resolved timestamps in UTC, including any fractional seconds, with `datetimeFormat` set to `%Y-%m-%dT%H:%M:%SZ`. A time that is compared with a custom field is written in the same way, but with the `datetimeFormat` of that field; the loader reads such a `value` in either format. A condition without a `datetimeFormat` gets `%Y-%m-%dT%H:%M:%SZ` for its field as well. String values keep their supplied formats. Timestamps without a zone load as local time.

With `value_type: "STRING"`, all four ordering operators use the same lexical order and `caseSensitive` setting as inferred text. Both operands stay text even when they look numeric, so `"10"` precedes `"2"`.

For scalar comparisons, `INT`, `DOUBLE`, `BOOL` and `LOG_LEVEL` apply to both the constant
and the field. An invalid constant prevents startup. If a field fails to convert and
the expression returns the error, the CLI skips the entry. It warns with the line and the
file for the first ten such entries and counts the others. A missing field simply fails
the comparison. Omit `value_type` or use `AUTO` to keep type inference.

- `INT` requires integer syntax without a leading `+`. Use `DOUBLE` for values such as `1.0`, `1.5` or `1e3`.
- `BOOL` accepts `true`, `false`, `yes`, `no`, `t`, `f`, `1` and `0`, ignoring case. As a JSON `value`, write `1` and `0` as strings.
- `VERSION` takes `1.10.0`. Only an inferred type also orders by a tag such as `v1.10.0`. Write a version as a string, as in `"1.10.0"`. A JSON number with a decimal point is compared only with numbers.
- `LOG_LEVEL` accepts recognized level names, including `WARN` and the literal `UNKNOWN`, ignoring case. An unrecognized name is an error.

An operator that does not fit the stated type prevents startup. `INT`, `DOUBLE`, `DATETIME`,
`VERSION`, `IP_ADDRESS` and `LOG_LEVEL` take the equality and ordering operators, `BOOL` takes
`EQUALS` and `NOT_EQUALS`, and `LOG_LEVEL` also takes `EQUALS_I` and `NOT_EQUALS_I`. Except on
`LEVEL`, `IN` and `NOT_IN` compare text with every type: `7` does not match `007`. With an
inferred type, `CONTAINS` and the other text operators compare a number or boolean `value` as text,
but `REGEX` requires a string.

On `LEVEL`, relational operators, `EQUALS_I` and `NOT_EQUALS_I` use the same level checks as
`filterRules` when `value_type` is `AUTO` or omitted. Set `value_type` to `STRING` to compare
the level name as text. For example, `EQUALS_I` then matches `WARNING` against `warning` but not `warn`.

Operators ending in `_I` always ignore case, even for a regular expression with `caseSensitive: true`.

With `value_type: "REGEX"`, `REGEX`, `EQUALS` and `CONTAINS` search the field for a match.
`NOT_EQUALS` and `NOT_CONTAINS` require a present field with no match. The same rules apply to
the `_I` variants. The node's `negated` flag then inverts the result. Ordering, prefix and suffix
operators are invalid with a regex. Use `^` or `$` in the pattern to anchor a match.

Condition node example:

```json
{
  "condition": {
    "field": "LEVEL",
    "op": "EQUALS",
    "value": "ERROR"
  }
}
```

Logical node example:

```json
{
  "operator": "OR",
  "operands": [
    { "condition": { "field": "LEVEL", "op": "EQUALS", "value": "FATAL" } },
    { "condition": { "field": "LEVEL", "op": "EQUALS", "value": "CRITICAL" } }
  ]
}
```

Complete `rootFilterExpression` configuration example:

```json
{
  "rootFilterExpression": {
    "operator": "OR",
    "operands": [
      {
        "condition": { "field": "LEVEL", "op": "EQUALS", "value": "FATAL" }
      },
      {
        "operator": "AND",
        "operands": [
          { "condition": { "field": "MESSAGE", "op": "CONTAINS", "value": "database" } },
          { "condition": { "field": "LEVEL", "op": "EQUALS", "value": "ERROR" } }
        ]
      }
    ]
  }
}
```

#### `exportSettings`

Configures output format, destination, sorting, and field selection. Every property also accepts `null` to reset it to unset.

With `--stream`, the CLI opens and truncates `outputPath` after validation and flushes any
CSV header before reading input. Streaming entries requires `text`, `csv`, `json` or `ndjson`.
`--stream --count` writes just the number, even if `format` is `xml`.

| Key | Type | Default | Description |
| :--- | :--- | :--- | :--- |
| `format` | string or `null` | `PLAINTEXT` | `PLAINTEXT` (`TEXT`), `JSON`, `NDJSON`, `CSV`, or `XML` (case-insensitive). |
| `outputPath` | string or `null` | `stdout` | Output file path. `null` and `"-"` mean standard output. An empty path, such as an unset variable leaves, is an error. |
| `fieldsToExport` | array of objects or `null` | `ID`, `TIMESTAMP`, `LEVEL`, `MESSAGE`, plus custom fields | List of fields to emit for `JSON`, `NDJSON`, `CSV`, and `XML`. CSV columns and XML elements keep its order, JSON keys are sorted by name. Default `NDJSON` also includes `SOURCE_FILE`, `LINE_NUMBER`, `THREAD_ID`, `MODULE`, and `HOST`. Default `CSV` with `--stream` has the columns `Timestamp`, `Level`, `Message`, and `File` only. |
| `includeHeader` | boolean or `null` | `true` | Writes a header row in `CSV` output. |
| `jsonIndent` | integer from `0` to `1024` or `null` | `null` (compact) | Spaces per indentation level for JSON exports and statistics. Even `0` inserts line breaks. NDJSON entries stay on one line. |
| `separator` | 1-byte string or `null` | `,` | Field delimiter for `CSV` output. Double quote (`"`), carriage return (`\r`), line feed (`\n`), and NUL (`\u0000`) are forbidden. |
| `textFormatString` | string or `null` | [Depends on the layout](cli-reference.md#recognized-log-layouts) | Format template for `PLAINTEXT` output. |
| `useAnsiColors` | boolean or `null` | auto (terminal and `NO_COLOR`) | Controls ANSI colors on `{level}` in `PLAINTEXT` output. Like `--color always`, `true` also displays colors from the log in text and CSV on a terminal. With `false`, `null` or an explicit `--color auto`, you see the codes as text, such as `^[[31m`. |
| `sortBy` | string or `null` | `TIMESTAMP` | Use `custom.KEY` for a case-sensitive custom key. Standard keys ignore case and include `timestamp` (`time`), `level`, `message` (`msg`), `source` (`source_file`, `sourcefile`), `thread` (`thread_id`, `threadid`), `module`, `host`, `id`, `line` (`line_number`, `linenumber`). |
| `sortOrder` | string or `null` | `ASCENDING` | Batch sort order: `asc` / `ascending` or `desc` / `descending` (case-insensitive). |
| `includeSummary` | boolean or `null` | `true` | Includes the `summary` object (`count`) in `JSON` output. |

For example, `"sortBy": "custom.ms", "sortOrder": "desc"` puts the largest durations first.
Both directions place finite decimal numbers before text and missing fields last.
Text sorts by byte value. Equal keys keep timestamp order. The CLI uses the same
[sorting rules](cli-reference.md#sorting) and warns when streaming ignores these settings.

**`fieldsToExport` item keys:**

| Key | Type | Required | Description |
| :--- | :--- | :--- | :--- |
| `field` | string | yes | `custom.KEY` looks up `custom.KEY` first, then `KEY` if absent. Unprefixed names resolve to a standard field (case-insensitive) first, then to a custom field. `raw` is the original text of the entry. |
| `customHeader` | string or `null` | no | Output key, CSV header, or XML tag name. Defaults to the field name, including the `custom.` prefix when written. |
| `datetimeFormat` | string or `null` | no | Non-empty timestamp format string. Valid only when `field` is `TIMESTAMP`. |

For example, with `x=1 custom.x=A`, `{"field": "custom.x"}` exports `A`. With only `x=1` it exports `1`
under the same name. The fallback checks one custom key, so `custom.level` can read a custom key named
`level` and `custom.custom.x` can read `custom.x`. The same rule applies to `sortBy`, `--dedup-field` and the `field` of `PERCENTILE_STATS`.

If a custom field shares an output name with a standard field, the exporter adds `custom.` to the custom name until it is unique. The original key still supplies the value, including in CSV without a header. In `JSON` and `NDJSON`, if several fields share a key, the last one wins. For custom fields, that is the last one that the entry has.

A final literal `Z` in a timestamp input format, export `datetimeFormat` or `{timestamp:FORMAT}` selects UTC.
The format `%Y-%m-%dT%H:%M:%SZ` writes midnight on 1 January 2026 in Kathmandu as `2025-12-31T18:15:00Z`.
Other export formats use local time. Use `%Z` for the local zone name or `%z` for its numeric offset.

For fractional seconds, use a column such as
`{"field": "timestamp", "datetimeFormat": "%Y-%m-%dT%H:%M:%S.%NZ"}`.
In both export columns and text templates, `%N` prints nine digits, including leading and trailing zeros.
For a fraction of `.007999999`, `%3N` prints `007` and `%6N` prints `007999` without rounding.
Use `%%N` for a literal `%N`. Default timestamps keep whole-second precision.

**`textFormatString` placeholders:**
- `{timestamp}` prints the local timestamp to whole seconds
- `{timestamp:FORMAT}` uses the same format as `datetimeFormat`, for example `{timestamp:%H:%M:%S.%3N}`
- `{level}`: log level (colorized when `useAnsiColors` is `true`, except `UNKNOWN`)
- `{message}`: log message
- `{raw}` preserves the original header and buffered continuation lines
- `{id}`: entry ID
- `{sourceFile}` gives the input identifier or the value captured by a [source mapping](#fieldmappings)
- `{lineNumber}`: line number in the source file
- `{threadId}`: thread ID
- `{module}`: module name
- `{host}`: host name
- `{customFields}`: all custom fields formatted as `key1:value1;key2:value2`
- `{custom.KEY}`: value of custom field `KEY` (empty if absent)

Without a template, `PLAINTEXT` preserves recognized access logs and time-first or level-first entries.
Built-in text, JSON and logfmt use `{timestamp} {level}: {message}`. Set a template containing `{raw}`
to preserve every entry, or include `raw` in `fieldsToExport` for another format.
The reader removes a leading UTF-8 BOM from each input and joins lines with LF, preserving indentation.
The exporter adds the final LF. If `maxMultilineBufferSize` truncates an entry, `{raw}` contains
the whole first line and only the continuation text that fit. With `--input-format json` it is
the JSON text of the line. A custom field named `raw`
remains available as `{custom.raw}`.

#### `statisticConfigs`

Each entry has a case-insensitive `type` string and an optional `params` object. Parameter values can be strings, numbers, or booleans. The loader converts numbers and booleans to text before checking the parameters for the selected statistic. For example, `"top_n": 5` and `"top_n": "5"` both select five messages for `TOP_MESSAGES`. Arrays, objects, and `null` are invalid parameter values.

| `type` | Description | `params` |
| :--- | :--- | :--- |
| `LOG_LEVEL_COUNT` (alias `COUNT_BY_LEVEL`) | Counts entries per log level. | None |
| `UNIQUE_MESSAGES` | Counts occurrences of each unique message. | None |
| `TOP_MESSAGES` | Finds the most frequent messages. | `top_n` (optional, positive integer, default `10`) |
| `ENTRY_RATE` | Computes average log entries per second. | None |
| `FIELD_VALUE_COUNT` | Counts unique values of a field. | `target_field` (required); `custom_field_key` (required non-empty string when `target_field` is `customFields`, otherwise refused) |
| `TOP_N_FIELD_VALUES` | Finds the top N values of a field. | `top_n` (required, positive integer), `target_field` (required), `custom_field_key` (required non-empty string when `target_field` is `customFields`, otherwise refused) |
| `TIME_BUCKET_HISTOGRAM` | Counts entries per fixed time bucket. Buckets start at multiples of their width since 1970-01-01 00:00 UTC, and `start_time` is in Unix seconds. | `bucket` (optional, positive integer in seconds, default `60`) |
| `PERCENTILE_STATS` | Computes min, max, mean, stddev, and percentiles for numeric samples. | `field` (required, non-empty string), `percentiles` (optional, comma- or semicolon-separated numbers in `(0, 100]`, default `"50,95,99"`) |
| `MOVING_AVERAGE_RATE` | Computes mean, min, and max entries per time bucket. | `bucket` (optional, positive integer in seconds, default `60`) |
| `FIND_GAPS` | Detects gaps between adjacent timestamps above a threshold. | `threshold_ms` (optional, positive integer in milliseconds, default `1000`) |

Accepted `target_field` values (case-insensitive): `level`, `message`, `source` (`source_file`, `sourceFile`), `timestamp` (`time`), `line` (`line_number`, `lineNumber`), `thread` (`thread_id`, `threadId`, `tid`), `module`, `host`, `id`, `custom` (`custom_fields`, `customFields`).

Each collector produces a separate JSON object. Its `name` is the type in lower case. `FIND_GAPS` is `gap_detector` instead, and the
two field statistics add the field, as in `field_value_count_sourceFile` or `top_n_field_values_customFields_user`. For [one report per line](usage-examples.md#reading-multiple-reports)
in `--stats-output`, leave `exportSettings.jsonIndent` unset or `null` and omit `--pretty`.
The file holds final reports only. Streaming interval reports go to stderr.

Message and field statistics replace malformed UTF-8 with U+FFFD (`�`) before counting or selecting the top N. Labels that become identical share one count, including labels that already contain U+FFFD. Text and CSV output keep the original bytes.

`PERCENTILE_STATS` reads `id`, `lineNumber`, or a custom field key. If an entry has no custom field with the requested name, the collector can also read `message`, `thread_id`, `module`, or `host`. A numeric message such as `42` contributes one sample. Units are ignored, so `20req/s` contributes `20`.

`ENTRY_RATE` divides the number of timestamped entries by the elapsed seconds from the earliest to the latest timestamp, including fractional seconds. `duration_sec` reports only whole elapsed seconds. With fewer than two timestamps the rate is zero. If two or more timestamps are identical and the span is zero, the rate equals the entry count.

`FIND_GAPS` compares adjacent timestamps in chronological order. A gap must strictly exceed `threshold_ms`. Its `duration_ms` includes fractional milliseconds. For example, two entries 2.5 ms apart give 800 entries per second and one gap at a 2 ms threshold.

`MOVING_AVERAGE_RATE` uses the same buckets as `TIME_BUCKET_HISTOGRAM`. It counts every fixed-width bucket from the first matching timestamp's bucket through the last, inclusive. `mean_per_bucket` divides the total timestamped matches by this `bucket_count`. A bucket with no matches contributes zero, making `min_per_bucket` zero. With no timestamped matches, the bucket count is zero and the mean, minimum, and maximum are null.

### Environment Variable Expansion

When loading a configuration file, `${VAR}` and `$VAR` inside string values are expanded after resolving includes. Unset variables expand to an empty string, and the CLI names them in a warning. A backslash before the `$` keeps a literal token; JSON writes that backslash twice (`"\\$VAR"`, `"\\${VAR}"`). A name without braces starts with a letter or `_`, so `$100` stays as written.
In a regular expression, write `[$]` for the character `$` in front of a name (`"[$]VAR"`).

```json
{
  "exportSettings": {
    "format": "json",
    "outputPath": "${HOME}/analysis_results.json"
  }
}
```

`outputPath` selects the destination. Set `format` explicitly because the CLI
defaults to plain text even when the filename ends in `.json`.

### Configuration Includes

`includes` lists paths to other JSON object files. Paths are resolved relative to the file that declares them, after environment variable expansion. Circular includes are rejected, and so are more than 64 levels or 1,024 included files. A file counts each time it is included.

In C++, `LogAnalyzerSettings::fromJson` accepts `"includes": []` just like an omitted key.

A configuration may nest at most 256 levels of objects and arrays.
Use `LogAnalyzerSettings::fromFile` when the list contains paths.

```json
{
  "includes": [
    "common_filters.json",
    "output_settings.json"
  ],
  "lineParsePattern": "^(\\d{4}-\\d{2}-\\d{2} \\d{2}:\\d{2}:\\d{2}) ([A-Z]+): (.*)$"
}
```

The loader applies each file as a JSON Merge Patch (RFC 7396) after its own includes, in the listed order. The main file takes precedence.

- JSON objects (`exportSettings`, `customLogLevelMappings`, `rootFilterExpression`) are merged recursively by key.
- Level names in `customLogLevelMappings` are case-insensitive. A later `ERR` replaces an earlier `err`.
- Setting a key to `null` removes the inherited value from earlier files, even when the file that sets `null` has its own includes.
- JSON arrays (`fieldMappings`, `filterRules`, `statisticConfigs`, `exportSettings.fieldsToExport`) are **replaced**, not appended.

The CLI protects the main file and all direct and nested includes from `outputPath`, `--output` and `--stats-output`, even through links. On POSIX it also checks [redirected standard output](cli-reference.md#general-options).

### Precedence and CLI Merging

Order of precedence from highest to lowest:
1. Command-line flags
2. Main configuration file (`--config`)
3. Included files in `includes` order (later entries override earlier ones)

The CLI combines these settings as follows.
- `--pattern`, `--multiline-start-pattern`, `--max-multiline-buffer` and `--on-parse-error` override the corresponding parser settings. Set `caseSensitiveParsing` in the file. `--case-sensitive` affects only keyword and regex filters.
- With `--config`, `--field-map` replaces the mappings for each named field and keeps other fields. Together with `--pattern`, or without a file, the list replaces all mappings. `--map-level` updates individual level names.
- `--expression` replaces `rootFilterExpression`. File rules and other CLI filters still apply. `--stats` adds collectors to those from the file.
- Output options override individual properties. `--csv-fields` replaces `fieldsToExport` for CSV and `--json-fields` does so for JSON, NDJSON and XML.
