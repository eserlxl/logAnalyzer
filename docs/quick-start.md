# Quick Start

This guide shows which logs `logAnalyzer` reads and its common commands.

## Log Formats

`logAnalyzer` reads syslog, `pacman.log`, JSON Lines, logfmt, the logs of common servers such as nginx and PostgreSQL,
and the usual application layouts without any option. The reference lists [every recognized layout](cli-reference.md#recognized-log-layouts) with its fields.
The simplest one is:

```text
YYYY-MM-DD HH:MM:SS LEVEL: message
```

The levels are `TRACE`, `DEBUG`, `INFO`, `WARN`/`WARNING`, `ERROR`, `CRITICAL`, and `FATAL`. Any `key=value` pairs inside `message` (for example `status=500` or `latency_ms=42`) are extracted as custom fields automatically.

Try it directly by piping two lines into `logAnalyzer`:

```bash
printf '%s\n' \
  '2023-10-27 10:00:00 INFO: server started port=8080' \
  '2023-10-27 10:00:05 ERROR: request failed status=500' \
  | logAnalyzer - --level ERROR
```

Output:

```text
2023-10-27 10:00:05 ERROR: request failed status=500
```

Use single or double quotes for values with spaces or commas, as in `user="Ann Lee"`.
Keys are case-sensitive. In `id=1 用户id=2 用户id=3`, the last value for each key wins.
Use `--expression 'custom.id = 1 and 用户id = 3'` to match this entry.
See the [parsing rules](cli-reference.md#parsing) for escapes and key boundaries.

### Parsing a Different Format

Use `--pattern` with a regular expression and `--field-map` (`INDEX=FIELD[:FORMAT]`, 1-based capture groups) when your log uses another layout:

```bash
printf '%s\n' \
  'INFO; 27.10.2023 10:00:00; started' \
  'ERROR; 27.10.2023 10:00:05; connection refused' \
  | logAnalyzer - \
      --pattern '^([A-Z]+); ([^;]+); (.*)$' \
      --field-map '1=level' \
      --field-map '2=timestamp:%d.%m.%Y %H:%M:%S' \
      --field-map '3=message' \
      --level ERROR
```

Output:

```text
2023-10-27 10:00:05 ERROR: connection refused
```

When you use `--field-map` without a configuration file, list every mapping you need.
The list replaces the defaults. Unknown field names such as `request_id` become custom fields that you can query or export.

A named capture takes priority over a field inferred from the message, including
continuation lines. With `--pattern '(.*)\|(.)'`, the mappings `--field-map 2=a`
and `--field-map 1=msg` give `a` the value `2` for `a=1|2` in either order. If several
captures map to the same name, the last matching one wins, even when it is empty.

### Keeping the input path

Suppose `app.log` contains `db.cpp: connection failed`. Map the filename in the
line to a custom field such as `origin` to keep both names. Map it to `source`
to replace the input name.

```bash
logAnalyzer app.log --pattern '^([^:]+): (.*)$' \
  --field-map 1=origin --field-map 2=message \
  --text-format '{sourceFile} {custom.origin}'

logAnalyzer - --pattern '^([^:]+): (.*)$' \
  --field-map 1=source --field-map 2=message \
  --text-format '{sourceFile}' < app.log
```

The first command prints `app.log db.cpp`. Reading from standard input with
the same mapping gives `stdin db.cpp`. The second command prints `db.cpp`
whether it reads standard input or a named file. Adding `--stream` leaves
these results unchanged.

## Basic Syntax

```bash
logAnalyzer [input-file(s)] [options]
```

- `[input-file(s)]`: One or more paths to log files, or `-` for standard input. When no file path is given and input is piped, `logAnalyzer` reads from standard input.
- `[options]`: Flags controlling parsing, filtering, sorting, output format, and statistics.

## Example: Basic Filtering

### Filter for specific log levels

Show only `ERROR` entries from `app.log`:

```bash
logAnalyzer app.log --level ERROR
```

### Process data from standard input

Standard input can be read with `--stdin`, `-`, or by omitting file arguments when input is piped. Both batch mode and `--stream` mode accept standard input:

```bash
cat app.log | logAnalyzer --stdin --keyword "authentication failed"
cat app.log | logAnalyzer - --keyword "authentication failed"
cat app.log | logAnalyzer --keyword "authentication failed"
```

When run on an interactive terminal with no file paths, `logAnalyzer` exits with an error instead of waiting for input.

### Export filtered logs to JSON

Export `ERROR` entries from the last 2 hours into a pretty-printed JSON file.
The matching duration excludes future timestamps.

```bash
logAnalyzer app.log --since 2h --duration 2h --level ERROR --format json --pretty --output errors.json
```

---

For more scenarios, see [**Usage Examples**](usage-examples.md) and the [**CLI Reference**](cli-reference.md).
