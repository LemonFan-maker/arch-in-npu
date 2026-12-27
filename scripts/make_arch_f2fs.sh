#!/usr/bin/env bash
set -euo pipefail

ROOTFS="${1:?usage: $0 <extracted-arch-rootfs> <out.f2fs> [size-mb]}"
OUT="${2:?usage: $0 <extracted-arch-rootfs> <out.f2fs> [size-mb]}"
SIZE_MB="${3:-768}"
REPO_DIR="$(cd "$(dirname "$0")/.." && pwd)"

mkdir -p "$ROOTFS/dev" "$ROOTFS/proc" "$ROOTFS/sys" "$ROOTFS/tmp" "$ROOTFS/run" "$ROOTFS/root"

# strip bulk docs
rm -rf "$ROOTFS/usr/share/locale" "$ROOTFS/usr/share/man" "$ROOTFS/usr/share/doc" \
  "$ROOTFS/usr/share/info" "$ROOTFS/usr/share/i18n"

chmod u+w "$ROOTFS/usr/bin" "$ROOTFS/root" 2>/dev/null || true
rm -f "$ROOTFS/usr/bin/mvpu-init"
cat > "$ROOTFS/usr/bin/mvpu-init" << 'EOF'
#!/bin/sh
mount -t proc proc /proc 2>/dev/null
mount -t sysfs sysfs /sys 2>/dev/null
mount -t devtmpfs devtmpfs /dev 2>/dev/null
mkdir -p /dev/pts /dev/shm /run/sshd /var/empty
mount -t devpts devpts /dev/pts 2>/dev/null
mount -t tmpfs tmpfs /dev/shm 2>/dev/null
mount -t tmpfs tmpfs /tmp 2>/dev/null
mount -t tmpfs tmpfs /run 2>/dev/null
echo arch-mvpu > /proc/sys/kernel/hostname 2>/dev/null
export PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
export HOME=/root
export TERM=xterm-256color
export PS1="[root@arch-mvpu \W]# "

# load mdla driver
if [ -f /lib/modules/7.4.0/mtk_mdla_virt.ko ]; then
  insmod /lib/modules/7.4.0/mtk_mdla_virt.ko 2>/dev/null || true
fi

# setup eth0
ip link set lo up 2>/dev/null || true
if ip link show eth0 >/dev/null 2>&1; then
  echo 1 > /proc/sys/net/ipv6/conf/eth0/disable_ipv6 2>/dev/null || true
  ip link set eth0 up 2>/dev/null || true
  ip addr add 172.29.0.2/24 dev eth0 2>/dev/null || true
  ip route add default via 172.29.0.1 dev eth0 2>/dev/null || true
  printf "nameserver 223.5.5.5\nnameserver 8.8.8.8\n" > /etc/resolv.conf
fi

# start sshd
if [ -x /usr/bin/sshd ]; then
  ssh-keygen -A >/dev/null 2>&1 || true
  /usr/bin/sshd 2>/dev/null || true
fi

cd /root
exec setsid -c /bin/bash -i </dev/ttyS0 >/dev/ttyS0 2>&1
EOF
chmod 755 "$ROOTFS/usr/bin/mvpu-init"

# install mdla module
if [ -f "$REPO_DIR/guest/driver/mtk_mdla_virt.ko" ]; then
  mkdir -p "$ROOTFS/usr/lib/modules/7.4.0"
  cp "$REPO_DIR/guest/driver/mtk_mdla_virt.ko" "$ROOTFS/usr/lib/modules/7.4.0/mtk_mdla_virt.ko"
  printf "mtk_mdla_virt.ko:\n" > "$ROOTFS/usr/lib/modules/7.4.0/modules.dep"
  printf "alias of:N*T*Cmediatek,mt6989-mdla5-virt mtk_mdla_virt\n" > "$ROOTFS/usr/lib/modules/7.4.0/modules.alias"
  : > "$ROOTFS/usr/lib/modules/7.4.0/modules.builtin"
  : > "$ROOTFS/usr/lib/modules/7.4.0/modules.order"
fi

