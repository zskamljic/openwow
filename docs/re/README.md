# Reverse engineering

## Target

| | |
|---|---|
| Binary | `Wow.exe`, WoW 3.3.5a build **12340**, PE32 i386, linked 2010-06-25 |
| SHA-256 (LAA-patched, the one we analyse) | `8d1067f7d3391248fee97fd7426fd86ac4ef9b88c06bce1b3e65f85c75112ede` |
| SHA-256 (`Wow (copy).exe`, no LAA flag) | `aa63a5750d60ef16746c686b3d5e26876d98953eab08b1c026cd0faf78e88cb8` |
| Image base | `0x00400000` (no ASLR/relocations: addresses are stable) |
| Sections | `.text 0x401000` · `.rdata 0x9DF000` · `.data 0xAB6000` · `.zdata 0xDD1000` · `.tls 0xDD2000` · `.rsrc 0xDD3000` |

The two executables differ by one byte: the `IMAGE_FILE_LARGE_ADDRESS_AWARE` flag in the PE header.
Addresses are therefore identical. The install is a Warmane repack. The `Data/` MPQs are the standard
3.3.5a set; `patches/patch-{B,R,T}.MPQ` are Warmane extras, are **not** loaded by default, and should be ignored.

## Where knowledge lives

| File | Contents |
|---|---|
| `re/symbols/functions.tsv` | one row per function we know something about |
| `re/symbols/globals.tsv` | global variables, tables, vtables, singletons |
| `re/types/*.h` | recovered structs/classes/enums as C (Ghidra's C parser must accept them) |
| `docs/re/<subsystem>.md` | how a subsystem works: call flow, data flow, file/packet handling, quirks |
| `docs/re/server-quirks.md` | where AzerothCore behaves differently from Blizzard's server, as far as the client is concerned |
| `docs/formats/*.md` | file formats as the 12340 client reads them (diff against wowdev.wiki where needed) |
| `docs/protocol/*.md` | packet layouts and sequences as the client reads/writes them |

### TSV format

Tab-separated, UTF-8, header row, sorted by address, header kept on the first line: `(head -1 f; tail -n +2 f | sort -t$'\t' -k1,1)`. A plain `sort` of
the whole file moves the header to the end and `ghidra.sh import` then fails (`tools/lint.py` checks it). Empty fields are empty.

`functions.tsv` columns:

| Column | Example | Meaning |
|---|---|---|
| `address` | `0x0047A0B0` | entry point, 8 hex digits, uppercase |
| `name` | `CDataStore::GetInt32` | Blizzard-style name (see naming below) |
| `status` | `named` | `guess` · `named` · `understood` · `reimpl` · `verified` |
| `signature` | `CDataStore* __thiscall(CDataStore* this, int32_t* out)` | C signature with calling convention |
| `reimpl` | `ow::net::ByteReader::readI32` | our counterpart, if any |
| `notes` | `assert string "CDataStore::GetInt32"` | the evidence for the name, and caveats |

`globals.tsv` columns: `address`, `name`, `status`, `type`, `notes`.

> convention (T-0142): whenever `src/` code carries a `// orig: <address>` comment, the
> `functions.tsv` row for that address must exist and the `reimpl` column must name our counterpart;
> a row that has `reimpl` filled is at least `reimpl` status in the ladder. Adding the row is part of
> writing the reimplementation, not bookkeeping for later - review checks this by hand against
> `grep -rn '// orig:' src/`. (The mapping - which comment belongs to which row - is too fuzzy to
> automate today.)

Status meanings:
- `guess`: plausible name, weak evidence (e.g. it's a caller of something known).
- `named`: strong evidence for the name (assert/error string, RTTI, Lua registration table, cross-checked public source).
- `understood`: behaviour documented in `docs/re/`.
- `reimpl`: our implementation exists (fill `reimpl`).
- `verified`: our implementation was compared against the original (test or hook) and matches.

### Naming

1. Blizzard's own name wins when there's evidence for it. Good sources inside the binary:
   assert strings (`"%s:%d"` file paths like `..\Object\ObjectClient\Unit_C.cpp`), error strings, RTTI
   type descriptors (`.?AVCGUnit_C@@`), Lua registration tables (`{"GetSpellInfo", Script_GetSpellInfo}`),
   CVar registration, opcode handler tables, and DBC name strings.
2. Otherwise use public community naming for 12340 (only once verified in the binary).
3. Otherwise use a descriptive `Subsystem_Verb_Noun` name and `guess` status.

Class-style names use `::` (Ghidra accepts them as namespaces).

## Tools

### rea (MCP / CLI)
Registered for Claude Code, opencode and antigravity. **Each CLI call re-analyses the exe (~4 min).** Prefer
`tools/ghidra.sh q` for quick lookups. Use rea through MCP, where one session keeps its analysis, for deeper work.
CLI examples:

```sh
export GHIDRA_INSTALL_DIR=/opt/ghidra
EXE=/mnt/big_media/Downloads/WarmaneLocal/Wow.exe
rea search    $EXE "GetSpellInfo"            # strings/procedure names
rea decompile $EXE 0x00401000
rea xrefs     $EXE 0x00ABCDEF
rea function  $EXE 0x00401000                # function plus evidence
```

Each new rea session re-imports and re-analyses the binary (**about 4 minutes** for Wow.exe), so batch
questions in one session. rea annotations are not persisted between sessions, so **write findings to
the TSV files**.

### Ghidra (persistent project), the fast path
The analysed project lives at `/home/zan/git/cpp/openwow-ghidra/openwow` (outside the repo, because Ghidra rejects
paths containing dot-directories such as `.re-cache`). Create it once with `tools/ghidra.sh init` (~5 min).
Query it read-only. Several agents may query at the same time, and each call takes ~6 s, so batch your commands:

```sh
tools/ghidra.sh q "strings NetClient" "xrefs 0x00a26cf4" "func 0x00632b50" "decompile 0x00632b50" \
                  "disasm 0x00631fe0 20" "dwords 0x00ac4160 6" "callers 0x00819210" "rtti CGUnit"
```

Commands are documented at the top of `re/ghidra/Query.java`. Add new ones there.

### Pushing the symbol DB into the project

The TSVs in git are the record; the Ghidra project is a derived cache. After adding or renaming
rows, apply them so queries resolve our names instead of `FUN_…`:

```sh
tools/ghidra.sh import        # renames, plate comments, and re/types/*.h data types
tools/ghidra.sh check         # round trip: export to a scratch dir and diff. Must say OK for both TSVs.
```

`import` opens the project read-write and **takes the project lock exclusively**, so queries from
another agent fail or block while it runs (it takes well under a minute). `check` and `export` are
read-only and safe alongside queries. Design notes and the two fields that make the round trip
lossless are in `re/ghidra/README.md`.

### Dynamic analysis
- The hook DLL (see `docs/TESTING.md`) for packet logs, call tracing and frame capture.
- `winedbg` / `gdb` on the Wine process for breakpoints.

## Extraction scripts

`re/scripts/` holds reproducible extractors that read data tables straight out of Wow.exe (`pe.py` is a small
VA→file-offset helper). Example: `re/scripts/extract_update_fields.py --header … --doc …` regenerates the
update-field layout. Prefer extracting from the binary over transcribing from other projects.

## Subsystem notes index

Create `docs/re/<subsystem>.md` as you learn things. Suggested names: `startup.md`, `vfs.md`, `cvars.md`,
`network.md`, `objects.md`, `world.md`, `m2.md`, `wmo.md`, `ui.md`, `lua-api.md`, `sound.md`,
`spells.md`, `movement.md`.
