#!/bin/bash
# Builds the web page: this same client, compiled for the browser by fan (fan/web/README.md), into web/. The built page
# is kept in git: a server needs only that folder next to it, no compiler and no other program.
#   FAN=~/fan bash nix/build-web.sh        FAN is a fan checkout where web/setup.sh has run once (Linux or WSL)
# DEBUG=1 builds one with names in its errors, into build/web_debug
set -euo pipefail
repo=$(cd "$(dirname "$0")/.." && pwd)
FAN=$(cd "${FAN:-$repo/../fan}" && pwd)
OUT=${OUT:-$repo/web}
WORK=${WORK:-$FAN/build/ecps_web}
mode=--release
if [ -n "${DEBUG:-}" ]; then
  mode=
  OUT=$repo/build/web_debug
  WORK=${WORK}_debug
fi

source "$FAN/third_party/fan/emsdk/emsdk_env.sh" 2>/dev/null
client=$repo/client
cd "$FAN"
# the server passes every connection on to its own port, whatever address the client names
python3 -u web/build.py $(ls "$client"/*.cpp | grep -v gui_pch) --engine $mode --modules="$client" --include="$client,$repo" \
  --title=ecps --args=--server=127.0.0.1:43254 --out="$WORK" \
  --data="$client/fonts@/data/fonts,$client/images@/data/images,$FAN/icons@/data/icons"
mkdir -p "$OUT"
# all of them: index.aw.js and index.ww.js are the sound's, without them the page is silent
cp "$WORK"/index.* "$OUT"/
echo "the page is in $OUT"
