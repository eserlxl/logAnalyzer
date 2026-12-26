# Installation Guide

This guide provides detailed instructions for building and installing `logAnalyzer` from source.

## Prerequisites

Before you begin, ensure you have the following dependencies installed on your system:

-   **A C++23 Compatible Compiler**: `logAnalyzer` uses features from the C++23 standard.
    -   GCC 14 or later. It is the first release with `<generator>` and `std::chrono::parse`.
    -   Clang 19 or later, with the standard library of GCC 14 or later (libstdc++).
-   **CMake**: A modern build system generator.
    -   Version 3.21 or later is required.
-   **Git**: The version control system used to clone the repository.

### Installing Dependencies

#### On Debian/Ubuntu

```bash
sudo apt-get update
sudo apt-get install -y build-essential g++-14 cmake git
```

#### On macOS

Using [Homebrew](https://brew.sh/):

```bash
brew install gcc cmake git
```
*Note: The standard library of Xcode's Clang may lack parts of C++23 that `logAnalyzer` uses, such as `<generator>`. Use the GCC of Homebrew and name it in the configure step, as described [below](#2-configure-the-build).*

#### On Windows

Use the Windows Subsystem for Linux (WSL) with a distribution such as Ubuntu, then follow the Debian/Ubuntu instructions above. Native Windows builds are not supported because the codebase uses POSIX networking headers (`<arpa/inet.h>` and `<sys/socket.h>`).

## Building from Source

### 1. Clone the Repository

First, clone the `logAnalyzer` repository from GitHub:

```bash
git clone https://github.com/eserlxl/logAnalyzer.git
cd logAnalyzer
```

### 2. Configure the Build

Next, use CMake to generate the build files. It's best practice to create a separate build directory.

```bash
cmake -B build -S . -DCMAKE_BUILD_TYPE=Release
```

-   `-B build`: Specifies that the build files should be generated in a directory named `build`.
-   `-S .`: Specifies that the source directory is the current directory.
-   `-DCMAKE_BUILD_TYPE=Release`: Configures the build for release, which enables optimizations for the best performance.

If the default compiler of your system is older than the versions above, name the newer one, for example `-DCMAKE_CXX_COMPILER=g++-14`.

### 3. Compile the Project

Now, compile the project using the `cmake --build` command:

```bash
cmake --build build --parallel
```

-   `--build build`: Tells CMake to build the project in the `build` directory.
-   `--parallel`: (Optional) Uses all available CPU cores to speed up the compilation process.

The compiled `logAnalyzer` executable will be located in the `build/bin` directory.

### 4. Run the Executable

You can run `logAnalyzer` directly from the build directory:

```bash
./build/bin/logAnalyzer --version
```

### 5. Install the Executable (Optional)

If you wish to install `logAnalyzer` system-wide, you can use the `cmake --install` command. This will typically copy the executable to `/usr/local/bin`.

```bash
sudo cmake --install build
```

Once installed, you can run `logAnalyzer` from any location:

```bash
logAnalyzer --version
```

On Linux, shared builds (`-DBUILD_SHARED_LIBS=ON`) use an `$ORIGIN`-relative
install RPATH so the CLI can find `LogAnalyzerLib` after moving the installation
tree. Keep the relative layout of `CMAKE_INSTALL_BINDIR` and `CMAKE_INSTALL_LIBDIR`
intact. Setting `CMAKE_INSTALL_RPATH` (even to an empty value), `CMAKE_SKIP_RPATH`
or `CMAKE_SKIP_INSTALL_RPATH` lets packagers control library lookup.

By default the library installs headers in `include` under the prefix.
To use a sibling directory such as `headers`, configure the build with
`-DCMAKE_INSTALL_INCLUDEDIR=headers`. In either layout, consumers can use
`find_package(logAnalyzer CONFIG REQUIRED)` and link `logAnalyzer::LogAnalyzerLib`
to include `<analyzer/core.h>` without adding include paths.

## Updating `logAnalyzer`

To update `logAnalyzer` to the latest version, navigate to your cloned repository and run the following commands:

```bash
git pull
cmake --build build --parallel
# If you installed it system-wide:
sudo cmake --install build
```
