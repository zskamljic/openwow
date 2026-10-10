#!/usr/bin/env bash
# Run the ORIGINAL Wow.exe under Wine without writing to the read-only install.
#
# WoW writes WTF/, Cache/, Logs/, Errors/ and Screenshots/ into its own directory,
# so we run it from an overlay directory: every top-level item of the install is
# symlinked, except those writable directories, which are real local copies.
# Interface/ starts EMPTY (no third-party addons) so the reference client is vanilla;
# pass --user-addons on first creation of the overlay to copy the install's Interface/.
#
#   tools/run-original.sh [--hook [DLL]] [-- extra Wow.exe args]
#     --hook without a path uses build/hook/hook/openwow_hook.dll of this checkout.
#     The hook log goes to $RUN/openwow-hook.log.
#   OW_RUN_DIR      overlay location (default: <repo>/.re-cache/client-run)
#   WINEPREFIX      wine prefix (default: ~/.wine, which is known to work)
#   OPENWOW_CLIENT_DIR  original install (default: /mnt/big_media/Downloads/WarmaneLocal)
set -euo pipefail

REPO=/home/zan/git/cpp/openwow                      # main checkout: owns the shared overlay
CHECKOUT=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)   # this checkout/worktree: provides the launcher
SRC=${OPENWOW_CLIENT_DIR:-/mnt/big_media/Downloads/WarmaneLocal}
RUN=${OW_RUN_DIR:-$REPO/.re-cache/client-run}
WRITABLE=(WTF Cache Logs Errors Screenshots Interface)

hook=""
userAddons=0
args=()
while (($#)); do
    case $1 in
    --hook)
        if [[ ${2:-} == *.dll ]]; then hook=$(realpath "$2"); shift 2
        else hook=$CHECKOUT/build/hook/hook/openwow_hook.dll; shift; fi ;;
    --user-addons) userAddons=1; shift ;;
    --) shift; args+=("$@"); break ;;
    *) args+=("$1"); shift ;;
    esac
done

mkdir -p "$RUN"
for item in "$SRC"/* "$SRC"/.rsrc; do
    name=$(basename "$item")
    [[ -e $RUN/$name || -L $RUN/$name ]] && continue
    if [[ $name == Interface && $userAddons == 0 ]]; then
        mkdir -p "$RUN/Interface/AddOns"   # vanilla UI
    elif printf '%s\n' "${WRITABLE[@]}" | grep -qx "$name"; then
        cp -r "$item" "$RUN/$name"     # first run: seed with the user's settings
    else
        ln -s "$item" "$RUN/$name"
    fi
done
for d in "${WRITABLE[@]}"; do mkdir -p "$RUN/$d"; done

export WINEPREFIX=${WINEPREFIX:-$HOME/.wine}
export WINEDEBUG=${WINEDEBUG:--all}
export OW_CAPTURE_DIR=${OW_CAPTURE_DIR:-$REPO/captures}   # hook packet captures (.owpk)
cd "$RUN"
if [[ -n $hook ]]; then
    launcher=$CHECKOUT/build/hook/hook/owlaunch.exe
    [[ -f $launcher ]] || { echo "build the hook preset first (cmake --build --preset hook)"; exit 1; }
    exec wine "$launcher" Wow.exe "$hook" "${args[@]}"
fi
exec wine Wow.exe "${args[@]}"
