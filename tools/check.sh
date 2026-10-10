#!/usr/bin/env bash
# Pre-landing check: run it in your worktree before land.sh.
#   tools/check.sh            debug build with -Werror + all tests (data tests if the client is present)
#   tools/check.sh --hook     also build the hook preset
#   tools/check.sh --format   also check clang-format on C++ files changed vs master (never CMake files)
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
hook=0; format=0
for a in "$@"; do
    case $a in --hook) hook=1 ;; --format) format=1 ;; *) sed -n '2,6p' "$0"; exit 2 ;; esac
done
export OPENWOW_CLIENT_DIR=${OPENWOW_CLIENT_DIR:-/mnt/big_media/Downloads/WarmaneLocal}
[[ -d $OPENWOW_CLIENT_DIR/Data ]] || unset OPENWOW_CLIENT_DIR

echo "== configure + build (debug, -Werror)"
cmake --preset debug -DOPENWOW_WERROR=ON > /dev/null
cmake --build --preset debug 2>&1 | grep -E "warning:|error:|FAILED" && { echo "build FAILED or has warnings"; exit 1; } || true
cmake --build --preset debug > /dev/null   # surface the real exit status

echo "== tests${OPENWOW_CLIENT_DIR:+ (with client data)}"
ctest --preset debug

if ((hook)); then
    echo "== hook (mingw)"
    cmake --preset hook -DOPENWOW_WERROR=ON > /dev/null
    cmake --build --preset hook > /dev/null
fi

if ((format)); then
    echo "== clang-format (changed C++ files)"
    mapfile -t files < <(git diff --name-only --diff-filter=AM master -- '*.cpp' '*.hpp' '*.h')
    bad=0
    for f in "${files[@]}"; do
        clang-format --dry-run --Werror "$f" 2>/dev/null || { echo "  needs formatting: $f"; bad=1; }
    done
    ((bad == 0)) || exit 1
fi
echo "== OK"
