#!/usr/bin/env bash
set -euo pipefail

ROOTFS="${1:?usage: $0 <extracted-arch-rootfs> <out.f2fs> [size-mb]}"
OUT="${2:?usage: $0 <extracted-arch-rootfs> <out.f2fs> [size-mb]}"
SIZE_MB="${3:-1536}"
ARCH_UPGRADE="${ARCH_UPGRADE:-1}"
ARCH_PKGS="${ARCH_PKGS:-openssh nano vim htop tmux less tree jq which fastfetch wget git python}"
ARCH_ROOT_PASS="${ARCH_ROOT_PASS:-root}"
ARCH_SSH_PUBKEY="${ARCH_SSH_PUBKEY:-}"
REPO_DIR="$(cd "$(dirname "$0")/.." && pwd)"

chmod u+w "$ROOTFS" 2>/dev/null || true
mkdir -p "$ROOTFS/dev" "$ROOTFS/proc" "$ROOTFS/sys" "$ROOTFS/tmp" "$ROOTFS/run" "$ROOTFS/root"

# http avoids tls overhead
cat > "$ROOTFS/etc/pacman.d/mirrorlist" << 'EOF'
Server = http://mirror.nju.edu.cn/archriscv/repo/$repo
Server = https://mirror.nju.edu.cn/archriscv/repo/$repo
Server = https://mirrors.sustech.edu.cn/archriscv/repo/$repo
Server = https://mirror.iscas.ac.cn/archriscv/repo/$repo
Server = https://mirrors.wsyu.edu.cn/archriscv/repo/$repo
Server = https://riscv.mirror.pkgbuild.com/repo/$repo
EOF

# preinstall packages from host
if [ -n "$ARCH_PKGS" ] || [ "$ARCH_UPGRADE" = "1" ]; then
  PAC_TMP="$(mktemp -d)"
  trap 'rm -rf "$PAC_TMP"' EXIT
  mkdir -p "$PAC_TMP/cache" "$PAC_TMP/hooks"
  cat > "$PAC_TMP/pacman.conf" << EOF
[options]
RootDir = $ROOTFS
DBPath = $ROOTFS/var/lib/pacman
CacheDir = $PAC_TMP/cache
HookDir = $PAC_TMP/hooks
LogFile = $PAC_TMP/pacman.log
Architecture = riscv64
ParallelDownloads = 5
SigLevel = Never

[core]
Server = http://mirror.nju.edu.cn/archriscv/repo/\$repo
Server = https://mirrors.sustech.edu.cn/archriscv/repo/\$repo
Server = https://mirror.iscas.ac.cn/archriscv/repo/\$repo

[extra]
Server = http://mirror.nju.edu.cn/archriscv/repo/\$repo
Server = https://mirrors.sustech.edu.cn/archriscv/repo/\$repo
Server = https://mirror.iscas.ac.cn/archriscv/repo/\$repo
EOF
  PAC_CMD=(pacman --config "$PAC_TMP/pacman.conf" --noconfirm --noscriptlet)
  if [ "$(id -u)" -ne 0 ] && command -v unshare >/dev/null 2>&1; then
    PAC_CMD=(unshare -r "${PAC_CMD[@]}")
  fi
  if [ "$ARCH_UPGRADE" = "1" ]; then
    "${PAC_CMD[@]}" -Syu
  else
    "${PAC_CMD[@]}" -Sy
  fi
  if [ -n "$ARCH_PKGS" ]; then
    read -r -a PKG_ARR <<< "$ARCH_PKGS"
    "${PAC_CMD[@]}" -S --needed "${PKG_ARR[@]}"
  fi
  # re-write mirrorlist after pkg updates
  cat > "$ROOTFS/etc/pacman.d/mirrorlist" << 'EOF'
Server = http://mirror.nju.edu.cn/archriscv/repo/$repo
Server = https://mirror.nju.edu.cn/archriscv/repo/$repo
Server = https://mirrors.sustech.edu.cn/archriscv/repo/$repo
Server = https://mirror.iscas.ac.cn/archriscv/repo/$repo
Server = https://mirrors.wsyu.edu.cn/archriscv/repo/$repo
Server = https://riscv.mirror.pkgbuild.com/repo/$repo
EOF
fi

# configure openssh
if [ -x "$ROOTFS/usr/bin/sshd" ]; then
  chmod u+w "$ROOTFS/run" "$ROOTFS/etc/ssh" "$ROOTFS/var/empty" 2>/dev/null || true
  mkdir -p "$ROOTFS/etc/ssh/sshd_config.d" "$ROOTFS/var/empty" "$ROOTFS/run/sshd"
  chmod 755 "$ROOTFS/var/empty"
  cat > "$ROOTFS/etc/ssh/sshd_config.d/90-mvpu.conf" << 'EOF'
