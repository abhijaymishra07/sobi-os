#!/usr/bin/env bash
set -uo pipefail

source "$(dirname "${BASH_SOURCE[0]}")/lib/run_qemu_test.sh"

failures=0

run_qemu_test bench "test=bench" "${QEMU_EXIT_PASS}" \
    "boot: ok" \
    "bench: syscall" \
    "bench: yield loop" \
    || failures=$((failures + 1))

if [[ ${failures} -eq 0 ]]; then
    echo "bench_test: all tests passed"
    exit 0
fi
echo "bench_test: ${failures} test(s) failed"
exit 1
