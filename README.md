# tuk - uv for C/C++

A lightweight, uv-style package manager and build wrapper for C/C++.

tuk hides CMake behind a single `tuk.toml` file. You declare your project and dependencies, and tuk pulls packages from registries or Git repositories, generates the underlying CMake files automatically, and handles building and running your targets with `add`, `build`, and `run`.

Currently in early design and development.