#!/bin/bash
# Adds the web page (watch and share from a browser) next to the ecps server on an Oracle instance.
# Run once on an instance that has the server (oracle-cloud-init.sh):
#   curl -sL https://raw.githubusercontent.com/6413/ecps_gui/main/nix/oracle-web-setup.sh | sudo bash
#
# What it does: the ecps server starts the web gateway itself (on 127.0.0.1:8080, from /opt/ecps/web-src/web), and
# Caddy puts it on https (browsers only decode video on https pages) with a free certificate. Without a domain of your own the address is
# https://<ip-with-dashes>.sslip.io, set DOMAIN=your.domain before running to use your own.
# The VCN security list is separate: add ingress rules for TCP 80 and TCP 443 from 0.0.0.0/0 in the console.
#
# Update the server and the web page to the newest commit later: sudo ecps-server-update (or sudo ecps-update)
# Page password: /etc/ecps/web.env (WEB_PASSWORD, empty means none), then: sudo systemctl restart ecps-server
# Logs: journalctl -u ecps-server -f (the gateway's lines are there too)      journalctl -u ecps-caddy -f
set -euo pipefail
exec > >(tee -a /var/log/ecps-web-setup.log) 2>&1
echo "=== ecps web setup $(date)"

REPO=https://github.com/6413/ecps_gui.git
NIX=/nix/var/nix/profiles/default/bin/nix
ECPS_PORT=${ECPS_PORT:-43254}

if [ "$(id -u)" != 0 ]; then
  echo "run it with sudo"
  exit 1
fi
if [ ! -x "$NIX" ]; then
  echo "Nix is missing: set up the server first (oracle-cloud-init.sh)"
  exit 1
fi
command -v git >/dev/null || dnf install -y git || apt-get install -y git

