#!/usr/bin/env bash
# Run Lua inside the ORIGINAL client (started with tools/run-original.sh --hook).
# The hook picks up ow-cmd.lua from the overlay dir on the game's main thread (≤200 ms).
#   tools/orig-lua.sh 'DefaultServerLogin("openwow", "openwow")'
#   tools/orig-lua.sh -f script.lua
set -euo pipefail
RUN=${OW_RUN_DIR:-/home/zan/git/cpp/openwow/.re-cache/client-run}
if [[ ${1:-} == -f ]]; then code=$(cat "$2"); else code=${1:?lua code}; fi
tmp=$RUN/.ow-cmd.tmp
printf '%s' "$code" > "$tmp"
mv "$tmp" "$RUN/ow-cmd.lua"
