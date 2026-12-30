# Why logAnalyzer?

`logAnalyzer` is a modern, high-performance log analysis tool designed to address the challenges of working with large and complex log files. It combines a powerful feature set with a user-friendly interface to provide a seamless and efficient log analysis experience.

## Key Advantages

### Performance and Scalability

-   **Stream Processing** reads one entry at a time with `--stream`. A single long line or multi-line entry can still be large.
-   For an optimized build, select [Release](build.md#build) when configuring CMake.

#### What stays in memory

For a long-running pipe, `logAnalyzer - --stream --count --stats count_by_level`
keeps a total and a fixed number of level counters. Other options can use more
memory as the stream grows.

| Streaming option | Data kept across entries |
| :--- | :--- |
| `--stats entry_rate` | A count and the earliest and latest timestamps. |
| `--last N` | The last `N` entries. With `--count` and no statistics, just a counter capped at `N`. |
| `--dedup-field` | Each distinct complete key seen after filtering, across all inputs, including keys skipped by `--offset`. |
| `unique_messages`, `top_messages`, `FIELD_VALUE_COUNT`, `TOP_N_FIELD_VALUES` | A count for every distinct message or field value. Even `top_messages:1` tracks all distinct messages to choose the winner. |
| `time_bucket_histogram`, `moving_average_rate` | One count per occupied fixed time bucket. The [mean, minimum and maximum](configuration.md#statisticconfigs) include empty buckets between the first and last. |
| `percentile_stats` | Every accepted numeric sample. |
| `find_gaps` | Every timestamp, but only one of equal neighbors. |

A report also needs memory for each line that it lists, about 700 bytes for a gap and 400 bytes for a time bucket.
Set the threshold of `find_gaps` above the usual distance between two entries.

Batch mode normally stores all matches. With `--dedup-field`, each pass keeps one entry
per distinct complete key plus every match missing any part of the key.
[`--limit` and `--last`](cli-reference.md#processing-order) can trim that list while reading.
Streaming and `--count` without statistics store only the distinct complete keys for deduplication.

`--stats-interval N` prints cumulative reports. It leaves all counts, keys,
samples and timestamps in place, and computes every report from all of them again.
Choose a larger `N` for a longer input: `percentile_stats` on 1,000,000 lines takes
about 20 seconds with `N` = 500 and 2 seconds with `N` = 10,000.
See the [statistics options](cli-reference.md#statistics).

### Advanced Filtering and Querying

-   **Rich Query Language**: Go beyond simple keyword searches. `logAnalyzer` supports a rich query language with logical operators (`AND`, `OR`, `NOT`), nested expressions, and a wide range of data types.
-   **Data-Aware Filtering**: The tool can recognize and filter on specific data types like IP addresses, semantic versions, and timestamps. This allows for more precise and meaningful queries.
-   **Automatic Type Inference** uses the value on the right of a comparison. For example, `status = 7` matches `status=007`, while `status = "7"` requires the exact spelling.

### Flexibility and Ease of Use

-   **Multiple I/O Options**: Read from one or more files, or pipe data directly from `stdin`. Export your results to a variety of formats, including JSON, CSV, XML, and plain text.
-   **Configuration Flexibility**: Specify your filtering and output options via command-line flags for quick, one-off analyses, or use a JSON configuration file to save and reuse complex setups.
-   **Intuitive CLI**: Despite its power, `logAnalyzer` maintains a simple and intuitive command-line interface, making it accessible to users of all experience levels.

### Extensibility

-   **C++ API**: For developers who need to integrate log analysis capabilities into their own applications, `logAnalyzer` provides a C++ API. This allows for direct access to the tool's powerful parsing and filtering engine.

In summary, `logAnalyzer` is the ideal tool for anyone who needs to quickly and efficiently extract insights from log files, from system administrators debugging a server issue to developers analyzing application behavior.
