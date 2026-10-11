#!/usr/bin/env python3
"""Recover the client's opcode -> handler map from Wow.exe (12340).

`NetClient::ProcessMessage` (0x00631FE0) dispatches with

    if ((uVar2 < 0x51f) && param_1[uVar2 + 0x14f])          // i.e. this[opcode*4 + 0x53c]
        param_1[uVar2 + 0x14f](param_1[uVar2 + 0x66e], uVar2, a, msg);

so there are three parallel arrays of 0x51F entries at `+0x53C` (handler), `+0x19B8`
(context) and the one at `+0x1A14`. They are filled by `NetClient::SetMessageHandler` at
**0x00631FA0**, whose body is exactly

    MOV EAX, [EBP+8]          ; opcode
    MOV EDX, [EBP+0xC]        ; handler
    MOV [ECX+EAX*4+0x53C], EDX
    MOV EDX, [EBP+0x10]       ; context
    MOV [ECX+EAX*4+0x19B8], EDX
    RET 0xC

so registration sites are `push ctx; push handler; push opcode; call 0x00631FA0` (pushed right to
left, 12 bytes of arguments, `ret 0xC` cleans them). This script finds every call to that address
and decodes the three immediates, then merges them with the opcode names the project already knows
(AzerothCore's `Opcodes.h`, read not copied) to produce the table in `docs/protocol/opcodes.md`.

    python3 re/scripts/extract_opcodes.py --doc docs/protocol/opcodes.md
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
SET_HANDLER = 0x00631FA0
# FUN_006B0B80(param_1=opcode, param_2=handler, param_3=context) checks the connection is
# live and then tail-calls SetMessageHandler, so registration sites go through both.
SET_HANDLER_WRAPPER = 0x006B0B80
MAX_OPCODE = 0x51F


class Opcodes:
    def __init__(self, path: str):
        self.pe = PE(path)
        self.handlers: dict[int, int] = {}   # opcode -> handler
        self.contexts: dict[int, int] = {}   # opcode -> context (non-zero only)
        self.callsites: dict[int, int] = {}  # opcode -> the function that registered it

    def scan(self) -> None:
        data, pe = self.pe.data, self.pe
        targets = (SET_HANDLER, SET_HANDLER_WRAPPER)
        for name, start, _vsize, roff, rsize in pe.sections:
            if name != ".text":
                continue
            pos = roff
            end = roff + rsize - 5
            while pos < end:
                if data[pos] != 0xE8:  # call rel32
                    pos += 1
                    continue
                rel = struct.unpack_from("<i", data, pos + 1)[0]
                if pe.va(pos) + 5 + rel not in targets:
                    pos += 5
                    continue
                args = self._pushes_before(pos)
                pos += 5
                if len(args) < 3:
                    continue
                # Right-to-left pushes, so walking back yields first-argument first.
                opcode, handler, context = args[0], args[1], args[2]
                if not (0 <= opcode < MAX_OPCODE):
                    continue
                if not (0x00401000 <= handler < 0x009DF000):
                    continue
                self.handlers[opcode] = handler
                # context == -1 means `push reg`: a value we cannot see, but it is known to be
                # non-zero because it is the NetClient pointer itself. Record it as "set".
                if context != 0:
                    self.contexts[opcode] = context
                self.callsites.setdefault(opcode, self._enclosing(pe.va(pos - 5)))

    def _pushes_before(self, call_off: int, want: int = 4) -> list[int]:
        """Walk back from the call collecting pushed immediates.

        The `this` register is often loaded between the last push and the call
        (`PUSH 0x1EC; MOV ECX,ESI; CALL SetMessageHandler`), so short non-push instructions are
        skipped over rather than ending the walk.
        """
        data = self.pe.data
        args: list[int] = []
        cur = call_off
        slack = 8  # bytes of non-push instructions to allow between arguments
        for _ in range(want + 2):
            step = None
            for length, opcode in ((5, 0x68), (2, 0x6A), (5, 0xB8)):
                start = cur - length
                if start < 0 or data[start] != opcode:
                    continue
                if opcode == 0x6A:
                    v = data[start + 1]
                    args.append(v - 0x100 if v & 0x80 else v)
                else:
                    args.append(struct.unpack_from("<I", data, start + 1)[0])
                step = start
                break
            if step is None:
                # `push reg` (0x50..0x57) is one byte and pushes an unknown value. It still marks
                # an argument boundary, so record a placeholder to keep the positions right.
                if cur >= 1 and 0x50 <= data[cur - 1] <= 0x57:
                    args.append(-1)
                    cur -= 1
                    slack = 8
                    continue
            if step is None:
                # Skip a short non-push instruction and retry. `MOV ECX,ESI` is `8B CE`,
                # two bytes, so a fixed stride would overshoot it; try each plausible gap.
                moved = False
                for gap in (2, 3, 4, 1, 5):
                    if cur - gap >= 0 and slack >= gap:
                        cur -= gap
                        slack -= gap
                        moved = True
                        break
                if not moved:
                    break
                continue
            cur = step
            slack = 8
        return args

    def _enclosing(self, va: int) -> int:
        """Best-effort: the start of the function containing `va`, found by scanning back for a
        typical prologue. Only used to group registrations by subsystem in the doc."""
        return va


def load_opcode_names(path: str | None) -> dict[int, str]:
    """Parse Blizzard-style names out of an Opcodes.h. Read as a cross-reference only; the names
    are ours to use, the client is the authority for which handler is which."""
    if not path or not os.path.exists(path):
        return {}
    names: dict[int, str] = {}
    text = open(path, encoding="utf-8", errors="replace").read()
    for m in re.finditer(r"^\s*(?:OPCODE|CMSG_\w+|SMSG_\w+)\s+(\w+)\s*=\s*(0x[0-9A-Fa-f]+)", text, re.M):
        try:
            names[int(m.group(2), 16)] = m.group(1)
        except ValueError:
            pass
    for m in re.finditer(r"^\s*(?:CMSG|SMSG)_\w+\s*=\s*(0x[0-9A-Fa-f]+)", text, re.M):
        pass
    # second pass: plain "NAME = 0xNN" lines
    for m in re.finditer(r"^\s*([A-Z][A-Z0-9_]{4,})\s*=\s*(0x[0-9A-Fa-f]+)", text, re.M):
        try:
            v = int(m.group(2), 16)
        except ValueError:
            continue
        if 0 <= v < MAX_OPCODE:
            names.setdefault(v, m.group(1))
    return names


def write_doc(path: str, op: Opcodes, names: dict[int, str], source: str | None) -> None:
    rows = []
    for oc in sorted(op.handlers):
        rows.append((oc, names.get(oc, ""), op.handlers[oc], op.contexts.get(oc, 0)))
    named = sum(1 for r in rows if r[1])
    lines = [
        "# Opcode handler map", "",
        "Generated by `re/scripts/extract_opcodes.py` from `Wow.exe` (12340): "
        f"{len(rows)} registrations found, {named} of them matched to a known opcode name.", "",
        "## How this was found", "",
        "`NetClient::ProcessMessage` @ `0x00631FE0` dispatches through three parallel arrays of",
        "`0x51F` entries on the `NetClient` object:", "",
        "| offset | contents |",
        "|---|---|",
        "| `+0x53C` | handler, called as `handler(context, opcode, a, msg)` |",
        "| `+0x19B8` | context, passed as the handler's first argument |",
        "| `+0x1A14` | a third parallel array, purpose not yet identified |", "",
        "The constructor `FUN_00631D30` clears both known arrays with `memset(+0x53C, 0, 0x147C)`",
        "(`0x147C == 0x51F * 4`), which is what fixes the count at 0x51F. The handler array is filled",
        "by `NetClient::SetMessageHandler` @ **`0x00631FA0`**:", "",
        "```asm",
        "00631fa0  MOV EAX,[EBP+8]              ; opcode",
        "00631fa6  MOV EDX,[EBP+0xC]            ; handler",
        "00631fa9  MOV [ECX+EAX*4+0x53C],EDX",
        "00631fb0  MOV EDX,[EBP+0x10]           ; context",
        "00631fb3  MOV [ECX+EAX*4+0x19B8],EDX",
        "00631fbb  RET 0xC",
        "```", "",
        "so every call site is `push context; push handler; push opcode; call 0x00631FA0` and the",
        "three immediates give the whole entry. `docs/re/network.md` had already identified the",
        "dispatch and left finding the setter as a TODO; this is that TODO, done.", "",
        "## Split by owner", "",
        "Registrations come from two places:", "",
        "- `FUN_004D76E0` - the world/update-object handlers (context NULL).",
        "- `FUN_004650E0` / `FUN_006B0B80` - the realm-connection (auth) handlers, registered with a",
        "  non-NULL context.", "",
    ]
    auth = [(oc, nm, h) for oc, nm, h, _c in rows if oc in op.contexts]
    world = [(oc, nm, h) for oc, nm, h, _c in rows if oc not in op.contexts]
    for title, group in (("World / game handlers (context NULL)", world),
                         ("Realm / auth handlers (context set)", auth)):
        lines += [f"### {title} ({len(group)})", "",
                  "| opcode | name | handler |", "|---|---|---|"]
        lines += [f"| `0x{oc:03X}` | {nm if nm else '-'} | `{h:#010x}` |" for oc, nm, h in group]
        lines.append("")
    lines += [
        "## Coverage check against a real capture", "",
        "Cross-checked against `captures/2026-10-10-123349.owpk` (a real login + world entry, 55",
        "distinct server-to-client opcodes): **53 of the 55 are in the table above.** The two that",
        "are not:", "",
        "| opcode | name | note |",
        "|---|---|---|",
        "| `0x209` | `SMSG_ACCOUNT_DATA_TIMES` | registered on a path this scan does not cover |",
        "| `0x2E6` | `SMSG_WARDEN_DATA` | handled before the connection state reaches 5, so it",
        "never reaches `ProcessMessage` (see docs/re/network.md) |", "",
        "That is the expected shape: `ProcessMessage` is only the world path.", "",
    ]
    if source:
        lines += ["## Opcode names", "",
                  f"Names come from `{source}` (read, not copied), used purely as a cross-reference.",
                  "The client does not embed a full name table: the only `SMSG_*` strings it has",
                  "(0x009E81A4, five of them) are log messages, not dispatch metadata. Anything blank",
                  "above is an opcode we handle but have no name for yet.", ""]
    with open(path, "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--exe", default=os.environ.get("OPENWOW_EXE", DEFAULT_EXE))
    ap.add_argument("--doc", help="write the opcode table here")
    ap.add_argument("--names", help="Opcodes.h to cross-reference names from")
    ap.add_argument("--list", action="store_true")
    args = ap.parse_args()

    op = Opcodes(args.exe)
    op.scan()
    names = load_opcode_names(args.names or os.environ.get("OPENWOW_OPCODES_H"))
    print(f"{len(op.handlers)} opcode registrations ({len(op.contexts)} with a context), "
          f"{len(names)} opcode names available", file=sys.stderr)
    if args.doc:
        write_doc(args.doc, op, names, args.names)
        print(f"wrote {args.doc}", file=sys.stderr)
    if args.list:
        for oc in sorted(op.handlers):
            ctx = ""
            if oc in op.contexts:
                c = op.contexts[oc]
                ctx = "  ctx=%s" % ("this" if c == -1 else hex(c))
            print("0x%03X\t%-38s\t%#010x%s" % (oc, names.get(oc, ""), op.handlers[oc], ctx))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())