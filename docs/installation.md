# Installation Guide

This guide explains how to install `logAnalyzer` from the AUR or from source.

## Arch Linux Package

The AUR package `loganalyzer` holds the program `logAnalyzer` and these guides.
`makepkg` checks the signature of the source archive, so import the signing key first:

```bash
gpg --recv-keys 2B0541BF62E91D538C55739DF677BC1E3BD7246E
git clone https://aur.archlinux.org/loganalyzer.git
cd loganalyzer
makepkg -si
```

An AUR helper does the same in one step, for example `yay -S loganalyzer`, and offers to import the key.
The package does not hold the C++ library. To use the library, build it from source as described below.

## Prerequisites

Before you begin, ensure you have the following dependencies installed on your system:

-   **A C++23 Compatible Compiler**: `logAnalyzer` uses features from the C++23 standard.
    -   GCC 14 or later. It is the first release with `<generator>` and `std::chrono::parse`.
    -   Clang 19 or later, with the standard library of GCC 14 or later (libstdc++).
    -   With the standard library of GCC 14 or 15, a very long line can overflow the stack and end the program when a regular
        expression reads it: your own line pattern, a start pattern or a regex filter. [GCC 16](https://gcc.gnu.org/gcc-16/changes.html)
        has no such limit, and the built-in line format uses no regular expression.
-   **CMake**: A modern build system generator.
    -   Version 3.21 or later is required.
-   **Git**: The version control system used to clone the repository.

### Installing Dependencies

#### On Debian/Ubuntu

```bash
sudo apt-get update
sudo apt-get install -y build-essential g++-14 cmake git tzdata
```

`tzdata` holds the time zones that the tests use. Small container images come without it.

#### On Arch Linux

```bash
sudo pacman -Syu gcc make cmake git
```

#### On macOS

Using [Homebrew](https://brew.sh/):

```bash
brew install gcc cmake git
```
*Note: The standard library of Xcode's Clang may lack parts of C++23 that `logAnalyzer` uses, such as `<generator>`. Use the GCC of Homebrew and name it in the configure step, as described [below](#2-configure-build-and-test).*

#### On Windows

Use the Windows Subsystem for Linux (WSL) with a distribution such as Ubuntu, then follow the Debian/Ubuntu instructions above. Native Windows builds are not supported because the codebase uses POSIX networking headers (`<arpa/inet.h>` and `<sys/socket.h>`).

## Building from Source

### 1. Clone the Repository

First, clone the `logAnalyzer` repository from GitHub:

```bash
git clone https://github.com/eserlxl/logAnalyzer.git
cd logAnalyzer
```

### 2. Configure, Build and Test

Run the remaining commands from the repository root. To select a newer compiler,
add an option such as `-DCMAKE_CXX_COMPILER=g++-14` on the first configuration.

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build build -j4
ctest --test-dir build -j4 --no-tests=error --output-on-failure
```

This builds the program, library and tests. CTest fails if no tests are found.
For a [build without tests](build.md#build-without-tests), use a separate directory.

### 3. Run the Executable

With Make or Ninja, check the version from the repository root.

```bash
./build/bin/logAnalyzer --version
```

### 4. Install the Program and Library (Optional)

For a personal installation, install under your home directory and add the
executable directory to your shell's search path.

```bash
cmake --install build --prefix "$HOME/.local"
export PATH="$HOME/.local/bin:$PATH"
logAnalyzer --version
```

For a system-wide installation, use `sudo cmake --install build` instead.
The default executable directory on Linux is usually `/usr/local/bin`.

On Linux, shared builds (`-DBUILD_SHARED_LIBS=ON`) use an `$ORIGIN`-relative
install RPATH so the CLI can find `LogAnalyzerLib` after moving the installation
tree. Keep the relative layout of `CMAKE_INSTALL_BINDIR` and `CMAKE_INSTALL_LIBDIR`
intact. Setting `CMAKE_INSTALL_RPATH` (even to an empty value), `CMAKE_SKIP_RPATH`
or `CMAKE_SKIP_INSTALL_RPATH` lets packagers control library lookup.

By default the library installs its headers in `include/logAnalyzer` under the prefix.
To use `headers/logAnalyzer`, configure the build with
`-DCMAKE_INSTALL_INCLUDEDIR=headers`. In either layout, consumers can use
`find_package(logAnalyzer CONFIG REQUIRED)` and link `logAnalyzer::LogAnalyzerLib`
to include `<analyzer/core.h>` without adding include paths. For the personal
installation above, configure the consuming project with `-DCMAKE_PREFIX_PATH="$HOME/.local"`.
The package also looks for [nlohmann/json](build.md#dependencies). Its types are part of the interface, so use
the version and the `JSON_` options that the library was built with.
To link the static library into a shared one, build it with `-DCMAKE_POSITION_INDEPENDENT_CODE=ON`.
A project that embeds the sources with `add_subdirectory` or `FetchContent` links the same target.
To keep the files of `logAnalyzer` out of that project's own installation, add `EXCLUDE_FROM_ALL` to the command.
`FetchContent_Declare` takes it since CMake 3.28.

## Updating `logAnalyzer`

From the repository root, update the sources, rebuild and test. If you installed
the program, repeat the install step with the same prefix.

```bash
git pull
cmake -S . -B build -DBUILD_TESTING=ON
cmake --build build -j4
ctest --test-dir build -j4 --no-tests=error --output-on-failure
```
