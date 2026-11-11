#!/usr/bin/env python3
"""Print the positions in a capture's client-sent movement packets (T-0079).

    owtool pkt dump CAPTURE.owpk --hex | tools/pkt_moves.py [--from SECONDS] [--to SECONDS] [--received]

With --received, the S>C ones instead: the other players' movement, with the mover's GUID (T-0371).
One line per C>S MSG_MOVE_* packet: time, opcode name, x, y, z and the movement flags (0x1 forward,
0x1000 falling). The payload is a packed GUID, then flags (u32), flags2 (u16), time (u32) and
x, y, z, orientation (docs/protocol/movement.md). This is how the original client's path is compared
with openwow's `-v` "player at" lines (docs/re/collision.md).
"""
import argparse, re, struct, sys

HEADER = re.compile(r"\s+([\d.]+)s (C>S|S>C) 0x[0-9A-F]+ (MSG_MOVE_\w+)")
HEX_ROW = re.compile(r"\s+[0-9a-f]{4}  ((?:[0-9a-f]{2} ?)+)")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--from", dest="start", type=float, default=0.0)
    ap.add_argument("--to", dest="end", type=float, default=float("inf"))
    ap.add_argument("--received", action="store_true", help="the S>C packets (other movers) instead")
    args = ap.parse_args()
    direction = "S>C" if args.received else "C>S"
    lines = sys.stdin.read().split("\n")
    for i, line in enumerate(lines):
        m = HEADER.match(line)
        if not m or m.group(2) != direction or not args.start <= float(m.group(1)) <= args.end:
            continue
        payload = b""
        for row in lines[i + 1:]:
            hex_row = HEX_ROW.match(row)
            if not hex_row:
                break
            payload += bytes.fromhex(hex_row.group(1).replace(" ", ""))
        if not payload:
            continue
        at = 1 + bin(payload[0]).count("1")  # packed GUID: a mask byte, then one byte per set bit
        guid = 0
        for bit, byte in zip((b for b in range(8) if payload[0] >> b & 1), payload[1:at]):
            guid |= byte << (8 * bit)
        if len(payload) < at + 26:
            continue
        flags = struct.unpack_from("<I", payload, at)[0]
        x, y, z, _ = struct.unpack_from("<4f", payload, at + 10)
        mover = f" {guid:#x}" if args.received else ""
        print(f"{m.group(1):>9} {m.group(3):<26} {x:9.2f} {y:8.2f} {z:7.2f} flags={flags:#x}{mover}")


if __name__ == "__main__":
    main()