# http avoids tls overhead
cat > "$ROOTFS/etc/pacman.d/mirrorlist" << 'EOF'
Server = http://mirror.nju.edu.cn/archriscv/repo/$repo
Server = https://mirror.nju.edu.cn/archriscv/repo/$repo
Server = https://mirrors.sustech.edu.cn/archriscv/repo/$repo
Server = https://mirror.iscas.ac.cn/archriscv/repo/$repo
Server = https://mirrors.wsyu.edu.cn/archriscv/repo/$repo
Server = https://riscv.mirror.pkgbuild.com/repo/$repo
EOF

# systemd units
echo "arch-mvpu" > "$ROOTFS/etc/hostname"
printf "nameserver 223.5.5.5\nnameserver 8.8.8.8\n" > "$ROOTFS/etc/resolv.conf"
mkdir -p "$ROOTFS/etc/modules-load.d" "$ROOTFS/etc/systemd/network" \
  "$ROOTFS/etc/systemd/system.conf.d" \
  "$ROOTFS/etc/systemd/system/multi-user.target.wants" \
  "$ROOTFS/etc/systemd/system/getty.target.wants" \
  "$ROOTFS/etc/systemd/system/serial-getty@ttyS0.service.d"
echo "mtk_mdla_virt" > "$ROOTFS/etc/modules-load.d/mdla.conf"
cat > "$ROOTFS/etc/systemd/network/20-mvpu0.network" << 'EOF'
[Match]
Name=eth0

[Network]
Address=172.29.0.2/24
Gateway=172.29.0.1
DNS=223.5.5.5
DNS=8.8.8.8
EOF
cat > "$ROOTFS/etc/systemd/system.conf.d/mvpu.conf" << 'EOF'
[Manager]
DefaultTimeoutStartSec=300s
DefaultTimeoutStopSec=30s
EOF
cat > "$ROOTFS/etc/systemd/system/serial-getty@ttyS0.service.d/autologin.conf" << 'EOF'
[Unit]
BindsTo=
After=systemd-user-sessions.service

[Service]
ExecStart=
ExecStart=-/sbin/agetty -o '-p -f -- \\u' --noclear --keep-baud -a root 115200,57600,38400,9600 %I $TERM
EOF
ln -sf /usr/lib/systemd/system/systemd-networkd.service \
  "$ROOTFS/etc/systemd/system/multi-user.target.wants/systemd-networkd.service"
ln -sf /usr/lib/systemd/system/serial-getty@.service \
  "$ROOTFS/etc/systemd/system/getty.target.wants/serial-getty@ttyS0.service"
for u in systemd-resolved.service systemd-homed.service systemd-userdbd.service \
  systemd-userdbd.socket systemd-random-seed.service ldconfig.service \
  systemd-journal-catalog-update.service systemd-update-done.service \
  systemd-firstboot.service; do
  ln -sf /dev/null "$ROOTFS/etc/systemd/system/$u"
done

# build mdla test
clang --target=riscv64-unknown-linux-gnu -march=rv64gc -mabi=lp64d -O2 -fPIE \
  -I"$REPO_DIR/include" --sysroot="$ROOTFS" -isystem "$ROOTFS/usr/include" \
  -c "$REPO_DIR/guest/mdla_guest_test.c" -o "$REPO_DIR/build/mdla_guest_test.o"
ld.lld -m elf64lriscv --sysroot="$ROOTFS" -pie --dynamic-linker=/lib/ld-linux-riscv64-lp64d.so.1 \
  "$ROOTFS/usr/lib/Scrt1.o" "$ROOTFS/usr/lib/crti.o" \
  "$REPO_DIR/build/mdla_guest_test.o" \
  -L"$ROOTFS/usr/lib" -lc "$ROOTFS/usr/lib/crtn.o" \
  -o "$ROOTFS/root/mdla_test"
chmod 755 "$ROOTFS/root/mdla_test"
cp "$REPO_DIR/guest/mdla_guest_test.c" "$ROOTFS/root/mdla_guest_test.c"

rm -f "$OUT"
truncate -s "${SIZE_MB}M" "$OUT"
mkfs.f2fs -l arch_mvpu -f "$OUT"
sload.f2fs -f "$ROOTFS" "$OUT"
fsck.f2fs -f "$OUT" || true
ls -lh "$OUT"
