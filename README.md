# openwow

An open-source reimplementation of the **World of Warcraft 3.3.5a (build 12340)** client,
built natively for Linux. The goal is full feature parity with the original client and at least
its performance, as a base we can extend later.

openwow contains **no Blizzard assets**. You need your own 3.3.5a client installation; openwow
reads its data files (MPQ archives) directly.

## Status

Early bring-up. See [docs/ROADMAP.md](docs/ROADMAP.md) for what works and what's next.

## Building

Requirements: CMake ≥ 3.25, Ninja, GCC ≥ 14 or Clang ≥ 18 (C++23), and system packages for
zlib, bzip2, SDL3, FreeType and OpenSSL. Other dependencies are fetched by CMake.

```sh
cmake --preset debug
cmake --build --preset debug
ctest --preset debug

# point tools/tests at a client install
export OPENWOW_CLIENT_DIR=/path/to/wow-3.3.5a
./build/debug/src/tools/owtool/owtool mpq ls 'DBFilesClient\*.dbc'
```

## Documentation

- [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md): engine design, module map, dependencies
- [docs/ROADMAP.md](docs/ROADMAP.md): components and their status
- [docs/TESTING.md](docs/TESTING.md): test server, running the original client, hook DLL
- [docs/re/](docs/re/): reverse-engineering notes and the symbol database workflow
- [docs/formats/](docs/formats/), [docs/protocol/](docs/protocol/): file formats and network protocol notes

## License

Not yet decided. Until a license is chosen, all rights are reserved by the contributors.
