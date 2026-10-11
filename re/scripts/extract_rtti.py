#!/usr/bin/env python3
"""Extract MSVC RTTI type descriptors (and the few real vtables) from Wow.exe (12340).

Walk the structures the compiler emits:

    TypeDescriptor              { pVFTable, spare, char name[] }   name at +8, ".?AVFoo@@"
    CompleteObjectLocator (COL) { signature, offset, cdOffset,
                                   pTypeDescriptor, pClassHierarchyDescriptor, pSelf }
    ClassHierarchyDescriptor    { signature, attributes, numBaseClasses, pBaseClassArray }
    BaseClassDescriptor         { pTypeDescriptor, numContainedBases }

Every type descriptor starts with the same pVFTable (the CRT's type-descriptor vftable), which is a
strong filter: coincidental ".?AV" strings in unrelated data will not have it.

**What this binary actually contains** (measured, not assumed):
  - 566 type descriptors, almost all Blizzard's own class names.
  - Only ~7 of them have a Complete Object Locator, i.e. a real vtable. They are all CRT types
    (`type_info`, `std::exception`, `std::bad_alloc`, ...). `pSelf` is zero throughout, so COLs are
    matched structurally and vtables are found by back-reference (a vftable stores its COL at
    `vftable[-1]`) rather than by trusting pSelf.
  - So the game's classes keep their RTTI *names* but have no vtables to enumerate. The class list
    is still the point of this script; do not expect virtual functions from it.

Everything is read straight out of the binary; nothing is copied from another project.

    python3 re/scripts/extract_rtti.py --tsv re/symbols/globals.tsv --doc docs/re/classes.md
"""
from __future__ import annotations

import argparse
import os
import re
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from pe import PE  # noqa: E402

DEFAULT_EXE = "/mnt/big_media/Downloads/WarmaneLocal/Wow.exe"

KIND = {".?AV": "class", ".?AU": "struct", ".?AT": "union"}


def demangle(name: str) -> tuple[str, str] | None:
    """Turn an MSVC type-descriptor name into (C++ name, kind), or None if unhandled.

    '.?AVFoo@@' -> ('Foo', 'class'); nesting uses '@' separators innermost first, so
    '.?AVOuter@Inner@@' -> 'Outer::Inner'. Templates and function-pointer types contain '?'
    and are left alone rather than guessed at.
    """
    for prefix, kind in KIND.items():
        if not name.startswith(prefix):
            continue
        body = name[len(prefix):]
        if not body.endswith("@@"):
            return None
        body = body[:-2]
        if not body or "?" in body:
            return None
        parts = [p for p in body.split("@") if p]
        return ("::".join(reversed(parts)), kind) if parts else None
    return None


