# Quick Start

This guide shows the expected log format and common `logAnalyzer` commands.

## Default Log Format

By default, `logAnalyzer` expects lines in this format:

```text
YYYY-MM-DD HH:MM:SS LEVEL: message
```

Recognized levels are `TRACE`, `DEBUG`, `INFO`, `WARN`/`WARNING`, `ERROR`, `CRITICAL`, and `FATAL`. Any `key=value` pairs inside `message` (for example `status=500` or `latency_ms=42`) are extracted as custom fields automatically.

Message keys can contain ASCII letters, digits, `_`, `.`, `-` and any well-formed
non-ASCII UTF-8 character. Other ASCII characters and invalid bytes delimit keys.
Keys retain their original spelling and case. In `id=1 用户id=2 用户id=3`, the last
value for each exact key wins, so `custom.id` is `1` and `custom.用户id` is `3`.

Use single or double quotes around values with spaces. A matching quote closes the
value after zero or an even number of consecutive backslashes. An odd number escapes
the quote. The parser keeps the backslashes and inner quotes, so in
`user=a note="say \"hi\" user=b now" next=yes`, the user stays `a` and `next` is `yes`.
A Windows folder may end in a backslash: `path="C:\Tmp\" user="ann"` has both fields.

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

### Parsing a Different Format

Use `--pattern` with a regular expression and `--field-map` (`INDEX=FIELD[:FORMAT]`, 1-based capture groups) when your log uses another layout:

```bash
printf '%s\n' \
  '[2023-10-27 10:00:00] [INFO] started' \
  '[2023-10-27 10:00:05] [ERROR] connection refused' \
  | logAnalyzer - \
      --pattern '^\[([^\]]+)\] \[([A-Z]+)\] (.*)$' \
      --field-map '1=timestamp:%Y-%m-%d %H:%M:%S' \
      --field-map '2=level' \
      --field-map '3=message' \
      --level ERROR
```

Output:

```text
2023-10-27 10:00:05 ERROR: connection refused
```

Unknown field names in `--field-map` (for example `4=request_id`) are stored as custom fields that can be queried with `--expression` or exported.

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
