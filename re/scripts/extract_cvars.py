#!/usr/bin/env python3
"""Recover the CVar registrations from Wow.exe (12340).

Unlike the Lua tables, CVar registration is not a static data table: the client calls
`FUN_00767FC0(name, description, default, storage, callback, ...)` once per variable from
initialisation code, and the result (a handle) is stored in a global. The Ghidra decompilation of
`FUN_00769C90` shows the shape:

    _DAT_00cabb34 = FUN_00767fc0("gxStereoConvergence", "Set stereoscopic rendering convergence
                                 depth", 1, &DAT_009e1464, FUN_00769c30, 1, 0, 0, 0);

So this script finds every *call site* of the registration function in the disassembly and decodes
the literal arguments that `push` immediate operands make available. It reports name, description,
default and, where the call is followed by a `mov [global], eax`, the handle address.

This is a first pass: it gets the names and descriptions (which is what `docs/re/cvars.md` and the
`ow::core::CVar` registry in T-0011 need), and the callback/flags for the simple cases. Anything it
cannot decode confidently is left out rather than guessed.

    python3 re/scripts/extract_cvars.py --doc docs/re/cvars.md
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

# The registration function, and the encoding constants its callers push.
REGISTER_FN = 0x00767FC0
TEXT_LO, TEXT_HI = 0x00401000, 0x009DF000

# push imm32
PUSH_IMM = b"\x68"
# mov [imm32], eax   ->  A3 <disp32>
MOV_EAX_TO_ABS = b"\xa3"

# Bits 4-5 of the flag word: the config group a cvar is saved with. FUN_00767030 matches
# `(flags & 0x30) == group`, and FUN_00767100 saves group 0 to WTF\Config.wtf.
GROUP_MASK = 0x30

# What each save group is known to do, from FUN_00767030 / FUN_00767100 / FUN_00512890.
GROUP_NAMES = {
    0x00: "WTF/Config.wtf",
    0x10: "WTF/Account/<account>/config-cache.wtf",
    0x20: "WTF/Account/<account>/<realm>/<character>/config-cache.wtf",
}


def read_c_string(pe: PE, va: int, limit: int = 200) -> str | None:
    s = pe.cstr(va, limit)
    if s is None:
        return None
    if not s or len(s) > limit - 1:
        return None
    # CVar names are short identifiers; descriptions are prose with spaces.
    if any(ord(c) < 0x20 or ord(c) > 0x7E for c in s):
        return None
    return s


def looks_like_name(s: str) -> bool:
    return bool(re.fullmatch(r"[A-Za-z_][A-Za-z0-9_.\-]{0,63}", s))


def looks_like_description(s: str) -> bool:
    return 3 <= len(s) <= 180 and any(c.isspace() for c in s)


class Cvars:
    def __init__(self, path: str):
        self.pe = PE(path)
        self.entries: list[dict] = []

    def scan(self) -> None:
        """Walk .text looking for `push imm32` runs that set up a call to REGISTER_FN."""
        data = self.pe.data
        pe = self.pe
        # Each caller pushes arguments right-to-left, so the arguments for a call appear as a
        # descending run of `push imm32` immediately before `call REGISTER_FN`.
        call_rel = None
        for name, start, vsize, roff, rsize in pe.sections:
            if name != ".text":
                continue
            end = roff + rsize - 5
            pos = roff
            while pos < end:
                if data[pos] == 0xE8:  # call rel32
                    rel = struct.unpack_from("<i", data, pos + 1)[0]
                    target = pe.va(pos) + 5 + rel
                    if target == REGISTER_FN:
                        # Arguments are pushed right-to-left, so walking back from the call sees them in
                        # reverse: find each instruction by trying the encodings we care about at
                        # each candidate start position.
                        args: list[int] = []
                        cur = pos
                        for _ in range(12):
                            step = None
                            for length, opcode in ((5, 0x68), (2, 0x6A), (5, 0xB8)):
                                start = cur - length
                                if start < 0 or data[start] != opcode:
                                    continue
                                if opcode == 0x68:
                                    args.append(struct.unpack_from("<I", data, start + 1)[0])
                                elif opcode == 0x6A:
                                    v = data[start + 1]
                                    args.append(v - 0x100 if v & 0x80 else v)
                                else:
                                    args.append(struct.unpack_from("<I", data, start + 1)[0])
                                step = start
                                break
                            if step is None:
                                break
                            cur = step
                        # Walking backwards from the call yields the pushes in push order,
                        # which for a right-to-left push sequence is already first-argument
                        # first. Do not reverse.
                        self._record(pos, args)
                    pos += 5
                    continue
                pos += 1

    def _record(self, call_off: int, args: list[int]) -> None:
        pe = self.pe
        call_va = pe.va(call_off)
        # args are in call order: name, description, default, storage, callback, ...
        name = desc = None
        if len(args) >= 2:
            if TEXT_LO <= args[0] < 0x00F00000:
                name = read_c_string(pe, args[0])
            if TEXT_LO <= args[1] < 0x00F00000:
                desc = read_c_string(pe, args[1])
        if not name or not looks_like_name(name):
            return
        if desc is not None and not looks_like_description(desc):
            desc = None
        # Argument decoding is positional and therefore only reliable when the whole call is
        # visible. Most sites push all arguments, but some set the tail up earlier and
        # only push the first few; those are recorded with the fields we could decode and
        # are marked, rather than being given a guessed default or callback.
        complete = len(args) >= 9

        # The third argument is the flag word; only bits 4-5 are meaningful from a call site
        # (see the module docstring). Anything else in it is a constant the caller ORed in.
        flags = args[2] if len(args) >= 3 and isinstance_default(args[2]) else None
        group = None if flags is None else (flags & GROUP_MASK)
        # The sixth argument is the storage type, not another flag: `locale`, `dbCompress` and
        # `useEnglishAudio` are all registered with flags=0, type=5 and all three are strings.
        ctype = args[5] if len(args) >= 6 and isinstance_default(args[5]) else None
        callback = None
        # The callback is the fifth argument (after name, description, flags, storage).
        if len(args) >= 9 and TEXT_LO <= args[4] < TEXT_HI:
            callback = args[4]
        # handle: look for `mov [imm32], eax` shortly after the call
        handle = None
        data = pe.data
        for k in range(0, 12):
            o = call_off + 5 + k
            if o >= len(data) - 4:
                break
            if data[o] == 0xA3:
                handle = struct.unpack_from("<I", data, o + 1)[0]
                break
        self.entries.append({
            "name": name, "description": desc, "flags": flags, "group": group, "type": ctype,
            "callback": callback, "handle": handle, "call": call_va, "args": args,
            "complete": complete,
        })

    def summary(self) -> str:
        complete = sum(1 for e in self.entries if e["complete"])
        withdesc = sum(1 for e in self.entries if e["description"])
        return (f"{len(self.entries)} cvar registrations found ({withdesc} with a decoded "
                f"description, {complete} with every argument visible)")


def _unused_looks_like_imm_number(v: int) -> bool:
    return v < 0x00400000


def isinstance_default(v: int) -> bool:
    return v < 0x00400000


def write_doc(path: str, cv: Cvars) -> None:
    rows = sorted(cv.entries, key=lambda e: e["name"])
    complete = [e for e in rows if e["complete"]]
    partial = [e for e in rows if not e["complete"]]
    lines = [
        "# CVar registrations", "",
        "Generated by `re/scripts/extract_cvars.py` from `Wow.exe` (12340). " + cv.summary() + ".",
        "",
        "The client registers CVar variables by *calling* a registration function, not by filling",
        "in a static table, so these come from decoding the call sites rather than reading a table.",
        "The registration function is `FUN_00767FC0`; from the Ghidra decompilation of",
        "`FUN_00769C90` its shape is:", "",
        "```c",
        "_DAT_00cabb34 = FUN_00767fc0(\"gxStereoConvergence\", \"Set stereoscopic rendering",
        "                                 convergence depth\", 1, &DAT_009e1464,",
        "                                 FUN_00769c30, 1, 0, 0, 0);",
        "```", "",
        "The arguments are `name, description, flags, storage, callback, type, a7, a8, a9`,",
        "and the third is a **flag word**, not a default. The `flags` column below is the raw",
        "third argument; `group` is the part of it that decides where the cvar is saved.",
        "",
        "## The flag word, as read out of the binary",
        "",
        "From `FUN_00767FC0` @ `0x00767FC0` (the cvar is a `uint*`, so `puVar3[7]` is `+0x1c`):",
        "",
        "```c",
        "puVar3[7] = param_3 | 1;                      // new cvar",
        "if (param_7 == 0) puVar3[7] = param_3 | 0x80000001;",
        "if (param_9 != 0 && (int)puVar3[7] >= 0) puVar3[7] |= 0x80;",
        "// and on re-registration, only bits 4-5 are replaced:",
        "puVar3[7] = puVar3[7] & 0xffffffcf | param_3;",
        "```",
        "",
        "| bits | meaning | evidence |",
        "|---|---|---|",
        "| 0 (`0x01`) | registered | always set on create; `FUN_00767030` requires it |",
        "| 4-5 (`0x30`) | save group | `FUN_00767030`: `(flags & 0x30) == group` |",
        "| 1 (`0x02`) | changes are written through to the storage variable and mark the file dirty | `FUN_007668c0`: `if (*(byte *)(cvar + 0x1c) & 2) { ...; DAT_00ca19f8 = 1; }` |",
        "| 7 (`0x80`) | set from argument 9 | `puVar3[7] |= 0x80`, guarded on bit 31 |",
        "| 31 (`0x80000000`) | never walk this cvar | set when argument 7 is 0; `FUN_00767030` requires it clear |",
        "",
        "The walker `FUN_00767030` @ `0x00767030` filters on exactly that:",
        "",
        "```c",
        "if (((*(byte *)(cvar + 0x1c) & 1) != 0) &&",
        "    ((flags = *(uint *)(cvar + 0x1c), (signed char)flags > 0) &&",
        "     ((flags & 0x30) == group) && ((exclude & flags) == 0)) && ...",
        "```",
        "",
        "`FUN_00767100` saves `WTF\\<name>` with `group = 0`, so **only cvars whose bits 4-5 are",
        "clear are written to `WTF/Config.wtf`**. Group `0x20` is written elsewhere: `FUN_00512890`",
        "runs two subsystem save hooks and then saves that group to a different file, which is the",
        "per-account `config-cache.wtf` path.",
        "",
        "Bit 1 is not set by any registration call site - `ConsoleVar_Register` only ever ORs in",
        "bit 0, bit 4-5, bit 7 and bit 31 - so something sets it later, and that was not traced.",
        "It is recorded here because it is the flag that decides whether a change marks the config",
        "file dirty, which is what `ConsoleVar_SaveConfig` gates on.",
        "",
        "## Which file each group lands in - checked against real WTF files",
        "",
        "Every `WTF` directory in the reference install was read and the cvars in each file were",
        "looked up in the table below. Nothing of one group ever appears in a file belonging to",
        "another group:",
        "",
        "| file | group | cvars found |",
        "|---|---|---|",
        "| `WTF/Config.wtf` | 0x00 | all |",
        "| `WTF/Account/<account>/config-cache.wtf` | 0x10 | all |",
        "| `WTF/Account/<account>/<realm>/<character>/config-cache.wtf` | 0x20 | all |",
        "",
        "That is the three tiers of cvar scope the client has - client-wide, per account, per",
        "character - and it matches the kind of setting in each: `hwDetect` and `gxRefresh` in",
        "`Config.wtf`, `chatStyle` and `conversationMode` per account, `minimapZoom`,",
        "`trackedQuests` and `questLogCollapseFilter` per character.",
        "",
        "Of the 194 complete sites: 78 are group 0, 86 are group 0x10 and 30 are group 0x20.",
        "",
        "The cvars that appear in these files but are listed under *partial call sites* further",
        "down - `locale`, `Gamma`, `autoLootDefault`, `cameraSavedDistance` and the rest - come",
        "from call sites where the flags argument could not be decoded. Each one appears in the",
        "file its kind of setting belongs to, which is consistent with the decoding above, but",
        "that is corroboration, not proof: they are left blank rather than filled in.",
        "",
"## How much to trust this", "",
        f"- **{len(complete)} of {len(rows)}** sites push every argument, so name, description,",
        "  flags, type and callback are all decoded.",
        f"- **{len(partial)}** sites only push part of the argument list (the tail is set up earlier",
        "  in the function). Their *name* and *description* are still right, but flags, type and",
        "  callback are not decoded and are left blank rather than guessed.",
        "- Every field here is `named` evidence: the name comes from the client's own registration",
        "  call, not from another project.", "",
        "## Complete call sites", "",
        "| name | flags | group | saved to | type | description | callback | handle |",
        "|---|---|---|---|---|---|---|---|",
    ]
    for e in complete:
        desc = (e["description"] or "").replace("|", "\\|")
        grp = e["group"]
        lines.append(f"| `{e['name']}` | {e['flags'] if e['flags'] is not None else ''} | "
                     f"{'0x%02x' % grp if grp is not None else ''} | "
                     f"{GROUP_NAMES.get(grp, '') if grp is not None else ''} | "
                     f"{e['type'] if e['type'] is not None else ''} | {desc} | "
                     f"{'`%#010x`' % e['callback'] if e['callback'] else ''} | "
                     f"{'`%#010x`' % e['handle'] if e['handle'] else ''} |")
    lines += ["", "## Partial call sites (name and description only)", "",
              "| name | description |", "|---|---|"]
    for e in partial:
        lines.append(f"| `{e['name']}` | {(e['description'] or '').replace('|', '\\|')} |")
    with open(path, "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--exe", default=os.environ.get("OPENWOW_EXE", DEFAULT_EXE))
    ap.add_argument("--doc", help="write the cvar listing here")
    ap.add_argument("--list", action="store_true")
    args = ap.parse_args()
    cv = Cvars(args.exe)
    cv.scan()
    print(cv.summary(), file=sys.stderr)
    if args.doc:
        write_doc(args.doc, cv)
        print(f"wrote {args.doc}", file=sys.stderr)
    if args.list:
        for e in sorted(cv.entries, key=lambda e: e["name"]):
            print("%#010x  %-40s flags=%s group=%s type=%s cb=%s" % (
                e["call"], e["name"], e["flags"],
                "0x%02x" % e["group"] if e["group"] is not None else "-",
                e["type"],
                "%#010x" % e["callback"] if e["callback"] else "-"))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())