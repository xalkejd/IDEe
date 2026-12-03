# IDEe — Lightweight C++ IDE

<p align="center">
  <img src="resources/icons/idee-1024.png" alt="IDEe Logo" width="140">
</p>

<h3 align="center">A lightweight development environment. Built for efficiency.</h3>

<p align="center">
  A modern, lightweight IDE built with C++ and GTK4.
  <br>
  Designed to make coding simple, fast and efficient.
</p>

<p align="center">
  <a href="https://github.com/xalkejd/IDEe/releases">
    <img src="https://img.shields.io/github/v/release/xalkejd/IDEe?style=for-the-badge&color=blue" alt="Latest Release">
  </a>
  <img src="https://img.shields.io/badge/C%2B%2B-17-blue?style=for-the-badge" alt="C++">
  <img src="https://img.shields.io/badge/GTK-4-4A86CF?style=for-the-badge" alt="GTK4">
  <img src="https://img.shields.io/badge/License-GPL--3.0-green?style=for-the-badge" alt="GPL-3.0">
  <img src="https://img.shields.io/badge/Platform-Windows-lightgrey?style=for-the-badge" alt="Windows">
</p>

---

## Overview

IDEe is an open-source IDE focused on performance, simplicity and low memory consumption.

Built with C++ and GTK4, it aims to provide an efficient coding experience without unnecessary complexity.

Whether you are working on small projects or larger codebases, IDEe aims to keep your development workflow responsive and organized.

## Screenshots

<p align="center">
  <img src="docs/media/idee-main.png" alt="IDEe Main Interface" width="90%">
</p>

<p align="center">
  <i>The IDEe development environment</i>
</p>

## Demo

<p align="center">
  <img src="docs/media/idee-demo.gif" alt="IDEe Animated Demo" width="90%">
</p>

## Features

- **Code Editing** — A clean environment for writing and editing source code.
- **Syntax Highlighting** — Improved readability through syntax colors.
- **Project Explorer** — Navigate files and folders in your projects.
- **Integrated Execution** — Compile and run programs from the IDE.
- **Output Panel** — View program output directly inside the application.
- **Tabbed Interface** — Work with multiple files.
- **Virtual Text Engine** — Architecture designed to handle large documents efficiently.
- **Cross-platform project structure** — Packaging scripts for Windows, Linux and macOS.

*Features and platform support may vary between releases.*

## Technology

| Component | Technology |
|---|---|
| Language | C++ |
| GUI Framework | GTK4 |
| Build System | CMake |
| Build Tool | Ninja |
| License | GNU GPL v3.0 |

## Download

Get the latest version of IDEe:

<p align="center">
  <a href="https://github.com/xalkejd/IDEe/releases">
    <img src="https://img.shields.io/badge/Download-IDEe-blue?style=for-the-badge&logo=github" alt="Download IDEe">
  </a>
</p>

Visit the [Releases](https://github.com/xalkejd/IDEe/releases) page to download the latest installer.

## Build from Source

### Requirements

- C++ compiler
- CMake
- Ninja
- GTK4 development libraries

### Build

```bash
git clone https://github.com/xalkejd/IDEe.git
cd IDEe

cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
```

For additional platform-specific instructions, see [BUILD.md](BUILD.md).

## Contributing

Contributions, suggestions and bug reports are welcome!

- Report bugs through [GitHub Issues](https://github.com/xalkejd/IDEe/issues).
- Suggest new features.
- Submit improvements through Pull Requests.

## License

IDEe is distributed under the **GNU General Public License v3.0**.

See the [LICENSE](LICENSE) file for details.

---

<p align="center">
  <b>IDEe — Code efficiently. Stay lightweight.</b>
  <br>
  Made with C++ and GTK4.
</p>
