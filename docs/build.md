## Building from Source

This guide covers building `logAnalyzer` from source.

### Prerequisites

- **C++ Compiler**: GCC 14 or later, or Clang 19 or later with the standard library of GCC 14 or later (libstdc++). See the [Installation Guide](installation.md#prerequisites) for the reason.
- **Build System**: CMake 3.21 or higher.
- **Version Control**: Git.

#### Installing Dependencies

**On Debian/Ubuntu:**

```bash
sudo apt-get update
sudo apt-get install -y g++-14 cmake git
```

**On macOS (using Homebrew):**

```bash
brew install gcc cmake git
```

**On Arch Linux:**

```bash
sudo pacman -Syu gcc cmake git
```

**On Windows:**

Use the Windows Subsystem for Linux (WSL) with a Linux distribution such as Ubuntu, then follow the Debian/Ubuntu instructions above. Native Windows (MSVC) builds are not supported because the codebase uses POSIX networking headers (`<arpa/inet.h>` and `<sys/socket.h>`).

### Dependencies

CMake automatically locates or fetches these third-party libraries:

- [**CLI11**](https://github.com/CLIUtils/CLI11): Command-line argument parser, header-only by default.
- [**nlohmann/json**](https://github.com/nlohmann/json): Header-only JSON library.
- [**GoogleTest**](https://github.com/google/googletest): Unit testing framework (used when `BUILD_TESTING=ON`).

Tests use `GTest::gtest`, `GTest::gtest_main` and `GTest::gmock` directly.
An installed GoogleTest 1.14 or newer can supply imported targets. A local
source tree selected with `LOGANALYZER_GTEST_SOURCE_DIR` can supply aliases
with the same names when no installed package is selected.

Consumers of the default build do not need CLI11. If a static
`LogAnalyzerLib` uses precompiled CLI11, install the matching precompiled
CLI11 package for consumers as well. For a private installation, set
`CLI11_DIR` to the directory containing `CLI11Config.cmake`. Linking
`logAnalyzer::LogAnalyzerLib` then supplies the CLI11 library at link time.

### Clone the Repository

```bash
git clone https://github.com/eserlxl/logAnalyzer.git
cd logAnalyzer
```

### Build

Run all three commands from the repository root. CMake remembers `BUILD_TESTING`
in each build directory. Setting it to `ON` registers the tests even if a previous
configuration disabled them. `--no-tests=error` makes an empty run fail.

```bash
cmake -S . -B build -DBUILD_TESTING=ON
cmake --build build -j4
ctest --test-dir build -j4 --no-tests=error --output-on-failure
```

With Make or Ninja, the executable is at `build/bin/logAnalyzer`.
Add `-DCMAKE_BUILD_TYPE=Release` to the configure command for an optimized build.

With `-DCMAKE_UNITY_BUILD=ON`, GCC compiles `src/analyzer/streaming.cpp`
separately to avoid linkage diagnostics for coroutine frames. The library's
warning flags still apply. Run `analyzer_stream` and `analyzer_generators`
with CTest to exercise the resulting library.

#### Build Options

| Option | Description | Default |
| :--- | :--- | :--- |
| `-DBUILD_TESTING=ON/OFF` | Enable or disable building the test suite. | `ON` |

#### Build without tests

For just the program and library, use a separate directory and skip CTest.

```bash
cmake -S . -B build-no-tests -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF
cmake --build build-no-tests -j4
```

---

## Running Tests

After the [build with tests enabled](#build), use `-R` to select tests by name.
With `--no-tests=error`, a pattern that matches no tests returns a nonzero status.

```bash
ctest --test-dir build -j4 -R '^cli_' --no-tests=error --output-on-failure
```

For a multi-configuration generator such as Ninja Multi-Config, use the
same configuration for the build and CTest. The package check uses that
configuration to install the program, build the consumer and run its tests.

```bash
cmake -S . -B build-multi -G "Ninja Multi-Config" -DBUILD_TESTING=ON
cmake --build build-multi --config Debug -j4
ctest --test-dir build-multi -C Debug -j4 --no-tests=error --output-on-failure
```

The `package_consumer` test installs into a private `DESTDIR`, including when
`CMAKE_INSTALL_BINDIR` is absolute. It restores the build's install manifest
even if installation fails. CTest skips layouts that cannot be isolated, such
as absolute library or header paths embedded in the exported target.

For additional test configuration options, see [Contributing Guide](../CONTRIBUTING.md#running-the-test-suite).
