#!/usr/bin/env python3
"""Summarise gcov's per-function coverage of src/ after a test run (tools/coverage.sh runs this).

    coverage_report.py BUILD_DIR [--module NAME] [--min-lines N] [--uncovered]

Prints, per module (src/<module>), how many functions and lines the tests ran, then each source file's
functions that never ran (at least --min-lines long), with their line ranges. Writes the raw data to
BUILD_DIR/coverage.json. Header-only functions count where they are defined.
"""
import argparse, collections, json, os, subprocess, sys

def gcov_json(build, gcno_files, src_root):
    """Runs gcov in JSON mode over the .gcda files and yields its per-file records under src/."""
    for i in range(0, len(gcno_files), 64):
        batch = gcno_files[i:i + 64]
        out = subprocess.run(["gcov", "--json-format", "--stdout", "--demangled-names", *batch],
                             capture_output=True, text=True, cwd=build).stdout
        for line in out.splitlines():
            if not line.startswith("{"):
                continue
            for f in json.loads(line).get("files", []):
                path = os.path.realpath(os.path.join(build, f["file"]) if not os.path.isabs(f["file"]) else f["file"])
                if path.startswith(src_root + os.sep):
                    yield os.path.relpath(path, os.path.dirname(src_root)), f

def main(argv):
    ap = argparse.ArgumentParser()
    ap.add_argument("build")
    ap.add_argument("--module", help="only src/<module>")
    ap.add_argument("--min-lines", type=int, default=3, help="hide unrun functions shorter than this")
    ap.add_argument("--uncovered", action="store_true", help="list every unrun function, not just the summary")
    a = ap.parse_args(argv)
    build = os.path.realpath(a.build)
    src_root = os.path.realpath(os.path.join(build, "..", "..", "src"))
    # Every compiled unit (.gcno), so code the test binary never even links counts as unrun; gcov reads the
    # matching .gcda when the tests produced one.
    notes = [os.path.join(dp, n) for dp, _, ns in os.walk(build) for n in ns if n.endswith(".gcno")]
    if not any(n.endswith(".gcda") for _, _, ns in os.walk(build) for n in ns):
        sys.exit("coverage: no .gcda files - did the tests run in a coverage build?")

    # The same function is reported once per translation unit that inlines it: merge by (file, line, name).
    funcs = {}
    lines = collections.defaultdict(dict)
    for rel, f in gcov_json(build, notes, src_root):
        for fn in f.get("functions", []):
            key = (rel, fn["start_line"], fn.get("demangled_name", fn["name"]))
            cur = funcs.setdefault(key, {"file": rel, "name": key[2], "start": fn["start_line"],
                                         "end": fn["end_line"], "count": 0})
            cur["count"] += fn["execution_count"]
        for ln in f.get("lines", []):
            lines[rel][ln["line_number"]] = lines[rel].get(ln["line_number"], 0) + ln["count"]

    json.dump(sorted(funcs.values(), key=lambda x: (x["file"], x["start"])),
              open(os.path.join(build, "coverage.json"), "w"), indent=1)

    module = lambda rel: rel.split("/")[1] if rel.count("/") >= 2 else rel
    per = collections.defaultdict(lambda: [0, 0, 0, 0])  # functions run, functions, lines run, lines
    for f in funcs.values():
        per[module(f["file"])][1] += 1
        per[module(f["file"])][0] += f["count"] > 0
    for rel, ls in lines.items():
        per[module(rel)][3] += len(ls)
        per[module(rel)][2] += sum(1 for c in ls.values() if c > 0)

    print(f"{'module':<10} {'functions':>16} {'lines':>18}")
    for m in sorted(per):
        if a.module and m != a.module:
            continue
        fr, ft, lr, lt = per[m]
        print(f"{m:<10} {fr:>6}/{ft:<6} {100*fr/max(ft,1):3.0f}% {lr:>7}/{lt:<7} {100*lr/max(lt,1):3.0f}%")

    if not a.uncovered:
        return 0
    byfile = collections.defaultdict(list)
    for f in funcs.values():
        if f["count"] == 0 and f["end"] - f["start"] + 1 >= a.min_lines and (not a.module or module(f["file"]) == a.module):
            byfile[f["file"]].append(f)
    for rel in sorted(byfile):
        fs = sorted(byfile[rel], key=lambda x: x["start"])
        total = sum(x["end"] - x["start"] + 1 for x in fs)
        print(f"\n{rel}: {len(fs)} unrun, {total} lines")
        for x in fs:
            print(f"  {x['start']:>5}-{x['end']:<5} {x['name']}")
    return 0

if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
