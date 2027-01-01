#!/bin/sh
set -eu

script_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build_dir=${MINMEA_TEST_BUILD_DIR:-$script_dir/build-tests}

cmake -S "$script_dir/test-build" -B "$build_dir" \
    -DCMAKE_RUNTIME_OUTPUT_DIRECTORY="$script_dir"
cmake --build "$build_dir" --target minmea_tests
ctest --test-dir "$build_dir" --output-on-failure
