#!/usr/bin/env bash
set -uo pipefail

source "$(dirname "${BASH_SOURCE[0]}")/lib/run_qemu_test.sh"

failures=0

run_qemu_test fork "test=fork" "${QEMU_EXIT_PASS}" \
    "boot: ok" \
    "fork: cow ok" \
    "exec: hello via exec" \
    "demand: ok" \
    || failures=$((failures + 1))

if [[ ${failures} -eq 0 ]]; then
    echo "fork_test: all tests passed"
    exit 0
fi
echo "fork_test: ${failures} test(s) failed"
exit 1
