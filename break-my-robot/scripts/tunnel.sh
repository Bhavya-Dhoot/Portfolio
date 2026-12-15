#!/bin/sh
# Runs on YOUR PC (the host of the QEMU VM). Exposes the dashboard through a
# free, account-less Cloudflare Quick Tunnel. The URL changes on every run
# and dies when you press Ctrl-C (keeps exposure temporary, see README).
#   ./scripts/tunnel.sh <target-ip>
IP=${1:?usage: tunnel.sh <target-ip>}
command -v cloudflared >/dev/null || { echo "install cloudflared: https://developers.cloudflare.com/cloudflare-one/connections/connect-networks/downloads/"; exit 1; }
exec cloudflared tunnel --url "http://$IP:8080"
