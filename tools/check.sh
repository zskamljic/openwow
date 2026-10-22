#!/usr/bin/env bash
# Pre-landing check: run it in your worktree before land.sh.
#   tools/check.sh            debug build (clang) with -Werror + clang-tidy (tools/tidy.py, changed
#                             files only) + all tests (data tests if the client is present) + the gcc
#                             build with -Werror (no tests: it keeps the code standard C++ both accept)
#   tools/check.sh --hook     also build the hook preset
#   always: tools/lint.py (project rules, baseline may only shrink) and clang-format --dry-run over
#           every C++ file (never CMake files). --no-format skips the latter.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
hook=0; format=1
for a in "$@"; do
    case $a in --hook) hook=1 ;; --format) format=1 ;; --no-format) format=0 ;; *) sed -n '2,8p' "$0"; exit 2 ;; esac
done

# Cheap checks first, so a rule violation doesn't wait for a full build.
echo "== lint (tools/lint.py)"
python3 -I tools/lint.py

if ((format)); then
    echo "== clang-format (whole files)"
    # Whole files, not just the lines changed since master: ab8592f reformatted the whole
    # tree, so a partial check would let pre-existing drift back in. Never CMake files.
    bad=$(find src hook tests tools \( -name '*.cpp' -o -name '*.hpp' -o -name '*.h' \) \
              -not -path '*/third_party/*' \
              -exec clang-format --dry-run --Werror {} + 2>&1 || true)
    if [[ -n $bad ]]; then
        echo "$bad" | head -40
        echo "format FAILED: run 'clang-format -i' on the files above (never CMakeLists.txt)"
        exit 1
    fi
fi
export OPENWOW_CLIENT_DIR=${OPENWOW_CLIENT_DIR:-/mnt/big_media/Downloads/WarmaneLocal}
[[ -d $OPENWOW_CLIENT_DIR/Data ]] || unset OPENWOW_CLIENT_DIR

echo "== configure + build (debug, clang, -Werror)"
cmake --preset debug -DOPENWOW_WERROR=ON > /dev/null
cmake --build --preset debug 2>&1 | grep -E "warning:|error:|FAILED" && { echo "build FAILED or has warnings"; exit 1; } || true
cmake --build --preset debug > /dev/null   # surface the real exit status

echo "== clang-tidy (tools/tidy.py, changed files only)"
python3 -I tools/tidy.py

echo "== tests${OPENWOW_CLIENT_DIR:+ (with client data)}"
ctest --preset debug

echo "== build (gcc, -Werror)"
cmake --preset gcc -DOPENWOW_WERROR=ON > /dev/null
cmake --build --preset gcc 2>&1 | grep -E "warning:|error:|FAILED" && { echo "gcc build FAILED or has warnings"; exit 1; } || true
cmake --build --preset gcc > /dev/null

if ((hook)); then
    echo "== hook (mingw)"
    cmake --preset hook -DOPENWOW_WERROR=ON > /dev/null
    cmake --build --preset hook > /dev/null
fi

# Stamp the commit this passed on, so land.sh can refuse one that never passed (T-0198). Only a clean tree:
# uncommitted changes are not what the commit holds.
if [[ -z $(git status --porcelain --untracked-files=no) ]]; then
    stamps="$(git rev-parse --git-common-dir)/ow-check-passed"
    mkdir -p "$stamps" && touch "$stamps/$(git rev-parse HEAD)"
else
    echo "note: uncommitted changes, so no land stamp for $(git rev-parse --short HEAD) - commit and re-run"
fi
echo "== OK"
