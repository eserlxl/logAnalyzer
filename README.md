# logAnalyzer

> **Command-line utility and C++23 library for parsing, filtering, and summarizing log files.**

`logAnalyzer` parses, filters, exports, and summarizes log files from the command line or through a C++23 library API. With `--stream`, it processes files and pipes one entry at a time.

[![Project Status: Active](https://img.shields.io/badge/Status-Active-brightgreen.svg?style=for-the-badge)](https://github.com/eserlxl/logAnalyzer)
[![GitHub release (latest by date)](https://img.shields.io/github/v/release/eserlxl/logAnalyzer?style=for-the-badge)](https://github.com/eserlxl/logAnalyzer/releases)
[![CI Status](https://github.com/eserlxl/logAnalyzer/actions/workflows/ci.yml/badge.svg?style=for-the-badge)](https://github.com/eserlxl/logAnalyzer/actions/workflows/ci.yml)
[![License: GPL v3 or later](https://img.shields.io/badge/License-GPLv3%2B-blue.svg?style=for-the-badge)](https://www.gnu.org/licenses/gpl-3.0)
[![C++ Standard](https://img.shields.io/badge/C%2B%2B-23-blue.svg?style=for-the-badge)](https://en.cppreference.com/w/cpp/23)
[![Platform](https://img.shields.io/badge/Platform-Linux%20%7C%20macOS%20%7C%20Windows%20(WSL)-blue.svg?style=for-the-badge)](https://cmake.org)

## Table of Contents

- [Why logAnalyzer?](#why-loganalyzer)
- [Features](#features)
- [Getting Started](#getting-started)
  - [Installation](#installation)
  - [Quick Start](#quick-start)
- [Documentation](#documentation)
- [Development](#development)
- [License](#license)

## Why logAnalyzer?

- **Streaming mode** works on large files and live pipes. A plain `--stream --count` uses a fixed-size counter. Deduplication and some statistics [retain data as input grows](docs/why-loganalyzer.md#what-stays-in-memory).
- **Expression filtering**: Combine field comparisons, regex, sets, presence checks, and `and`/`or`/`not` logic in one command.
- **Automatic type inference**: Numeric, boolean, semantic version, IP address, and timestamp comparisons work without cast functions.
- **Multiple output formats**: Export filtered results as text, JSON, NDJSON, CSV, or XML and compute statistics in the same run.
- **C++23 library**: Use the parser, filter engine, exporters, and statistics collectors directly in C++ applications.

## Features

- **Common Formats Without Setup**: Reads syslog, `pacman.log`, JSON Lines, logfmt, the logs of nginx, Apache, PHP, PostgreSQL, MySQL and Elasticsearch, and the usual application layouts with a time and a level, [as they are](docs/cli-reference.md#recognized-log-layouts).
- **Stream and Batch Processing**: Analyze files or standard input in batch mode or line-by-line with `--stream`.
- **Expression Language**: Filter with `=`, `!=`, `<`, `>`, `<=`, `>=`, `in (...)`, `contains`/`starts_with`/`ends_with` (and `_i` case-insensitive forms), `regex`, `is present`/`is absent`, and nested `and`/`or`/`not` logic.
- **Export Formats**: Output `text`, `json`, `ndjson`, `csv`, or `xml`. All but `xml` also work in `--stream` mode.
- **Statistics**: Compute entry rates, log level counts, unique/top messages, field value counts, top-N field values, time-bucket histograms, P50/P95/P99 (or custom) percentiles, moving average rates, and gap detection in batch or `--stream` mode.
- **Pagination, Counts, and Deduplication**: `--limit N`, `--offset N`, `--count`, `--exit-code`, `--dedup-field FIELD`, and `--dedup-keep-last`.
- **Configuration Files**: Load reusable settings from a JSON configuration file via `--config`.
- **Custom Line Formats & Multi-line Logs**: Match other formats with `--pattern` and `--field-map`, and group stack traces with `--multiline-start-pattern`.
- **Multi-File & Sorting**: Read multiple files in one run and sort by timestamp, level, message, source, thread, module, host, id, or line number in batch mode.

For the full feature list, see [Features](docs/features.md).

## Getting Started

### Installation

On Arch Linux, install the package [`loganalyzer`](https://aur.archlinux.org/packages/loganalyzer) from the AUR, for example with `yay`:

```bash
yay -S loganalyzer
```

Elsewhere, build `logAnalyzer` from source on Linux, macOS, or Windows (via WSL).

#### Prerequisites

- GCC 14+, or Clang 19+ with the standard library of GCC 14+ (libstdc++).
- CMake 3.21+.
- Git.

#### Build

1. Clone the repository:
   ```bash
   git clone https://github.com/eserlxl/logAnalyzer.git
   cd logAnalyzer
   ```

2. Configure and build:
   ```bash
   cmake -B build -S . -DCMAKE_BUILD_TYPE=Release
   cmake --build build -j4
   ```

3. Install the program and library (optional):
   ```bash
   sudo cmake --install build
   ```

For more details, see the [Build Guide](docs/build.md) and [Installation Guide](docs/installation.md).
If you skip installation, use `./build/bin/logAnalyzer` from the repository root in the examples below.

### Quick Start

`logAnalyzer` recognizes [common log layouts](docs/cli-reference.md#recognized-log-layouts) line by line and extracts `key=value` pairs from the message. Use `--pattern` and `--field-map` for other text layouts.

- **Show the last week of the package manager's log**:
  ```bash
  logAnalyzer /var/log/pacman.log --since 7d
  ```

- **Find the failed requests of a web server**:
  ```bash
  logAnalyzer access.log --expression 'status >= 500'
  ```

- **Filter by log level**:
  ```bash
  logAnalyzer app.log --level ERROR
  ```

- **Find entries with "database" or "timeout"**:
  ```bash
  logAnalyzer app.log --keyword "database" --keyword "timeout" --logic OR
  ```

- **Use a complex expression**:
  ```bash
  logAnalyzer app.log --expression '(level=ERROR and msg contains "auth") or status_code >= 500'
  ```

- **Export errors from the last 30 minutes to JSON**:
  ```bash
  logAnalyzer system.log --level ERROR --since 30m --duration 30m --format json --pretty
  ```

- **Export errors from [JSON Lines](docs/usage-examples.md#reading-json-lines) to a CSV file**:
  ```bash
  logAnalyzer app.jsonl --level ERROR --format csv --output errors.csv
  ```

For more examples, see the [Quick Start Guide](docs/quick-start.md) and [Usage Examples](docs/usage-examples.md).
For all options, see the [CLI Reference](docs/cli-reference.md).

## Documentation

| For users | Content |
| :--- | :--- |
| [Why logAnalyzer?](docs/why-loganalyzer.md) | What the program is good at, and what it keeps in memory |
| [Features](docs/features.md) | All features in one table |
| [Installation Guide](docs/installation.md) | Compilers, packages, installing, updating |
| [Quick Start Guide](docs/quick-start.md) | The log format and the first commands |
| [Usage Examples](docs/usage-examples.md) | Commands for common tasks |
| [CLI Reference](docs/cli-reference.md) | All options, expressions and statistics |
| [Configuration Guide](docs/configuration.md) | The JSON configuration file |
| [API Reference](docs/api-reference.md) | The C++ library |

| For maintainers | Content |
| :--- | :--- |
| [Building from Source](docs/build.md) | Dependencies, build options, running some of the tests |
| [Project Structure](docs/project-structure.md) | Layout of the repository |
| [Contributing Guide](CONTRIBUTING.md) | Branches, tests, formatting, pull requests |

## Development

Build and run the tests before you open a pull request:

```bash
cmake -S . -B build -DBUILD_TESTING=ON
cmake --build build -j4
ctest --test-dir build -j4 --no-tests=error --output-on-failure
```

The [Contributing Guide](CONTRIBUTING.md) describes formatting and pull requests.

## License

This project is licensed under the GNU General Public License, version 3 or (at your option) any later version. See [LICENSE](LICENSE).
