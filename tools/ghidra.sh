#!/usr/bin/env bash
# Persistent Ghidra project for Wow.exe (12340), shared by all agents.
#   tools/ghidra.sh init                   import + auto-analyse Wow.exe (~5 min, once)
#   tools/ghidra.sh q "<cmd>" ["<cmd>"...]  run read-only queries (see re/ghidra/Query.java)
#   tools/ghidra.sh import                 apply re/symbols/*.tsv names + re/types/*.h (T-0004)
#   tools/ghidra.sh export ["<dir>"]       write the symbol DB back out of the project
#   tools/ghidra.sh check                  round trip: export to a temp dir and diff (T-0004)
#   tools/ghidra.sh gui                    open the Ghidra GUI
# Queries open the project read-only, so several agents may query at the same time;
# each call costs ~15-30 s of JVM/project startup, so batch commands into one call.
#
# import opens the project read-write and takes the project lock EXCLUSIVELY: while it runs, `q`
# from another agent will fail or block. It is short (well under a minute), so if you see someone
# else's query fail, wait and retry rather than assuming the project is broken. `export` and
# `check` open read-only and are safe to run alongside queries.
#
# After changing re/symbols/*.tsv, run `import` so the project picks the names up, and `check` to
# confirm the round trip is still lossless.
set -euo pipefail

GHIDRA=${GHIDRA_INSTALL_DIR:-/opt/ghidra}
REPO=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
PROJ_DIR=${OW_GHIDRA_PROJECT_DIR:-/home/zan/git/cpp/openwow-ghidra}   # Ghidra rejects paths with dot-dirs
PROJ=openwow
EXE=${OPENWOW_CLIENT_DIR:-/mnt/big_media/Downloads/WarmaneLocal}/Wow.exe
SCRIPTS=$REPO/re/ghidra

# Run ExportSymbols.java read-only into <dest>. Echoes its one-line summary on stdout.
gh_export() {
    local dest=$1 out log
    mkdir -p "$dest"
    out=$(mktemp); log=$out.log
    OW_REPO="$REPO" OW_EXPORT_DIR="$dest" OW_QUERY_OUT="$out" \
        "$GHIDRA/support/analyzeHeadless" "$PROJ_DIR" "$PROJ" -process Wow.exe -noanalysis -readOnly \
        -scriptPath "$SCRIPTS" -postScript ExportSymbols.java > "$log" 2>&1 \
        || { tail -20 "$log"; rm -f "$out" "$log"; return 1; }
    cat "$out"; rm -f "$out" "$log"
}

case ${1:-} in
init)
    mkdir -p "$PROJ_DIR"
    "$GHIDRA/support/analyzeHeadless" "$PROJ_DIR" "$PROJ" -import "$EXE" -overwrite ;;
q)
    shift
    out=$(mktemp)
    trap 'rm -f "$out"' EXIT
    OW_QUERY_OUT=$out "$GHIDRA/support/analyzeHeadless" "$PROJ_DIR" "$PROJ" -process Wow.exe -noanalysis -readOnly \
        -scriptPath "$SCRIPTS" -postScript Query.java "$@" > "$out.log" 2>&1 || { tail -20 "$out.log"; exit 1; }
    if grep -q "ERROR" "$out.log" && [[ ! -s $out ]]; then grep -A5 ERROR "$out.log" | head -30; fi
    cat "$out"; rm -f "$out.log" ;;
import)
    # Takes the project lock exclusively - see the note at the top of this file.
    OW_REPO="$REPO" "$GHIDRA/support/analyzeHeadless" "$PROJ_DIR" "$PROJ" -process Wow.exe -noanalysis \
        -scriptPath "$SCRIPTS" -postScript ImportSymbols.java ;;
export)
    shift
    dest=${1:-$REPO/re/symbols}
    gh_export "$dest"
    if [ "$dest" = "$REPO/re/symbols" ]; then
        echo "NOTE: overwrote $dest - commit those changes if they are wanted"
    fi ;;
check)
    # The round-trip acceptance test for T-0004: exporting what we imported must give back the
    # TSVs byte for byte. Exports into a scratch directory, so the repo is never modified.
    tmp=$(mktemp -d)
    trap 'rm -rf "$tmp"' EXIT
    gh_export "$tmp" > /dev/null
    rc=0
    for f in functions.tsv globals.tsv; do
        if diff -u "$REPO/re/symbols/$f" "$tmp/$f" > "$tmp/$f.diff"; then
            echo "OK   re/symbols/$f round trips unchanged"
        else
            echo "FAIL re/symbols/$f differs after a round trip:"
            head -40 "$tmp/$f.diff"
            rc=1
        fi
    done
    exit $rc ;;
gui)
    exec "$GHIDRA/ghidraRun" ;;
*)
    sed -n '2,16p' "$0"; exit 2 ;;
esac
