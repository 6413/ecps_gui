#!/bin/bash
# sudo ecps-server-update (or ecps-update): the newest ecps server and web page on an Oracle instance. Installed as
# /usr/local/bin/ecps-server-update by oracle-cloud-init.sh. A server set up before this came gets it with
#   curl -sfL https://raw.githubusercontent.com/6413/ecps_gui/main/nix/oracle-server-update.sh | sudo tee /usr/local/bin/ecps-server-update >/dev/null
#
# A release has the server ready made for x86_64 (ecps_server_linux_x86_64.tar.xz, with every library it needs): it is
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

# ---- the page's files are fetched first and put in place last, together with the server
page=$D/web-src
if [ -d $page/.git ]; then
  git -C $page fetch -q --depth 1 origin HEAD
  version=$(git -C $page show FETCH_HEAD:client/version.h)
else
  version=$(curl -sfL "https://raw.githubusercontent.com/$REPO/main/client/version.h")
fi
version=$(sed -n 's/.*ecps_version = "\([0-9.]*\)".*/\1/p' <<< "$version")

ready_made() {
  [ "$(uname -m)" = x86_64 ] && [ "${ECPS_COMPILE:-0}" != 1 ] && [ -n "$version" ] && command -v python3 >/dev/null || return 1
  local url=https://github.com/$REPO/releases/download/v$version/ecps_server_linux_x86_64.tar.xz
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
  (cd "$work/try" && WEB_PORT=0 WEB_RTC_PORT=0 timeout 3 "$work/new/bin/ecps-server" 43990 < /dev/null > "$work/said" 2>&1) && r=0 || r=$?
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
  echo "building the ecps server from github:$REPO (the first build takes a while)"
  # the repo has no flake.lock, nix makes one for the build and must not try to write it back to GitHub
  $NIX build --refresh --no-write-lock-file "github:$REPO#ecps-server" --out-link $D/server
  runnable "$(readlink -f $D/server/bin/ecps-server)"
fi
echo "done: $(readlink -f $D/server)"
if [ -d $page/.git ]; then
  git -C $page reset -q --hard FETCH_HEAD
  echo "web page: $(git -C $page log -1 --format='%h %s' | cut -c1-80)"
fi
# the server asks for 8 MB of room for datagrams, Linux gives 208 KB of it by default: a keyframe or two, what comes
# while the server is busy with something else is lost
if [ ! -f /etc/sysctl.d/60-ecps.conf ]; then
  printf 'net.core.rmem_max = 8388608\nnet.core.wmem_max = 8388608\n' > /etc/sysctl.d/60-ecps.conf
  sysctl -q -p /etc/sysctl.d/60-ecps.conf || true
fi
systemctl restart ecps-server 2>/dev/null || true
