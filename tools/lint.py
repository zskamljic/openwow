#!/usr/bin/env python3
"""Project rules that the compiler and clang-format don't check (docs/STYLE.md).

    tools/lint.py                    check: fail on any violation not covered by tools/lint-baseline.tsv
    tools/lint.py --update-baseline  rewrite the baseline after removing violations (never raises counts
                                     unless --allow-increase, which needs a reason in the commit message)
    tools/lint.py --report           code-health report for the periodic review: every violation, duplicated
                                     functions, the longest functions, clang-format drift

The baseline is the debt that existed when a rule was introduced (one line per rule and file). It may
only shrink: a file may not gain violations, and when you fix some, lower the baseline in the same commit
(check fails until you do, so the ratchet can't slip back).

Suppress a deliberate exception with a comment on the same or the previous line, with a reason:
    // lint: allow(throwing-parse) argv is validated above
"""

from __future__ import annotations

import argparse
import hashlib
import re
import subprocess
import sys
from collections import defaultdict
from dataclasses import dataclass
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BASELINE = ROOT / "tools" / "lint-baseline.tsv"
SOURCE_DIRS = ("src", "hook", "tests")
SUFFIXES = {".cpp", ".hpp", ".h"}
SKIP_PARTS = {"third_party"}
GENERATED = {"src/db/include/ow/db/dbc_schemas.hpp", "src/net/include/ow/net/update_fields.hpp"}


@dataclass(frozen=True)
class Rule:
    name: str
    pattern: re.Pattern[str]
    why: str
    dirs: tuple[str, ...] = ("src", "hook")  # path prefixes the rule applies to
    exempt: tuple[str, ...] = ()            # path prefixes where the pattern is the right thing
    on_strings: bool = False                # match string literals too (default: code only)
    unless: re.Pattern[str] | None = None   # line pattern that makes a match acceptable


def rx(s: str) -> re.Pattern[str]:
    return re.compile(s)


