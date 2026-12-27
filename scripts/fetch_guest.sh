#!/usr/bin/env bash
set -euo pipefail

REPO_DIR="$(cd "$(dirname "$0")/.." && pwd)"
WORK_DIR="$REPO_DIR/build/guest_src"
MODE="${1:-arch}"
DISK_MB="${DISK_MB:-1536}"

mkdir -p "$REPO_DIR/guest" "$WORK_DIR"

fetch_kernel() {
  local ver="${KERNEL_VER:-}"
  if [ -z "$ver" ]; then
    ver="$(curl -fsSL --max-time 10 https://www.kernel.org/releases.json | \
      python3 -c 'import sys,json; print(json.load(sys.stdin)["latest_stable"]["version"])' 2>/dev/null || echo "7.4")"
  fi
  local major="${ver%%.*}"
  local tar="$WORK_DIR/linux-${ver}.tar.xz"
  local src="$WORK_DIR/linux-${ver}"

  if [ ! -f "$tar" ]; then
    curl -L --fail -C - -o "$tar" "https://mirrors.tuna.tsinghua.edu.cn/kernel/v${major}.x/linux-${ver}.tar.xz" || \
      curl -L --fail -C - -o "$tar" "https://cdn.kernel.org/pub/linux/kernel/v${major}.x/linux-${ver}.tar.xz"
  fi
  if [ ! -d "$src" ]; then
    tar -xf "$tar" -C "$WORK_DIR"
  fi
  bash "$REPO_DIR/scripts/build_kernel.sh" "$src"
}

fetch_rootfs() {
  local base_url="https://archriscv.felixc.at/images"
  local fname="${ARCH_TAR:-}"
  if [ -z "$fname" ]; then
    fname="$(curl -fsSL --max-time 15 "$base_url/" | \
      python3 -c 'import sys,re; ms=re.findall(r"archriscv-[0-9]{4}-[0-9]{2}-[0-9]{2}\.tar\.zst", sys.stdin.read()); print(sorted(set(ms))[-1])')"
  fi
  local tar="$WORK_DIR/$fname"
  local rootfs="$WORK_DIR/arch_rootfs"

  if [ ! -f "$tar" ]; then
    curl -L --fail -C - -o "$tar" "$base_url/$fname"
  fi
  rm -rf "$rootfs"
  mkdir -p "$rootfs"
  zstd -dc "$tar" | tar -xf - -C "$rootfs" --no-same-owner --exclude='dev/*'
  bash "$REPO_DIR/scripts/make_arch_f2fs.sh" "$rootfs" "$REPO_DIR/guest/arch_riscv64.f2fs" "$DISK_MB"
}

fetch_rv32() {
  local url="https://github.com/cnlohr/mini-rv32ima-images/raw/master/images/linux-6.1.14-rv32nommu-cnl-1.zip"
  if [ ! -f "$REPO_DIR/guest/Image" ]; then
    curl -L --fail -o "$REPO_DIR/guest/linux-6.1.14-rv32nommu.zip" "$url"
    unzip -o "$REPO_DIR/guest/linux-6.1.14-rv32nommu.zip" -d "$REPO_DIR/guest/"
  fi
  ls -lh "$REPO_DIR/guest/Image"
}

case "$MODE" in
  arch)
    fetch_kernel
    fetch_rootfs
    ;;
  kernel)
    fetch_kernel
    ;;
  rootfs)
    fetch_rootfs
    ;;
  rv32)
    fetch_rv32
    ;;
  *)
    echo "usage: $0 [arch|kernel|rootfs|rv32]" >&2
    exit 1
    ;;
esac
