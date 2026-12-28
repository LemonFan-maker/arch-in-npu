#!/usr/bin/env bash
set -euo pipefail

KDIR="${1:?usage: $0 <linux-src-dir>}"
REPO_DIR="$(cd "$(dirname "$0")/.." && pwd)"
JOBS="$(nproc)"

cp "$REPO_DIR/guest/driver/mtk_mdla_virt.c" "$REPO_DIR/include/uapi_mdla_virt.h" \
  "$KDIR/drivers/misc/"
cp "$REPO_DIR/guest/driver/Kconfig" "$KDIR/drivers/misc/Kconfig.mtk_mdla_virt"

if ! grep -Fxq 'source "drivers/misc/Kconfig.mtk_mdla_virt"' "$KDIR/drivers/misc/Kconfig"; then
  printf '\nsource "drivers/misc/Kconfig.mtk_mdla_virt"\n' >> "$KDIR/drivers/misc/Kconfig"
fi
MDLA_OBJ="obj-\$(CONFIG_MTK_MDLA_VIRT) += mtk_mdla_virt.o"
if ! grep -Fxq "$MDLA_OBJ" "$KDIR/drivers/misc/Makefile"; then
  printf '\n%s\n' "$MDLA_OBJ" >> "$KDIR/drivers/misc/Makefile"
fi

# Preserve SCSI fallback defaults.
sed -i '/^config SCSI_MOD$/,/^$/s/^\([[:space:]]*tristate\)$/\1 "SCSI transport compatibility" if SCSI=n/' \
  "$KDIR/drivers/scsi/Kconfig"

make -C "$KDIR" ARCH=riscv LLVM=1 tinyconfig
"$KDIR/scripts/kconfig/merge_config.sh" -m -O "$KDIR" \
  "$KDIR/.config" "$REPO_DIR/guest/mvpu_rv64.config"
make -C "$KDIR" ARCH=riscv LLVM=1 olddefconfig
make -C "$KDIR" ARCH=riscv LLVM=1 -j"$JOBS" Image modules
cp "$KDIR/arch/riscv/boot/Image" "$REPO_DIR/guest/Image-rv64"
ls -lh "$REPO_DIR/guest/Image-rv64"
