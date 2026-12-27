#!/usr/bin/env bash
set -euo pipefail

REPO_DIR="$(cd "$(dirname "$0")/.." && pwd)"
REMOTE_DIR="/data/local/tmp/mvpu_arch"
REMOTE_DISK="/data/local/tmp/arch_riscv64.f2fs"

adb shell "mkdir -p $REMOTE_DIR"
adb push "$REPO_DIR/build/mvpu_arch" "$REMOTE_DIR/mvpu_arch"
adb push "$REPO_DIR/build/mvpu25_rv64.dtb" "$REMOTE_DIR/mvpu25_rv64.dtb"
adb push "$REPO_DIR/build/mvpu25_rv64_systemd.dtb" "$REMOTE_DIR/mvpu25_rv64_systemd.dtb"
adb push "$REPO_DIR/guest/Image-rv64" "$REMOTE_DIR/Image-rv64"
adb push "$REPO_DIR/scripts/archctl" "$REMOTE_DIR/archctl"
adb shell "chmod 755 $REMOTE_DIR/mvpu_arch $REMOTE_DIR/archctl"

if [ "${PUSH_DISK:-1}" = "1" ]; then
  adb push "$REPO_DIR/guest/arch_riscv64.f2fs" "$REMOTE_DISK"
fi

echo "pushed to $REMOTE_DIR and $REMOTE_DISK"