RULES = [
    Rule("naked-new", rx(r"\bnew\s+[A-Za-z_:]"),
         "owning raw pointer: use std::make_unique (or unique_ptr<T>(new T) for a private constructor)",
         dirs=("src", "hook", "tests"), unless=rx(r"unique_ptr<[^>]*>\s*\w*\s*\(\s*new\b")),
    Rule("naked-delete", rx(r"\bdelete\b\s*(\[\])?\s*[A-Za-z_(*]"), "manual delete: ownership belongs in a smart pointer",
         dirs=("src", "hook", "tests")),
    Rule("c-alloc", rx(r"(?<![\w.>:])(malloc|calloc|realloc|free)\s*\("), "C allocation: use containers/smart pointers",
         dirs=("src", "hook", "tests")),
    Rule("throwing-parse", rx(r"\bstd::sto(i|l|ll|ul|ull|f|d|ld)\s*\(|(?<![\w:])(std::)?(sscanf|atoi|atol|atof)\s*\("),
         "std::sto* throw and sscanf/ato* don't report errors: use std::from_chars and return std::expected",
         dirs=("src", "hook", "tests")),
    Rule("c-string", rx(r"(?<![\w:])(std::)?(sprintf|vsprintf|strcpy|strcat)\s*\("), "use std::format / std::string"),
    Rule("throw", rx(r"\bthrow\b"), "no exceptions across module APIs: return std::expected (see T-0063)",
         dirs=("src",)),
    Rule("unscoped-enum", rx(r"^\s*enum\s+(?!class\b|struct\b)\w+"), "use enum class"),
    Rule("typedef", rx(r"\btypedef\b"), "use `using`", exempt=("hook/",)),
    Rule("null-macro", rx(r"\bNULL\b"), "use nullptr", exempt=("hook/",)),
    Rule("macro", rx(r"^\s*#\s*define\b"), "no macros: constexpr, inline functions or templates",
         exempt=("src/gx/src/vma.cpp", "src/gx/include/ow/gx/vk.hpp", "hook/")),
    Rule("dbc-loader", rx(r"DBFilesClient\\\\"), "load DBCs through ow::db (one loader, see T-0067)",
         dirs=("src",), exempt=("src/db/", "src/tools/owtool/"), on_strings=True),
    Rule("dbc-offset-literal", rx(r"\b(getU?Int(8|16|32)|getFloat|getString)\(\s*[0-9]"),
         "a DBC byte offset literal: use a named column from ow/db/dbc_schemas.hpp (offsets are bytes; T-0539)",
         dirs=("src",), exempt=("src/db/",)),
    Rule("case-helper", rx(r"^\s*(static\s+)?(inline\s+)?std::string\s+(lower|lowercase|toLower|upper|uppercase|toUpper)\w*\s*\("),
         "string helpers live in ow::core (see T-0068) and, for the hook that cannot link it, in "
         "hook/dll/text.hpp - don't write another one (see T-0135)", dirs=("src", "hook"), exempt=("src/core/", "hook/dll/text.hpp")),
    Rule("byte-cast", rx(r"reinterpret_cast<\s*const\s+(std::)?(uint8_t|byte|char)\s*\*\s*>\s*\(\s*\w+(\.|->)data\(\)"),
         "viewing bytes as text or text as bytes: use core::asBytes / core::asChars / core::writeBytes (see T-0089)",
         dirs=("src",), exempt=("src/core/",)),
    Rule("wait-idle", rx(r"\.waitIdle\(\)"), "a full GPU stall: defer destruction by frames in flight (see T-0069)",
         dirs=("src",)),
    Rule("world-transform", rx(r"glm::transpose\([^)]*\.rotation\)\s*\*"),
         "convert world positions with Placement::toModel (see T-0274)", dirs=("src/world/",)),
    Rule("speed-index", rx(r"[sS]peeds\[\d\]"), "use named movement speeds, not array indices (see T-0066)",
         dirs=("src",)),
    Rule("pi-literal", rx(r"\b3\.141592\d*"), "use std::numbers::pi_v<float> / std::numbers::pi (see T-0085)",
         dirs=("src", "hook", "tests")),
    Rule("ctor-return", rx(r"(?!x)x"),
         "a constructor that returns early leaves a half-built object: make it a static create() -> "
         "std::expected (docs/ARCHITECTURE.md error policy, T-0086)", dirs=("src",)),
    Rule("enum-cast", rx(r"static_cast<\s*(std::)?(size_t|u?int(8|16|32|64)_t|int|unsigned)\s*>\s*\(\s*[A-Z]\w*::[A-Z]\w*\s*\)"),
         "a scoped enumerator's value: use std::to_underlying (see T-0085)", dirs=("src", "tests")),
    Rule("pipeline-boilerplate", rx(r"\bvk::GraphicsPipelineCreateInfo\b"),
         "build graphics pipelines with gx::createMeshPipeline (one copy of the boilerplate, see T-0111)",
         dirs=("src",), exempt=("src/gx/src/pipelines.cpp",)),
    Rule("address-key", rx(r"reinterpret_cast<\s*(std::)?uintptr_t\s*>\s*\(\s*&"),
         "an object's address is not a stable identity (containers move their elements): give it an id "
         "(see T-0111)", dirs=("src",)),
    Rule("discarded-from-chars", rx(r"^\s*std::from_chars\s*\("),
         "the parsed value is thrown away, so a bad number looks like a good one: check .ec or assign it "
         "(see T-0129)", dirs=("src", "tests"), on_strings=True),
    Rule("lua-pushboolean", rx(r"\blua_pushboolean\s*\("),
         "push Lua booleans through ow::ui::lua::pushBoolean (see T-0323)", dirs=("src/ui/",),
         exempt=("src/ui/src/lua_helpers.hpp",)),
    Rule("action-encoding",
         rx(r"\b(cursor\.)?action\b\s*(&|>>)\s*(0x[0-9A-Fa-f]{8}|24\b|kTypeMask)|\b0x[248]0000000U?\s*\|\s*\w"),
         "decode and build action slots through ow/net/spell.hpp's helpers (actionType, isMacroAction, "
         "itemActionEntry, itemAction, ...), each with the client function's mask (see T-0439)",
         dirs=("src/ui/", "src/app/", "src/client/")),
    Rule("unit-type-test",
         rx(r"ObjectTypeId::Unit\s*\|\|[^;]*ObjectTypeId::Player|ObjectTypeId::Player\s*\|\|[^;]*ObjectTypeId::Unit"),
         "a unit or a player: use ow::object::isUnit (object/unit.hpp) (see T-0482)", dirs=("src",),
         exempt=("src/object/include/ow/object/unit.hpp",)),
    Rule("player-flag-literal", rx(r"PLAYER_FLAGS\)\s*&\s*0x"),
         "a PLAYER_FLAGS bit by its number: use net::player_flag (ow/net/unit_flags.hpp, see T-0495)", dirs=("src",)),
    Rule("ghost-test", rx(r"PLAYER_FLAGS\)\s*&\s*(net::)?player_flag::Ghost\b"),
         "a player's ghost tested by hand: use object::isGhost (ow/object/unit.hpp, see T-0572)", dirs=("src",),
         exempt=("src/object/include/ow/object/unit.hpp",)),
    Rule("take-const", rx(r"\btake[A-Z]\w*\([^)]*\)\s*const\b"),
         "a take*() that is const takes nothing: make it clear what it hands over (see T-0571, T-0536)",
         dirs=("src",)),
    Rule("function-param", rx(r"\bconst\s+std::function<.*>\s*&"),
         "a synchronous callback parameter: use core::FunctionRef (ow/core/function_ref.hpp, see T-0499); keep "
         "std::function only when the callable is stored", dirs=("src",)),
    Rule("spell-attr-literal",
         rx(r"attributes\[[0-9]\]\s*&\s*(0x|[0-9])|constexpr\s.*\bkAttr[0-9]\w*\s*="),
         "a Spell.dbc attribute bit by its number, or a second local name for one: use the single kAttr* "
         "constant in ow/app/spellbook.hpp (see T-0540)", dirs=("src",),
         exempt=("src/app/include/ow/app/spellbook.hpp",)),
    Rule("east-const", rx(r"(\b\w+|>)\s+const\s*[&*]"),
         "const goes on the left (`const T&`, `const auto*`), as everywhere else in the code (see T-0533)",
         dirs=("src", "tests")),
]
RULES_BY_NAME = {r.name: r for r in RULES}
ALLOW = re.compile(r"lint:\s*allow\(([\w-]+(?:\s*,\s*[\w-]+)*)\)")


def source_files() -> list[Path]:
    out = []
    for d in SOURCE_DIRS:
        for p in sorted((ROOT / d).rglob("*")):
            rel = p.relative_to(ROOT).as_posix()
            if p.suffix in SUFFIXES and not SKIP_PARTS & set(p.parts) and rel not in GENERATED:
                out.append(p)
    return out


def strip_line(line: str, in_block: bool) -> tuple[str, str, bool]:
    """Returns (code without comments or string contents, code without comments, still in /* */)."""
    code, nostr = [], []
    i, n = 0, len(line)
    quote = None
    while i < n:
        c = line[i]
        if in_block:
            if line.startswith("*/", i):
                in_block, i = False, i + 2
            else:
                i += 1
            continue
        if quote:
            nostr.append(c)
            if c == "\\" and i + 1 < n:
                nostr.append(line[i + 1])
                i += 2
                continue
            if c == quote:
                quote = None
                code.append(c)
            i += 1
            continue
        if line.startswith("//", i):
            break
        if line.startswith("/*", i):
            in_block, i = True, i + 2
            continue
        if c in "\"'" and not (c == "'" and i > 0 and line[i - 1].isalnum()):  # 1'000 digit separators
            quote = c
        code.append(c)
        nostr.append(c)
        i += 1
    return "".join(code), "".join(nostr), in_block


def _match(code: str, i: int, open_c: str, close_c: str) -> int:
    """Index just past the bracket that closes the one at code[i] (len(code) if unbalanced)."""
    depth = 0
    for j in range(i, len(code)):
        if code[j] == open_c:
            depth += 1
        elif code[j] == close_c:
            depth -= 1
            if depth == 0:
                return j + 1
    return len(code)


