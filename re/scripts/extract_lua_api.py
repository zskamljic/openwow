#!/usr/bin/env python3
"""Find the Lua C-function registration tables in Wow.exe (12340).

Blizzard registers Lua API from static arrays of `{ const char* name; lua_CFunction fn; }`,
eight bytes per entry, null-terminated. Rather than hunt for individual known tables, scan every
aligned slot in .rdata/.data for a (string pointer, .text pointer) pair and keep the ones that
form a contiguous run. That finds every table, including ones nobody has looked at yet.

    python3 re/scripts/extract_lua_api.py --tsv re/symbols/functions.tsv --doc docs/re/lua-api.md
"""
from __future__ import annotations

import argparse
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from pe import PE  # noqa: E402
from extract_rtti import merge_tsv  # noqa: E402

DEFAULT_EXE = "/mnt/big_media/Downloads/WarmaneLocal/Wow.exe"

TEXT_LO, TEXT_HI = 0x00401000, 0x009DF000


def is_identifier(s: str) -> bool:
    """Lua function names are plain identifiers; this keeps unrelated strings out."""
    if not (1 <= len(s) <= 48):
        return False
    if not (s[0].isalpha() or s[0] == "_"):
        return False
    return all(c.isalnum() or c == "_" for c in s)


class LuaApi:
    def __init__(self, path: str):
        self.pe = PE(path)
        self.entries: list[tuple[int, int, str]] = []  # (table slot, fn, name)
        self.tables: list[tuple[int, list[tuple[int, str]]]] = []  # (va, [(fn, name)])

    def _read_name(self, va: int) -> str | None:
        s = self.pe.cstr(va)
        if s is None or not is_identifier(s):
            return None
        return s

    def scan(self) -> None:
        found: list[tuple[int, int, str]] = []  # (slot va, fn, name)
        for sec, _start, _vsize, roff, rsize in self.pe.sections:
            if sec not in (".rdata", ".data"):
                continue
            for off in range(roff, roff + rsize - 8, 4):
                name_ptr, fn = struct.unpack_from("<II", self.pe.data, off)
                if not (TEXT_LO <= fn < TEXT_HI):
                    continue
                name = self._read_name(name_ptr)
                if name is None:
                    continue
                va = self.pe.va(off)
                if va is not None:
                    found.append((va, fn, name))

        # Group into contiguous runs of 8-byte slots.
        by_va = {va: (fn, name) for va, fn, name in found}
        self.entries = found
        run: list[tuple[int, str]] = []
        start = None
        prev = None
        for va in sorted(by_va):
            if prev is not None and va == prev + 8:
                run.append(by_va[va])
            else:
                if len(run) >= 3:
                    self.tables.append((start, run))
                run = [by_va[va]]
                start = va
            prev = va
        if len(run) >= 3:
            self.tables.append((start, run))

    # ---------------------------------------------------------------- emit
    def rows(self) -> list[tuple[str, str, str, str, str, str]]:
        """Rows for functions.tsv: address, name, status, signature, reimpl, notes."""
        # The same C function can be registered under several Lua names; keep the first and
        # list the rest, since functions.tsv is keyed by address.
        names: dict[int, list[str]] = {}
        table_of: dict[int, list[int]] = {}
        for base, entries in self.tables:
            for fn, name in entries:
                names.setdefault(fn, [])
                if name not in names[fn]:
                    names[fn].append(name)
                table_of.setdefault(fn, []).append(base)
        out = []
        for fn in sorted(names):
            ns = names[fn]
            name = f"Script_{ns[0]}"
            note = f'Lua registration entry "{ns[0]}"'
            if len(ns) > 1:
                note += f'; also registered as {", ".join(chr(34)+n+chr(34) for n in ns[1:])}'
            note += f"; table {table_of[fn][0]:#010x}"
            out.append((f"0x{fn:08X}", name, "named",
                        "void __cdecl(void* L)", "", note))
        return out

    def summary(self) -> str:
        total = sum(len(e) for _b, e in self.tables)
        uniq = len({fn for _b, e in self.tables for fn, _n in e})
        return f"{len(self.tables)} tables, {total} entries, {uniq} distinct functions"


