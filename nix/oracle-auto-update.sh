#!/bin/bash
# Makes an Oracle server (set up with oracle-cloud-init.sh) update itself: every 10 minutes it looks at the newest
# commit on GitHub and, when it changed, runs ecps-update (server and web page). Run once on the server:
#   curl -sL https://raw.githubusercontent.com/6413/ecps_gui/main/nix/oracle-auto-update.sh | sudo bash
# Log: journalctl -u ecps-auto-update     Off: sudo systemctl disable --now ecps-auto-update.timer
set -euo pipefail

cat > /usr/local/bin/ecps-auto-update <<'EOF'
#!/bin/bash
set -euo pipefail
state=/var/lib/ecps-auto-update
mkdir -p $state
latest=$(git ls-remote https://github.com/6413/ecps_gui.git HEAD | cut -f1)
if [ -z "$latest" ]; then
  echo "could not reach GitHub"
  exit 0
fi
if [ "$latest" = "$(cat $state/commit 2>/dev/null || true)" ]; then
  exit 0
fi
echo "new commit $latest, updating"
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
Description=update ecps when GitHub has a new commit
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