# ---- the address: your own domain, or one made from the public ip
if [ -z "${DOMAIN:-}" ]; then
  ip=$(curl -s4 --max-time 10 https://api.ipify.org || true)
  if [ -z "$ip" ]; then
    echo "could not find the public ip, run again with DOMAIN=..."
    exit 1
  fi
  DOMAIN="${ip//./-}.sslip.io"
fi
echo "web address: https://$DOMAIN"

id ecps >/dev/null 2>&1 || useradd --system --home-dir /var/lib/ecps --create-home --shell /usr/sbin/nologin ecps
mkdir -p /opt/ecps /etc/ecps /var/lib/ecps-web/caddy
chown -R ecps:ecps /var/lib/ecps-web

# ---- settings, kept when this runs again. The password is made once, change it in the file
if [ ! -f /etc/ecps/web.env ]; then
  cat > /etc/ecps/web.env <<EOF
WEB_HOST=127.0.0.1
WEB_PORT=8080
ECPS_KNOWN_HOSTS=/var/lib/ecps-web/known_hosts
WEB_PASSWORD=$(head -c 12 /dev/urandom | base64 | tr -dc 'A-Za-z0-9' | head -c 12)
EOF
  chmod 640 /etc/ecps/web.env
  chgrp ecps /etc/ecps/web.env
fi
# what the stream links made in the app start with
sed -i '/^ECPS_WEB_ADDRESS=/d' /etc/ecps/web.env
echo "ECPS_WEB_ADDRESS=https://$DOMAIN" >> /etc/ecps/web.env

cat > /etc/ecps/Caddyfile <<EOF
$DOMAIN {
  encode gzip
  reverse_proxy 127.0.0.1:8080
}
EOF

# ---- the update command for the web page: newest commit, build, restart
cat > /usr/local/bin/ecps-web-update <<EOF
#!/bin/bash
set -euo pipefail
$NIX build --refresh nixpkgs#nodejs_22 --out-link /opt/ecps/node
$NIX build nixpkgs#caddy --out-link /opt/ecps/caddy
if [ -d /opt/ecps/web-src/.git ]; then
  git -C /opt/ecps/web-src fetch --depth 1 origin HEAD
  git -C /opt/ecps/web-src reset --hard FETCH_HEAD
else
  git clone --depth 1 $REPO /opt/ecps/web-src
fi
cd /opt/ecps/web-src/web
export PATH=/opt/ecps/node/bin:\$PATH
npm ci --no-audit --no-fund
npm run build
# SELinux (Oracle Linux) only lets systemd start programs labelled as programs
if command -v getenforce >/dev/null && [ "\$(getenforce)" = "Enforcing" ]; then
  chcon -t bin_t "\$(readlink -f /opt/ecps/node/bin/node)" "\$(readlink -f /opt/ecps/caddy/bin/caddy)" || true
fi
# the server starts the gateway: a restart brings both up on the new commit
systemctl restart ecps-server 2>/dev/null || true
systemctl reload-or-restart ecps-caddy 2>/dev/null || true
echo "web page updated: \$(git -C /opt/ecps/web-src log -1 --format='%h %s' | cut -c1-80)"
EOF
chmod +x /usr/local/bin/ecps-web-update
ln -sf /usr/local/bin/ecps-web-update /usr/bin/ecps-web-update

# ---- the web page ships with the server: the server's update command updates the page too (a server set up before
# the page has a command without that), and ecps-update is a shorter name for it
if [ -f /usr/local/bin/ecps-server-update ] && ! grep -q ecps-web-update /usr/local/bin/ecps-server-update; then
  cat >> /usr/local/bin/ecps-server-update <<'EOF'
# the web page ships with the server: the same commit, updated together
if [ -x /usr/local/bin/ecps-web-update ]; then
  /usr/local/bin/ecps-web-update
fi
EOF
fi
cat > /usr/local/bin/ecps-update <<'EOF'
#!/bin/bash
exec /usr/local/bin/ecps-server-update "$@"
EOF
chmod +x /usr/local/bin/ecps-update
ln -sf /usr/local/bin/ecps-update /usr/bin/ecps-update

# ---- the server starts the gateway: it is told where the page and node are, and the page's settings
mkdir -p /etc/systemd/system/ecps-server.service.d
cat > /etc/systemd/system/ecps-server.service.d/web.conf <<EOF
[Service]
EnvironmentFile=-/etc/ecps/web.env
Environment=ECPS_WEB_DIR=/opt/ecps/web-src/web ECPS_NODE=/opt/ecps/node/bin/node
EOF
# an earlier setup ran the gateway as its own service
if [ -f /etc/systemd/system/ecps-web.service ]; then
  systemctl disable --now ecps-web 2>/dev/null || true
  rm -f /etc/systemd/system/ecps-web.service
fi

cat > /etc/systemd/system/ecps-caddy.service <<EOF
[Unit]
Description=https for the ecps web page
After=network-online.target
Wants=network-online.target

[Service]
User=ecps
Environment=XDG_DATA_HOME=/var/lib/ecps-web/caddy XDG_CONFIG_HOME=/var/lib/ecps-web/caddy
ExecStart=/opt/ecps/caddy/bin/caddy run --config /etc/ecps/Caddyfile --adapter caddyfile
ExecReload=/opt/ecps/caddy/bin/caddy reload --config /etc/ecps/Caddyfile --adapter caddyfile
AmbientCapabilities=CAP_NET_BIND_SERVICE
Restart=always
RestartSec=5

[Install]
WantedBy=multi-user.target
EOF
systemctl daemon-reload

systemctl enable ecps-caddy
/usr/local/bin/ecps-web-update

# ---- the instance's own firewall: 80 for the certificate, 443 for the page
if command -v firewall-cmd >/dev/null && systemctl is-active --quiet firewalld; then
  firewall-cmd --permanent --add-service=http --add-service=https
  firewall-cmd --reload
elif command -v iptables >/dev/null; then
  for port in 80 443; do
    iptables -C INPUT -p tcp --dport $port -j ACCEPT 2>/dev/null || iptables -I INPUT 1 -p tcp --dport $port -j ACCEPT
  done
  if command -v netfilter-persistent >/dev/null; then
    netfilter-persistent save
  elif [ -d /etc/iptables ]; then
    iptables-save > /etc/iptables/rules.v4
  fi
fi

echo "=== the web page: https://$DOMAIN"
echo "page password: $(grep ^WEB_PASSWORD= /etc/ecps/web.env | cut -d= -f2-)  (empty means none, change it in /etc/ecps/web.env)"
echo "Remember the VCN security list: ingress TCP 80 and TCP 443 from 0.0.0.0/0"
echo "Update everything later: sudo ecps-update"
