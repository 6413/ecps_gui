#!/bin/bash
# The tests of ECPS, each release runs them before it goes out. Linux or WSL.
#   run.sh                   every .cpp here (test.h says how to add one), with the checks for memory errors on
#   run.sh --write-protocol  the same, and keeps messages added to prot.h in protocol.txt
#   run.sh --server <exe> [a program to run it with first ...]   server_live.cpp against a built server
# CXX: another compiler. WITCH: where WITCH is, else next to this repo
set -e
here=$(cd "$(dirname "$0")" && pwd); out=$(mktemp -d); trap 'rm -rf "$out"' EXIT
cxx=${CXX:-c++}
if [ "${1:-}" = --server ]; then
  shift; $cxx -std=c++20 -O1 "$here/server_live.cpp" -o "$out/live" -lcrypto; "$out/live" "$@"; exit
fi
flags="-std=c++20 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -Wno-builtin-macro-redefined"
jobs=
for f in "$here"/*.cpp; do
  name=$(basename "$f" .cpp); [ $name != server_live ] || continue
  extra=
  # its messages lie unaligned on purpose
  [ $name != protocol ] || extra="-I${WITCH:-$here/../../WITCH}/internal -fno-sanitize=undefined -w"
  $cxx $flags $extra -c "$f" -o "$out/$name.o" & jobs="$jobs $!"
done
bad=0; for j in $jobs; do wait $j || bad=1; done; [ $bad = 0 ]
$cxx -fsanitize=address,undefined "$out"/*.o -o "$out/tests" -lcrypto
"$out/tests" "$here" "$@"
bash "$here/nix_start.sh"
