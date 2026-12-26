#!/bin/bash
# Makes an Oracle server (set up with oracle-cloud-init.sh) update itself: every 10 minutes it looks on GitHub for
# a new commit that changes the server or the web page and then runs ecps-update. Client-only commits are skipped. Run once on the server:
#   curl -sL https://raw.githubusercontent.com/6413/ecps_gui/main/nix/oracle-auto-update.sh | sudo bash
# Log: journalctl -u ecps-auto-update     Off: sudo systemctl disable --now ecps-auto-update.timer
set -euo pipefail

cat > /usr/local/bin/ecps-auto-update <<'EOF'
#!/bin/bash
set -euo pipefail
state=/var/lib/ecps-auto-update
mkdir -p $state
# only what the server and the web page are built from: a client-only change doesn't update the server
paths="server prot.h web flake.nix nix/server.nix nix/oracle-server-update.sh compile_server.sh"
# a copy of the history without the files, small and fast to fetch
if [ ! -d $state/repo ]; then
  git clone -q --filter=blob:none --no-checkout https://github.com/6413/ecps_gui.git $state/repo
fi
if ! git -C $state/repo fetch -q origin; then
  echo "could not reach GitHub"
  exit 0
fi
latest=$(git -C $state/repo log -1 --format=%H origin/HEAD -- $paths)
if [ -z "$latest" ] || [ "$latest" = "$(cat $state/commit 2>/dev/null || true)" ]; then
  exit 0
fi
echo "server change in $latest, updating"
if [ -x /usr/local/bin/ecps-update ]; then
  /usr/local/bin/ecps-update
else
  /usr/local/bin/ecps-server-update
fi
echo "$latest" > $state/commit
EOF
chmod +x /usr/local/bin/ecps-auto-update

cat > /etc/systemd/system/ecps-auto-update.service <<'EOF'
[Unit]
Description=update the ecps server when GitHub has a server change
After=network-online.target
Wants=network-online.target

[Service]
Type=oneshot
ExecStart=/usr/local/bin/ecps-auto-update
TimeoutStartSec=2h
EOF

cat > /etc/systemd/system/ecps-auto-update.timer <<'EOF'
[Unit]
Description=look for a new ecps commit every 10 minutes

[Timer]
OnBootSec=2min
OnUnitInactiveSec=10min

[Install]
WantedBy=timers.target
EOF

systemctl daemon-reload
systemctl enable --now ecps-auto-update.timer
echo "auto update on: every 10 minutes, log with journalctl -u ecps-auto-update"
