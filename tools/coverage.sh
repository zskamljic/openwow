#!/usr/bin/env bash
# Which of our functions does no test run? Builds the `coverage` preset (gcc --coverage), runs the
# whole test suite (with game data when OPENWOW_CLIENT_DIR is set), then summarises gcov's per-function
# counts for src/ by tools/coverage_report.py.
#   tools/coverage.sh [--no-build] [report options, see tools/coverage_report.py --help]
# The report goes to stdout; build/coverage/coverage.json keeps the raw per-function data.
set -euo pipefail
cd "$(dirname "$0")/.."
build=build/coverage
if [[ ${1:-} == --no-build ]]; then shift; else
    cmake --preset coverage >/dev/null
    cmake --build --preset coverage --target ow_tests
fi
find "$build" -name '*.gcda' -delete
"$build/tests/ow_tests" >/dev/null || echo "coverage: some tests failed; the counts are still usable" >&2
python3 tools/coverage_report.py "$build" "$@"
