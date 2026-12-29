#!/usr/bin/env bash
#
# mayhem/build.sh — builds the sanitized fuzz harnesses (+ -standalone reproducers) and the
# selftest used by mayhem/test.sh. Runs in the commit image as `mayhem` in /mayhem, offline:
# Granite comes from /opt/toolchains/deps/granite-53090429/src (fetched by the Dockerfile).
set -euo pipefail

[ -n "${SOURCE_DATE_EPOCH:-}" ] || unset SOURCE_DATE_EPOCH

: "${SANITIZER_FLAGS=-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer}"
: "${DEBUG_FLAGS:=-g -gdwarf-3}"
: "${CC:=clang}" ; : "${CXX:=clang++}" ; : "${LIB_FUZZING_ENGINE:=-fsanitize=fuzzer}"
: "${MAYHEM_JOBS:=$(nproc)}"
: "${COVERAGE_FLAGS=}"
export SANITIZER_FLAGS DEBUG_FLAGS CC CXX LIB_FUZZING_ENGINE MAYHEM_JOBS COVERAGE_FLAGS

: "${SRC:=/mayhem}"
export SRC
cd "$SRC"
: "${STANDALONE_FUZZ_MAIN:=/opt/mayhem/StandaloneFuzzTargetMain.c}"
export STANDALONE_FUZZ_MAIN

# 1) Sanitized build (mayhem/lsan_off.cc, which turns LeakSanitizer off at build time, is linked into
#    every fuzz and -standalone binary by mayhem/CMakeLists.txt):
#   Sanitized build: pyrowave AND Granite are compiled with $SANITIZER_FLAGS / $DEBUG_FLAGS, so the
#    whole stack the harnesses reach is instrumented; the Vulkan driver (lavapipe) is not.
cmake -S mayhem -B mayhem/build -G Ninja -DMAYHEM_MODE=fuzz -DOUT_DIR="$SRC" \
      -DCMAKE_C_FLAGS="-O1 $SANITIZER_FLAGS -fsanitize=fuzzer-no-link $DEBUG_FLAGS" \
      -DCMAKE_CXX_FLAGS="-O1 $SANITIZER_FLAGS -fsanitize=fuzzer-no-link $DEBUG_FLAGS"
cmake --build mayhem/build -j"$MAYHEM_JOBS" \
      --target fuzz_decoder fuzz_decoder-standalone fuzz_encoder fuzz_encoder-standalone \
               fuzz_y4m fuzz_y4m-standalone

# 2) The functional oracle, with the project's NORMAL flags (no sanitizers), in its own build dir.
cmake -S mayhem -B mayhem/build-tests -G Ninja -DMAYHEM_MODE=test -DOUT_DIR="$SRC" \
      -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_C_FLAGS="$COVERAGE_FLAGS" -DCMAKE_CXX_FLAGS="$COVERAGE_FLAGS"
cmake --build mayhem/build-tests -j"$MAYHEM_JOBS" --target selftest
