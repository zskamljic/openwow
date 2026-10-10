#!/usr/bin/env bash
# Persistent Ghidra project for Wow.exe (12340), shared by all agents.
#   tools/ghidra.sh init                   import + auto-analyse Wow.exe (~5 min, once)
#   tools/ghidra.sh q "<cmd>" ["<cmd>"...]  run read-only queries (see re/ghidra/Query.java)
#   tools/ghidra.sh gui                    open the Ghidra GUI
# Queries open the project read-only, so several agents may query at the same time;
# each call costs ~15-30 s of JVM/project startup, so batch commands into one call.
set -euo pipefail

GHIDRA=${GHIDRA_INSTALL_DIR:-/opt/ghidra}
REPO=/home/zan/git/cpp/openwow
PROJ_DIR=${OW_GHIDRA_PROJECT_DIR:-/home/zan/git/cpp/openwow-ghidra}   # Ghidra rejects paths with dot-dirs
PROJ=openwow
EXE=${OPENWOW_CLIENT_DIR:-/mnt/big_media/Downloads/WarmaneLocal}/Wow.exe
SCRIPTS=$(cd "$(dirname "${BASH_SOURCE[0]}")/../re/ghidra" && pwd)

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
gui)
    exec "$GHIDRA/ghidraRun" ;;
*)
    sed -n '2,8p' "$0"; exit 2 ;;
esac
