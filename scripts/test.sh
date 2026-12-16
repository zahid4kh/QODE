#!/usr/bin/env bash
# Build QODE (incrementally, into build/ as scripts/compile.sh does), then the test suites in tests/ into build/tests,
# and run them headless. The suites link QODE's object files from build/, so only the test files are compiled again.
#   scripts/test.sh                    every suite
#   QODE_SUITE=Chat scripts/test.sh    the suites whose class name contains "Chat"
#   scripts/test.sh -- <QtTest args>   e.g. -- -v2, or a test function name
# QODE_JOBS sets make's parallel jobs (default 4); everything runs under nice.
set -euo pipefail
cd "$(dirname "$0")/.."
source scripts/ui.sh
source scripts/qt.sh

JOBS="${QODE_JOBS:-4}"
QMAKE_ARGS=()
TEST_ARGS=()
while [ $# -gt 0 ]; do
    if [ "$1" = "--" ]; then shift; TEST_ARGS=("$@"); break; fi
    QMAKE_ARGS+=("$1"); shift
done

banner "QODE tests" "Qt $QT_VERSION_USED, $JOBS jobs"
qt_prepare_build_dir build
(
    cd build
    [ -f Makefile ] || "$QMAKE" ../QODE.pro CONFIG+=release ${QMAKE_ARGS[@]+"${QMAKE_ARGS[@]}"}
    nice -n 10 make -j"$JOBS" >/dev/null
)
mkdir -p build/tests
(
    cd build/tests
    "$QMAKE" ../../tests/tests.pro CONFIG+=release ${QMAKE_ARGS[@]+"${QMAKE_ARGS[@]}"} >/dev/null
    nice -n 10 make -j"$JOBS" >/dev/null
)
ok "Built build/tests/qode_tests"
timeout --kill-after=10 "${QODE_TEST_TIMEOUT:-3600}" nice -n 10 ./build/tests/qode_tests ${TEST_ARGS[@]+"${TEST_ARGS[@]}"}