PermitRootLogin yes
PasswordAuthentication yes
UseDNS no
EOF
  if ! grep -q '^Include /etc/ssh/sshd_config.d/\*\.conf' "$ROOTFS/etc/ssh/sshd_config" 2>/dev/null; then
    printf "Include /etc/ssh/sshd_config.d/*.conf\n\n%s\n" "$(cat "$ROOTFS/etc/ssh/sshd_config")" > "$ROOTFS/etc/ssh/sshd_config"
  fi
  # pregen host keys to skip slow boot keygen
  for kt in rsa ecdsa ed25519; do
    if [ ! -f "$ROOTFS/etc/ssh/ssh_host_${kt}_key" ]; then
      if [ "$kt" = "rsa" ]; then
        ssh-keygen -q -t rsa -b 2048 -N "" -f "$ROOTFS/etc/ssh/ssh_host_rsa_key"
      else
        ssh-keygen -q -t "$kt" -N "" -f "$ROOTFS/etc/ssh/ssh_host_${kt}_key"
      fi
      chmod 600 "$ROOTFS/etc/ssh/ssh_host_${kt}_key"
      chmod 644 "$ROOTFS/etc/ssh/ssh_host_${kt}_key.pub"
    fi
  done
  if [ -f "$ROOTFS/usr/lib/systemd/system/sshd.service" ]; then
    mkdir -p "$ROOTFS/etc/systemd/system/multi-user.target.wants"
    ln -sf /usr/lib/systemd/system/sshd.service \
      "$ROOTFS/etc/systemd/system/multi-user.target.wants/sshd.service"
  fi
fi

# optional ssh pubkey
if [ -n "$ARCH_SSH_PUBKEY" ] && [ -f "$ARCH_SSH_PUBKEY" ]; then
  mkdir -p "$ROOTFS/root/.ssh"
  chmod 700 "$ROOTFS/root/.ssh"
  cat "$ARCH_SSH_PUBKEY" > "$ROOTFS/root/.ssh/authorized_keys"
  chmod 600 "$ROOTFS/root/.ssh/authorized_keys"
fi

# set root password in shadow
if [ -n "$ARCH_ROOT_PASS" ] && [ -f "$ROOTFS/etc/shadow" ]; then
  PW_HASH="$(openssl passwd -6 "$ARCH_ROOT_PASS")"
  python3 - "$ROOTFS/etc/shadow" "$PW_HASH" << 'PYEOF'
import sys
path, h = sys.argv[1], sys.argv[2]
lines = open(path).read().splitlines()
out = []
done = False
for ln in lines:
    if ln.startswith("root:"):
        parts = ln.split(":")
        parts[1] = h
        out.append(":".join(parts))
        done = True
    else:
        out.append(ln)
if not done:
    out.insert(0, f"root:{h}:20691::::::")
open(path, "w").write("\n".join(out) + "\n")
PYEOF
  chmod 600 "$ROOTFS/etc/shadow"
fi

# strip bulk docs and pkg cache
rm -rf "$ROOTFS/usr/share/locale" "$ROOTFS/usr/share/man" "$ROOTFS/usr/share/doc" \
  "$ROOTFS/usr/share/info" "$ROOTFS/usr/share/i18n" \
  "$ROOTFS/var/cache/pacman/pkg"/*

chmod u+w "$ROOTFS/usr/bin" "$ROOTFS/root" 2>/dev/null || true
rm -f "$ROOTFS/usr/bin/mvpu-init"
if [ -f "$REPO_DIR/build/mvpu-init" ]; then
  cp "$REPO_DIR/build/mvpu-init" "$ROOTFS/usr/bin/mvpu-init"
else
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
if [ -f /lib/modules/7.4.0/mtk_mdla_virt.ko ]; then
  insmod /lib/modules/7.4.0/mtk_mdla_virt.ko 2>/dev/null || true
fi
ip link set lo up 2>/dev/null || true
if ip link show eth0 >/dev/null 2>&1; then
  echo 1 > /proc/sys/net/ipv6/conf/eth0/disable_ipv6 2>/dev/null || true
  ip link set eth0 up 2>/dev/null || true
  ip addr add 172.29.0.2/24 dev eth0 2>/dev/null || true
  ip route add default via 172.29.0.1 dev eth0 2>/dev/null || true
  printf "nameserver 223.5.5.5\nnameserver 8.8.8.8\n" > /etc/resolv.conf
fi
if [ -x /usr/bin/sshd ]; then
  if [ ! -f /etc/ssh/ssh_host_ed25519_key ]; then
    ssh-keygen -A >/dev/null 2>&1 || true
  fi
  (/usr/bin/sshd -E /run/sshd.log >/dev/null 2>&1 &)
fi
cd /root
exec setsid -c /bin/bash -i </dev/ttyS0 >/dev/ttyS0 2>&1
EOF
fi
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

# ensure enough room in image
USED_MB="$(du -sm "$ROOTFS" | awk '{print $1}')"
MIN_MB=$((USED_MB + 512))
if [ "$SIZE_MB" -lt "$MIN_MB" ]; then
  SIZE_MB="$MIN_MB"
fi

rm -f "$OUT"
truncate -s "${SIZE_MB}M" "$OUT"
mkfs.f2fs -l arch_mvpu -f "$OUT"
sload.f2fs -f "$ROOTFS" "$OUT"
fsck.f2fs -f "$OUT" || true
ls -lh "$OUT"
