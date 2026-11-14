#!/usr/bin/env python3
"""clang-tidy driver (.clang-tidy, docs/STYLE.md): gates new code, never the whole legacy tree.

    tools/tidy.py           tidy the files changed against master (src/, tests/) and fail on any
                            finding whose line a change touched. Needs the debug preset built
                            first, for the compile database and the generated shader headers:
                                cmake --preset debug && cmake --build --preset debug
    tools/tidy.py --report  whole-tree per-check counts, for the periodic review and follow-up
                            tasks (read-only, exit 0); --report --list also prints every finding
    OPENWOW_TIDY_WORKERS=N caps concurrent clang-tidy jobs (default: 8)

A changed header also tidies the TUs that include it (clang-tidy reports the header through them),
capped at MAX_DEPENDENT_TUS. Excluded: third_party/_deps, tools/lint.py's GENERATED outputs and
the vendored src/gx/src/vma.cpp. The mingw hook DLL is not in the debug compile database and is
skipped here; tools/lint.py covers hook/ (docs/TESTING.md has the rationale).

Suppress a deliberate exception with clang-tidy's marker, the check name and a reason (bare
NOLINT is itself a finding):
    // NOLINT(performance-enum-size) AnimationData.dbc spells the id this way
"""

from __future__ import annotations

import argparse
import json
import os
import re
import subprocess
import sys
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
from functools import partial
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
COMPILE_DB = ROOT / "build" / "debug" / "compile_commands.json"
SOURCE_DIRS = ("src", "tests")  # hook/ has no debug compile database (docs/TESTING.md)
HEADER_SUFFIXES = (".hpp", ".h")
ALL_SUFFIXES = {".cpp", *HEADER_SUFFIXES}
SKIP_PARTS = {"third_party", "_deps"}
EXCLUDE_FILES = {  # GENERATED: tool output that clang-tidy misreads; vma.cpp is vendored (lint.py's record)
    "src/db/include/ow/db/dbc_schemas.hpp",
    "src/net/include/ow/net/update_fields.hpp",
    "src/gx/src/vma.cpp",
}
MAX_DEPENDENT_TUS = 24
WORKERS = max(1, min(8, int(os.environ.get("OPENWOW_TIDY_WORKERS", "8"))))
FINDING = re.compile(r"(?m)^(?P<file>[^:\n]+):(?P<line>\d+):(?P<col>\d+): (?:error|warning): (?P<text>.*) \[(?P<check>[^,\]]+)[^\]]*\]$")
HUNK = re.compile(r"(?m)^@@ -\d+(?:,\d+)? \+(\d+)(?:,(\d+))? @@")


def git(*args: str) -> str:
    return subprocess.run(["git", *args], cwd=ROOT, check=True, capture_output=True, text=True).stdout


def merge_base() -> str:
    return git("merge-base", "HEAD", "master").strip()


def rel_of(path: str) -> str | None:
    p = Path(path)
    if not p.is_absolute():
        p = ROOT / p
    p = p.resolve()
    try:
        rel = p.relative_to(ROOT).as_posix()
    except ValueError:
        return None
    return rel


def in_scope(rel: str | None) -> bool:
    if rel is None:
        return False
    p = Path(rel)
    return (
        bool(p.parts) and p.parts[0] in SOURCE_DIRS
        and p.suffix in ALL_SUFFIXES
        and not SKIP_PARTS & set(p.parts)
        and rel not in EXCLUDE_FILES
        and (ROOT / rel).is_file()
    )


def scope_tus() -> list[str]:
    """Every in-scope TU of the compile database."""
    db = json.loads(COMPILE_DB.read_text())
    return sorted({rel for rel in (rel_of(entry["file"]) for entry in db) if in_scope(rel)})


# A moved file's new path -> its old one: its hunks are the ones the move changed, not the whole file (T-0233).
RENAMED: dict[str, str] = {}