_LAMBDA = re.compile(r"\[[^\[\]]*\]\s*(\([^()]*\))?\s*(mutable\s*)?(noexcept\s*)?(->\s*[\w:<>,\s*&]+?)?\s*\{")


def _body_after_params(code: str, i: int) -> tuple[int, int] | None:
    """`i` is at the '(' of a constructor's parameter list. Returns the [start, end) of its body
    braces, skipping noexcept and the member-initializer list; None for a declaration."""
    j = _match(code, i, "(", ")")
    m = re.compile(r"\s*(noexcept(\s*\([^)]*\))?)?\s*").match(code, j)
    j = m.end()
    if j < len(code) and code[j] == ":" and not code.startswith("::", j):
        j += 1
        while j < len(code):  # name(args) or name{args}, separated by commas
            m = re.compile(r"\s*[\w:<>]+\s*").match(code, j)
            if not m or m.end() >= len(code) or code[m.end()] not in "({":
                return None
            j = m.end()
            j = _match(code, j, code[j], ")" if code[j] == "(" else "}")
            m = re.compile(r"\s*").match(code, j)
            j = m.end()
            if j < len(code) and code[j] == ",":
                j += 1
                continue
            break
    if j >= len(code) or code[j] != "{":
        return None  # a declaration, `= default` or `= delete`
    return j, _match(code, j, "{", "}")


def ctor_early_returns(code: str) -> list[int]:
    """Offsets of constructors (in comment- and string-free `code`) whose body contains a
    `return;` outside a nested lambda. Out-of-line `C::C(` and in-class `C(` inside `class C`."""
    starts: list[tuple[int, int]] = []  # (offset of the name, offset of its '(')
    for m in re.finditer(r"(?<![\w~])(\w+)::\1\s*\(", code):
        starts.append((m.start(), m.end() - 1))
    for c in re.finditer(r"\b(?:class|struct)\s+(\w+)[^;{(]*\{", code):
        name, open_brace = c.group(1), c.end() - 1
        end = _match(code, open_brace, "{", "}")
        for m in re.finditer(rf"(?:^|[;{{}}:]|\bexplicit|\bconstexpr|\binline)\s*({name})\s*\(", code[open_brace:end],
                             re.M):
            starts.append((open_brace + m.start(1), open_brace + m.end() - 1))
    hits = []
    for name_at, paren in sorted(set(starts)):
        body = _body_after_params(code, paren)
        if not body:
            continue
        text = code[body[0] + 1 : body[1] - 1]
        for lam in _LAMBDA.finditer(text):  # blank out lambda bodies: their return is their own
            b0 = lam.end() - 1
            b1 = _match(text, b0, "{", "}")
            text = text[:b0] + " " * (b1 - b0) + text[b1:]
        if re.search(r"\breturn\s*;", text):
            hits.append(name_at)
    return hits


@dataclass
class Finding:
    rule: str
    path: str
    line: int
    text: str
    # What the baseline counts: one per finding by default. A `long-function` finding is keyed by the
    # function and weighs its length, so the baseline holds each long function's line count and a
    # function that grows fails like a new violation would (T-0152: `main` grew 157 -> 180 lines under
    # a baseline that only counted long functions per file).
    key: str = ""
    weight: int = 1

    def baseline_key(self) -> tuple[str, str]:
        return (self.rule, self.key or self.path)


def scan(path: Path) -> list[Finding]:
    rel = path.relative_to(ROOT).as_posix()
    rules = [r for r in RULES if rel.startswith(r.dirs) and not (r.exempt and rel.startswith(r.exempt))]
    if not rules:
        return []
    out: list[Finding] = []
    in_block = False
    lines = path.read_text(errors="replace").splitlines()
    for no, raw in enumerate(lines, 1):
        code, with_strings, in_block = strip_line(raw, in_block)
        allowed = set()
        for src in (raw, lines[no - 2] if no > 1 else ""):
            for m in ALLOW.finditer(src):
                allowed.update(x.strip() for x in m.group(1).split(","))
        for r in rules:
            text = with_strings if r.on_strings else code
            if r.name in allowed or not r.pattern.search(text):
                continue
            if r.unless and r.unless.search(text):
                continue
            if r.name == "naked-delete" and re.search(r"=\s*delete\b", text):
                continue
            out.append(Finding(r.name, rel, no, raw.strip()))
    if any(r.name == "ctor-return" for r in rules):
        out += ctor_findings(rel, lines)
    out += structural_findings(rel, path, lines)
    return out


