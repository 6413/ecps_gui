#!/usr/bin/env bash
# Builds the web gui into web_gui/dist. Usage: ./build.sh [--release]
# FAN_DIR points at the fan source tree (default: ../fan next to this repo), run fan's web/setup.sh there once
set -euo pipefail
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
fan_dir=$(realpath "${FAN_DIR:-$here/../../fan}")
python3 "$fan_dir/web/build.py" "$here/main.cpp" --out="$here/build" --shell="$here/index.html" \
  --ldflags="--js-library $here/ecps_web.js" "$@"
mkdir -p "$here/dist"
cp "$here"/build/index.{html,js,wasm,data} "$here/bridge.js" "$here/dist/"
# the web page's own sharing, sound and file modules, bridge.js imports them
cp "$here"/../web/src/{audio,media,h264,transfers}.js "$here/dist/"
echo "built $here/dist"