class Rtti:
    def __init__(self, path: str):
        self.pe = PE(path)
        self.type_descriptors: dict[int, tuple[str, tuple[str, str] | None]] = {}
        self.anchor = 0
        self._scan_type_descriptors()
        self.vtables: dict[int, dict] = {}  # vftable va -> info

    # ---------------------------------------------------------------- type descriptors
    def _scan_type_descriptors(self) -> None:
        data = self.pe.data
        anchor: int | None = None
        for m in re.finditer(rb"\.(\?AV|\?AU|\?AT)[A-Za-z0-9_@$?<>]+@@\x00", data):
            off = m.start() - 8  # pVFTable and spare precede the name
            if off < 0:
                continue
            name = m.group(0)[:-1].decode("ascii")
            vf = struct.unpack_from("<I", data, off)[0]
            if not (self.pe.image_base <= vf < self.pe.image_base + 0x1000000):
                continue
            if anchor is None:
                anchor = vf
            if vf != anchor:
                continue
            td = self.pe.va(off)
            if td is not None:
                self.type_descriptors[td] = (name, demangle(name))
        self.anchor = anchor or 0

    # ---------------------------------------------------------------- vtables
    def _find_vtables(self) -> None:
        """Locate vftables via their Complete Object Locator.

        A COL is a 24-byte record whose +12 field is a known type descriptor. It does not need
        signature==0 or a valid pSelf (both unreliable here); a vftable pointing back at it is
        what confirms it.
        """
        data = self.pe.data
        cols: dict[int, tuple[int, int, int]] = {}  # col va -> (offset, td, chd)
        for name, _start, _vsize, roff, rsize in self.pe.sections:
            if name == ".text":
                continue
            for off in range(roff, roff + rsize - 24, 4):
                _sig, col_off, cd, td, chd, _self = struct.unpack_from("<6I", data, off)
                if td not in self.type_descriptors or cd >= 0x1000:
                    continue
                if not (self.pe.image_base <= chd < self.pe.image_base + 0x1000000):
                    continue
                va = self.pe.va(off)
                if va is not None:
                    cols[va] = (col_off, td, chd)

        for col_va, (col_off, td, _chd) in cols.items():
            needle = struct.pack("<I", col_va)
            pos = 0
            while True:
                i = data.find(needle, pos)
                if i < 0:
                    break
                pos = i + 4
                ref = self.pe.va(i)
                if ref is None:
                    continue
                vt = ref + 4  # the COL sits at vftable[-1]
                first = self.pe.u32(vt)
                # A real vftable starts with a function pointer. Deliberately *not* checking
                # vt == col_va + col_off: the offset field does not describe that distance in
                # this build (it is 0 for every COL here, yet the vftables live elsewhere).
                if not (self.pe.image_base + 0x1000 <= first < self.pe.image_base + 0xE00000):
                    continue
                funcs: list[int] = []
                for k in range(512):
                    f = self.pe.u32(vt + k * 4)
                    if not (self.pe.image_base + 0x1000 <= f < self.pe.image_base + 0xE00000):
                        break
                    funcs.append(f)
                if not funcs:
                    continue
                info = self.type_descriptors[td]
                demangled = info[1]
                self.vtables[vt] = {
                    "vtable": vt, "col": col_va, "type_descriptor": td,
                    "name": demangled[0] if demangled else info[0],
                    "raw": info[0], "bases": self._base_classes(_chd), "functions": funcs,
                }

    def _base_classes(self, chd_va: int) -> list[str]:
        out: list[str] = []
        chd_off = self.pe.offset(chd_va)
        if chd_off is None:
            return out
        sig, _attrs, count = struct.unpack_from("<3I", self.pe.data, chd_off)
        if sig != 0 or not (1 <= count <= 64):
            return out
        arr_va = struct.unpack_from("<I", self.pe.data, chd_off + 12)[0]
        arr_off = self.pe.offset(arr_va)
        if arr_off is None:
            return out
        for i in range(count):
            td, contained = struct.unpack_from("<2I", self.pe.data, arr_off + i * 8)
            info = self.type_descriptors.get(td)
            if info is None:
                continue
            name = info[1][0] if info[1] else info[0]
            out.append(name if contained == 1 else f"{name}[{contained}]")
        return out

    def build(self) -> None:
        self._find_vtables()

    # ---------------------------------------------------------------- emit
    def rows(self) -> list[tuple[str, str, str, str, str]]:
        """Rows for globals.tsv: address, name, status, type, notes."""
        out: list[tuple[str, str, str, str, str]] = []
        vt_owner = {c["type_descriptor"]: vt for vt, c in self.vtables.items()}
        for td in sorted(self.type_descriptors):
            raw, demangled = self.type_descriptors[td]
            if demangled:
                name, kind = demangled
                status = "named"
                note = f"RTTI type descriptor {raw}"
                vt = vt_owner.get(td)
                if vt:
                    c = self.vtables[vt]
                    note += f"; vtable {c['vtable']:#010x} with {len(c['functions'])} virtual functions"
                    if c["bases"]:
                        note += "; derives " + ", ".join(c["bases"])
                out.append((f"0x{td:08X}", f"typeid_{name.replace('::', '_')}", status,
                            f"{kind} TypeDescriptor", note))
            else:
                # Template and function-pointer types: keep the mangled name verbatim.
                out.append((f"0x{td:08X}", f"typeid_{raw.lstrip('.')}", "named",
                            "TypeDescriptor", f"RTTI type descriptor {raw} (not demangled)"))
        for vt in sorted(self.vtables):
            c = self.vtables[vt]
            note = f"vftable for {c['raw']}, COL {c['col']:#010x}"
            if c["bases"]:
                note += "; derives " + ", ".join(c["bases"])
            out.append((f"0x{vt:08X}", f"vtable_{c['name'].replace('::', '_')}", "named", "void*[]",
                        note + f"; {len(c['functions'])} virtual functions"))
        return out

    def summary(self) -> str:
        named = sum(1 for v in self.type_descriptors.values() if v[1])
        slots = sum(len(c["functions"]) for c in self.vtables.values())
        return (f"{len(self.type_descriptors)} type descriptors ({named} demangled), "
                f"{len(self.vtables)} vtables, {slots} virtual function slots")


