#!/usr/bin/env bash
# Pre-landing check: run it in your worktree before land.sh.
#   tools/check.sh            debug build (clang) with -Werror + clang-tidy (tools/tidy.py, changed
#                             files only) + all tests (data tests if the client is present) + the gcc
#                             build with -Werror (no tests: it keeps the code standard C++ both accept)
#   tools/check.sh --hook     also build the hook preset
#   tools/check.sh --quick    the cheap gates only, in seconds: lint, clang-format, clang-tidy on changed lines
#                             (builds the debug preset only when it was never built). No tests, no gcc build and
#                             no land stamp: run it while working, then the full check before land.sh (T-0381)
#   always: tools/lint.py (project rules, baseline may only shrink) and clang-format --dry-run over
#           every C++ file (never CMake files). --no-format skips the latter.
#   memory: runs in a systemd scope capped by MemoryMax, with build jobs capped by memory (OW_CHECK_*)
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
hook=0; format=1; quick=0
for a in "$@"; do
    case $a in --hook) hook=1 ;; --format) format=1 ;; --no-format) format=0 ;; --quick) quick=1 ;; *) sed -n '2,12p' "$0"; exit 2 ;; esac
done

# Memory: a from-scratch build at ninja's default -j (nproc+2 = 18 here, ~1-1.2 GB per gcc/clang job)
# plus the desktop and the test server ran a 31 GB machine with no swap out of memory and hung it
# for minutes (2026-11-10). So: cap the job count by memory, and run the whole check in a systemd
# scope with MemoryMax, so an overflow kills a compiler inside the check instead of the desktop.
#   OW_CHECK_MEM_GB  the scope's cap (default: MemAvailable - 2 GiB, at most 60% of RAM, at least 4)
#   OW_CHECK_JOBS    build jobs (default: cap / 1.5 GiB, at most nproc); also caps clang-tidy workers
#   OW_CHECK_SCOPE=0 don't use the systemd scope (job cap only)
if [[ -z ${OW_CHECK_SCOPED:-} ]]; then
    mem_kb() { awk -v k="$1:" '$1 == k { print $2 }' /proc/meminfo; }
    total_gb=$(($(mem_kb MemTotal) / 1048576))
    cap=${OW_CHECK_MEM_GB:-$(($(mem_kb MemAvailable) / 1048576 - 2))}
    ((cap > total_gb * 6 / 10)) && [[ -z ${OW_CHECK_MEM_GB:-} ]] && cap=$((total_gb * 6 / 10))
    ((cap < 4)) && cap=4
    jobs=${OW_CHECK_JOBS:-$((cap * 2 / 3))}
    ((jobs > $(nproc))) && jobs=$(nproc)
    ((jobs < 1)) && jobs=1
    export OW_CHECK_MEM_GB=$cap OW_CHECK_JOBS=$jobs OW_CHECK_SCOPED=1
    if [[ ${OW_CHECK_SCOPE:-1} != 0 ]] && systemd-run --user --scope --quiet true 2> /dev/null; then
        echo "== memory: ${cap} GiB cap (systemd scope), ${jobs} build jobs"
        exec systemd-run --user --scope --quiet --collect -p MemoryMax="${cap}G" -p MemorySwapMax=0 \
            -p OOMPolicy=continue -- "$(realpath "${BASH_SOURCE[0]}")" "$@"
    fi
    echo "== memory: no systemd scope (OW_CHECK_SCOPE=0 or no user systemd), ${jobs} build jobs only"
fi
jobs=$OW_CHECK_JOBS
export OPENWOW_TIDY_WORKERS=${OPENWOW_TIDY_WORKERS:-$((jobs < 8 ? jobs : 8))}
oom_note() {
    local rc=$? events n
    ((rc)) || return 0
    events=/sys/fs/cgroup$(cut -d: -f3- /proc/self/cgroup)/memory.events
    n=$(awk '$1 == "oom_kill" { print $2 }' "$events" 2> /dev/null || true)
    if ((${n:-0} > 0)); then
        echo "check.sh: a process was killed at the ${OW_CHECK_MEM_GB} GiB memory cap ($n time(s));" \
            "free memory, or re-run with a lower OW_CHECK_JOBS (now $jobs)"
    fi
}
trap oom_note EXIT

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

if ((quick)); then
    if [[ ! -f build/debug/.ninja_log ]]; then
        echo "== first build of this worktree (debug; tidy needs its generated headers)"
        cmake --preset debug -DOPENWOW_WERROR=ON > /dev/null
        cmake --build --preset debug -j "$jobs" > /dev/null
    fi
    echo "== clang-tidy (tools/tidy.py, changed files only)"
    python3 -I tools/tidy.py
    echo "== quick OK (not a landing check: run tools/check.sh before land.sh)"
    exit 0
fi

echo "== configure + build (debug, clang, -Werror)"
cmake --preset debug -DOPENWOW_WERROR=ON > /dev/null
cmake --build --preset debug -j "$jobs" 2>&1 | grep -E "warning:|error:|FAILED" && { echo "build FAILED or has warnings"; exit 1; } || true
cmake --build --preset debug -j "$jobs" > /dev/null   # surface the real exit status

echo "== clang-tidy (tools/tidy.py, changed files only)"
python3 -I tools/tidy.py

echo "== tests${OPENWOW_CLIENT_DIR:+ (with client data)}"
ctest --preset debug

echo "== build (gcc, -Werror)"
cmake --preset gcc -DOPENWOW_WERROR=ON > /dev/null
cmake --build --preset gcc -j "$jobs" 2>&1 | grep -E "warning:|error:|FAILED" && { echo "gcc build FAILED or has warnings"; exit 1; } || true
cmake --build --preset gcc -j "$jobs" > /dev/null

if ((hook)); then
    echo "== hook (mingw)"
    cmake --preset hook -DOPENWOW_WERROR=ON > /dev/null
    cmake --build --preset hook -j "$jobs" > /dev/null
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