# The structural rules that cannot be one line each. `kLongFunction` is deliberately generous: it is a
# ratchet against growth, not a style law (the previous review filed the long ones by hand, every time).
kLongFunction = 120
STRUCTURAL_WHY = (
    ("long-function", f"a definition longer than {kLongFunction} lines: split it; the baseline holds each one's "
                      "length, so it may shrink but not grow (see T-0129, T-0152)"),
    ("opcode-order", "opcodes.hpp is sorted by value, so a duplicate is a glance away"),
    ("log-and-return", "one failure, one report: the caller logs the error it received"),
    ("optional-deref", "an optional read off the wire is dereferenced without being checked (see T-0132)"),
    ("symbol-tsv", "re/symbols/*.tsv: the header is the first line (ImportSymbols.java reads the columns "
                   "from it), every row has its columns and rows are sorted by address (see T-0112)"),
    ("undrained-queue", "a take*() that drains an event queue has no caller outside its own module, so the queue "
                        "grows for the whole session: drain it where the events are used, or stop collecting "
                        "them (see T-0280)"),
    ("client-dir-skip", "a test that reads the client data must skip itself when it is missing: declare the "
                        "TEST_CASE with * doctest::skip(!ow::test::clientDir()) (see T-0222)"),
    ("doctest-nolint", "tests/.clang-tidy disables checks that report doctest macro expansions; don't suppress "
                       "them at each TEST_CASE (see T-0404)"),
    ("array-count", "a std::array<T, N> with fewer initializers than N zero-fills the rest and no compiler warns: "
                    "spell out every entry (a zeroed luaL_Reg is a null func and segfaults, see T-0210)"),
    ("duplicate-body", "a function body copied into another file: move the helper where both can use it (a "
                       "module's shared header, ow::core), or mark a real exception (see T-0323, T-0375)"),
    ("doc-stale-symbol", "docs name `Class::member` of one of our classes, but no such member is left in src/ or "
                         "hook/: say what the code is called now (see T-0609)"),
    ("orig-address", "an address on an `orig` line has no row in re/symbols/functions.tsv or globals.tsv: add the "
                     "row with the evidence, or the address is wrong (invented addresses, review T-0651)"),
    ("duplicate-global", "a Lua global registered in two kXxxGlobals/kNotWired tables under src/ui: the table "
                         "registered last silently replaces the other; keep one (see T-0651)"),
    ("symbol-default-name", "a re/symbols row kept Ghidra's default name (FUN_/DAT_/..._ or a name with a space): "
                            "rename it to the real Subsystem_Verb_Noun (globals g_/k_ + the words, T-0665)"),
    ("symbol-duplicate-name", "two re/symbols rows share a name: give each address its own (Class_Script_Method for "
                              "the per-class Lua methods); a row for an address inside a function is not a second "
                              "function (review T-0670)"),
)
kOpcodeHeader = "src/net/include/ow/net/opcodes.hpp"
OPCODE_CONST = re.compile(r"^inline constexpr std::uint32_t (\w+)\s*=\s*(0x[0-9A-Fa-f]+|\d+);")
# A reader read bound to a local, and the ways that local gets checked. Dereferencing a disengaged
# std::optional is undefined behaviour, and a multi-declarator `const auto a = r.get<...>(),
# b = r.get<...>()` is what hides it - so one declarator per statement is the habit this rule teaches.
OPTIONAL_BIND = re.compile(
    r"(?:const\s+)?auto\s+&?\s*(\w+)\s*=\s*[^;()]*?\.\s*(?:get<[^>]*>|cstring\(\)|bytes\([^()]*\))")
OPTIONAL_CHECKED = (r"!\s*{n}\b|{n}\.has_value\(\)|\bif\s*\(\s*{n}\b|\b{n}\s*&&|\b{n}\s*\|\||"
                    r"\bwhile\s*\(\s*{n}\b|\breturn\s+{n}\b")
OPTIONAL_DEREF = re.compile(r"\*\s*{n}\b")

# `std::array<T, N> x{ a, b, c }` with fewer than N entries compiles everywhere and zero-fills the rest;
# neither clang nor gcc has a warning for it. T-0210 found one this way only after lua_setfield crashed on
# the null `func` of a zeroed luaL_Reg. Both spellings are counted: `x{ {a, b} }` (the inner braces are
# std::array's own) and the flat `x{ a, b }`.
ARRAY_DECL = re.compile(r"\bstd::array\s*<\s*(?P<type>.+?)\s*,\s*(?P<count>\d+)\s*>\s*(?P<name>\w+)\s*(?:=\s*)?\{")
# A scalar element type: each bare entry is one element.
ARRAY_SCALAR = re.compile(r"^(?:const\s+)?(?:unsigned\s+|signed\s+)?"
                          r"(?:char|short|int|long|bool|float|double|size_t|u?int\w*_t|std::u?int\w*_t|char\w*_t|"
                          r"std::string_view|const char ?\*)\s*(?:\*+|&)?$")


def array_entries(text: str, start: int, end: int) -> list[str]:
    """The top-level comma-separated entries of the braced content text[start:end]."""
    entries, current, depth = [], [], 0
    for c in text[start:end]:
        if c == "{":
            depth += 1
        elif c == "}":
            depth -= 1
        if c == "," and depth == 0:
            entries.append("".join(current).strip())
            current = []
        else:
            current.append(c)
    entries.append("".join(current).strip())
    if entries[-1] == "":
        entries.pop()
    return entries


def array_findings(rel: str, lines: list[str]) -> list[Finding]:
    code, in_block = [], False
    for line in lines:
        stripped, _, in_block = strip_line(line, in_block)
        code.append(stripped)
    text = "\n".join(code)
    out: list[Finding] = []
    for m in ARRAY_DECL.finditer(text):
        element = " ".join(m.group("type").split())
        count = int(m.group("count"))
        opening = m.end() - 1
        end = _match(text, opening, "{", "}")
        # An unbalanced brace (broken or partial input) says nothing about the count.
        if end - 1 >= len(text) or text[end - 1] != "}":
            continue
        content = text[opening + 1 : end - 1]
        # A preprocessor branch or a pack expansion makes the written count meaningless.
        if "#" in content or "..." in content:
            continue
        # A char array from a string literal is the one initializer that is meant to be short.
        if element in {"char", "unsigned char", "signed char", "std::uint8_t"} and '"' in content:
            continue
        start, stop = opening + 1, end - 1
        first = start + len(text[start:stop]) - len(text[start:stop].lstrip())
        if text[first : first + 1] == "{":
            group = _match(text, first, "{", "}")
            if group > 0 and text[group:stop].strip(" \t\n,") == "":
                start, stop = first + 1, group - 1
        entries = array_entries(text, start, stop)
        if not entries:
            continue
        # An entry is one element when it is braced (`{...}` or `T{...}`), or when the element type is a
        # scalar; anything else may be brace elision across fields, where a top-level count says nothing.
        typed = all(e.startswith("{") or re.match(r"^[\w:]+(?:<[^()]*>)?\s*\{", e) for e in entries)
        if not (typed or ARRAY_SCALAR.match(element)):
            continue
        if len(entries) != count:
            out.append(Finding("array-count", rel, text.count("\n", 0, m.start()) + 1,
                               f"{m.group('name')}: {len(entries)} initializer(s) for {count} element(s); "
                               "the rest zero-fills"))
    return out


