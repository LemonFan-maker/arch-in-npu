#!/usr/bin/env bash
set -euo pipefail

KDIR="${1:?usage: $0 <linux-src-dir>}"
REPO_DIR="$(cd "$(dirname "$0")/.." && pwd)"
JOBS="$(nproc)"

make -C "$KDIR" ARCH=riscv LLVM=1 tinyconfig
"$KDIR/scripts/kconfig/merge_config.sh" -m -O "$KDIR" \
  "$KDIR/.config" "$REPO_DIR/guest/mvpu_rv64.config"
make -C "$KDIR" ARCH=riscv LLVM=1 olddefconfig
make -C "$KDIR" ARCH=riscv LLVM=1 -j"$JOBS" Image modules
cp "$KDIR/arch/riscv/boot/Image" "$REPO_DIR/guest/Image-rv64"
ls -lh "$REPO_DIR/guest/Image-rv64"