def write_doc(path: str, api: LuaApi) -> None:
    # Measured split, not guessed: Lua's own base/math/string/bit/coroutine tables live in
    # .rdata, Blizzard's API tables live in .data.
    def section_of(base: int) -> str:
        for sec, start, vsize, _roff, _rsize in api.pe.sections:
            if start <= base < start + vsize:
                return sec
        return "?"

    stdlib = [(b, e) for b, e in api.tables if section_of(b) == ".rdata"]
    game = [(b, e) for b, e in api.tables if section_of(b) != ".rdata"]
    shared: dict[int, list[str]] = {}
    for _b, entries in api.tables:
        for fn, n in entries:
            shared.setdefault(fn, []).append(n)
    stubs = sorted(((fn, ns) for fn, ns in shared.items() if len(ns) > 3),
                   key=lambda t: -len(t[1]))

    lines = [
        "# Lua API (original client)", "",
        "Generated by `re/scripts/extract_lua_api.py` from `Wow.exe` (12340). " + api.summary() + ".",
        "",
        "Blizzard registers Lua C functions from static arrays of",
        "`{ const char* name; lua_CFunction fn; }` (8 bytes per entry, null-terminated). The scan",
        "looks for any aligned (string pointer, `.text` pointer) pair and keeps contiguous runs of",
        "three or more, so this finds **every** table rather than only the ones already known.",
        "",
        f"- **{len(game)} Blizzard API tables** in `.data` ({sum(len(e) for _b, e in game)} entries).",
        f"- **{len(stdlib)} Lua 5.1 standard-library tables** in `.rdata`"
        f" ({sum(len(e) for _b, e in stdlib)} entries): base, `math`, `string`, `bit`, `coroutine`,",
        "  `os`, `io`, `debug`. These are Lua's own, not WoW's — but the `bit` library is one of",
        "  Blizzard's additions to Lua, which is what T-0040 needs to know.",
        "",
        "Every entry is `named` in `re/symbols/functions.tsv` as `Script_<LuaName>`: the",
        "registration table *is* the evidence. Where one C function answers to several Lua names,",
        "the first name wins and the aliases are listed in the notes column.", "",
    ]
    if stubs:
        lines += ["## Functions registered under several names", "",
                  "Worth knowing: a single C function can answer to many Lua names, so these are",
                  "shared implementations rather than a parsing mistake.", "",
                  "| function | names |", "|---|---|"]
        for fn, ns in stubs[:12]:
            lines.append(f"| `{fn:#010x}` | {len(ns)}: " + ", ".join(f"`{n}`" for n in sorted(ns)[:6])
                         + ("..." if len(ns) > 6 else "") + " |")
        lines.append("")
    for title, group in (("Blizzard API tables (.data)", game), ("Lua standard library (.rdata)", stdlib)):
        lines += [f"## {title}", ""]
        for base, entries in sorted(group, key=lambda t: -len(t[1])):
            lines += [f"### `{base:#010x}` ({len(entries)} entries)", "",
                      "| Lua name | function |", "|---|---|"]
            lines += [f"| `{n}` | `{fn:#010x}` |" for fn, n in entries]
            lines.append("")
    lines += [
        "## Other notes", "",
        "`FrameScript_Execute(code, chunkName, taint)` @ `0x00819210` runs a Lua string on the UI state",
        "(`0x00D3F78C`). The hook's command channel uses it (docs/re/hook.md).", "",
    ]
    with open(path, "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--exe", default=os.environ.get("OPENWOW_EXE", DEFAULT_EXE))
    ap.add_argument("--tsv", help="merge rows into this functions.tsv")
    ap.add_argument("--doc", help="write the API listing here")
    ap.add_argument("--list", action="store_true")
    args = ap.parse_args()

    api = LuaApi(args.exe)
    api.scan()
    print(api.summary(), file=sys.stderr)
    if args.tsv:
        print(f"merged {merge_tsv(args.tsv, api.rows())} new rows into {args.tsv}", file=sys.stderr)
    if args.doc:
        write_doc(args.doc, api)
        print(f"wrote {args.doc}", file=sys.stderr)
    if args.list:
        for base, entries in api.tables:
            print(f"table {base:#010x}: {len(entries)} entries, e.g. {entries[0][1]} -> {entries[0][0]:#010x}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())