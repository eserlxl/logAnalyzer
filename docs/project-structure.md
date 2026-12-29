## Project Structure

Layout of the repository:

```text
logAnalyzer/
├── aur/                     # Settings of the Arch Linux package.
├── build/                   # Out-of-source build directory (compiled binaries, libraries, fetched deps).
├── cmake/                   # CMake helper modules and package config templates.
├── docs/                    # Markdown documentation.
├── include/                 # Public header files for LogAnalyzerLib.
│   ├── analyzer/            # Core analysis engine, log reading/writing, and streaming.
│   ├── config/              # Configuration loading, CLI parsing, and settings.
│   ├── core/                # Core data structures, error handling, and log parsers.
│   ├── export/              # Exporters for text, JSON, NDJSON, CSV, and XML.
│   ├── filter/              # Filter expressions, query parser, and condition evaluation.
│   ├── stats/               # Statistics collectors and helpers.
│   └── utils/               # Time, string, IP address, and semantic version utilities.
├── src/                     # Implementation files for LogAnalyzerLib and the CLI binary.
│   ├── analyzer/            # Analysis engine implementation.
│   ├── config/              # Configuration and CLI implementation.
│   ├── core/                # Core data structures and log parsers.
│   ├── export/              # Exporter implementations.
│   ├── filter/              # Filter engine and query parser implementation.
│   ├── stats/               # Statistics collector implementations.
│   ├── utils/               # Utility implementations.
│   └── main.cpp             # Command-line entry point.
├── tests/                   # GoogleTest unit and integration tests.
├── .clang-format            # Code formatting rules for clang-format.
├── .clang-tidy              # Checks for clang-tidy.
├── .gitignore               # Files and directories ignored by Git.
├── CMakeLists.txt           # Top-level CMake build script.
├── CMakePresets.json        # Named build configurations.
├── CODE_OF_CONDUCT.md       # Community guidelines.
├── CONTRIBUTING.md          # Developer setup and contribution guide.
├── LICENSE                  # License text (GPLv3).
└── README.md                # Project overview and entry point.
```