def structural_findings(rel: str, path: Path, lines: list[str]) -> list[Finding]:
    out: list[Finding] = []
    if rel.startswith(("src/", "tests/")):
        for name, line, length, _ in functions(path):
            if length > kLongFunction:
                out.append(Finding("long-function", rel, line, f"{name}: {length} lines (split it; see T-0129)",
                                   key=f"{rel}:{name}", weight=length))
        out += array_findings(rel, lines)
    # A data-backed test (it reads OPENWOW_CLIENT_DIR through test::clientDir) must skip itself when the
    # data is missing: `if (!dir) return;` inside the case reports a pass with zero assertions, while a
    # `* doctest::skip(...)` declaration reports the case as skipped (24 tests did it right when this
    # rule caught the first two, T-0222).
    if rel.startswith("tests/") and rel.endswith(".cpp"):
        text = "\n".join(lines)
        for no, raw in enumerate(lines, 1):
            if re.search(r"\bNOLINT(?:NEXTLINE|BEGIN|END)?\s*\([^)]*\b(?:bugprone-throwing-static-initialization|cert-err58-cpp|readability-function-cognitive-complexity)\b", raw):
                out.append(Finding("doctest-nolint", rel, no, raw.strip()))
        if "clientDir()" in text and "doctest::skip" not in text:
            for no, raw in enumerate(lines, 1):
                if "clientDir()" in raw:
                    out.append(Finding("client-dir-skip", rel, no,
                                       "a data-backed test without doctest::skip: declare the TEST_CASE with "
                                       "* doctest::skip(!ow::test::clientDir()); an in-case early return would "
                                       "report a pass with 0 assertions"))
                    break
    if rel == kOpcodeHeader:
        # The header's own convention: ascending by value, so "is this one already in here?" is a glance.
        last, lastLine = -1, 0
        for no, raw in enumerate(lines, 1):
            m = OPCODE_CONST.match(raw)
            if not m:
                continue
            value = int(m.group(2), 0)
            if value < last:
                out.append(Finding("opcode-order", rel, no,
                                   f"{m.group(1)} = {m.group(2)} sorts before line {lastLine}"))
            last, lastLine = value, no
    # An optional read off the wire, dereferenced without ever being checked *in this function* (a check
    # elsewhere in the file does not excuse it). Matched against code with comments and string contents
    # stripped, so a comment that mentions `auto a = r.get<...>()` is not a hit.
    code, still_in_block = [], False
    for raw in lines:
        stripped, _, still_in_block = strip_line(raw, still_in_block)
        code.append(stripped)
    for fname, line, length, _ in functions(path):
        text = "\n".join(code[line - 1 : line - 1 + length])
        for bound in sorted({m.group(1) for m in OPTIONAL_BIND.finditer(text)}):
            if not OPTIONAL_DEREF.sub("", bound):
                continue
            if re.search(OPTIONAL_CHECKED.format(n=re.escape(bound)), text):
                continue
            out.append(Finding("optional-deref", rel, line, f"{fname}: *{bound} without a check of {bound}"))
    # A failure reported twice: the branch logs it and returns an unexpected for the same thing, and
    # the caller logs the error it just received (src/formats/src/png.cpp).
    in_block, code = False, []
    for raw in lines:
        stripped, _, in_block = strip_line(raw, in_block)
        code.append(stripped)
    i = 0
    while i < len(code):
        header = code[i].strip()
        if not header.endswith("{") or not re.match(r"^(\}\s*)?(else\s+)?if\b", header):
            i += 1
            continue
        depth, j, body = 0, i, []
        while j < len(code):
            depth += code[j].count("{") - code[j].count("}")
            body.append(code[j])
            if depth <= 0 and j > i:
                break
            j += 1
        text = "\n".join(body)
        # log::error is the duplicate (the caller reports the error it received); a log::warn that keeps
        # the *detail* the bare error cannot carry is the pattern this leaves alone
        # (src/vfs/src/filesystem.cpp's short read).
        if "log::error(" in text and "return std::unexpected" in text:
            out.append(Finding("log-and-return", rel, i + 1,
                               "this branch logs and also returns the error: one report"))
        i = j + 1
    return out


def ctor_findings(rel: str, lines: list[str]) -> list[Finding]:
    """The structural `ctor-return` rule over one file (comments and string contents removed)."""
    in_block, code_lines = False, []
    for raw in lines:
        code, _, in_block = strip_line(raw, in_block)
        code_lines.append(code)
    code = "\n".join(code_lines)
    out = []
    for offset in ctor_early_returns(code):
        no = code.count("\n", 0, offset) + 1
        allow_src = lines[no - 1] + (lines[no - 2] if no > 1 else "")
        if any("ctor-return" in m.group(1) for m in ALLOW.finditer(allow_src)):
            continue
        out.append(Finding("ctor-return", rel, no, lines[no - 1].strip()))
    return out


def load_baseline() -> dict[tuple[str, str], int]:
    base = {}
    if BASELINE.exists():
        for line in BASELINE.read_text().splitlines():
            if line.strip() and not line.startswith("#"):
                rule, path, count = line.split("\t")
                base[(rule, path)] = int(count)
    return base


def write_baseline(counts: dict[tuple[str, str], int]) -> None:
    lines = ["# tools/lint.py baseline: existing violations per rule and file (long-function: per function, its"
             " length in lines). May only shrink (see tools/lint.py)."]
    lines += [f"{rule}\t{path}\t{n}" for (rule, path), n in sorted(counts.items()) if n > 0]
    BASELINE.write_text("\n".join(lines) + "\n")


def check(findings: list[Finding]) -> int:
    base = load_baseline()
    counts: dict[tuple[str, str], int] = defaultdict(int)
    by_key: dict[tuple[str, str], list[Finding]] = defaultdict(list)
    for f in findings:
        counts[f.baseline_key()] += f.weight
        by_key[f.baseline_key()].append(f)
    failed = False
    for key, n in sorted(counts.items()):
        allowed = base.get(key, 0)
        if n > allowed:
            failed = True
            rule = RULES_BY_NAME.get(key[0])
            why = rule.why if rule else next(w for n_, w in STRUCTURAL_WHY if n_ == key[0])
            print(f"lint: {key[1]}: {n} '{key[0]}' (baseline {allowed}) - {why}")
            for f in by_key[key]:
                print(f"    {f.path}:{f.line}: {f.text}")
    stale = [(k, v) for k, v in sorted(base.items()) if counts.get(k, 0) < v]
    if stale:
        failed = True
        print("lint: fewer violations than the baseline - lock the improvement in with "
              "`tools/lint.py --update-baseline`:")
        for (rule, path), v in stale:
            print(f"    {rule} {path}: {counts.get((rule, path), 0)} < {v}")
    print(f"lint: {'FAILED' if failed else 'ok'} ({len(findings)} known violations in the baseline, may only shrink)")
    return 1 if failed else 0


