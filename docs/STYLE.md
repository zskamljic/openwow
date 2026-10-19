# Code style and the rules `tools/check.sh` enforces

C++23, CMake/Ninja. The layout and module map are in [ARCHITECTURE.md](ARCHITECTURE.md).

## Conventions

- Namespaces `ow::<module>`; headers in `src/<module>/include/ow/<module>/`, sources in `src/<module>/src/`.
- `PascalCase` types, `camelCase` functions and variables, `m_` members, `g_` globals, `k` constants,
  4-space indent, 120 columns. Formatting is `.clang-format` (C++ only, never CMakeLists.txt).
- **Ownership:** `std::unique_ptr` by default, `std::shared_ptr` only for real shared ownership, no naked
  `new`/`delete`, no `malloc`. Wrap C handles (StormLib, Vulkan/VMA, SDL, OpenSSL, Win32) in RAII types.
  Raw pointers and references only as non-owning observers.
- **Errors:** `std::expected` (or `std::optional` when the reason doesn't matter) and log at the failure point.
  No exceptions escaping a module's API. Parse numbers with `std::from_chars`, never `std::sto*`/`sscanf`.
- **Modern C++ where it makes code clearer or faster:** `std::span`, `std::format`/`std::print`, ranges,
  `std::to_underlying`, `std::bit_cast`, `std::byteswap`, `std::flat_map`, `std::as_bytes`, deducing `this`.
- **One home per helper.** Before writing a small helper (case folding, byte reading, DBC loading, mesh upload,
  graphics pipelines: `gx::createMeshPipeline`),
  look in `ow::core` and the owning module; if it isn't there, add it there rather than in your file.
- Reimplemented client functions carry `// orig: Name @ 0xADDRESS (docs/re/<file>.md)`.

## Enforcement

`tools/check.sh` (required before landing) runs, before building:

1. **`tools/lint.py`**: project rules the compiler can't check (owning `new`/`delete`, C allocation, throwing or
   unchecked number parsing, a `std::from_chars` whose result is dropped, `throw` in engine code, unscoped enums,
   `typedef`, `NULL`, macros, DBC loading outside `ow::db`, private case-folding helpers, byte views via
   `reinterpret_cast`, `waitIdle()` stalls, movement speeds by array index, hand-written π, `static_cast` of a
   scoped enumerator instead of `std::to_underlying`, and a constructor whose body has a `return;` - a failing
   constructor is a `static create() -> std::expected`, never a log + return that leaves a half-built object,
   T-0086; an object's address used as a map key - containers move their elements, give it an id; and graphics
   pipelines built by hand instead of with `gx::createMeshPipeline`, T-0111). Five rules are structural, because
   they cannot be one line each: **`long-function`** (a definition over 120 lines - split it; the baseline records each existing one's
   length, so it may shrink but never grow),
   **`opcode-order`** (`opcodes.hpp` sorted by value, so a duplicate opcode is a glance away),
   **`log-and-return`** (a branch that logs with `log::error` *and* returns the error the caller will report;
   a `log::warn` that keeps the detail the bare error cannot carry is fine, see
   `src/vfs/src/filesystem.cpp`) and **`optional-deref`** (a local read from a `ByteReader` - `get<>()`, `cstring()`,
   `bytes()` - that is dereferenced with `*` and never checked in the same function; dereferencing a disengaged
   `std::optional` is undefined behaviour, and one declarator per statement is what keeps the checks visible,
   T-0132), and **`symbol-tsv`** (`re/symbols/*.tsv`: the header is the first line, every row has the header's
   column count, rows are sorted by address; a whole-file `sort` moved the header to the end and every
   `ghidra.sh import` failed for a day, T-0112). Violations that existed when a rule was added are listed in
   `tools/lint-baseline.tsv`, which **may only shrink**: a file can't gain violations, and fixing some
   requires lowering the baseline in the same commit (`tools/lint.py --update-baseline`). A deliberate
   exception gets `// lint: allow(rule) reason` on the line or the line above.
2. **clang-format on the lines you changed** (`git clang-format --diff <merge-base>`), so older files that
   drift from the config don't block unrelated work. Fix with `git clang-format $(git merge-base HEAD master)`.
3. The debug build with `-Werror`, then every test.

`tools/lint.py --report` prints a code-health report: all violations, identical function bodies across files,
helpers with the same name in several files, the longest functions and clang-format drift. It is the
starting point of the periodic code review.