def merge_tsv(path: str, rows: list[tuple[str, ...]]) -> int:
    """Merge rows into a TSV keyed by address, keeping the file sorted by address."""
    existing: list[str] = []
    if os.path.exists(path):
        with open(path, encoding="utf-8") as f:
            existing = [ln.rstrip("\n") for ln in f if ln.strip()]
    header = existing[0] if existing else "address\tname\tstatus\ttype\tnotes"
    body = existing[1:] if existing else []
    by_addr = {ln.split("\t")[0]: ln for ln in body}
    added = 0
    for row in rows:
        if row[0] not in by_addr:
            added += 1
        by_addr[row[0]] = "\t".join(row)
    merged = [header] + [by_addr[a] for a in sorted(by_addr, key=lambda x: int(x, 16))]
    with open(path, "w", encoding="utf-8") as f:
        f.write("\n".join(merged) + "\n")
    return added


def write_doc(path: str, r: Rtti) -> None:
    named = sorted((v[1][0], k) for k, v in r.type_descriptors.items() if v[1])
    other = sorted(v[0] for v in r.type_descriptors.values() if not v[1])
    lines = [
        "# Class names recovered from RTTI", "",
        "Generated by `re/scripts/extract_rtti.py` from `Wow.exe` (12340). " + r.summary() + ".",
        "",
        "These are Blizzard's own names, straight out of the compiler's type descriptors, so the",
        "`named` status in `re/symbols/globals.tsv` is justified. Nothing here is copied from another",
        "project.", "",
        "## What is and is not there", "",
        f"- **{len(named)} classes** with usable names.",
        f"- **{len(r.vtables)} vtables.** Only the CRT types have one, so this does *not* give us the",
        "  game's virtual function tables; it gives us the class names. Virtual functions have to come",
        "  from somewhere else (assert strings, Lua registration tables, Ghidra analysis).",
        "- `pSelf` is zero in every Complete Object Locator in this build, so COLs are matched",
        "  structurally and vftables are found by back-reference instead.", "",
        "## Classes", "",
        "| type descriptor | class |",
        "|---|---|",
    ]
    lines += [f"| `{va:#010x}` | `{name}` |" for name, va in named]
    if other:
        lines += ["", "## Not demangled (templates and function-pointer types)", "",
                  "Kept verbatim rather than guessed at.", ""]
        lines += [f"- `{va}` `{n}`" for va, n in other] if False else \
                 [f"- `{n}`" for n in other]
    with open(path, "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--exe", default=os.environ.get("OPENWOW_EXE", DEFAULT_EXE))
    ap.add_argument("--tsv", help="merge rows into this globals.tsv")
    ap.add_argument("--doc", help="write the class list here")
    ap.add_argument("--list", action="store_true", help="print every class name")
    args = ap.parse_args()

    r = Rtti(args.exe)
    r.build()
    print(r.summary(), file=sys.stderr)
    if args.tsv:
        print(f"merged {merge_tsv(args.tsv, r.rows())} new rows into {args.tsv}", file=sys.stderr)
    if args.doc:
        write_doc(args.doc, r)
        print(f"wrote {args.doc}", file=sys.stderr)
    if args.list:
        for va, (raw, d) in sorted(r.type_descriptors.items(), key=lambda kv: kv[1][1][0] if kv[1][1] else raw):
            print(f"0x{va:08X}\t{d[0] if d else raw}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())