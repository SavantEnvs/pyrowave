#!/usr/bin/env bash
#
# mayhem/test.sh — RUNS the functional tests built by mayhem/build.sh (mayhem/selftest): known-answer
# checks of the y4m reader and of the PyroWave encode -> decode round trip on a known picture.
# Each test prints "PASS <name>" or "FAIL <name>"; a missing/neutered runner prints nothing and fails.
set -uo pipefail
[ -n "${SOURCE_DATE_EPOCH:-}" ] || unset SOURCE_DATE_EPOCH
: "${SRC:=/mayhem}"
cd "$SRC"
EXPECTED=9

emit_ctrf() {
  local tool="$1" passed="$2" failed="$3" skipped="${4:-0}" pending="${5:-0}" other="${6:-0}"
  local tests=$(( passed + failed + skipped + pending + other ))
  cat > "${CTRF_REPORT:-$SRC/ctrf-report.json}" <<JSON
{
  "results": {
    "tool": { "name": "$tool" },
    "summary": {
      "tests": $tests,
      "passed": $passed,
      "failed": $failed,
      "pending": $pending,
      "skipped": $skipped,
      "other": $other
    }
  }
}
JSON
  printf 'CTRF {"results":{"tool":{"name":"%s"},"summary":{"tests":%d,"passed":%d,"failed":%d,"pending":%d,"skipped":%d,"other":%d}}}\n' \
    "$tool" "$tests" "$passed" "$failed" "$pending" "$skipped" "$other"
  [ "$failed" -eq 0 ]
}

if [ ! -x mayhem/selftest ]; then
  echo "mayhem/selftest missing: build.sh did not produce it" >&2
  emit_ctrf "pyrowave-selftest" 0 1 0
  exit $?
fi

out="$(mayhem/selftest 2>&1)"; rc=$?
echo "$out"
passed=$(printf '%s\n' "$out" | grep -c '^PASS ')
failed=$(printf '%s\n' "$out" | grep -c '^FAIL ')
# Tests that never reported (crash, early exit) count as failures.
missing=$(( EXPECTED - passed - failed ))
[ "$missing" -gt 0 ] && failed=$(( failed + missing ))
[ "$rc" -ne 0 ] && [ "$failed" -eq 0 ] && failed=1
emit_ctrf "pyrowave-selftest" "$passed" "$failed" 0
