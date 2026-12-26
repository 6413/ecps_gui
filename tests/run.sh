#!/bin/bash
# builds and runs tests.cpp with the checks for memory errors on. CXX: another compiler
set -e
here=$(cd "$(dirname "$0")" && pwd); out=$(mktemp -d); trap 'rm -rf "$out"' EXIT
${CXX:-c++} -std=c++20 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all "$here/tests.cpp" -o "$out/tests"
"$out/tests"