def changed_files() -> dict[str, str | None]:
    """rel path -> the revision it is a diff against (None for an untracked file)."""
    base = merge_base()
    out: dict[str, str | None] = {}
    fields = git("diff", "--name-status", "-M", "-z", base, "--", *SOURCE_DIRS).split("\0")
    i = 0
    while i < len(fields) and fields[i]:
        status = fields[i]
        if status.startswith(("R", "C")):  # a rename or copy names the old path, then the new one
            old, rel = fields[i + 1], fields[i + 2]
            RENAMED[rel] = old
            i += 3
        else:
            rel = fields[i + 1]
            i += 2
        if rel and in_scope(rel):
            out[rel] = base
    for rel in git("ls-files", "--others", "--exclude-standard", "-z", "--", *SOURCE_DIRS).split("\0"):
        if rel and in_scope(rel):
            out.setdefault(rel, None)
    return out


def changed_hunks(rev: str | None, rel: str) -> list[tuple[int, int]]:
    """(first_line, count) ranges of the diff for rel; a whole untracked file is one range."""
    if rev is None:
        return [(1, len((ROOT / rel).read_text(errors="ignore").splitlines()))]
    paths = [RENAMED[rel], rel] if rel in RENAMED else [rel]
    diff = git("diff", "-U0", "-M", rev, "--", *paths)
    return [(int(m.group(1)), max(int(m.group(2) or "1"), 1)) for m in HUNK.finditer(diff)]


def dependents(header_rel: str, tus: list[str]) -> list[str]:
    """TUs that include the header, by its concise include or a relative one."""
    base = Path(header_rel).name
    needles = (f"<{base}", f'"{base}')
    hits = []
    for tu in tus:
        text = (ROOT / tu).read_text(errors="ignore")
        if any(n in text for n in needles):
            hits.append(tu)
    return hits


def tidy_one(tu: str, header_filter: str = "", line_filter: str = "") -> str:
    cmd = ["clang-tidy", "-p", "build/debug", "--quiet"]
    if header_filter:
        cmd.append(f"--header-filter={header_filter}")
    if line_filter:
        cmd.append(f"--line-filter={line_filter}")
    cmd.append(tu)
    try:
        proc = subprocess.run(
            cmd,
            cwd=ROOT, capture_output=True, text=True, timeout=600, env=os.environ.copy(),
        )
    except subprocess.TimeoutExpired:
        sys.stderr.write(f"clang-tidy timed out after 600 s on {tu}\n")
        return f"__process_error__ {tu}"
    if "Error while processing" in proc.stderr:
        sys.stderr.write(proc.stderr)
        return f"__process_error__ {tu}"
    return proc.stdout  # paths are relative to ROOT because cwd=ROOT and tu is relative


def parse_findings(text: str) -> list[tuple[str, int, str, str]]:
    out = []
    for m in FINDING.finditer(text):
        rel = rel_of(m["file"])
        if rel is None:
            continue  # findings outside the repo (system headers) are not ours to gate
        out.append((rel, int(m["line"]), m["check"], m["text"]))
    return out


