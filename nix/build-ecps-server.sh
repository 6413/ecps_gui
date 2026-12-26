#!/usr/bin/env bash
# Builds the headless ecps server inside a fan source tree using only libraries
# already installed in the environment, like build-ecps.sh does for the client.
# The server only imports fan.event, fan.print and fan.network.crypto (a core module
# on OpenSSL), so fan is built with every optional feature off: no window, Vulkan,
# shaderc or GUI.
#
# Usage: build-ecps-server.sh <writable-fan-src> <ecps-src> [gcc|clang]
# Extra flags can be passed with ECPS_EXTRA_CFLAGS / ECPS_EXTRA_LDFLAGS.
set -euo pipefail

fan_src=$1
ecps_src=$(realpath "$2")
compiler=${3:-gcc}
# a share of the threads (30 % by default, ECPS_BUILD_PERCENT), so the machine stays usable; ECPS_BUILD_JOBS sets it outright
threads=${NIX_BUILD_CORES:-0}
if [ "$threads" -le 0 ] 2>/dev/null; then threads=$(nproc); fi
jobs=${ECPS_BUILD_JOBS:-$(( threads * ${ECPS_BUILD_PERCENT:-30} / 100 ))}
if [ "$jobs" -lt 1 ] 2>/dev/null; then jobs=1; fi

cd "$fan_src"

# Every dependency fan pulls through add_requires comes from the environment instead.
sed -i '1i function add_requires(...) end\nfunction add_requireconfs(...) end\nfunction add_packages(...) end' xmake.lua

# WITCH's NET and EV headers; install.sh would git clone them.
for dir in WITCH BCOL BLL BVEC BDBT bcontainer; do
  [[ -d third_party/fan/include/$dir ]] || { echo "missing third_party/fan/include/$dir" >&2; exit 1; }
done
touch third_party/fan/.core.stamp

# fan.event and WITCH EV (the server's TCP/UDP loop, EV_set_backend 1 in ecps_server.cpp) both run on libuv
pkgs="libuv openssl"
cflags="$(pkg-config --cflags $pkgs) ${ECPS_EXTRA_CFLAGS:-}"
ldflags="$(pkg-config --libs $pkgs) ${ECPS_EXTRA_LDFLAGS:-}"

# char has no sign on ARM, the code was written where it has one
arch=${ECPS_ARCH:-$(uname -m)}
if [ "$arch" = aarch64 ]; then cflags="$cflags -fsigned-char"; fi
# ECPS_ARCH=aarch64 on an x86_64 computer: clang builds for the other one, with its gcc's libraries
cross=()
if [ "$arch" != "$(uname -m)" ]; then
  cflags="$cflags --target=$arch-linux-gnu"
  # fan asks for gold or mold, --ld-path goes before that: lld links for every kind
  ldflags="$ldflags --target=$arch-linux-gnu --ld-path=$(command -v ld.lld) -Wl,--sysroot=$($arch-linux-gnu-gcc -print-sysroot)"
  cross=(-p linux -a "$([ "$arch" = aarch64 ] && echo arm64 || echo "$arch")")
fi

# WebRTC for the browsers' streams: ECPS_RTC is where fan's web/libdatachannel.sh put it. Without it they get WebSockets
if [ -n "${ECPS_RTC:-}" ]; then
  cflags="$cflags -DFAN_WEB_RTC -I$ECPS_RTC/include"
  ldflags="$ldflags -L$ECPS_RTC/lib -ldatachannel-static -ljuice-static -lusrsctp -lssl -lcrypto"
fi

# xmake dedups repeated flag tokens, which turns "-isystem a -isystem b" into
# "-isystem a b"; join path flags with their argument so nothing gets dropped
join_flags() {
  tr -s '[:space:]' ' ' <<< "$1" |
    sed -E 's/(^| )(-cxx-isystem|-isystem-after|-isystem|-idirafter|-iquote|-I|-L|-B) +/\1\2/g'
}
cflags=$(join_flags "$cflags")
ldflags=$(join_flags "$ldflags")

# a path left on its own would be read by clang-scan-deps as an input file
for flag in $cflags $ldflags; do
  if [[ $flag == /* ]]; then
    echo "build-ecps-server.sh: path without a flag in compiler flags: $flag" >&2
    echo "cflags: $cflags" >&2
    exit 1
  fi
done

# only the fan modules the server imports and what they import in turn (the module files), not all of fan's core
only=$(bash "$ecps_src/nix/fan-modules.sh" . "$ecps_src"/server/*.cpp "$ecps_src"/server/*.h)
echo "fan modules for the server: $only"

xmake f -y -c -m release "${cross[@]}" --compiler="$compiler" --toolchain="$compiler" \
  --FAN_WINDOW=n --FAN_2D=n --FAN_GUI=n --FAN_PHYSICS_2D=n --FAN_JSON=n \
  --FAN_NETWORK=n --FAN_VIDEO=n --FAN_FMT=n --FAN_SHADERC=n \
  --FAN_3D=n --FAN_AUDIO=n --FAN_WAYLAND_SCREEN=n --FAN_REFLECTION=n \
  --FAN_ONLY="$only" \
  --main="$ecps_src/server/ecps_server.cpp" \
  --cxflags="$cflags" --ldflags="$ldflags"
nice -n 10 xmake -y -j"$jobs" a.exe
