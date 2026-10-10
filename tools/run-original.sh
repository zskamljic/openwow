#!/usr/bin/env bash
# Run the ORIGINAL Wow.exe under Wine without writing to the read-only install.
#
# WoW writes WTF/, Cache/, Logs/, Errors/ and Screenshots/ into its own directory,
# so we run it from an overlay directory: every top-level item of the install is
# symlinked, except those writable directories, which are real local copies.
#
#   tools/run-original.sh [--hook DLL] [-- extra Wow.exe args]
#   OW_RUN_DIR      overlay location (default: <repo>/.re-cache/client-run)
#   WINEPREFIX      wine prefix (default: ~/.wine, which is known to work)
#   OPENWOW_CLIENT_DIR  original install (default: /mnt/big_media/Downloads/WarmaneLocal)
set -euo pipefail

REPO=/home/zan/git/cpp/openwow
SRC=${OPENWOW_CLIENT_DIR:-/mnt/big_media/Downloads/WarmaneLocal}
RUN=${OW_RUN_DIR:-$REPO/.re-cache/client-run}
WRITABLE=(WTF Cache Logs Errors Screenshots Interface)

hook=""
args=()
while (($#)); do
    case $1 in
    --hook) hook=$(realpath "$2"); shift 2 ;;
    --) shift; args+=("$@"); break ;;
    *) args+=("$1"); shift ;;
    esac
done

mkdir -p "$RUN"
for item in "$SRC"/* "$SRC"/.rsrc; do
    name=$(basename "$item")
    [[ -e $RUN/$name || -L $RUN/$name ]] && continue
    if printf '%s\n' "${WRITABLE[@]}" | grep -qx "$name"; then
        cp -r "$item" "$RUN/$name"     # first run: seed with the user's settings
    else
        ln -s "$item" "$RUN/$name"
    fi
done
for d in "${WRITABLE[@]}"; do mkdir -p "$RUN/$d"; done

export WINEPREFIX=${WINEPREFIX:-$HOME/.wine}
export WINEDEBUG=${WINEDEBUG:--all}
cd "$RUN"
if [[ -n $hook ]]; then
    launcher=$REPO/build/hook/hook/launcher/owlaunch.exe
    [[ -f $launcher ]] || { echo "build the hook preset first (cmake --build --preset hook)"; exit 1; }
    exec wine "$launcher" Wow.exe "$hook" "${args[@]}"
fi
exec wine Wow.exe "${args[@]}"
