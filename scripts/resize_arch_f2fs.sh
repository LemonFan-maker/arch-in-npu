#!/usr/bin/env bash
set -euo pipefail

IMG="${1:?usage: $0 <image.f2fs> <new-size e.g. 2G or 4096M>}"
NEW_SIZE="${2:?usage: $0 <image.f2fs> <new-size e.g. 2G or 4096M>}"

# unmount first
truncate -s "$NEW_SIZE" "$IMG"
printf 'y\n' | resize.f2fs "$IMG"
fsck.f2fs -f "$IMG" || true
ls -lh "$IMG"