def update_baseline(findings: list[Finding], allow_increase: bool) -> int:
    counts: dict[tuple[str, str], int] = defaultdict(int)
    for f in findings:
        counts[f.baseline_key()] += f.weight
    base = load_baseline()
    grew = [(k, n, base.get(k, 0)) for k, n in counts.items() if n > base.get(k, 0)]
    if grew and BASELINE.exists() and not allow_increase:
        print("lint: refusing to raise the baseline (fix these, or add `// lint: allow(rule) reason`):")
        for (rule, path), n, b in sorted(grew):
            print(f"    {rule} {path}: {b} -> {n}")
        return 1
    write_baseline(counts)
    print(f"lint: baseline written ({len(findings)} violations)")
    return 0


# ----------------------------------------------------------------- report (periodic review)

FUNC_START = re.compile(
    r"^(?:template\s*<.*>\s*)?(?:(?:static|inline|constexpr|\[\[nodiscard\]\])\s+)*"
    r"[\w:<>,*&\s]+?[\s*&](?P<name>~?[\w:]+)\s*\((?P<args>[^;{}]*)\)\s*(?:const\s*)?(?:noexcept\s*)?(?:->\s*[^{]+)?\{\s*$")

# A definition whose parameters wrap over several lines: the first line has the name and the opening
# bracket but neither the closing bracket nor the brace. Joining the continuation lines makes the
# length report see the functions we wrap the most (Hud::update was 98 lines and invisible).
FUNC_HEAD = re.compile(r"^(?:template\s*<.*>\s*)?(?:(?:static|inline|constexpr|\[\[nodiscard\]\])\s+)*"
                       r"[\w:<>,*&\s]+?[\s*&](?P<name>~?[\w:]+)\s*\([^;{}()]*$")
kMaxSignatureLines = 12


def join_signature(lines: list[str], i: int) -> tuple[str, int] | None:
    """(definition text, line of its opening brace) at line `i`, or None if there is none."""
    joined = lines[i]
    while not (j := i) or "{" not in lines[j]:
        i += 1
        if i >= len(lines) or i - j >= kMaxSignatureLines:
            return None
        joined += " " + lines[i].strip()
    return (joined, i) if FUNC_START.match(joined) else None


def functions(path: Path):
    """Yields (name, first line, line count, normalised body) for definitions starting in column 0."""
    lines = path.read_text(errors="replace").splitlines()
    i = 0
    while i < len(lines):
        m = FUNC_START.match(lines[i])
        brace = i
        if not m and not lines[i].startswith((" ", "\t", "#", "//")):
            joined = join_signature(lines, i)
            if joined:
                m = FUNC_START.match(joined[0])
                brace = joined[1]
        if not m or lines[i].startswith((" ", "\t", "#", "//")) or m.group("name") in {"if", "for", "while", "switch"}:
            i += 1
            continue
        depth, body, j = 0, [], brace
        in_block = False
        while j < len(lines):
            code, _, in_block = strip_line(lines[j], in_block)
            depth += code.count("{") - code.count("}")
            body.append(re.sub(r"\s+", "", code))
            if depth <= 0 and j > i or (depth <= 0 and "}" in code):
                break
            j += 1
        yield m.group("name"), i + 1, j - i + 1, "".join(body[1:])
        i = j + 1


def report(findings: list[Finding]) -> int:
    print("# Code-health report\n")
    per_rule: dict[str, list[Finding]] = defaultdict(list)
    for f in findings:
        per_rule[f.rule].append(f)
    print("## Rule violations (baseline debt included)\n")
    for r in RULES:
        fs = per_rule.get(r.name, [])
        files = len({f.path for f in fs})
        print(f"- {r.name}: {len(fs)} in {files} file(s) - {r.why}")
    for name, why in STRUCTURAL_WHY:
        fs = per_rule.get(name, [])
        print(f"- {name}: {len(fs)} in {len({f.path for f in fs})} file(s) - {why}")
    names: dict[str, list[str]] = defaultdict(list)
    longest = []
    for p in source_files():
        rel = p.relative_to(ROOT).as_posix()
        if not rel.startswith("src/"):
            continue
        for name, line, length, _ in functions(p):
            if "::" not in name and p.suffix == ".cpp":
                names[name].append(f"{rel}:{line}")
            longest.append((length, f"{rel}:{line}", name))
    print("\n## Identical function bodies (copy-paste)\n")
    dup = duplicate_body_groups(source_files())
    for group in sorted(dup, key=lambda g: -g[0][3]):
        print("- " + ", ".join(f"{n} ({f}:{l}, {c} lines)" for n, f, l, c in group))
    if not dup:
        print("- none")
    print("\n## Free functions with the same name in several .cpp files (likely re-implemented helpers)\n")
    shared = {n: v for n, v in names.items() if len({x.split(':')[0] for x in v}) > 1 and n not in {"main"}}
    for n, v in sorted(shared.items(), key=lambda kv: -len(kv[1])):
        print(f"- {n}: " + ", ".join(v))
    if not shared:
        print("- none")
    print("\n## Longest functions (candidates for splitting)\n")
    for length, where, name in sorted(longest, reverse=True)[:12]:
        print(f"- {length:4} lines  {name}  {where}")
    print("\n## clang-format drift\n")
    drift = 0
    for p in source_files():
        if p.relative_to(ROOT).as_posix().startswith(("src/", "tests/")):
            r = subprocess.run(["clang-format", "--dry-run", str(p)], capture_output=True, text=True, cwd=ROOT)
            drift += r.stderr.count("warning:") > 0
    print(f"- {drift} file(s) differ from .clang-format")
    return 0