def bare_nolint(changed: dict[str, str | None]) -> list[tuple[str, int, str, str]]:
    """The .clang-tidy policy: NOLINT needs the check name and a reason. Changed lines only, so
    a legacy bare NOLINT does not block an unrelated change."""
    out = []
    for rel, rev in changed.items():
        hunk_lines = {line for first, count in changed_hunks(rev, rel) for line in range(first, first + count)}
        lines = (ROOT / rel).read_text(errors="ignore").splitlines()
        for i, line in enumerate(lines, 1):
            if i not in hunk_lines:
                continue
            comment = line[line.index("//"):] if "//" in line else ""
            m = re.search(r"\b(NOLINTNEXTLINE|NOLINT)\b", comment)
            if not m:
                continue
            rest = comment[m.end():].lstrip()
            if not rest.startswith("("):
                out.append((rel, i, "tidy-bare-nolint", "bare NOLINT: name the check in parentheses"))
            elif not re.search(r"\([^)]*\)\s+\S", rest):
                out.append((rel, i, "tidy-bare-nolint", "NOLINT without a reason: write one after the parenthesis"))
    return out


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--report", action="store_true", help="whole-tree per-check counts, exit 0")
    ap.add_argument("--list", action="store_true", help="with --report: print each finding as file:line")
    args = ap.parse_args()

    if not COMPILE_DB.exists():
        raise SystemExit(
            f"tidy.py: {COMPILE_DB.relative_to(ROOT)} missing - build the debug preset first "
            "(cmake --preset debug && cmake --build --preset debug); clang-tidy also needs the "
            "generated shader headers, which are build outputs."
        )
    tus = scope_tus()

    if args.report:
        findings: list[tuple[str, int, str, str]] = []
        with ThreadPoolExecutor(max_workers=WORKERS) as pool:
            for text in pool.map(tidy_one, tus):
                findings += parse_findings(text)
        findings = sorted(set(findings))  # a header's finding arrives once per TU that includes it
        by_check = Counter(c for _, _, c, _ in findings)
        if args.list:
            for rel, line, check, text in findings:
                print(f"{rel}:{line}: {text} [{check}]")
        print(f"tidy.py --report: {len(tus)} in-scope TUs, {len(findings)} findings")
        for check, n in by_check.most_common():
            print(f"{n:6d}  {check}")
        return 0

    changed = changed_files()
    if not changed:
        print("tidy.py: nothing changed in src/ or tests/ - nothing to gate")
        return 0
    headers = sorted(f for f in changed if f.endswith(HEADER_SUFFIXES))
    run: dict[str, str] = {f: "" for f in changed if f.endswith(".cpp") and in_scope(f)}
    for h in headers:
        for dep in dependents(h, tus):
            if len(run) >= MAX_DEPENDENT_TUS:
                print(f"tidy.py: dependent-TU cap ({MAX_DEPENDENT_TUS}) reached; remaining includes of "
                      f"{h} are not tidied - list them by hand once in a while (tools/tidy.py --report)")
                break
            run.setdefault(dep, "")
    ranges = {rel: changed_hunks(rev, rel) for rel, rev in changed.items()}
    print(f"tidy.py: {len(changed)} changed file(s), {len(headers)} changed header(s), {len(run)} TU(s) to tidy")

    findings: list[tuple[str, int, str, str]] = []
    process_errors = 0
    if run:
        header_filter = "|".join(re.escape(str((ROOT / h).resolve())) for h in headers)
        line_filter = json.dumps([
            {"name": str((ROOT / rel).resolve()),
             "lines": [[first, first + count - 1] for first, count in file_ranges]}
            for rel, file_ranges in ranges.items()
        ])
        with ThreadPoolExecutor(max_workers=WORKERS) as pool:
            tidy = partial(tidy_one, header_filter=header_filter, line_filter=line_filter)
            for text in pool.map(tidy, sorted(run)):
                if text.startswith("__process_error__"):
                    process_errors += 1
                    continue
                findings += parse_findings(text)
    else:
        print("tidy.py: no changed .cpp is in the compile database (new file? build once)")

    findings = sorted(set(findings))  # a header's finding arrives once per TU that includes it

    def touched(rel: str, line: int) -> bool:
        return any(first <= line < first + count for first, count in ranges.get(rel, []))

    gated = sorted((rel, line, check, text) for rel, line, check, text in [*findings, *bare_nolint(changed)]
                   if touched(rel, line))
    for rel, line, check, text in gated:
        print(f"{rel}:{line}: error: {text} [{check}]")
    if gated:
        print("tidy findings on changed lines, by check:")
        for check, n in Counter(c for _, _, c, _ in gated).most_common():
            print(f"  {n:4d}  {check}")
    ungated = sum(1 for rel, line, check, _text in findings if not touched(rel, line))
    if ungated:
        print(f"({ungated} finding(s) outside changed lines are not gated; tools/tidy.py --report for the whole tree)")
    if process_errors:
        print(f"tidy.py: {process_errors} TU(s) failed to process - fix the clang parse errors above")
        return 1
    return 1 if gated else 0


if __name__ == "__main__":
    sys.exit(main())
