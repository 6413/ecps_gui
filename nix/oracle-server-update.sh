#!/bin/bash
# sudo ecps-server-update (or ecps-update): the newest ecps server and web page on an Oracle instance. Installed as
# /usr/local/bin/ecps-server-update by oracle-cloud-init.sh. A server set up before this came gets it with
#   curl -sfL https://raw.githubusercontent.com/6413/ecps_gui/main/nix/oracle-server-update.sh | sudo tee /usr/local/bin/ecps-server-update >/dev/null
#
# A release has the server ready made for x86_64 and ARM (ecps_server_linux_<x86_64 or aarch64>.tar.xz, with every library it needs
# and the web page): it is
# downloaded and tried before it takes over, some seconds in all. Compiled here with Nix, which took a small server 4 to
# 12 minutes each time, only when there is none for this version or this computer, or it doesn't start.
# ECPS_COMPILE=1 always compiles
set -euo pipefail
REPO=6413/ecps_gui
NIX=/nix/var/nix/profiles/default/bin/nix
D=/opt/ecps
mkdir -p $D
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

# SELinux (Oracle Linux) only lets systemd start programs labelled as programs
runnable() {
  if command -v getenforce >/dev/null && [ "$(getenforce)" = "Enforcing" ]; then
    chcon -t bin_t "$@" || true
  fi
}

# ---- which version: the newest release. A commit is on GitHub a little before its release, whoever updates by the commits
# (oracle-auto-update.sh) would get the old one again: that release is waited for
of() { sed -n 's/.*ecps_version = "\([0-9.]*\)".*/\1/p'; }
released() { curl -sI --max-time 20 "https://github.com/$REPO/releases/latest" | tr -d '\r' | sed -n 's#^[Ll]ocation: .*/tag/v\([0-9.]*\)$#\1#p'; }
file_of() { echo "https://github.com/$REPO/releases/download/v$1/ecps_server_linux_$(uname -m).tar.xz"; }
version=$(released || true)
# not from raw.githubusercontent.com first, that one can be five minutes old
newest=$({ curl -sfL --max-time 20 -H 'Accept: application/vnd.github.raw' "https://api.github.com/repos/$REPO/contents/client/version.h" ||
  curl -sfL --max-time 20 "https://raw.githubusercontent.com/$REPO/main/client/version.h"; } | of || true)
if [ -z "$version" ]; then
  version=$newest
elif [ -n "$newest" ] && [ "$newest" != "$version" ] && [ "$(printf '%s\n' "$newest" "$version" | sort -V | tail -1)" = "$newest" ]; then
  echo "v$newest is on its way, waiting for its release"
  for _ in $(seq 18); do
    if curl -sfIL --max-time 20 -o /dev/null "$(file_of "$newest")"; then version=$newest; break; fi
    sleep 10
  done
fi

ready_made() {
  local arch=$(uname -m)
  [[ $arch = x86_64 || $arch = aarch64 ]] && [ "${ECPS_COMPILE:-0}" != 1 ] && [ -n "$version" ] && command -v python3 >/dev/null || return 1
  local url=$(file_of "$version")
  echo "downloading the ready made server v$version"
  curl -sfL --retry 3 --max-time 180 "$url" -o "$work/server.tar.xz" || { echo "there is none"; return 1; }
  # tar is not on every image, python3 is
  python3 - "$work/server.tar.xz" "$work/new" <<'PY' || return 1
import sys, tarfile
with tarfile.open(sys.argv[1]) as t:
    t.extractall(sys.argv[2], **({'filter': 'data'} if hasattr(tarfile, 'data_filter') else {}))
PY
  # tried on a port of its own, in an empty folder: it has to say its version and be up still
  mkdir "$work/try"
  chmod -R a+rX "$work"
  (cd "$work/try" && WEB_PORT=43991 WEB_RTC_PORT=0 timeout 3 "$work/new/bin/ecps-server" 43990 < /dev/null > "$work/said" 2>&1) && r=0 || r=$?
  if [ "$r" != 124 ] || ! grep -q "ecps server v$version" "$work/said"; then
    echo "it does not run here (exit $r):"; head -5 "$work/said"
    return 1
  fi
  local to=$D/ready/$version
  mkdir -p $D/ready
  rm -rf "$to.new"
  mv "$work/new" "$to.new"
  chown -R root:root "$to.new"
  # the same version again: the running one keeps its open files
  rm -rf "$to"
  mv "$to.new" "$to"
  runnable "$to"/bin/* "$to"/lib/*
  ln -sfn "$to" $D/server
  # the last three stay, to go back to
  ls -1dt $D/ready/* | tail -n +4 | xargs -r rm -rf
}

if ! ready_made; then
  if [ ! -x $NIX ]; then
    echo "no ready made server v$version for this computer, and no Nix to compile one: nothing was changed"
    exit 1
  fi
  echo "building the ecps server from github:$REPO (the first build takes a while)"
  # the repo has no flake.lock, nix makes one for the build and must not try to write it back to GitHub
  $NIX build --refresh --no-write-lock-file "github:$REPO#ecps-server" --out-link $D/server
  runnable "$(readlink -f $D/server/bin/ecps-server)"
fi
echo "done: $(readlink -f $D/server)"
# ---- the web page comes with the server. One from before that has it in a folder of its own, from git
page=$D/web-src
conf=/etc/systemd/system/ecps-server.service.d/web.conf
page_from() {
  if [ -f $conf ] && ! grep -qx "Environment=ECPS_WEB_DIR=$1" $conf; then
    sed -i "s#^Environment=ECPS_WEB_DIR=.*#Environment=ECPS_WEB_DIR=$1#" $conf
    systemctl daemon-reload
  fi
}
if [ -f $D/server/web/index.wasm ]; then
  page_from $D/server/web
  echo "web page: the server's own"
elif [ -d $page/.git ]; then
  if git -C $page fetch -q --depth 1 origin HEAD; then git -C $page reset -q --hard FETCH_HEAD; fi
  page_from $page/web
  echo "web page: $(git -C $page log -1 --format='%h %s' | cut -c1-80)"
fi
# the server asks for 8 MB of room for datagrams, Linux gives 208 KB of it by default: a keyframe or two, what comes
# while the server is busy with something else is lost
if [ ! -f /etc/sysctl.d/60-ecps.conf ]; then
  printf 'net.core.rmem_max = 8388608\nnet.core.wmem_max = 8388608\n' > /etc/sysctl.d/60-ecps.conf
  sysctl -q -p /etc/sysctl.d/60-ecps.conf || true
fi
systemctl restart ecps-server 2>/dev/null || true
