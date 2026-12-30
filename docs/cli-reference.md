## Command-Line Interface (CLI)

Command-line options for `logAnalyzer`. Run `logAnalyzer --help` for the built-in summary.

Every option that takes a value requires nonempty text. Both `--keyword ""` and `--keyword=` are errors.
Omit an option to keep its default or the value from the configuration file.

Only the list of input files accepts several arguments at once. In `--keyword disk full`, `full` is a file path.
To require both words, use `--keyword disk --keyword full`. In `--csv-fields level,message`, the list is one argument.

Quote filenames and filters that contain spaces, brackets, `<` or `>` so the shell leaves them intact.
In `--expression status >= 500`, the shell would send the output to a file named `=`.
For example, `logAnalyzer '[app]' --regex '[0-9]'` reads the file named `[app]` and selects messages containing a digit.
Use `--keyword '[app]'` to match the literal text including the brackets.

`--limit`, `--offset`, `--last`, `--stats-interval`, `--top-n`, `--stats-window`, `--find-gaps` and `--tail-interval`
accept decimal digits with an optional leading `+`. The sign must touch the first digit.
Leading zeros are allowed, so `08` means eight and both `010` and `+010` mean ten.
Only `--offset` accepts zero, including `+0`.

### General Options

| Option | Shorthand | Description | Default |
| :--- | :--- | :--- | :--- |
| `--help` | `-h` | Prints the help message and exits. | |
| `--version` | | Prints the version and exits. | |
| `--config FILE` | | Loads settings from a JSON configuration file or a pipe, as in `--config <(command)`. Command-line options override file settings. | |
| `--output FILE` | | Writes matching entries (or `--count`) to `FILE` instead of standard output. `-` means standard output. | `(stdout)` |
| `--color OPT` | | `auto` colors levels in text output to a terminal when `NO_COLOR` is unset or empty. `never` disables level colors. `always` enables them and lets the terminal display ANSI colors from the log in text and CSV. `UNKNOWN` and [lines printed as read](#recognized-log-layouts) get no added color. | `auto` |
| `--stream` | | Reads one entry at a time. Writes entries in `text`, `csv`, `json`, or `ndjson` format. Ignores `--sort-by`, `--order`, and `--dedup-keep-last` with a warning. See [what stays in memory](why-loganalyzer.md#what-stays-in-memory). | `false` |
| `--stdin` | | Reads log entries from standard input. Also enabled by passing `-` as a file path, or by piping input with no file paths. Cannot be combined with file paths. | `false` |
| `--exit-code` | | Exits with status `0` for a nonempty page and `1` for an empty page in both modes. An error gives `2` instead of `1`, as with `grep`. | `false` |

On POSIX systems, when writing to standard output, `logAnalyzer` checks whether the shell redirected it
to the same regular file as an input (including active stdin), any loaded configuration file or the active
statistics report. It rejects conflicts before processing entries, including append redirection such as
`logAnalyzer - --stream <app.log >>app.log`. The shell opens files before the program starts, so a
truncating `>` may already have erased the file. Pipes, devices and unused standard streams are exempt.

`--output` (or the configured `outputPath`) and `--stats-output` must refer to different regular files.
Neither can overwrite a log, the main configuration file or any direct or nested include.
Before opening either file, the program checks existing hard links and follows symbolic links on both paths.
If both paths lead to the same new file, or a link forms a loop, the program exits without creating the file.
A path that is a folder, lies in a missing folder or may not be written also ends the program before it reads the input.

After checking options, paths and inputs, `--stream` opens and truncates the output file
before reading the first line. It flushes the CSV header immediately when enabled, even
if no entries match. If reading the input or writing the rows fails later, the rows written
so far stay in the file, and a `json` document lacks its end. Batch mode waits until analysis
succeeds before opening the file.

### Parsing

| Option | Description | Default |
| :--- | :--- | :--- |
| `--input-format [auto\|text\|json]` | Choose a [layout per line](#recognized-log-layouts) with `auto`, apply one pattern with `text`, or require one JSON object per line with `json`. | `auto` |
| `--pattern REGEX` | Match a whole line with an ECMAScript regex. Use `[^\]]` to exclude `]` and `--field-map` to assign captures. The parser tries a custom pattern on the whole joined entry first. Only if that fails does it retry on the first line and append continuations to the message. Use `[ \t]*` for padding before `.*` because `\s*` can cross a newline and let `.*` discard a stack frame. | `^(\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}) ([A-Z]+): (.*)$` |
| `--multiline-start-pattern REGEX` | The first line of each file starts a candidate entry even if it misses the regex. Each later match (e.g. `^\d{4}-`) starts a new entry. Other lines join the current entry until the next match or EOF. A warning names any multi-line input with no match. | `(disabled)` |
| `--max-multiline-buffer SIZE` | Limits a multi-line entry in bytes. The first line stays whole. Accepts raw bytes or a [size suffix](configuration.md#top-level-keys). `1MB` means 1,048,576 bytes. | `10MB` |
| `--field-map MAPPING` | Maps a 1-based regex capture group to a field: `INDEX=FIELD[:FORMAT]`. With `--input-format json`, maps a [key](#other-json-keys): `KEY=FIELD[:FORMAT]`. Only `timestamp` and `structured_field` use a `FORMAT`. Standard names (case-insensitive): `timestamp` (`time`), `level` (`lvl`, `severity`), `message` (`msg`, `text`), `id` (`pid`), `source_file` (`source`, `sourceFile`, `file`, `filename`), `line_number` (`line`, `lineNumber`, `line_no`, `lineno`), `thread_id` (`thread`, `threadId`, `tid`, `thread-id`), `module`, `host`, `structured_field`. Unknown names become custom fields. Repeat for each group or key. | `1=timestamp:%Y-%m-%d %H:%M:%S`, `2=level`, `3=message` |
| `--on-parse-error OPT` | `skip`/`ignore` drops unparseable lines silently. `warn`/`log` drops them and prints up to 10 warnings per input to stderr plus a summary line. Both keep entries with field errors, which count toward the warning cap. `fail`/`throw` exits with an error status on the first unparseable line or field error and prints `Error: <file> line <n>: <reason>` to stderr. | `warn` |

#### Recognized log layouts

With `auto`, a file can mix layouts. Each line gets the first match in the order below.
The same checks run on standard input and pipes, including with `--stream`. For a
[multi-line entry](#parsing), the first line selects the layout and the rest joins its message.
At the start of a rotated file, `auto` can read `Error: timeout` as a separate entry.
If rotation splits a stack trace, [pipe the files together in order](usage-examples.md#example-5-process-logs-from-standard-input).

| Layout | Example line | Fields |
| :--- | :--- | :--- |
| Built-in text | `2026-12-29 13:07:05 ERROR: boom` | `timestamp`, `level`, `message` |
| JSON object | `{"time":1,"lvl":"info","msg":"up","code":7}` | [JSON fields](#json-input) and custom `code` |
| Apache common, combined or `vhost_combined`, nginx combined | `web - joe [29/Dec/2026:13:07:06 +0300] "GET / HTTP/1.1" 500 12 "-" "curl"` | `timestamp`, `host`, request as `message`, custom `method`, `path`, `status`, `bytes`, `user`, `referer`, `user_agent` and `vhost` when present |
| logfmt | `ts=1 lvl=info msg="server up" ready` | JSON fields with string values, custom `ready=true` |
| Syslog | `Dec 29 13:07:05 host sshd[812]: error: failed port=22` | `timestamp`, `host`, program as `module`, `level`, `message`, custom `pid` and `port` |
| pacman | `[2026-12-29T13:07:05+0300] [ALPM] upgraded foo` | `timestamp`, `module`, `message` |
| nginx error | `2026/12/29 13:07:05 [error] open() failed` | `timestamp`, `level`, `message` |
| Apache error | `[Tue Dec 29 13:07:05.123456 2026] [core:error] missing` | `timestamp`, `module`, `level`, `message` |
| PHP | `[29-Dec-2026 13:07:05 UTC] PHP Warning:  Undefined variable $x`, `PHP Fatal error:  Uncaught Error` | `module`, `level`, `message`, optional `timestamp` |
| PostgreSQL | `2026-12-29 13:07:05.123 UTC [812] joe@shop ERROR:  no such table` | `timestamp`, `threadId`, `module`, `level`, `message`, optional `host` and custom `port` |
| MySQL, MariaDB | `2026-12-29T13:07:05.123456Z 8 [Warning] [Server] slow reply` | `timestamp`, `threadId`, `level`, `message` |
| Elasticsearch | `[2026-12-29T13:07:05,123][WARN ][o.e.n.Node ] [node-1] disk almost full` | `timestamp`, `level`, `module`, `message` |
| Tomcat | `29-Dec-2026 13:07:05.123 SEVERE [main] startup failed` | `timestamp`, `level`, `message` |
| fail2ban | `2026-12-29 13:07:05,123 fail2ban.actions [812]: NOTICE [sshd] Ban 203.0.113.7` | `timestamp`, `module`, `threadId`, `level`, `message` |
| Application log | `2026-12-29 13:07:05,123 [main] app.db ERROR boom` | `timestamp`, `threadId`, `module`, `level`, `message` |
| Level first | `[INFO] 2026-12-29 13:07:05 started`, `[WARN] low disk`, `ERROR:root:boom` | `level`, `message`, optional `timestamp` or `module` |

Use `--input-format text` to accept only the built-in pattern. Supplying `--pattern`, `--field-map`
or a different `lineParsePattern` in the configuration also limits `auto` to one text pattern.
A built-in match keeps its field errors, including an unknown level.

An opening `{` followed by `"` or `}` (ignoring blanks) selects the JSON reader, even for malformed JSON.
Logfmt requires UTF-8, an initial `key=`, a message key and a time or level key. These are the keys
of the [JSON field rules](#json-input) and those that you map to these fields.
Separate pairs with spaces or tabs. An unquoted key starts with an ASCII letter, `_`, `@` or
a non-ASCII character other than whitespace. Later characters can also be digits, `.`, `-` or `/`.
Quote a key containing spaces and put `=` immediately after the closing quote, as in `"request id"=72`.
Double-quoted keys and values decode `\"`, `\\`, `\n`, `\t`, `\r` and `\uXXXX`.
After the first pair, a bare key means `true`. The last value for a repeated key wins. JSON and logfmt share the
[JSON field rules](#json-input), including errors for missing fields and configured key mappings.

For access logs, `-` means absent, and so does the empty client column that gunicorn writes behind a Unix socket. User names can contain spaces, brackets, quotes and even a date, and behind an IP address also a dash between spaces.
A leading `docker logs -t` timestamp is stripped before reading the access line, and a
comma-separated IP list stays together as `host`. In `vhost_combined`, a leading `name:port`
before an IP address or such a list identifies the virtual host.
When IDENT has a value, the client between the virtual host and IDENT must be an IP address.
The reader extracts the method and path from a versioned HTTP request or a simple `GET /path`.
The path includes the query string. The request keeps its escapes and contributes no message pairs.
In other text headers, a timestamp or a level can
stand alone. A missing level becomes `UNKNOWN` unless you supply a default such as `--map-level =INFO`.
Header fields and top-level logfmt keys take precedence over [pairs in the message](#text-input).

In an application header, up to two names before the level fill `module` and `threadId`:

- A decimal number is the thread. Of two numbers the first counts, and they need brackets or
  separators.
- If only one of two names is dotted, such as `app.db` or `app.db:372`, it is the logger and the
  other one the thread.
- Otherwise the first name is the logger and the second the thread. The first name is the thread if
  it is the only one in brackets, as in `[2026-12-29 13:07:05] [main] app INFO ready`, or if it is
  in brackets after a date without them.
- If the level brings its own logger, as in `[main] [ERROR][app.db]`, a name in front is the thread.
- A single name with a process ID and a colon, such as `worker[812]:`, gives the logger and the thread.

Two plain words are names only if one is a number and the other is dotted, as in
`812 app.db ERROR offline`. After a number, or after a name in brackets behind a date without them, a
second word with a colon is a name too, as in `2026-12-29 13:07:05 [main] root: ERROR refused`.
Elsewhere it starts the message unless it is dotted, as `db` does in
`[2026-12-29 13:07:05] [app] db: error: refused`.
An uppercase level can stand alone. Brackets, a colon before a blank or the end of the line,
or a spaced dash, pipe or tab on either side also identify lowercase levels.
After a syslog tag even an uppercase level needs a mark, as in `ERROR:` or `[ERROR]`. The tag
supplies `module`, so a second header behind it gives only its level and stays in the message. This
holds for a header with its own timestamp, where a plain uppercase level is enough, for a PHP
diagnostic, for one that names a logger, and on a line with a host also for `[main] ERROR: offline`.
An entry in JSON or logfmt with a message key gives its level there too, as in
`dockerd[812]: level=error msg="no route"`. Behind the time that `docker logs -t` and `kubectl logs --timestamps` put
in front of a line, a second header with its own time or an entry in JSON or logfmt gives the level in the same way.
The entry stays in the message. Its JSON keys are not fields, but `key=value` pairs in it are, even inside a JSON text.
To filter by its JSON keys, leave out `-t` or `--timestamps`.
Behind the tag, the number of a PostgreSQL line can stand in front of its timestamp, as in
`Dec 29 13:07:06 db postgres[812]: [4-1] 2026-12-29 13:07:05 UTC [812] ERROR:  denied`.
There a word without brackets or a separator is a name only if it is dotted or ends with a colon,
as in `imap-login: Error: refused`. Only the short form `app.ERROR: failed` gives the message
`failed`. An ISO line without a host is read further:
`2026-12-29T13:07:05 worker[82]: [main] INFO ready` gives `threadId` `main` and the message `ready`.
Without a time, use a marked level such as `[warn]`, `<warn>`, `(warn)`, `warn:` or `warn|`.
Leading blanks are allowed before a level only when a valid timestamp follows it.
An ordinary sentence such as `Error opening file` stays unrecognized.

A dash or pipe after a level's colon stays in the message unless it introduces a timestamp. A second
dash after a level stays in the message too, as in `ERROR - - item`. After a slash date such as
`2026/12/29 13:07:05` a dash or pipe stays in the message unless a level follows in the header.
After a bracketed date, a single group such as `[ALPM]` can supply the module even without a level.
If the date has a weekday, a group without a level, such as `[UFW BLOCK]`, stays in the message.

A timestamp without a zone uses local time. In recognized text headers, every date accepts a space followed by `UTC` or
`GMT`. Dates with a year also accept offsets such as `+03`, `+0300` or `+03:00`, and `Z` directly after the clock time.
After a space, an offset needs its
minutes, as in ` +0300`, because a message can start with a number such as `-12`. PostgreSQL's
` +03 [812]` is the exception. PostgreSQL and PHP can name another zone, as in ` CET [812]` and
`[29-Dec-2026 13:07:05 Europe/Istanbul]`. These times count as local, so set `TZ` to that zone
if yours differs. Fractions after the seconds take
one to nine digits after a dot or comma. Month and weekday names use English abbreviations.
Syslog uses the [year inference rule](configuration.md#fieldmappings) for dates without a year.
An ISO timestamp with `T` can start a syslog header when it has a numeric offset or the program has a PID.
The header usually gives the host and the program with a colon, as in `web01 kernel: text`.
Without a program, the first word is the host unless a zone, colon, dash, pipe or tab separates it from the date
or it starts an entry in JSON or logfmt.
A program with a PID can omit the host and the space after the colon, as in `sshd[82]:Accepted key`.
A marked level can touch the tag, as in `web01 kernel:WARNING: retry`. A level name such as
`ERROR:` is not a program.

Default text output keeps access logs, PHP diagnostics and other recognized text headers as
written, including padding and continuations. Built-in text, JSON and logfmt use `{timestamp} {level}: {message}`.
An explicit `--text-format` or configured `textFormatString` applies to every entry.

##### Level names in logs

All input formats accept these additional names in any letter case. Only the built-in text pattern
is limited to capital letters without digits. Custom mappings take precedence. Use the level in the
left column in [filters](#filtering), including `--level` and `--min-level`.

| Level | Additional input names |
| :--- | :--- |
| `FATAL` | `EMERG`, `EMERGENCY`, `PANIC`, `FTL` |
| `CRITICAL` | `ALERT`, `CRIT` |
| `ERROR` | `ERR`, `SEVERE` |
| `WARNING` | `WRN` |
| `INFO` | `NOTICE`, `INF`, `INFORMATION` |
| `DEBUG` | `DBG`, `VERBOSE`, `VRB`, `DDEBUG`, `SUBDEBUG`, `DEBUG1` through `DEBUG5` |
| `TRACE` | `TRC`, `TRACE1` through `TRACE8` |

In `auto` mode, `[Note]` and `[System]` from MySQL and `LOG:` from PostgreSQL mean `INFO` after a time.
This includes `2026-12-29 13:07:05 LOG:  ready`. The built-in pattern keeps the second space in the message.
Both `[7] joe@shop ERROR:` and `UTC:10.0.0.3(50332):joe@shop:[7]:ERROR:` give `threadId` 7 and
`module` `joe@shop`, even with `--map-level 7=DEBUG`. The second also gives `host` `10.0.0.3`
and custom `port` `50332`. Background processes can leave the client and account empty.
After a time, a mapped number before a marked level is the thread in other headers too, as in
`[2026-12-29 13:07:05] [7] [ERROR] refused`.

Map a PHP diagnostic by its full name, as in `--map-level 'Fatal error=CRITICAL'`.
The .NET console labels `fail:`, `dbug:` and `trce:` before a category such as `Web.Server[13]`
mean `ERROR`, `DEBUG` and `TRACE`. In tab-separated zap output, `DPANIC` means `CRITICAL`.
Between a day-first Tomcat timestamp and a bracketed thread, `FINE` and `FINER` mean `DEBUG`,
`FINEST` means `TRACE` and `CONFIG` means `INFO`.

#### JSON input

With `--input-format json`, blank lines are skipped. Malformed JSON and values such as arrays
follow `--on-parse-error`. The text layout options `--pattern` and
`--multiline-start-pattern` cannot be combined with JSON input. Use `--format` to choose the output.

The first key in each row that is present and not `null` supplies the field. Key names are case-sensitive.
The names that `--format ndjson` writes, such as `TIMESTAMP` and `THREAD_ID`, come before these keys, even with
`null`, so `logAnalyzer errors.ndjson --input-format json` reads an earlier result again. `"TIMESTAMP":null` stands
for an entry without a time and is no error. A string in `SOURCE_FILE` restores the original source.
Automatic lookup of `ID` and `LINE_NUMBER` requires unsigned integer tokens such as `7`.
With `7.0` or `7e0`, the generated ID and physical line number remain in use.

| Field | JSON keys in priority order |
| :--- | :--- |
| Timestamp | `timestamp`, `time`, `ts`, `@timestamp` |
| Level | `level`, `log.level`, `lvl`, `severity` |
| Message | `message`, `msg` |
| Thread | `threadId`, `thread`, `thread_id` |
| Host | `host`, `hostname` |

Filters and other options use the name of the field: a key `hostname` is `host` there, and `ts` is `timestamp`.

Timestamp, level and message are required. A missing or mistyped field, or a time in an unknown format, is a field error.
`warn` and `skip` still keep the object, but not that value; `--text-format '{raw}'` prints the whole line. Use `fail` to reject it.
Timestamp strings follow the [time filter rules](#filtering).
Numeric times use Unix seconds or, with exactly 13, 16 or 19 digits, milliseconds, microseconds or nanoseconds.
Seconds and milliseconds can have a fraction. A JSON number keeps it to about 0.2 microseconds, so write
the time as a string if you need nanoseconds. Numeric levels use decimal keys for `--map-level` and
`customLogLevelMappings`. By default, Pino levels `10`, `20`, `30`, `40`, `50` and `60` map to
`TRACE`, `DEBUG`, `INFO`, `WARNING`, `ERROR` and `FATAL` respectively.

An unrecognized level name or number produces an `Unknown log level` warning by default.
Both `warn` and `skip` keep the entry with level `UNKNOWN`. Only `warn` prints the warning.
`--on-parse-error fail` exits with an error status. The name `UNKNOWN` and values explicitly mapped
to it are valid. For example, use `--map-level AUDIT=INFO` or `--map-level 75=UNKNOWN`.
A missing level produces a separate `Missing 'level' field` error.

The `message` value is a string. Host, `module` and `structuredData` values are optional strings.
A thread can be a string or a signed or unsigned integer token. A decimal point or exponent
in a thread number causes a field error. An object or array under an optional key,
such as `"host":{"name":"web1"}`, stays a [custom field](#expression-filter-reference). Objects and arrays keep their
compact JSON representation. An integer beyond 64 bits keeps its digits, up to 308, as text. See [Reading JSON Lines](usage-examples.md#reading-json-lines).

##### Other JSON keys

Use `--field-map KEY=FIELD` for a log with other keys, for example `--field-map log=message`. Key names are case-sensitive here too.

- For each field, the last mapping whose key is present and non-null wins. If none applies, the standard keys above still work.
- A dot reaches into nested objects: `--field-map user.name=user` reads `ann` from `{"user":{"name":"ann"}}` into the
  custom field `user`. A key with the whole name `user.name` comes first. Filters, sorting and statistics
  read a nested value only through such a field, as in `--field-map attr.durationMillis=ms --expression 'ms > 500'`.
- One key can fill several fields. Unused keys remain available to other mappings and standard lookup.
  Any non-null keys left over become custom fields.
- Mapping a key removes a trailing line break from its text.
- Where a field holds text, a number, a boolean, an object or an array becomes its compact JSON text.
- For `timestamp`, a `FORMAT` is tried before the usual times. For `structured_field`, it is a [regex for extracting pairs](configuration.md#fieldmappings).

JSON messages supply no automatic `key=value` pairs. Use a separate key such as `"status":503`.
To extract `status=503` from `message` and keep the message too, use
`--input-format json --field-map message=message --field-map 'message=structured_field:(status)=(\d+)'`.

In a configuration file, use [`key`](configuration.md#fieldmappings). A key that contains `=` can be mapped only there. See the
[mappings for Docker, journald and other programs](usage-examples.md#json-logs-with-other-keys).

#### Text input

Blank lines are skipped, unless the pattern matches them. Inside a multi-line entry they belong to the entry.

Without a configuration file, or together with `--pattern`, `--field-map` replaces all three default mappings.
With the built-in pattern, group 1 is the timestamp, group 2 keeps the level's original spelling,
and group 3 contains every byte after the required space following the colon. Group 3 can be empty.
An embedded carriage return breaks the match. A final carriage return in a CRLF line ending is removed
before parsing. You can remap any of these groups with `--field-map` alone.

Message keys accept ASCII letters, digits, `_`, `.`, `-` and valid non-ASCII characters
other than whitespace. A no-break space separates `user=bob` from preceding text.
Keys such as `größe` and `用户` keep their spelling. The last pair for each key wins.
Comparisons and arrows, as in `status == 200` and `a => b`, are not pairs. Encoded mail headers
such as `subject==?utf-8?Q?hi?=` are.

Use single or double quotes for values with spaces or commas. Escaped quotes and
backslashes stay in the value. In `user=a note="say \"hi\" user=b now" next=yes`,
`user` stays `a`. A folder can end in a backslash, as in `path="C:\Tmp\" user="ann"`.

With a custom `--pattern`, use `--field-map 1=timestamp` to read the same times as `--start` from group 1.
If you specify a format, `--field-map` tries it as written first. It also accepts a dot or comma
and one to nine digits immediately after the seconds (`%S` or the seconds in `%T`), so leave them out
of the format: `%S.%f` and `%S.%N` match no time.
For example, `%a %b %d %H:%M:%S %Y` reads both `Sun Dec 06 10:03:00 2026` and
`Sun Dec 06 10:03:00.123456 2026`. Both need the year.
Repeat the option to accept several formats for one group, such as
`--field-map '1=timestamp:%d/%b/%Y:%H:%M:%S' --field-map '1=timestamp:%d.%m.%Y %H:%M:%S'`.
The last one given is tried first. The parser tries the [standard time formats](#filtering)
only if none of the supplied formats matches. If the fields match but the date or local hour
does not exist, another supplied format can still succeed. For example, with `%Y%m%d%H`
alone, `2026022910` fails because February 2026 has only 28 days. It cannot become Unix seconds.

Log4j and Logback pad level names, as in `[INFO ]`. Blanks around a captured time, level, line number
or ID do not count. Other fields keep them, so leave them outside the group: `\[ *([^\]]+)\]` captures
`main` from `[           main]`.

In a timestamp format, `%Z` requires `UTC` or `GMT`. Both select UTC.
For example, `--field-map '1=timestamp:%Y-%m-%d %H:%M:%S %Z'` reads
`2026-01-01 00:00:00.123 UTC` as `2026-01-01T00:00:00.123Z`, and `%a %b %d %H:%M:%S %Z %Y` reads the output of `LC_ALL=C date -u`.
Other zone abbreviations can be ambiguous. Use `%z` for a numeric offset such as `+03:00`, or write the
abbreviation of your local time into the format, as in `%H:%M:%S CET`.

The source defaults to the file path or `stdin`. A matching `source` capture overrides
that default for filtering, deduplication and output. A group that matches an empty
string sets the source to `""`, distinct from `stdin` in both modes. If an optional
group does not participate, the default remains. Parse warnings name the physical input, filter
warnings the source of the entry.

To keep the input path, map the captured filename to a custom key such as
`--field-map 1=origin`. Then `--expression 'origin = "db.cpp"'` selects the
captured name while `source` still identifies the input. See [both mappings](quick-start.md#keeping-the-input-path).

### Monitoring

| Option | Description | Default |
| :--- | :--- | :--- |
| `--tail` | Not implemented; exits with an error. Use `tail -F FILE \| logAnalyzer - --stream`. | `false` |
| `--tail-interval MS` | Reserved for `--tail` (not implemented). | `1000` |

### Filtering

Levels, times, and exclusions always apply alongside the keyword and regex matches selected by `--logic`.

| Option | Shorthand | Description | Default |
| :--- | :--- | :--- | :--- |
| `--keyword TEXT` | | Matches entries whose message contains `TEXT`. Repeat to add multiple keywords; combined by `--logic`. | |
| `--exclude-keyword TEXT` | | Excludes entries whose message contains `TEXT`. Repeat to exclude multiple keywords. | |
| `--regex PATTERN` | | Matches entries whose message matches the ECMAScript regular expression `PATTERN` (`disk.*full`, not `*full*`). Repeat to add multiple patterns; combined by `--logic`. | |
| `--exclude-regex PATTERN` | | Excludes entries whose message matches `PATTERN`. Repeat to exclude multiple patterns. | |
| `--logic [AND\|OR]` | | Combines `--keyword` and `--regex` inclusion filters. Case-insensitive. | `AND` |
| `--case-sensitive` | | Makes `--keyword`, `--exclude-keyword`, `--regex`, and `--exclude-regex` case-sensitive. Without it they ignore the case of ASCII letters only: `cafe` finds `CAFE`, but `café` does not find `CAFÉ`. | `false` |
| `--level LEVEL` | | Includes entries of `LEVEL` (`TRACE`, `DEBUG`, `INFO`, `WARN`/`WARNING`, `ERROR`, `CRITICAL`, `FATAL`, `UNKNOWN`). Repeat for multiple levels (e.g., `--level WARNING --level ERROR`). Case-insensitive. | |
| `--min-level LEVEL` | | Includes entries at or above `LEVEL` (e.g., `--min-level WARNING` includes `WARNING`, `ERROR`, `CRITICAL`, `FATAL`). Case-insensitive. Leaves out unknown levels. Give a name such as `FAILURE` a rank with `--map-level FAILURE=ERROR`. | |
| `--max-level LEVEL` | | Includes entries at or below `LEVEL` (e.g., `--max-level WARNING` includes `TRACE`, `DEBUG`, `INFO`, `WARNING`). Case-insensitive. Leaves out unknown levels too. | |
| `--map-level KEY=LEVEL` | | Maps a custom level string (`KEY`) in log lines to a built-in `LEVEL` (e.g., `CAUTION=WARNING`). Repeat as needed. Surrounding whitespace is trimmed; `LEVEL` is case-insensitive. `=INFO` sets the level of entries that have none. | |
| `--start TIME` | | Includes entries at or after `TIME`. Accepts local dates and times (`YYYY-MM-DD`, `YYYYMMDD`, `YYYY-MM-DD HH`, `YYYY-MM-DD HH:MM`, `YYYY-MM-DD HH:MM:SS`), ISO 8601 (`YYYY-MM-DDTHH:MM` or `YYYY-MM-DDTHH:MM:SS`), Unix timestamps (seconds, or milliseconds, microseconds or nanoseconds with 13, 16 or 19 digits), and relative times (`today`, `yesterday`, `tomorrow`, `30m ago`, `in 1h`). `YYYY-MM-DD HH:MM:SS` and ISO 8601 times can name their zone, also after a space: `Z`, `UTC`, `GMT` or an offset such as `+0300`. Relative times take the units of `--since` and also `M` (30 days) and `y` (365 days), so `30M ago` is not 30 minutes. | |
| `--end TIME` | | Includes entries before `TIME`; an entry at exactly `TIME` is not included. Accepts the same formats as `--start`. | |
| `--since DURATION` | | Shorthand for `--start "DURATION ago"`. Accepts `us`, `ms`, `s`, `m`, `h`, `d` or `w` (e.g., `350ms`, `30m`, `1h`). Cannot be combined with `--start`. | |
| `--duration DURATION` | | Sets the window length (`us`, `ms`, `s`, `m`, `h`, `d`, `w`). Pair with exactly one of `--start`, `--since` or `--end`. With `--end`, the window runs backwards from that time. | |
| `--expression "EXPR"` | | Filters entries with a boolean expression. Example: `(level = ERROR and msg contains_i "database") or status not in ("200", "304")`. See [Expression Filter Reference](#expression-filter-reference). | |

Omitted local time fields default to zero. For example, `--start '2026-01-01 10' --end '2026-01-01 10:30'`
includes 10:00:00 and excludes 10:30:00. With a `T` separator, minutes are required
and omitted seconds default to zero. `2026-01-01T10:30` uses local time, while
`2026-01-01T10:30+03:00` means `2026-01-01T07:30Z`. Fractions require seconds.

Unix seconds accept an optional sign and a dot followed by one to nine digits.
For example, `1735689600.123456` means `2025-01-01T00:00:00.123456Z` and `-0.5` is
half a second before the epoch. Integers with exactly 13, 16 or 19 digits count
milliseconds, microseconds or nanoseconds. Milliseconds accept a fraction too.
Eight digits that begin with `19` or `20` are a date, so `20260103` means `2026-01-03`.
Bounds, timestamp filters, timestamp captures without a format and JSON timestamp strings
all use these rules.

`--start` or `--since` alone sets only a lower bound, so future entries also match.
An entry without a time matches no time range.
For the last hour, use `--since 1h --duration 1h`. The start (one hour ago) is
inclusive and the end (now) is exclusive. Both bounds stay fixed while streaming.
The same date for both bounds, such as `--start 2026-01-01 --end 2026-01-01`, selects nothing.
Use `--start 2026-01-01 --end 2026-01-02` for one day. `--duration 1d` is always 24 hours, also on a day
when the clocks change. The program warns when no entry can match the time range, or the level range of
`--min-level` and `--max-level`.

Use `ms` for milliseconds and `us` for microseconds. For example,
`--start 2026-01-01T00:00:00.999999Z --duration 1us` selects the last microsecond
before `2026-01-01T00:00:01Z`.

When clocks move back and a local time occurs twice, log entries and `--start` and `--end` bounds
use the earlier occurrence. In Berlin, `2026-10-25 02:00:00` means `2026-10-25T02:00:00+02:00`.
Use `2026-10-25T02:00:00+01:00` to select the occurrence one hour later.

#### Expression Filter Reference

**Fields:** Standard field names are case-insensitive:
- `id` (alias: `pid`)
- `timestamp` (alias: `time`)
- `level` (aliases: `lvl`, `severity`)
- `message` (aliases: `msg`, `text`)
- `source_file` (aliases: `source`, `sourceFile`, `file`, `filename`)
- `line_number` (aliases: `line`, `lineNumber`, `line_no`, `lineno`)
- `thread_id` (aliases: `thread`, `threadId`, `tid`, `thread-id`)
- `module`
- `host`
- `structured_field`

Any other name looks up a custom field key (exact case). If nothing matches and standard error is a terminal,
a warning names required fields that no entry has. This includes `not (status is absent)` and
`not (status is null)`, which both require `status`.
The warning also checks the first 1,000 entries for custom keys such as `pid` or `file` that a standard name hides.
These can come from a header, JSON or logfmt keys, or pairs in a text message. JSON messages and web requests
contribute no pairs. A substring or regex search of a message already searches the pairs in it.
Every entry has a level and a message. A missing level is `UNKNOWN` and a missing message is empty, so both
count as present in filters and for `--dedup-field`.
In `--expression`, the first `custom.` is part of the syntax. A key or pair of the input with one of the names
above needs it: `file` is the log itself, and `custom.file` the key `file`. Use `custom.custom.x` for the literal
key `custom.x`. A key that is a word of the syntax needs the prefix too, such as `custom.not`.
Write a key with spaces or signs of the syntax in quotes behind the prefix, as in `--expression 'custom."request id" = r1'`.
Text placeholders work the same way, so `{custom.x}` always reads `x`. Outside of `--expression`, a key with spaces needs no quotes, as in `--sort-by 'custom.request id'`.

**Operators:** Operator keywords are case-insensitive.

| Category | Operators | Aliases / short forms | Notes |
| :--- | :--- | :--- | :--- |
| Equality (case-sensitive) | `=`, `!=` | `==`, `equals`, `eq`, `not_equals`, `not equals`, `ne` | Respects letter case for text. Auto-typed for unquoted values (see below). |
| Equality (case-insensitive) | `equals_i`, `not_equals_i` | | Ignores letter case. |
| Relational | `<`, `>`, `<=`, `>=` | `lt`, `less_than`, `gt`, `greater_than`, `lte`, `less_than_or_equal`, `less_than_or_equals`, `gte`, `greater_than_or_equal`, `greater_than_or_equals` | Compares instants for `timestamp`, severities for `level`, and auto-typed values for other fields. |
| Substring (case-sensitive) | `contains`, `not contains`, `starts_with`, `ends_with` | `ct`, `not_contains`, `nct`, `sw`, `ew` | Respects letter case. |
| Substring (case-insensitive) | `contains_i`, `not_contains_i`, `starts_with_i`, `ends_with_i` | `cti`, `ncti`, `swi`, `ewi` | Ignores the case of ASCII letters. Use `not_contains_i` (with underscore), not `not contains_i`. |
| Regular expression | `regex`, `regex_i` | `regex_match`, `rx` | ECMAScript regex search. `regex_i` ignores the case of ASCII letters, as `--regex` does. |
| Set membership | `in (v1, v2, ...)`, `not in (v1, v2, ...)` | `not_in (...)` | Comma-separated values in parentheses. Compares text and respects its letter case, so `7` does not match `007`; for `level`, level names and aliases (e.g., `warn`) match case-insensitively. |
| Presence / null | `is present`, `is absent`, `is null`, `is not null` | `is_present`, `present`, `exists`, `is_absent`, `absent`, `missing`, `is_null`, `null`, `is_not_null`, `not_null`, `non_null` | Unary (no value). `is present` and `is not null` match when the field exists; `is absent` and `is null` match when it is missing. |

**Case sensitivity and automatic type inference:**
- `=` and `in` respect letter case on text fields (use `equals_i` for case-insensitive equality). On the standard `level` field, `=`, `!=`, `equals_i`, `not_equals_i`, `in` and `not in` treat `WARN` and `WARNING` as the same severity in any case. The other text operators and `regex` see the built-in name, so `level regex "^WARN$"` never matches: `WARN` is stored as `WARNING`. On `custom.level`, `equals_i` ignores case but keeps those spellings distinct.
- There are no cast functions. For relational operators (`=`, `!=`, `<`, `>`, `<=`, `>=`) on non-`timestamp`/non-`level` fields, the value type is inferred automatically in this order: semantic version (`X.Y.Z`), IPv4/IPv6 address, decimal number with or without a sign, boolean (`true`/`false`, with `=` and `!=` only), then plain text. Ordering also reads a version behind a `v`, as in `v1.10.0` or `v2`. There, and in a value that is compared with one, missing parts are 0, so `release >= 1.9` finds `1.10.0` and `v2`. A field `1.10` is a number below `1.9`. To compare both as versions, write `release >= v1.9`. A value that is no version, such as `dev`, is neither below nor above one. A number with a unit is plain text, so a warning tells that `took > 500ms` compares letters.
- Semantic versions compare major, minor and patch components numerically, even beyond the native integer range. For example, `1.0.4294967296` follows `1.0.4294967295`. Ordering ignores build metadata (`+build`), while `=` and `!=` include it.
- IP comparisons require the entire field to be a valid IPv4 or IPv6 address. An embedded zero byte invalidates the address. Compressed and expanded forms of the same IPv6 address compare equal. IPv4 addresses sort before IPv6 addresses.
- Quoting a number or boolean with `=` or `!=` (for example, `code = "007"` or `flag = "true"`) forces an exact case-sensitive text comparison.
- Inside single or double quotes, a backslash escapes either quote character or another backslash and stays literal before any other character, as in `msg regex "\d+"`.
- Integers compare exactly, even beyond 64 bits. Floating-point comparisons allow a relative difference of four times double precision epsilon (about `8.9e-16`). Only zero compares equal to zero.
- With automatic typing, `ms > 500` skips values such as `950ms`, and a warning on a terminal shows one if nothing matches and no value of the field can be compared. Blanks around a value count only in text comparisons, so `uptime < 100` is true for a captured `   67.128477`. `status != 200` matches `status=abc` and skips entries without a `status` field. An explicit `INT` or `DOUBLE` in a JSON condition reports a conversion error for a nonnumeric or padded field.
- For `timestamp`, relational operators accept the same times as `--start`, for example `timestamp >= "2026-01-01 10:30"`.

**Logic and precedence:** `not` / `!` > `and` / `&&` > `or` / `||`. Parentheses override precedence: `(A or B) and C`.

**Examples:**
```
level = ERROR and message contains_i "timeout"
level in ("WARNING", "ERROR") and source starts_with "db/"
status not in ("200", "204", "304")
app_version >= "2.1.0"
client_ip = "10.0.0.1"
```

### Processing order

1. Batch mode waits for the end of input (EOF) and orders matches by timestamp, earliest first by default.
   Ties on another sort key keep timestamp order. Remaining ties retain file and line order.
   With `--stream`, matches stay in input order.
2. `--dedup-field` keeps the first match for each combination of values in that order. In batch mode,
   `--dedup-keep-last` keeps the last instead. Descending timestamp order makes the newest match first.
3. `--offset` skips entries after deduplication. `--limit` caps the remaining page.
   Only `--stream` stops reading as soon as the page is full. See the [pipe example](usage-examples.md#example-5-process-logs-from-standard-input).
   `--last N` selects up to the final `N` whole entries after deduplication, preserving their order.
   With `--stream`, they are written when the input ends.
4. `--count`, `--exit-code`, the JSON summary and statistics use that page.
   With one match, `--offset 1 --count --exit-code` prints `0` and exits with status `1`.

Batch mode reads to EOF even with a limit. A late parse failure can still prevent
the output file from opening. `--count` stores no entries unless statistics cover a
page or deduplicated entries. With `--limit` or `--last`, the program trims the sorted
list to the requested entries plus any `--offset` while reading. With `--dedup-field`,
trimming waits until EOF for `--last` without `--dedup-keep-last` or `--limit` with it.
See [what stays in memory](why-loganalyzer.md#what-stays-in-memory).

### Sorting

Standard sort field names and directions are case-insensitive. Custom keys are case-sensitive.
Streaming keeps input order. It warns once if you explicitly request a sort field or direction on the
command line or in `exportSettings`, even for the defaults `timestamp` and `ascending`.

| Option | Shorthand | Description | Default |
| :--- | :--- | :--- | :--- |
| `--sort-by FIELD` | | Sorts by `custom.KEY` or a standard field. Standard fields include `time`/`timestamp`, `level`, `msg`/`message`, `source`/`source_file`/`sourcefile`, `thread`/`thread_id`/`threadid`, `module`, `host`, `id`, `line`/`line_number`/`linenumber`. Missing standard fields sort first in ascending order, but a missing level is `UNKNOWN` and sorts last. Both `id` and `line_number` sort numerically. If the option is repeated, only the last field counts. | `timestamp` |
| `--order ORDER` | | Sort direction: `asc`/`ascending` or `desc`/`descending`. Ignored with a warning in `--stream` mode. | `ascending` |

`logAnalyzer app.log --sort-by custom.ms --order desc --limit 2` shows the two slowest requests.
Add `--dedup-field custom.host` to keep the slowest request per `host=` value before applying the limit.
A warning tells when no entry has the field, unless only a count is asked for.

In either direction, custom fields sort in three groups. Finite decimal numbers, with or without
a sign or blanks around them, come first, then text in byte order, then entries without the field.
Descending order reverses the comparisons within the first two groups. Equal values such as `2`, `2.0`
and `2e0` keep timestamp order. Empty strings, `NaN`, `inf` and `12ms` count as text.

### Output & Export

| Option | Shorthand | Description | Default |
| :--- | :--- | :--- | :--- |
| `--format [text\|json\|ndjson\|csv\|xml]` | | Output format. `ndjson` writes one JSON object per line. With `--stream`, `xml` requires `--count`. | `text` |
| `--text-format FORMAT_STRING` | | The `text` template accepts `{timestamp}`, `{timestamp:FORMAT}`, `{level}`, `{message}`, `{raw}`, `{id}`, `{sourceFile}`, `{lineNumber}`, `{threadId}`, `{module}`, `{host}`, `{customFields}`, and `{custom.KEY}` (empty when `KEY` is absent). | [Depends on the layout](#recognized-log-layouts) |
| `--csv-sep CHAR` | | One single-byte character for `csv` output. Double quotes, carriage returns, line feeds and NUL are invalid. | `,` |
| `--csv-fields "FIELDS"` | | Comma-separated list of fields for `csv` output, with optional `as Alias` headers (e.g., `timestamp as Time, level, message`). | Batch: `ID, TIMESTAMP, LEVEL, MESSAGE` + custom fields; `--stream`: `Timestamp, Level, Message, File` |
| `--json-fields "FIELDS"` | | Comma-separated list of fields for `json`, `ndjson` and `xml` output, with optional `as Alias` keys (e.g., `timestamp as time, level as severity, message`). XML elements keep the order of the list, and JSON keys are written sorted by name. If several fields share a key in JSON, the last one wins. For custom fields, that is the last one that the entry has. A custom field that shares its key with a standard field gets the prefix `custom.` instead. | `json` and `xml`: `ID, TIMESTAMP, LEVEL, MESSAGE` + custom fields; `ndjson`: `ID, TIMESTAMP, LEVEL, MESSAGE, SOURCE_FILE, LINE_NUMBER, THREAD_ID, MODULE, HOST` + custom fields |
| `--pretty` | | Pretty-prints `json` output and statistics JSON with 4-space indentation. | `false` |
| `--include-summary` | | Includes `"summary": {"count": N}` in `json` output. Pass `--include-summary=false` to omit it. | `true` |
| `--limit N` | | Returns at most `N` entries after the offset (`N > 0`). Only `--stream` stops reading at that point. | `(unlimited)` |
| `--offset N` | | Skips the first `N` matches after deduplication (`N >= 0`). | `0` |
| `--last N` | | Returns the last `N` matches (`N > 0`), or all matches if fewer remain. Cannot be combined with `--limit` or `--offset`. | `(disabled)` |
| `--count` | | Prints only the size of the [result page](#processing-order) in every format, without a CSV header. Requested statistics still run. | `false` |
| `--dedup-field FIELD` | | Keeps the first entry for each distinct value. Repeat to group by several fields together. Entries missing any selected field are always kept. | `(disabled)` |
| `--dedup-keep-last` | | With `--dedup-field`, keeps the last entry per key in batch sort order. Streaming warns and keeps the first. | `false` |

For example, `--dedup-field custom.host --dedup-field req` keeps one entry per request ID on each host when
messages contain pairs such as `host=web1 req=7`. A warning tells when no entry has the fields.
Standard names ignore case and include `level`, `message`, `sourceFile` (`source`, `source_file`), `id`,
`lineNumber` (`line_number`, `line`), `threadId` (`thread_id`, `thread`, `tid`), `module`, `host` and `timestamp` (`time`).
Custom keys are case-sensitive. Use `custom.` for a shared name, as in `custom.sourceFile` for `sourceFile=` in a message.

In `--text-format`, placeholders can repeat. Braces in field values and unknown placeholders stay literal.

Use `--level ERROR --text-format '{raw}'` to print each matching entry with its original header.
With `--multiline-start-pattern`, this includes indented lines up to the next header or end of input.
The reader removes an initial UTF-8 BOM and normalizes CRLF to LF. Text output adds one LF after
each formatted entry, even if the input ended without a newline. The first line stays whole.
`--max-multiline-buffer` can truncate continuation lines.

On a terminal, text, CSV and XML show control characters from the log so a message cannot clear the
screen. ESC appears as `^[`, carriage return as `^M`, DEL as `^?` and U+009B as `<U+009B>` (with
the brackets escaped in XML). Tabs and line feeds stay intact.
JSON, NDJSON and statistics use escapes such as `\u007f` and `\u009b` on a terminal. Messages on a terminal
show control characters as well.
Use `--color always` to see the log's colors in text or CSV. A pipe such as `| less -R` or an output
file receives the original control characters in those formats. XML forbids ESC, so terminal XML
shows color codes as text even with `--color always`.

A CSV value can begin with `=`, `+`, `-` or `@`, and a spreadsheet can run such a value as a formula.
If other people can write to the log, import the columns as text.

Use `--text-format '{timestamp:%H:%M:%S.%N}'` to print local time with nine fractional digits.
The format accepts `strftime` directives. A final literal `Z` selects UTC.
Use `%3N` for milliseconds or `%6N` for microseconds. Both truncate without rounding.
Write `%%N` to print a literal `%N`.

`{timestamp}` and default export columns display the start of the second containing the event, even before the Unix epoch.
In UTC, `1969-12-31T23:59:59.5Z` displays as `1969-12-31 23:59:59` and falls in the one-second bucket starting at `-1`.
Time filters still use the full timestamp.

#### Selecting fields

`--csv-fields` and `--json-fields` accept both `'level,message'` and `'[level,message]'`.
To select a literal key such as `[app]`, use [`fieldsToExport`](configuration.md#exportsettings).
Only JSON and logfmt (`key=value`) entries get a generated `ID` as a fallback.
A mapping or the JSON `ID` key takes precedence, and IDs can repeat.
Use `custom.id` or `custom.pid` to select an input key named `id` or `pid`.

`raw` is the entry's original text, as in `--text-format '{raw}'`. For example,
`--level ERROR --format csv --csv-fields timestamp,level,raw` keeps the whole entry next to its parsed fields.
Use `custom.raw` for an input key with that name.

In `--csv-fields` and `--json-fields`, both names in `FIELD as ALIAS` are required. The alias keeps its spelling, except for characters
that [an XML tag](#xml-tag-names) cannot hold.
For example, `level` produces `LEVEL` and `level as level` produces `level`.
JSON and NDJSON omit missing custom fields, leaving `{}` if none of the selected fields are present.
XML writes an empty element for each.

Use `--field-map 3=structured_field` to keep the third capture without extracting keys.
To also extract key-value pairs, supply a pattern such as `--field-map '3=structured_field:(x)=(.)'`.
A colon with no pattern is an error. Without `--config`, explicit mappings replace the defaults.
Map `message` separately if you also want it in text output.

When you select `structured_field` with `--json-fields`, valid JSON values are expanded, in XML as nested elements.
An integer beyond 64 bits becomes a string with all its digits, up to 308.
A literal NUL byte makes the entire capture a string, including any text after
the NUL. The JSON escape `\u0000` inside a quoted string remains valid.

In `--csv-fields`, `--json-fields`, `--sort-by` and `--dedup-field`, `custom.x` looks for the exact key `custom.x`
in each entry. Only if that key is absent does it try `x`. An empty value still counts.
The output name stays `custom.x` unless you supply an alias. The fallback removes just one prefix,
so `custom.custom.x` can also reach `custom.x`. Unprefixed names select standard fields first.

**Default fields by format:**

| Format | Batch mode (default fields) | `--stream` mode (default fields) |
| :--- | :--- | :--- |
| `text` | [Depends on the layout](#recognized-log-layouts) | Same as batch |
| `json` | `ID`, `TIMESTAMP`, `LEVEL`, `MESSAGE`, plus each entry's custom fields (wrapped in `{"entries":[...],"summary":{"count":N}}`) | Same as batch |
| `ndjson` | `ID`, `TIMESTAMP`, `LEVEL`, `MESSAGE`, `SOURCE_FILE`, `LINE_NUMBER`, `THREAD_ID`, `MODULE`, `HOST`, plus each entry's custom fields | Same as batch |
| `csv` | `ID`, `TIMESTAMP`, `LEVEL`, `MESSAGE`, plus all custom field names found across exported entries | `Timestamp`, `Level`, `Message`, `File` |
| `xml` | `ID`, `TIMESTAMP`, `LEVEL`, `MESSAGE`, plus each entry's custom fields | Not supported |

JSON and NDJSON write custom fields as strings, also numbers of JSON input, so `jq 'select(.status >= 500)'` keeps
`"200"` too. Choose the entries with `--expression 'status >= 500'`, convert them in `jq` with
`select((.status | tonumber?) >= 500)` (behind `.entries[] |` for JSON), or select `structured_field`,
which keeps the types of JSON input.

JSON and XML replace invalid UTF-8 with U+FFFD (`�`). In pipes and files, XML also replaces characters
that XML forbids, such as ESC, and text and CSV preserve invalid UTF-8 bytes.

Every CSV row fills every column. Text such as `job-17=done`, with another key name on each line, makes thousands of
columns and a file of many gigabytes. A warning tells when there are more than 1,000 key names. Choose the columns with
`--csv-fields` then.

#### XML tag names

Within each entry or nested object, the first occurrence of each valid output name keeps its tag.
The exporter replaces bytes outside ASCII letters, digits, `_`, `-` and `.` with `_` and prepends
`_` if the name starts with a digit, `-` or `.`.

Changed names and repeated aliases take the first available tag in output order, adding
`_2`, `_3`, and so on when needed. Selected fields keep the order of the list. Default custom
fields and object members follow key order. For example, with `1=a _1=b _1_2=c`, the tag
`_1` holds `b`, `_1_2` holds `c`, and `_1_3` holds `a`. Array elements always use `item`.

### Statistics

For a fixed number of counters, use `--stats count_by_level`. Even `--stats top_messages:1`
counts every distinct message. The size limits the report only. Streaming
[storage costs](why-loganalyzer.md#what-stays-in-memory) also depend on the number
of distinct keys, occupied time buckets, numeric samples or timestamps retained.

| Option | Description | Default |
| :--- | :--- | :--- |
| `--stats NAME` | Enables one collector in either mode. Repeat for more reports. See the names and parameters below. | |
| `--stats-output PATH` | Writes the final reports to `PATH`, one JSON object per enabled collector, even when no entries match. `-` means standard output. | `(stderr)` |
| `--stats-interval N` | With `--stream`, writes cumulative reports to stderr every `N` [results on the page](#processing-order) (`N > 0`), even with `--count`. With `--last`, reports wait until EOF. Ignored with a warning in batch mode. | |
| `--top-n N` | Deprecated. Supplies a fallback size for every `TOP_MESSAGES` collector from the configuration file or `--stats`. A collector's own `top_n` or inline size (e.g., `top_messages:5`) takes precedence. | `10` |
| `--stats-window SEC` | Counts entries in `SEC`-second buckets. Equivalent to `--stats time_bucket_histogram:SEC`. Deprecated. | |
| `--find-gaps MS` | Reports gaps between adjacent entries longer than `MS` milliseconds. Equivalent to `--stats find_gaps:MS`. Deprecated. | |

With several collectors, the file contains a sequence of JSON values. A parser
expecting a single document will encounter extra data after the first object.
Compact output puts [one object per line](usage-examples.md#reading-multiple-reports).
With `--pretty` or a nonnegative `exportSettings.jsonIndent`, objects span multiple
lines. Use a parser that reads successive JSON values in that case.

Without `--stats-output`, the final reports go to stderr after a line `--- Statistics ---`.
When batch results go to stdout, the program writes the reports before the first row or count.
Piping the results to `head` leaves the full report intact.
If writing the `--stats-output` file fails, the program exits with an error status before printing batch results.
With an output file or `--stream`, the program writes the final reports only after writing
the results successfully.

Streaming interval reports always go to stderr without a heading, even when
the final reports go to a file. If a final or interval report cannot be written
to stderr, the program exits with an error status. A failed interval report stops
input processing after the current row and skips the final report.

The number from `--count` and the final reports appear at the end of the input. On POSIX systems
with `--stream`, Ctrl-C (`SIGINT`) on standard input or regular files ends the input cleanly:
any pending entry is delivered, an incomplete line is dropped, `--last`, the end of a `json`
document, `--count` and the final reports are written, and the program then exits by `SIGINT`
(status `130`). A second Ctrl-C ends the program at once. In batch mode, or when one of the inputs is
a named pipe given by its path, the first Ctrl-C does that. For a live log, you can also use `--stream`
with `--stats-interval` for periodic reports, or with `--limit N` to finish after `N` results.

Use a short name or a [parameter list](configuration.md#statisticconfigs). Unknown parameters are errors.

- `count_by_level` (also `log_level_count`), `entry_rate`, `unique_messages`, `top_messages[:N]`
- `time_bucket_histogram[:BUCKET_SECONDS]`, `moving_average_rate[:BUCKET_SECONDS]`, `find_gaps[:THRESHOLD_MS]`.
  A duration such as `1h` or `2s` can stand in place of the number.
  Buckets follow UTC, so `86400` counts UTC days. If the times in the log name no zone, `TZ=UTC logAnalyzer ...` counts the days of the log.
- `type=FIELD_VALUE_COUNT,target_field=level` or `type=TOP_N_FIELD_VALUES,target_field=custom,custom_field_key=user,top_n=5`
- `percentile_stats:FIELD` reports count, min, max, mean, population standard deviation and P50/P95/P99.
  Configuration files accept commas or semicolons between percentiles. With `--stats`, commas separate parameters,
  so use semicolons between percentiles and quote the argument in the shell, for example `--stats 'type=PERCENTILE_STATS,field=latency,percentiles=50;90;99.9'`.

Percentile statistics read `id` and `lineNumber` (aliases `line`, `line_number`) directly.
Write `custom.KEY` to skip the standard field of that name.
For other names, each entry uses the matching custom field first. If it is absent,
`message`, `thread_id` (aliases `thread`, `threadId`, `tid`), `module`, and `host` use the corresponding standard field.

Values must be finite decimal numbers. The collector ignores unit suffixes without
converting them, so `12ms`, `40µs`, `85%`, `5MB/s`, `1.5 KiB/s`, and `7/s` contribute
`12`, `40`, `85`, `5`, `1.5`, and `7`, also with a period at the end of a sentence (`42ms.`). A slash requires a unit name after it.
The collector skips fractions such as `5/8`, addresses, times, and incomplete rates such as `5MB/`.