# `std::vector<T> takeX();` in a module's public header: a queue another module is meant to drain each frame.
TASK_ID = re.compile(r"\bT-\d{4}\b")
TAKE_DECL = re.compile(r"^\s*(?:\[\[nodiscard\]\]\s*)?std::vector<.*>\s+(take\w+)\s*\(\s*\)\s*;")


def undrained_queue_findings(files: list[Path]) -> list[Finding]:
    # T-0186 added three queues to Session (xp, item pushes, enchantments) that nothing drained: each grew for
    # the whole session. The tests call them, so only a caller in src/ outside the declaring module counts.
    texts = {p.relative_to(ROOT).as_posix(): p.read_text(errors="replace") for p in files}
    out: list[Finding] = []
    for rel, text in texts.items():
        if not (rel.startswith("src/") and "/include/" in rel):
            continue
        module = "/".join(rel.split("/")[:2]) + "/"
        lines = text.splitlines()
        for no, line in enumerate(lines, 1):
            m = TAKE_DECL.match(line)
            if not m:
                continue
            allow_line = line if ALLOW.search(line) else (lines[no - 2] if no > 1 else "")
            allow = ALLOW.search(allow_line)
            if allow and "undrained-queue" in allow.group(1):
                # T-0187 waved three queues through "for a later consumer" (T-0300): an exemption names the
                # task that adds the consumer, so the growth has an owner.
                if not TASK_ID.search(allow_line):
                    out.append(Finding("undrained-queue", rel, no, "allow(undrained-queue) must name the task "
                                       "that drains it (T-NNNN): " + line.strip()))
                continue
            call = re.compile(rf"(\.|->)\s*{m.group(1)}\s*\(")
            if not any(o.startswith("src/") and not o.startswith(module) and call.search(t) for o, t in texts.items()):
                out.append(Finding("undrained-queue", rel, no, line.strip()))
    return out


kMinBody = 60  # normalised characters: shorter bodies are one-liners (getters, forwards) that may repeat


def duplicate_body_groups(files: list[Path]) -> list[list[tuple[str, str, int, int]]]:
    """Groups of (name, path, line, length) under src/ whose bodies are identical, in more than one file."""
    bodies: dict[str, list[tuple[str, str, int, int]]] = defaultdict(list)
    for p in files:
        rel = p.relative_to(ROOT).as_posix()
        if not rel.startswith("src/"):
            continue
        lines = p.read_text(errors="replace").splitlines()
        for name, line, length, body in functions(p):
            if len(body) <= kMinBody:
                continue
            here = lines[line - 1] + (lines[line - 2] if line > 1 else "")
            allow = ALLOW.search(here)
            if allow and "duplicate-body" in allow.group(1):
                continue
            bodies[hashlib.sha1(body.encode()).hexdigest()].append((name, rel, line, length))
    return [v for v in bodies.values() if len({x[1] for x in v}) > 1]


def duplicate_body_findings(files: list[Path]) -> list[Finding]:
    # The review of T-0352 found three groups of copied Lua helpers and filed T-0323; by the next review (T-0375)
    # there were seven: every new *_api.cpp copied fire/rounded/truncated/isTrivial from its neighbour. Every copy
    # in a group counts, so a new copy fails in the file that adds it.
    return [Finding("duplicate-body", rel, line, f"{name}: the same body is in " +
                    ", ".join(f"{r}:{n}" for _, r, n, _ in group if r != rel))
            for group in duplicate_body_groups(files) for name, rel, line, _ in group]


# A `constexpr auto kXxxGlobals = std::to_array<...>({ ... });` table (or kNotWired) under src/ui and its entries.
GLOBAL_TABLE = re.compile(r"constexpr auto (k\w*(?:Globals|NotWired)\w*) = std::to_array<[\w:]+>\(\{(.*?)\n\}\);", re.S)
GLOBAL_NAME = re.compile(r'\.name = "(\w+)"')


def duplicate_global_findings(files: list[Path]) -> list[Finding]:
    # The review after T-0648 found pvp_api.cpp re-registering nine globals game_api.cpp already had (RE'd
    # versions); the table registered later silently wins, so whichever registerXxxApi runs last decides what
    # FrameXML gets. Every registration of a duplicated name counts.
    seen: dict[str, list[tuple[str, int, str]]] = defaultdict(list)
    for p in files:
        rel = p.relative_to(ROOT).as_posix()
        if not rel.startswith("src/ui/") or p.suffix != ".cpp":
            continue
        text = p.read_text(errors="replace")
        for table in GLOBAL_TABLE.finditer(text):
            for m in GLOBAL_NAME.finditer(table.group(2)):
                line = text.count("\n", 0, table.start(2) + m.start()) + 1
                seen[m.group(1)].append((rel, line, table.group(1)))
    return [Finding("duplicate-global", rel, line, f"{name} ({table}) is also registered in " +
                    ", ".join(f"{r}:{t}" for r, _, t in regs if (r, t) != (rel, table)))
            for name, regs in seen.items() if len(regs) > 1 for rel, line, table in regs]


ORIG_ADDRESS = re.compile(r"\b0x(00[0-9A-Fa-f]{6})\b")


def orig_address_findings(files: list[Path]) -> list[Finding]:
    # Review T-0651: opencode's friends API cited one made-up address (0x0084E4D0) for 29 different Script_*
    # functions, and its PvP/talent stubs cited addresses nobody had looked at. An address on an `orig` line in src/
    # must be in the symbol DB (functions.tsv, globals.tsv), which AGENTS.md requires anyway; mid-function call
    # sites and other real exceptions take `lint: allow(orig-address) reason`. Existing gaps are baselined.
    known: set[int] = set()
    for name in ("functions.tsv", "globals.tsv"):
        for row in (ROOT / "re" / "symbols" / name).read_text(encoding="utf-8").splitlines()[1:]:
            if row.startswith("0x"):
                known.add(int(row.split("\t", 1)[0], 16))
    out: list[Finding] = []
    for p in files:
        rel = p.relative_to(ROOT).as_posix()
        if not rel.startswith("src/"):
            continue
        for no, line in enumerate(p.read_text(errors="replace").splitlines(), 1):
            if "orig" not in line:
                continue
            allow = ALLOW.search(line)
            if allow and "orig-address" in allow.group(1):
                continue
            for m in ORIG_ADDRESS.finditer(line):
                value = int(m.group(1), 16)
                if 0x00401000 <= value < 0x00A00000 and value not in known:
                    out.append(Finding("orig-address", rel, no, f"0x{m.group(1).upper()} is not in re/symbols"))
    return out


