#!/bin/sh
# Runs the offline tests on Linux / macOS / WSL (the GUI itself is Windows-only).
set -e
CORE="src/dns_protocol.c src/dns_engine.c src/dns_cache.c src/analytics.c src/logger.c src/health_monitor.c src/platform.c"
mkdir -p .tmp_tests
gcc -Wall -Wextra -Isrc tests/unit_tests.c  $CORE -o .tmp_tests/unit_tests  -lpthread
gcc -Wall -Wextra -Isrc tests/engine_test.c $CORE -o .tmp_tests/engine_test -lpthread
( cd .tmp_tests && ./unit_tests && ./engine_test )
rm -rf .tmp_tests
echo "All offline tests passed."
