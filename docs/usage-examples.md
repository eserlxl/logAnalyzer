## Usage Examples

After building, run `logAnalyzer` in either of two ways:

1. **From the repository root after building with Make or Ninja**
   ```bash
   ./build/bin/logAnalyzer app.log --level ERROR
   ```
2. **As an installed command**:
   ```bash
   logAnalyzer app.log --level ERROR
   ```

The examples below assume `logAnalyzer` is in your `PATH`. Unless shown otherwise, log lines use `YYYY-MM-DD HH:MM:SS LEVEL: message`. See [Quick Start](quick-start.md#parsing-a-different-format) for custom formats.

### Quick Start Examples

- **Display help:**
  ```bash
  logAnalyzer --help
  ```

- **Process a log line from `stdin`:**
  ```bash
  echo "2023-10-27 12:30:00 INFO: This is a test log message." | logAnalyzer -
  ```

- **Analyze a specific log file:**
  ```bash
  logAnalyzer app.log
  ```

- **Count the top 5 most common error messages:**
  ```bash
  logAnalyzer system.log --level ERROR --stats "type=TOP_MESSAGES,top_n=5"
  ```

- **Export errors from the last 2 hours to a JSON file:**
  ```bash
  logAnalyzer app.log --since 2h --duration 2h --level ERROR --format json --pretty --output errors.json
  ```

### Example 1: Basic Filtering

```bash
# Find all errors containing "database"
logAnalyzer app.log --level ERROR --keyword "database"

# Show the five most recent errors in chronological order
logAnalyzer app.log --level ERROR --last 5

# Read two log files and exclude entries whose message contains "DEBUG"
logAnalyzer app.log kern.log --exclude-keyword "DEBUG"
```

### Example 2: Advanced Filtering and Output

```bash
# Find WARNING or ERROR entries containing "timeout" OR "refused"
logAnalyzer access.log --level WARNING --level ERROR --keyword "timeout" --keyword "refused" --logic OR

# Export errors between two timestamps to a pretty-printed JSON file
logAnalyzer system.log --level ERROR --start "2023-11-01 00:00:00" --end "2023-11-02 00:00:00" --format json --pretty --output errors.json
```

### Example 3: Complex Expression

```bash
# Find database errors or any message containing "timeout"
logAnalyzer app.log --expression '(level=ERROR and msg contains "database") or msg contains "timeout"'
```

```bash
# Find entries that are not DEBUG and contain "session"
logAnalyzer app.log --expression 'not level=DEBUG and msg contains "session"'
```

### Example 4: Stream a Large File

```bash
# Stream a file without loading it all into memory, writing errors to a file
logAnalyzer large_log.log --stream --level ERROR --output filtered_errors.txt
```

**Note:** `--stream` supports `text`, `csv`, `json`, and `ndjson` output. `--sort-by`, `--order`, and `--dedup-keep-last` are ignored with a warning in stream mode. Statistics and first-match deduplication (`--dedup-field`) work in stream mode.

### Example 5: Process Logs from Standard Input

```bash
# Read rotated logs, compressed or not, from the oldest to the newest
gunzip -cf app.log.2.gz app.log.1 app.log | logAnalyzer - --level ERROR

# Read a log with color codes in the timestamp or level
sed $'s/\x1b\\[[0-9:;]*[mK]//g' app.log | logAnalyzer - --level ERROR

# Keep the colors in error messages
docker logs app 2>&1 | logAnalyzer - --level ERROR --color always

# Follow a growing log file and filter in stream mode
tail -F app.log | logAnalyzer - --stream --keyword "error"
```

On a terminal, text, CSV and XML show the code for red as `^[[31m`. JSON and NDJSON use escapes.
In text and CSV, `--color always` displays message colors while `^[[2J` stays visible and cannot
clear the screen. A pipe such as `| less -R` receives the original controls in those formats.

In one stream, an entry can go on in the next file, such as a stack trace with `--multiline-start-pattern`.
If the last line of a file has no line break, the first line of the next file is joined to it.
Among several named files, each file ends its last entry.

To stop after the first match on a live pipe, use `--stream --limit 1`.
Here the later timestamp arrives first.

```bash
events='2026-01-01 10:00:02 INFO: late
2026-01-01 10:00:01 INFO: early'
printf '%s\n' "$events" | logAnalyzer - --stream --limit 1 --text-format '{message}'
printf '%s\n' "$events" | logAnalyzer - --limit 1 --text-format '{message}'
```

The streaming command prints `late` and exits even if the writer keeps the pipe open.
The batch command waits for EOF, sorts by timestamp and prints `early`.

#### Watching a live log

```bash
# Count errors and print final statistics when stopped with Ctrl-C
tail -F app.log | logAnalyzer - --stream --level ERROR --count --stats count_by_level

# Write cumulative statistics to stderr after every 100 matching entries
tail -F app.log | logAnalyzer - --stream --level ERROR --stats count_by_level --stats-interval 100

# Stop after 10 matching entries with the count and final report
tail -F app.log | logAnalyzer - --stream --level ERROR --limit 10 --count --stats count_by_level
```

On POSIX systems, Ctrl-C ends the first command cleanly, writes the count and final reports (and
closes `--format json` or flushes `--last`), and exits with status `130`. Press Ctrl-C a second
time to exit immediately.

### Example 6: Statistical Analysis

```bash
# Top 5 most common error messages (shorthand)
logAnalyzer system.log --level ERROR --stats top_messages:5

# Top 10 messages (key-value form)
logAnalyzer system.log --stats "type=TOP_MESSAGES,top_n=10"

# P50/P95/P99 percentiles for the response_time custom field across errors
logAnalyzer api.log --level ERROR --stats "percentile_stats:response_time"

# Mean, minimum and maximum counts across fixed 30-second buckets, including empty ones
logAnalyzer app.log --stats "moving_average_rate:30"

# Count quiet minutes in the average error rate
logAnalyzer app.log --level ERROR --stats "moving_average_rate:60"

# Report cumulative percentiles to stderr every 10000 results and at the end
logAnalyzer app.log --stream --stats "percentile_stats:response_time" --stats-interval 10000

# Update the 60-second bucket summary every 1000 results and at the end
logAnalyzer app.log --stream --stats "moving_average_rate:60" --stats-interval 1000

# Count entries per log level
logAnalyzer app.log --stats count_by_level

# Count entries per source file
logAnalyzer app.log kern.log --stats "type=field_value_count,target_field=source"

# Top 5 source files generating the most ERROR entries
logAnalyzer app.log kern.log --level ERROR --stats "type=top_n_field_values,target_field=source,top_n=5"

# Detect time gaps longer than 5 seconds (5000 ms)
logAnalyzer app.log --stats "find_gaps:5000"
```

With one error at 10:00 and one at 10:03, the one-minute buckets contain 1, 0, 0, and 1 errors. The report divides two errors by four minutes, giving a mean of 0.5 errors per minute, a minimum of 0, and a maximum of 1.

#### Reading multiple reports

Write the final reports to a compact file and read each line independently.
The count goes to stdout. Every 1000 results, both collectors also send
cumulative reports to stderr.

```bash
logAnalyzer app.log --stream --count \
  --stats entry_rate --stats count_by_level \
  --stats-interval 1000 --stats-output stats.jsonl

python3 - <<'PY'
import json

with open("stats.jsonl", encoding="utf-8") as reports:
    for line in reports:
        print(json.loads(line)["name"])
PY
```

The Python reader prints `entry_rate` and `log_level_count`, one name per line.
The file contains two JSON objects. With `--pretty` or a numeric `jsonIndent`,
each object spans several lines, so use a [reader for successive JSON values](cli-reference.md#statistics).

### Example 7: Custom Export

```bash
# Export specific fields to CSV with a custom column header
logAnalyzer application.log --format csv --csv-fields "timestamp as Time, level, message" --output report.csv
```

### Example 8: Export to XML

```bash
# Export filtered errors to XML
logAnalyzer production.log --level ERROR --format xml --output errors.xml

# Export entries from today (local midnight onward) to XML
logAnalyzer server.log --start "today" --format xml --output today_logs.xml
```

### Reading JSON Lines

Suppose `app.jsonl` contains one JSON object per line.

```jsonl
{"time":"2026-01-01T10:00:00Z","level":"error","msg":"disk full","host":"web1","status":507}
{"time":"2026-01-01T10:00:01Z","level":"info","msg":"ready","host":"web2","status":200}
```

Filter on the custom field `status` and export the matching error. Add `--stream` to
process entries as they arrive.

```bash
TZ=UTC logAnalyzer app.jsonl --level ERROR --expression 'status >= 500' \
  --format csv --csv-fields timestamp,level,message,host
```

```csv
TIMESTAMP,LEVEL,MESSAGE,HOST
2026-01-01 10:00:00,ERROR,disk full,web1
```

### JSON logs with other keys

Map the keys of a program that names them differently with [`--field-map KEY=FIELD`](cli-reference.md#other-json-keys).
Docker's log files, for example, hold the message as `log` and the output stream instead of a level:

```bash
logAnalyzer container-json.log --input-format json --field-map log=message \
  --field-map stream=level --map-level stdout=INFO --map-level stderr=ERROR
```

For `journalctl -o json`, save the mappings and the names of its levels in a file such as `journal.json`:

```json
{
  "fieldMappings": [
    {"key": "__REALTIME_TIMESTAMP", "field": "timestamp"},
    {"key": "PRIORITY", "field": "level"},
    {"key": "MESSAGE", "field": "message"},
    {"key": "_HOSTNAME", "field": "host"},
    {"key": "SYSLOG_IDENTIFIER", "field": "module"}
  ],
  "customLogLevelMappings": {
    "0": "FATAL", "1": "FATAL", "2": "CRITICAL", "3": "ERROR",
    "4": "WARNING", "5": "INFO", "6": "INFO", "7": "DEBUG"
  }
}
```

```bash
journalctl -o json --all --since today | logAnalyzer - --input-format json --config journal.json --min-level ERROR
```

journald writes a message with control characters as an array of byte values. Because the file maps `MESSAGE`, the array appears as the message.

Other programs need these options with `--input-format json`:

| Program | Options |
| :--- | :--- |
| Rust `tracing` | `--field-map fields.message=message --field-map target=module` |
| Log4j `JsonLayout` (whole seconds, string messages) | `--field-map instant.epochSecond=timestamp --field-map loggerName=module` |
| Serilog compact | `--field-map @t=timestamp --field-map @l=level --field-map @mt=message --field-map @m=message --map-level =INFO --map-level Verbose=TRACE` |
| structlog | `--field-map event=message` |
| python-json-logger | `--field-map asctime=timestamp --field-map levelname=level` |

For Log4j with `includeTimeMillis`, replace the time mapping with `--field-map timeMillis=timestamp`.
For object messages from `objectMessageAsJsonObject`, add `--field-map message=message`.

Serilog's `@mt` holds the template and `@m` the rendered message. When both occur,
`@m` wins and `@mt` remains a custom field.

### Parsing syslog and nginx logs

Run `logAnalyzer syslog` or `logAnalyzer access.log` to read the original lines.
The [recognized layouts](cli-reference.md#recognized-log-layouts) also supply fields for filters and exports.

For `Dec 26 12:00:00 host sshd[42]: error: denied`, the program is `sshd` and the custom
field `pid` is `42`. A time without a year uses the [year inference rule](configuration.md#fieldmappings).

```bash
logAnalyzer syslog --level ERROR --text-format '{host} {module}[{custom.pid}] {message}'
```

To find server errors in nginx combined or Apache common and combined access logs, filter
on `status`. For the request `GET /x?a=b HTTP/1.1`, the `path` column contains `/x?a=b`.

```bash
TZ=UTC logAnalyzer access.log --expression 'status >= 500' \
  --format csv --csv-fields timestamp,host,method,path,status,bytes
```

### Filtering an Apache error log by microsecond

Run `logAnalyzer error.log` to see the whole entry, including Apache's module and level.

```text
[Sun Dec 06 10:03:00.123456 2026] [core:error] access denied
```

If Apache writes UTC without a zone, set `TZ=UTC` so its time matches the UTC bounds.

```bash
TZ=UTC logAnalyzer error.log \
  --start 2026-12-06T10:03:00.123456Z --end 2026-12-06T10:03:00.123457Z --count
```

This prints `1` in batch mode and with `--stream`. The start is inclusive and the end is exclusive,
so the preceding and following microseconds each give `0`.

### Reading a layout of your own

Suppose your application writes `29.12.2026 13:07:05 ERROR payments > declined`.
Capture the date and time together and map the next three groups to level, module and message.

```bash
logAnalyzer payments.log \
  --pattern '^(\d{2}\.\d{2}\.\d{4} \d{2}:\d{2}:\d{2}) (\w+) (\S+) > (.*)$' \
  --field-map '1=timestamp:%d.%m.%Y %H:%M:%S' --field-map 2=level \
  --field-map 3=module --field-map 4=message --text-format '{module} {level}: {message}'
```

The result is `payments ERROR: declined`. With `--pattern`, every line must match your pattern.

### Advanced Expression Examples

`--expression` accepts standard fields, [JSON keys](cli-reference.md#other-json-keys) and `key=value` pairs from text and logfmt messages, excluding web requests. Put `in` and `not in` lists in parentheses. Both `=` and `in` respect case on text fields.

- **Check for presence of a custom field:**
  ```bash
  # Find entries that contain a user.id custom field (e.g., user.id=42 in the message)
  logAnalyzer app.log --expression 'custom.user.id is present'
  ```

- **Filter using a set of values:**
  ```bash
  # Find entries whose status field is one of several error codes
  logAnalyzer api.log --expression 'status in ("500", "502", "503")'
  ```

- **Compare semantic versions (inferred automatically):**
  ```bash
  # Find entries with version older than 2.1.0 (e.g., version=2.0.5 matches; version=2.10.0 does not)
  logAnalyzer deployment.log --expression 'version < "2.1.0"'
  ```

- **Filter by IP address range (inferred automatically):**
  ```bash
  # Find entries with src_ip inside 192.168.1.1-192.168.1.255
  logAnalyzer firewall.log --expression 'src_ip >= "192.168.1.1" and src_ip <= "192.168.1.255"'
  ```

- **Case-insensitive search:**
  ```bash
  # Match "error" or "failure" ignoring letter case
  logAnalyzer app.log --expression 'msg contains_i "error" or msg contains_i "failure"'
  ```

- **Using negation:**
  ```bash
  # Exclude entries with service=healthcheck or messages containing "noise"
  logAnalyzer app.log --expression 'not (service = "healthcheck" or msg contains "noise")'
  ```

### Time-based Filtering

Filter entries by timestamp with `--start`, `--end`, `--since`, and `--duration`.

See the [accepted times for `--start` and `--end`](cli-reference.md#filtering).

#### Using `--since`

`--since DURATION` is shorthand for `--start "DURATION ago"`. Accepted units are `us`, `ms`, `s`, `m`, `h`, `d`, and `w`.
Either option alone includes future entries. For a window ending now, give
`--duration` the same value as `--since`. The start is inclusive and the end is exclusive.

```bash
# Entries from the last hour
logAnalyzer app.log --since 1h --duration 1h

# Errors from the last 30 minutes
logAnalyzer app.log --since 30m --duration 30m --level ERROR
```

#### Using `--duration`

`--duration DURATION` defines a time window (`us`, `ms`, `s`, `m`, `h`, `d`, `w`) combined with `--start`, `--since`, or `--end`.

```bash
# The 30 minutes before noon
logAnalyzer app.log --end "2023-11-20 12:00" --duration 30m

# Logs from yesterday (yesterday 00:00:00 to today 00:00:00 local time)
logAnalyzer app.log --start "yesterday" --end "today"

# Logs in a 30-minute window starting at a specific time
logAnalyzer app.log --start "2023-11-20 10:00:00" --duration "30m"

# Logs from a specific UTC day (ISO 8601)
logAnalyzer app.log --start "2023-11-20T00:00:00Z" --end "2023-11-21T00:00:00Z"

# Logs in a specific local time range
logAnalyzer app.log --start "2023-10-27 10:00:00" --end "2023-10-27 11:00:00"
```

### Combining Filters

```bash
# Combine --level with --expression
logAnalyzer server.log --level CRITICAL --expression 'msg contains "failed to connect"'
```

### CLI Advanced Filtering and Parsing

- **Expression filter:**
  ```bash
  logAnalyzer app.log --expression 'level >= WARNING and message contains "timeout"'
  ```
- **Multi-line entry parsing:**
  Join stack traces or other continuation lines onto the preceding entry by giving a regex that matches the start of a new entry:
  ```bash
  logAnalyzer app.log \
    --multiline-start-pattern '^\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2} [A-Z]+:' \
    --max-multiline-buffer 10MB
  ```
- **Parse error behavior:**
  Drop unparseable lines with warnings on stderr (`warn`), drop them silently (`skip`), or stop with an error status at the first error (`fail`):
  ```bash
  logAnalyzer app.log --on-parse-error warn
  ```

### Example 9: Counting and Deduplication

Batch mode uses the [sort order](cli-reference.md#processing-order) to choose duplicates.
For the two `INFO` entries in Example 5, `--dedup-field level` keeps `early`.
Adding `--dedup-keep-last` keeps `late`. With `--order desc` the choices reverse.
Streaming always keeps the first match in input order, here `late`.

- **Count matching entries (like `grep -c`):**
  ```bash
  logAnalyzer app.log --level ERROR --count
  ```

- **Count entries from the last hour:**
  ```bash
  logAnalyzer app.log --since 1h --duration 1h --count
  ```

- **Count matching entries and write statistics to a file:**
  ```bash
  logAnalyzer app.log --level ERROR --count --stats "count_by_level" --stats-output stats.json
  ```

- **Keep the earliest entry for each message**
  ```bash
  logAnalyzer app.log --dedup-field message
  ```

- **Keep the earliest error from each file**
  ```bash
  logAnalyzer app.log kern.log --level ERROR --dedup-field source
  ```

- **Keep the latest entry per request ID and all entries without a request ID**
  ```bash
  logAnalyzer app.log --dedup-field request_id --dedup-keep-last
  ```