def symbol_tsv_findings() -> list[Finding]:
    # A plain `sort` of the whole file moves the header to the end, and then every `ghidra.sh import`
    # fails with "no address/name column" while the rows themselves look fine (3c3550e, found in T-0112).
    out: list[Finding] = []
    for path in sorted((ROOT / "re" / "symbols").glob("*.tsv")):
        rel = path.relative_to(ROOT).as_posix()
        lines = path.read_text(encoding="utf-8").splitlines()
        if not lines or not lines[0].startswith("address\t"):
            out.append(Finding("symbol-tsv", rel, 1, "the first line must be the header (address<TAB>name...)"))
        columns = lines[0].count("\t") if lines else 0
        last, lastLine = -1, 0
        for no, raw in enumerate(lines, 1):
            if raw.count("\t") != columns:
                out.append(Finding("symbol-tsv", rel, no, f"{raw.count(chr(9)) + 1} columns, the header has {columns + 1}"))
            if no == 1 or not raw.startswith("0x"):
                if no != 1:
                    out.append(Finding("symbol-tsv", rel, no, "not a row: every line after the header starts with 0x"))
                continue
            value = int(raw.split("\t", 1)[0], 16)
            if value < last:
                out.append(Finding("symbol-tsv", rel, no, f"{raw[:10]} sorts before line {lastLine}"))
            last, lastLine = value, no
    return out


# `Class::member` in backticks in docs/, where Class is a class or struct of ours and `member` a lowerCamel name.
DOC_MEMBER = re.compile(r"`((?:[A-Z]\w*::)*([A-Z]\w*)::([a-z]\w*))(?:\([^`]*\))?`")
CLASS_DECL = re.compile(r"\b(?:class|struct)\s+([A-Z]\w*)\b")
IDENTIFIER = re.compile(r"[A-Za-z_]\w*")


def doc_stale_symbol_findings(files: list[Path]) -> list[Finding]:
    # Renames and removals leave docs/ naming functions that are gone (T-0609: docs/re/collision.md still listed
    # PlayerController's helpers after the T-0548/T-0568 port replaced them).
    classes: set[str] = set()
    names: set[str] = set()
    for path in files:
        if path.relative_to(ROOT).as_posix().startswith("tests/"):
            continue
        text = path.read_text(encoding="utf-8", errors="replace")
        classes.update(CLASS_DECL.findall(text))
        names.update(IDENTIFIER.findall(text))
    out: list[Finding] = []
    for path in sorted((ROOT / "docs").rglob("*.md")):
        rel = path.relative_to(ROOT).as_posix()
        for no, line in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
            for m in DOC_MEMBER.finditer(line):
                if m.group(2) in classes and m.group(3) not in names:
                    out.append(Finding("doc-stale-symbol", rel, no, f"`{m.group(1)}` is not in the code"))
    return out


SYMBOL_DEFAULT_NAME = re.compile(r"^(FUN|DAT|LAB|SUB|sub|data|thunk_FUN)_[0-9a-fA-F]+$")


def symbol_default_name_findings() -> list[Finding]:
    # Review T-0665: Ghidra's ImportSymbols keeps the default names (FUN_/DAT_/LAB_/SUB_/sub_/data_/thunk_FUN_...)
    # because the exporter writes only USER_DEFINED symbols, so a placeholder row does not survive the round
    # trip and tools/ghidra.sh check fails on it; T-0658..T-0661 added rows with the placeholder instead of the
    # documented name. A row whose name is still a placeholder or that carries whitespace is a finding.
    out: list[Finding] = []
    for path in sorted((ROOT / "re" / "symbols").glob("*.tsv")):
        rel = path.relative_to(ROOT).as_posix()
        lines = path.read_text(encoding="utf-8").splitlines()
        for no, raw in enumerate(lines, 1):
            if no == 1 or not raw.startswith("0x") or "\t" not in raw:
                continue
            name = raw.split("\t", 1)[1].split("\t", 1)[0]
            if SYMBOL_DEFAULT_NAME.match(name) or " " in name:
                out.append(Finding("symbol-default-name", rel, no, f"{name} is a placeholder/default name"))
    return out


def symbol_duplicate_name_findings() -> list[Finding]:
    # Review T-0670: rows added for addresses cited in src/ (T-0658..T-0667) named a mid-function address after
    # the function holding it, and one name sat on two unrelated functions. Every row after the first with a name
    # already used in the same file is a finding.
    out: list[Finding] = []
    for path in sorted((ROOT / "re" / "symbols").glob("*.tsv")):
        rel = path.relative_to(ROOT).as_posix()
        seen: dict[str, str] = {}
        for no, raw in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
            if no == 1 or not raw.startswith("0x") or "\t" not in raw:
                continue
            address, name = raw.split("\t", 2)[:2]
            if name in seen:
                out.append(Finding("symbol-duplicate-name", rel, no, f"{name} is also {seen[name]}"))
            else:
                seen[name] = address
    return out


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--update-baseline", action="store_true")
    ap.add_argument("--allow-increase", action="store_true")
    ap.add_argument("--report", action="store_true")
    a = ap.parse_args()
    files = source_files()
    findings = [f for p in files for f in scan(p)] + symbol_tsv_findings() + undrained_queue_findings(files)
    findings += duplicate_body_findings(files) + doc_stale_symbol_findings(files) + duplicate_global_findings(files)
    findings += orig_address_findings(files)
    findings += symbol_default_name_findings() + symbol_duplicate_name_findings()
    if a.report:
        return report(findings)
    if a.update_baseline:
        return update_baseline(findings, a.allow_increase)
    return check(findings)


if __name__ == "__main__":
    sys.exit(main())
