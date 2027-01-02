# scrap 🔧

<div align="center">

[![Build](https://github.com/skipbit/scrap/actions/workflows/main-checks.yml/badge.svg?branch=main)](https://github.com/skipbit/scrap/actions/workflows/main-checks.yml)
[![codecov](https://codecov.io/gh/skipbit/scrap/branch/main/graph/badge.svg)](https://codecov.io/gh/skipbit/scrap)
[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](https://opensource.org/licenses/MIT)
[![C++23](https://img.shields.io/badge/C%2B%2B-23-blue.svg)](https://en.cppreference.com/w/cpp/23)

**A Modern C++ Package Manager and Build System**

[Quick Start](#-quick-start) • [Features](#-features) • [Project Status](#-project-status) • [Installation](#-installation) • [Contributing](#-contributing)

</div>

---

## 🎯 What is scrap?

scrap is a modern development tool for C++ that brings the simplicity and power of Rust's Cargo to the C++ ecosystem. It aims to provide a unified interface for project management, dependency handling, and build orchestration - all without the traditional complexity of C++ development.

### Why scrap?

C++ development has traditionally suffered from:

- **🔧 Complex build systems** - CMake, Make, Bazel, Meson... each with its own learning curve
- **📦 No standard package manager** - Unlike Rust, Go, or Node.js, C++ lacks a unified ecosystem
- **🖥️ System-dependent toolchains** - "It works on my machine" is too common
- **📚 High barrier to entry** - Setting up a C++ project shouldn't require a PhD

scrap aims to solve these problems with:

- **🚀 Zero-configuration project setup** - Get started in seconds, not hours
- **📁 Standardized project structure** - Convention over configuration
- **🔄 Reproducible builds** - Same toolchain, same results, everywhere
- **📦 Modern package management** - GitHub-based ecosystem for sharing libraries
- **🛠️ Integrated toolchain management** - No more system dependency hell

What works today is listed under [Project Status](#-project-status).

## 🚀 Quick Start

```bash
# Create a new C++ application
scrap new my-app

# Build your project
cd my-app
scrap build

# Run your application
scrap run

# Clean build artifacts
scrap clean
```

That's it! No CMakeLists.txt, no Makefiles, no complex setup. scrap handles everything.

## ✨ Features

### 📝 Simple Configuration

Projects are configured with a simple `scrap.toml` file:

```toml
[package]
name = "my-app"
version = "0.1.0"
std = "23"

[[bin]]
name = "my-app"
src = "src/main.cpp"
```

`std` names the C++ standard to build against: `"11"`, `"14"`, `"17"`, `"20"`, `"23"` (the default) or `"26"`. Whether a given compiler can build the one you name is the compiler's to answer, and `scrap build` says so before it compiles anything.

Sources ending in `.c` are compiled as C by a C compiler and linked with the C++ sources. `c-std` names the C standard for them: `"99"`, `"11"`, `"17"` (the default) or `"23"`. As with `std`, `scrap build` says before it compiles anything whether the compiler can build it.

A target can add to the commands that build it. Settings written on a target apply to it alone; a library's settings under `[lib.public]` also apply to every executable that uses it:

```toml
[[lib]]
name = "core"
include-dirs = ["src"]
compile-flags = ["-Werror"]
cpp-compile-flags = ["-Wold-style-cast"]

[lib.public]
compile-flags = ["-pthread"]
link-flags = ["-pthread"]
```

`compile-flags` apply to C and C++ sources alike. `c-compile-flags` apply to C sources alone and `cpp-compile-flags` to C++ sources alone, and come after every `compile-flags`, including those of the libraries a target uses. A flag only one language takes belongs in the one for that language: gcc warns of `-Wold-style-cast` when it compiles C, and with `-Werror` the warning stops the build.

### 🎨 Project Templates

Get started quickly with the built-in template:

```bash
# Create a project from the default app template
scrap new my-project
```

The project comes with a `.clang-format` in the style scrap and dross are written in at this release, and a `.clang-tidy` that enables the checks clang-tidy enables by default up to version 21 (from version 22 it enables none without a configuration) and has it report on the headers below `src/` and `include/`. `scrap format` and `scrap check` follow them. The `.clang-format` needs clang-format 16 or later.

### 🔧 Integrated Toolchain Management

```bash
# Install the newest version of a series, which becomes the default if none is set
scrap toolchain install llvm@18

# Select an installed toolchain as the global default
scrap toolchain select llvm@18

# Remove the global default
scrap toolchain unselect

# List the system's compiler and the installed toolchains, with the default
# and the one used in the project here marked
scrap toolchain list

# List the toolchains of the index this machine can install, as last fetched;
# --all lists every one, with why this machine cannot install it
scrap toolchain list --remote

# Show where a toolchain came from, where it is, what it is made of and
# whether it is chosen; one that is not installed is shown as the index has it
scrap toolchain info llvm@18

# Fetch the index of toolchains, and show what is new and what changed since
# it was last fetched; nothing installed changes
scrap toolchain update

# Remove the one installed version a specifier names, unselecting it if it was
# the global default and leaving the other versions of the series
scrap toolchain uninstall llvm@18.1.8
```

A project can name its own toolchain in `scrap.toml`, which comes before the global default; `system` names the compiler of the system, found through `CXX` or on `PATH`, and for C sources the C compiler, found through `CC` or as `cc`, `gcc` or `clang` on `PATH`:

```toml
[toolchain]
name = "llvm@18"
```

The `SCRAP_TOOLCHAIN` environment variable comes before both. A toolchain that is named and not installed is an error, unless `scrap.lock` fixes it as below; scrap does not install it in passing.

`scrap build` fixes the toolchain the project names in `scrap.lock`: its full version, and the digest of its archive for this machine and for each other OS and architecture the saved copy of the index lists. Later builds keep to that version when a newer one is installed, and `scrap update --toolchain` moves it to the newest installed version the name covers. `system` is fixed by its name alone. Nothing is fixed for a project that names no toolchain, and a build with `SCRAP_TOOLCHAIN` leaves `scrap.lock` as it is. When the installed toolchain is another build of the version than the one fixed, or was installed by an earlier version of scrap that did not record its digest, the build stops and says what to run. `scrap fetch` stops in the same way, whatever `SCRAP_TOOLCHAIN` says.

When the version `scrap.lock` fixes is not installed, `scrap build`, `run`, `check` and `fetch` install it from the index, without selecting it as the global default. The index has to list the archive whose digest `scrap.lock` fixes for this machine; when it lists another, the command stops. When `scrap.lock` holds no digest for this machine, the command installs the archive the index lists and adds its digest, and with `--locked` it stops instead. With `--offline` the build stops and says to run it once without. A build with `SCRAP_TOOLCHAIN` installs nothing, while `scrap fetch` installs the fixed version whatever `SCRAP_TOOLCHAIN` says.

When the version is installed already and `scrap.lock` holds no digest for this machine, the same commands add the digest recorded when it was installed, without the network, and with `--locked` they stop instead. A build with `SCRAP_TOOLCHAIN` leaves `scrap.lock` as it is, while `scrap fetch` adds the digest whatever `SCRAP_TOOLCHAIN` says.

A toolchain the index deprecates or no longer provides is warned of, with a version to install instead, when it is installed, selected, listed, shown or built with. One that is installed and no longer provided still builds. Only `install` fetches the index for this; the others read the copy saved when the index was last fetched, and say nothing when there is none for the index in use or it cannot be read.

A program built with an installed toolchain runs with the runtime libraries of that toolchain; with LLVM, that is the libc++ it carries. On Linux, the linker of LLVM 17 to 22 needs `libxml2` on the machine. On macOS, an installed LLVM uses the SDK that `xcrun` names, which the Command Line Tools provide, or the one `SDKROOT` names. An LLVM installed by an earlier version of scrap has to be installed again with `--force`, as a build with it says. A toolchain installed by an earlier version of scrap does not record its C compiler, so it has to be installed again with `--force` to build C sources, as a build with it says.

### 🧹 Formatting

`scrap format` formats the sources of a project in place with the `clang-format` found on `PATH`, and names the one it uses and its version before it starts. It covers the sources and headers below `src/`, the headers below `include/` and below the `include-dirs` of each target, its own and its public ones, and the entry points a target names in `src`. Nothing below `build/` is covered, nor a symbolic link to a file. Files and directories named after the command narrow that down. A named file the command does not cover is left out with a warning, and so is a named directory below which it covers nothing. When everything named is left out, nothing is formatted and the command exits with 0. A named path is resolved through the file system first, so a path through a symbolic link names the file the link reaches.

```bash
# Format the whole project
scrap format

# Format one file and what lies below a directory
scrap format src/main.cpp src/net

# Report the files formatting would change, and change none
scrap format --check
```

With `--check`, no file is changed: each file formatting would change is reported with a warning. The command exits with 1 when there is any, or when a file cannot be checked, and with 0 otherwise, also when the paths given leave no file to check.

Without a style, clang-format follows the `.clang-format` it finds in the directory of each file or above it. A style in `scrap.toml` is passed to the `--style` of clang-format as written, and takes the place of any `.clang-format`:

```toml
[format]
style = "llvm"
```

`tool` names the formatter, and `"clang-format"`, the default, is the only one. When clang-format fails on a file, the file and what clang-format wrote are shown, the other files are still formatted, and `scrap format` exits with 1.

The version of clang-format is remembered below `build/`. When it is not the one `scrap format` last ran with in the project, a warning says so once, with what may differ and how to keep using another clang-format.

### 🔍 Static Analysis

`scrap check` analyzes the sources of a project with the `clang-tidy` found on `PATH`, and names the one it uses and its version before it starts. It covers the sources the targets compile. The commands `scrap build` would compile them with are written to `compile_commands.json` below `build/` and passed to clang-tidy, and nothing is compiled. On macOS, clang-tidy uses the SDK that `xcrun` names, or the one `SDKROOT` names. A source that more than one target compiles is analyzed with the command of each. Files and directories named after the command narrow that down, as they do for `scrap format`, and a named header is left out with a warning.

```bash
# Analyze the whole project
scrap check

# Analyze one file with the commands of the release profile
scrap check src/main.cpp --release

# Analyze one file at a time
scrap check -j 1
```

What clang-tidy writes for a file is shown once the file has been analyzed. Whether the check passes is for clang-tidy to say: `scrap check` exits with 1 when clang-tidy fails on a file, as it does on a compile error or on a warning that `WarningsAsErrors` in `.clang-tidy` makes an error, and with 0 when it only warns. The files it failed on are named at the end. When clang-tidy enables no checks for one of them, as clang-tidy 22 and later do without a `.clang-tidy` that names some, the end also says how to enable checks.

Without checks in `scrap.toml`, clang-tidy enables the checks of the `.clang-tidy` of the project. Checks in `scrap.toml`, in the notation of the `--checks` of clang-tidy, take their place, and the other settings of `.clang-tidy` still apply:

```toml
[check]
checks = "readability-*,modernize-use-nullptr"
```

Which of the headers a source includes are reported on is for `HeaderFilterRegex` in `.clang-tidy` to say. Without it, clang-tidy 22 reports warnings in the headers of dependencies too, and clang-tidy 18 in no header. The `.clang-tidy` of `scrap new` names those of the project; a header the compiler cannot compile is reported wherever it is:

```yaml
HeaderFilterRegex: '^(src|include)/'
```

`tool` names the analyzer, and `"clang-tidy"`, the default, is the only one. The version of clang-tidy is remembered and its change told as for `scrap format`.

### 🧩 Molds

A mold says how to make one version of a package: where its source is, and how to build it. It is a file named `mold.toml`, and a channel is a directory that holds molds as `<name>/<version>/mold.toml`. The keys are those of a dependency in `scrap.toml`, with what names and describes the package, so a definition that works in a project becomes a mold by adding those:

```toml
# fmt/11.1.4/mold.toml
name = "fmt"
version = "11.1.4"
license = "MIT"
url = "https://github.com/fmtlib/fmt/archive/refs/tags/11.1.4.tar.gz"
sha256 = "<64 hexadecimal digits>"
headers = ["fmt/format.h"]

[lib]
src = ["src/format.cc", "src/os.cc"]
public = { include-dirs = ["include"] }

[platforms]
supported = ["linux-x86_64", "darwin-aarch64"]
unsupported = []

[dependencies]
# Packages of the same channel, such as zlib = "1.3"
```

`name`, `version`, `license`, `url` and `sha256` are required, and so is `headers`, what a user of the library includes, unless `kind = "tool"`. `description`, `homepage`, `compat`, `build`, `libs` and `cmake-args` are optional. A mold that is published is not changed: a revision of it has `revision = 1` and is in a directory of its own, `fmt/11.1.4+1/`.

`scrap mold check` checks every mold below the current directory, or those of the channel or the one `mold.toml` it is given. It tells everything that is wrong, with the file and the key, and fails when something is; `--json` writes the result to standard output for other programs. Nothing builds or fetches from a mold yet.

## 📋 Project Status

scrap is in early alpha development.

✅ **Works today**
- **Creating a project** - `scrap new <name>` creates a project from the built-in template
- **Building** - `scrap build` makes a debug build, or an optimised one with `--release`, below `build/`, along with a `compile_commands.json` for editors and other tools. `--target <name>` builds one target, and `-j <n>` (`--jobs`) sets how many steps run at once
- **Building only what changed** - a source is compiled again when it, a header it includes, the compiler or the command that compiles it has changed
- **C sources** - `.c` sources are compiled as C and linked with the C++ sources
- **Static libraries** - with a `[[lib]]` in `scrap.toml`, the sources below `src/` become a static library that each executable links
- **Settings per target** - include directories, defines and flags, as shown in [Simple Configuration](#-simple-configuration)
- **Path dependencies** - `mylib = { path = "../mylib" }` under `[dependencies]` builds the scrap project at that path as a static library of the same build, below `build/<profile>/deps/mylib/`, and `scrap.lock` records where it is. Its `include/` and its `[lib.public]` settings reach every target of the project; those of its own dependencies reach them only when it declares them with `public = true`.
- **Dependencies from git and URLs** - `{ git = "<repository>", tag = "<tag>" }`, with `branch` or `rev` in place of `tag`, is fetched with the `git` on `PATH`, submodules included, and `{ url = "<archive>", sha256 = "<hash>" }` is a `.tar.xz` or `.tar.gz` archive. Both are kept below `SCRAP_HOME` and shared among projects, and `scrap.lock` fixes the commit or the hash. `scrap build`, `scrap run` and `scrap check` take `--locked`, which fails instead of updating `scrap.lock`, and `--offline`, which fails instead of fetching
- **Adding and removing dependencies** - `scrap add <name>` with `--git <url>` (and `--tag`, `--branch` or `--rev`), `--url <url>` or `--path <path>` declares a dependency in `scrap.toml` and adds it to `scrap.lock`, with the `sha256` of an archive written for you. `scrap remove <name>` takes one out of both. They leave the other lines and comments of `scrap.toml` as they are, and a failure changes neither file. `scrap dependency add` and `scrap dependency remove` are the same commands
- **Updating and fetching dependencies** - `scrap update` moves every git dependency, those of dependencies included, to the commit its tag or branch is at now, and tells what changed in `scrap.lock`; `scrap update <name>...` moves only those named, and `scrap update --toolchain` the toolchain alone. `scrap fetch` fetches the dependencies and builds nothing, so that a later build can use `--offline`; with `--locked`, it fails instead of updating `scrap.lock`. `scrap dependency update` and `scrap dependency fetch` are the same commands
- **Dependencies without a `scrap.toml`** - `[dependencies.<name>.lib]` lists the sources to build one from, and `[dependencies.<name>.lib.public]` the include directories what uses it needs. `scrap add` declares such a dependency as a `[dependencies.<name>]` table, which these can follow, and tells that they are missing
- **Dependencies built with CMake** - a dependency that has a `CMakeLists.txt` and no `scrap.toml`, or that is declared with `build = "cmake"`, is built and installed with the CMake, 3.15 or later, and the Ninja or else Make on `PATH`. `libs = ["gtest"]` names the static libraries to link, by their file or their CMake target, and `cmake-args` gives options of the dependency. CMake gets the compilers and the profile of the build, and not the defines, flags or standard of the project. `--offline` also keeps what such a dependency fetches with FetchContent from the network, though not what it downloads in another way. `scrap check` builds these dependencies too, as the sources read the headers they install
- **Warnings of dependencies** - a dependency from git or a URL is built without what makes errors of its warnings: its `-Werror` and `-pedantic-errors` are left out and `-Werror=<name>` becomes `-W<name>`, also in the settings that reach the project, and CMake 3.24 or later is told to ignore its `COMPILE_WARNING_AS_ERROR`. A CMake project that gives its compiler `-Werror` itself can still fail, and the failure tells the `cmake-args` to add. The build says how many warnings there were in each one it compiled, and keeps them in `build/<profile>/deps/<name>/warnings.txt`. A path dependency is built as it says. A warning in the header of a dependency that a source of the project includes is a warning of that source: with `-Werror` in its `compile-flags`, the project can add `-Wno-error=<name>`
- **Running** - `scrap run` builds the executable and starts it with the arguments after `--`, and exits with its exit code. `--bin <name>` chooses the executable when there is more than one, and `-j <n>` sets how many steps of the build run at once
- **Noticing a changed environment** - `scrap build` remembers below `build/` the glibc on Linux, the macOS SDK on macOS, the compilers of the system and the CMake it built with, and warns once of each that is not what it was when last recorded, with what that means
- **Cleaning** - `scrap clean` removes `build/`
- **Commands at the same time** - `scrap build`, `scrap run` and `scrap clean` wait for one another while they use the same directory below `build/`, and say so. A debug and a release build run side by side, and `scrap run` lets the others go on once its program starts
- **Formatting** - `scrap format` formats the sources with the `clang-format` on `PATH`, and `--check` reports the files it would change, as shown in [Formatting](#-formatting)
- **Static analysis** - `scrap check` analyzes the sources with the `clang-tidy` on `PATH` and the commands a build would compile them with, as shown in [Static Analysis](#-static-analysis)
- **Toolchains** - `scrap toolchain install`, `select`, `unselect`, `list` (with `--remote`), `info`, `update` and `uninstall`, and a toolchain per project in `scrap.toml`, which `scrap.lock` fixes, as shown in [Integrated Toolchain Management](#-integrated-toolchain-management)
- **Checking molds** - `scrap mold check` checks the descriptions of packages that a registry will be made of, as shown in [Molds](#-molds). It is a program of its own, `scrap-mold`, which comes with scrap
- **External commands** - an executable named `scrap-<name>` runs as `scrap <name>` with the arguments after it, `--help` included, and is listed in `scrap --help`. It is looked for beside `scrap` itself, then in `$SCRAP_HOME/bin` (`~/.scrap/bin` by default), then on `PATH`, and the first one found is used. A command of scrap with the same name comes first

📅 **Planned**
- Package management: a package registry, and `scrap search`
- Binary package distribution and package publishing tools
- Project templates: choosing one with `--template`, templates from Git repositories, and `scrap template list` and `scrap template update`
- Cross-compilation
- IDE integrations
- CI/CD templates
- SBOM generation

## 🛠️ Installation

### Install a prebuilt binary

```bash
curl -fsSL https://skipbit.github.io/scrap/install.sh | sh
```

This installs `scrap` and `scrap-mold` of the latest release to `~/.scrap/bin` (`$SCRAP_HOME/bin` when `SCRAP_HOME` is set), after checking the archive against its published sha256, and offers to add that directory to `PATH`. To install a specific release, give its version as the [releases page](https://github.com/skipbit/scrap/releases) names it, in place of `vX.Y.Z`:

```bash
curl -fsSL https://skipbit.github.io/scrap/install.sh | sh -s -- vX.Y.Z
```

Prebuilt binaries are available for:

- Linux x86_64, with glibc 2.29 or later
- macOS on Apple silicon, 15.0 or later

The archives, their checksums and build provenance attestations are on the [releases page](https://github.com/skipbit/scrap/releases).

### Building from Source

To build scrap yourself, you need:

- A C++23 compiler and standard library. CI builds and tests scrap with:
  - On Linux, GCC 13 and 15 with their libstdc++, and Clang 22 with libstdc++ 15
  - On macOS, the Apple Clang of macOS 15 and 26
- A C compiler as well: the build fetches liblzma and links it in, and on Linux libcurl and Mbed TLS too. macOS uses the libcurl it ships with.
- CMake 3.25 or higher
- Git

Then build it and copy it, with `scrap-mold` beside it, to a directory on your `PATH`:

```bash
git clone https://github.com/skipbit/scrap.git
cd scrap

# Build scrap, without its tests
cmake --preset release-no-tests
cmake --build --preset release-no-tests --parallel

# Copy them to where the install script puts them
mkdir -p ~/.scrap/bin
cp build/release-no-tests/bin/scrap build/release-no-tests/bin/scrap-mold ~/.scrap/bin/
```

## 🌐 Ecosystem

scrap is building a comprehensive C++ ecosystem:

### Related Repositories

- [scrap-templates](https://github.com/skipbit/scrap-templates) - Official project templates
- [scrap-toolchain](https://github.com/skipbit/scrap-toolchain) - The toolchains that `scrap toolchain install` installs
- scrap-packages (Coming Soon) - Package registry

### Vision

Our goal is to create a Homebrew-like ecosystem for C++ development, where:
- Libraries are easily discoverable and installable
- Toolchains are managed independently from the system
- Projects are reproducible across different environments
- The community can easily contribute and share packages

## 🤝 Contributing

We welcome contributions! scrap is written in C++23, and its design aims for:

- **Clean Architecture** - Keep the core free of I/O, platform and command-line details
- **Single responsibility** - Give each unit one job, so that a change stays in one place

### How to Contribute

1. Fork the repository
2. Create a feature branch (`git checkout -b feature/amazing-feature`)
3. Follow our [coding style guide](docs/CODINGSTYLE.md)
4. Commit your changes
5. Push to your branch
6. Open a Pull Request

### Development Setup

```bash
git clone https://github.com/skipbit/scrap.git

# Configure, build and run the tests in debug mode
cmake --workflow --preset debug

# Run the tests again after a change
cmake --build --preset debug --parallel
ctest --preset debug
```

### Testing

The project uses GoogleTest for unit and end-to-end testing, run through ctest. The tests are built unless `BUILD_TESTS` is set to `OFF`.

```bash
# Build and run all tests
cmake --workflow --preset debug

# Run tests with verbose output
ctest --preset debug --verbose

# Run the tests of one module directly, or the end-to-end tests
./build/debug/test/scrap_gtest_<module>
./build/debug/test/scrap_e2e

# Release build testing
cmake --workflow --preset release
```

**Test Structure:**
- `test/unit/command/` - Unit tests for the command layer
- `test/unit/file/` - Unit tests for reading and writing whole files
- `test/unit/digest/` - Unit tests for SHA-256 digests
- `test/unit/tar/` - Unit tests for reading and extracting tar archives
- `test/unit/json/` - Unit tests for the JSON parser
- `test/unit/environment/` - Unit tests for recording the environment a command ran in
- `test/unit/xz/` - Unit tests for reading xz-compressed files
- `test/unit/fetch/` - Unit tests for fetching a URL
- `test/unit/registry/` - Unit tests for fetching toolchains from a container registry
- `test/unit/install/` - Unit tests for installing a fetched toolchain
- `test/unit/project/` - Unit tests for project configuration (`scrap.toml`) and layout
- `test/unit/process/` - Unit tests for running other programs
- `test/unit/toolchain/` - Unit tests for toolchain detection
- `test/unit/compile/` - Unit tests for the compile and link commands, the compiler drivers and the compilation database
- `test/unit/build/` - Unit tests for running the steps of a build
- `test/support/` - Helpers shared by the tests of more than one module
- `test/e2e/` - End-to-end tests that spawn the built `scrap` binary as a subprocess
- `test/cmake/` - Tests of the CMake modules, run in script mode

## 🎯 Design Philosophy

scrap follows these core principles:

1. **Convention over Configuration** - Sensible defaults that just work
2. **Reproducible Builds** - Same input, same output, everywhere
3. **Modern C++ First** - New projects start on a modern standard; older ones are there when a project needs them
4. **Community Driven** - Open source, open development
5. **Developer Experience** - Making C++ development enjoyable

## 📜 License

scrap is MIT licensed. See [LICENSE](LICENSE) for details. A release archive also holds THIRD_PARTY_LICENSES, with the licenses of the libraries and the Unicode data built into the binary.

## 🙏 Acknowledgments

scrap is inspired by:
- [Cargo](https://doc.rust-lang.org/cargo/) - Rust's excellent package manager
- [Homebrew](https://brew.sh/) - The missing package manager for macOS
- [Poetry](https://python-poetry.org/) - Python's modern dependency management

Special thanks to all contributors and the C++ community for feedback and support.

## 📬 Contact

- **GitHub Issues**: [Report bugs or request features](https://github.com/skipbit/scrap/issues)

---

<div align="center">

**Made with ❤️ for the C++ Community**

[⬆ Back to top](#scrap-)

</div>
