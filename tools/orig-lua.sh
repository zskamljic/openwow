#!/usr/bin/env bash
# Run Lua inside the ORIGINAL client (started with tools/run-original.sh --hook).
# The hook picks up ow-cmd.lua from the overlay dir on the game's main thread (≤200 ms).
#
#   tools/orig-lua.sh 'OwPrint(GetSpellInfo(133))'
#   tools/orig-lua.sh 'DefaultServerLogin("openwow", "openwow")'
#   tools/orig-lua.sh -f script.lua
#
# Values come back over a console-command bridge: the hook detours ConsoleExec and
# collects any line the snippet sends as `ConsoleExec("OWRES " .. text)` into ow-result.txt.
# OwPrint(...) is pre-defined here as that call, and multiple arguments are printed
# tab-separated on one line. Everything printed is echoed after the snippet has run
# (pass -q to suppress the wait), and the exit status is non-zero if nothing came back. The snippet's
# last line is OWEND, so a long output is only read once all of it is there (T-0218: it used to be read
# as soon as the file was non-empty, and came back cut).
#
# Snippets run in the game's own FrameScript VM, so /console, frames and addon APIs are
# all available. The result file is deleted before each run, so only this command's
# output is reported.
set -euo pipefail
RUN=${OW_RUN_DIR:-/home/zan/git/cpp/openwow/.re-cache/client-run}

quiet=0
if [[ ${1:-} == -q ]]; then quiet=1; shift; fi
if [[ ${1:-} == -f ]]; then code=$(cat "$2"); else code=${1:?lua code}; fi

tmp=$RUN/.ow-cmd.tmp
cat > "$tmp" <<'OWLUA_PRELUDE'
local __owsend = function(...)
  local n = select("#", ...)
  local parts = {}
  for i = 1, n do parts[#parts + 1] = tostring((select(i, ...))) end
  ConsoleExec("OWRES " .. table.concat(parts, "\t"))
end
OwPrint = __owsend
local __owok, __owerr = pcall(function()
OWLUA_PRELUDE
printf '%s\n' "$code" >> "$tmp"
cat >> "$tmp" <<'OWLUA_EPILOGUE'
end)
if not __owok then __owsend("ERROR: " .. tostring(__owerr)) end
__owsend("OWEND")
OWLUA_EPILOGUE
# Clear the previous result *here*, before the command is queued: the hook also deletes it when
# it picks the command up, but the poll below would otherwise happily print the last run's
# output while this one is still waiting to be executed.
rm -f "$RUN/ow-result.txt"
mv "$tmp" "$RUN/ow-cmd.lua"

if ((quiet)); then exit 0; fi

# The hook picks up the command within ~200 ms and deletes ow-result.txt as it does, so the
# file appearing again means this run is executing. Allow a generous window: the poll runs
# every 200 ms, but the game may be mid-frame or on the character screen.
#
# The snippet runs inside pcall and a thrown error is reported as an "ERROR: ..." line, because
# a bare error would otherwise abort the chunk and look exactly like "no result" — and the
# client only shows Lua errors as an on-screen dialog (docs/re/hook.md).
result=$RUN/ow-result.txt
for _ in $(seq 1 150); do
  # The hook appends one line per OwPrint; the snippet's last line is OWEND, so a long output is
  # read only once it is all there.
  if [[ -s $result ]] && grep -qx OWEND "$result"; then
    grep -vx OWEND "$result"
    grep -qvx OWEND "$result" && exit 0
    echo "orig-lua: the snippet produced no OwPrint output" >&2
    exit 1
  fi
  sleep 0.1
done
echo "orig-lua: no result after 15s (snippet produced no OwPrint output?)" >&2
exit 1