#!/usr/bin/env bash
# Build and install govwatch on Ubuntu 24.04. Run as root from the repo root.
set -euo pipefail

apt-get update
apt-get install -y --no-install-recommends build-essential cmake libcurl4-openssl-dev ca-certificates chrony

cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
./build/govwatch_selftest

id govwatch >/dev/null 2>&1 || useradd --system --no-create-home --shell /usr/sbin/nologin govwatch
install -d -m 0755 /opt/govwatch
install -m 0755 build/govwatch /opt/govwatch/govwatch
install -d -m 0750 -g govwatch /etc/govwatch
[ -f /etc/govwatch/config.json ] || install -m 0640 -g govwatch config.example.json /etc/govwatch/config.json
install -d -m 0700 /etc/govwatch/creds
install -m 0644 deploy/govwatch.service /etc/systemd/system/govwatch.service
systemctl daemon-reload

cat <<'EOF'

Installed. Next:
  1. Secrets (one value per file, chmod 600, owned by root):
       /etc/govwatch/creds/hl_agent_key        Hyperliquid API-wallet private key
       /etc/govwatch/creds/telegram_bot_token  from @BotFather
       /etc/govwatch/creds/ntfy_token          ntfy access token (tk_...)
  2. Edit /etc/govwatch/config.json (state_file / kill_switch_file under /var/lib/govwatch).
  3. Validate (read-only):
       CREDENTIALS_DIRECTORY=/etc/govwatch/creds /opt/govwatch/govwatch --config /etc/govwatch/config.json --check
       CREDENTIALS_DIRECTORY=/etc/govwatch/creds /opt/govwatch/govwatch --config /etc/govwatch/config.json --test-alert
  4. systemctl enable --now govwatch && journalctl -u govwatch -f
EOF
