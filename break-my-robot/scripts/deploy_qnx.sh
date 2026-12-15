#!/bin/sh
# Build for QNX 8.0 and copy everything to the QEMU (or RPi5) target.
#   source ~/qnx800/qnxsdp-env.sh
#   ./scripts/deploy_qnx.sh <target-ip> [x86_64|aarch64le]
# Get the IP of the QEMU image with:  mkqnximage --getip
set -e
IP=${1:?usage: deploy_qnx.sh <target-ip> [arch]}
ARCH=${2:-x86_64}
DIR=${BMR_TARGET_DIR:-/tmp/break-my-robot}
cd "$(dirname "$0")/.."
command -v qcc >/dev/null || { echo "qcc not found: source qnxsdp-env.sh first"; exit 1; }
make qnx ARCH="$ARCH"
ssh root@"$IP" "mkdir -p $DIR/bin $DIR/web"
scp build/qnx-"$ARCH"/* root@"$IP":"$DIR"/bin/
scp web/server.py web/index.html root@"$IP":"$DIR"/web/
[ -f web/replay.json ] && scp web/replay.json root@"$IP":"$DIR"/web/ || true
scp scripts/start_qnx.sh root@"$IP":"$DIR"/
echo "Deployed. Start it with:  ssh root@$IP sh $DIR/start_qnx.sh"
echo "Dashboard:                http://$IP:8080"
