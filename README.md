# arch-in-npu

**Mainline Linux 7.4 and Arch Linux (riscv64, Sv39 MMU, F2FS, virtio-net, and a `/dev/mdla0` kernel driver) running inside a smartphone's AI NPU, with a locked bootloader, zero firmware signing.**

Tested on a rooted iQOO Neo9S Pro (`V2339FA`, MediaTek Dimensity 9300+ / MT6989, APU 790, Android GKI `6.1.172`, `verifiedbootstate=green`).

The Arch Linux guest running inside MVPU 2.5 even ships its own Linux 7.4 kernel module (`mtk_mdla_virt.ko`) that exposes the phone's 4-core MDLA 5.1 tensor engine as `/dev/mdla0` over zero-copy shared SMMU memory: Linux inside the NPU accelerates matrix math on the NPU.

---

## Highlights

- **Full Arch Linux inside MVPU 2.5**: boots mainline Linux `7.4.0` with Sv39 virtual memory, Landlock LSM, `pacman`, `bash`, and optional `systemd` / `systemd-udevd`.
- **0.3% host CPU overhead**: the Android ARM64 process only submits `/dev/apusys` slices and bridges UART, disk, network, and NPU ioctls.
- **Persistent, expandable F2FS disk**: root filesystem lives in `/data/local/tmp/arch_riscv64.f2fs`, mounts inside Linux via `virtio-blk` (`/dev/vda`), loop-mounts directly on Android, and expands offline on the phone with `/system/bin/resize.f2fs`.
- **Android network sharing and SSH**: `virtio-net` (`eth0` at `172.29.0.2`) bridges to Android `mvpu0` (`172.29.0.1`) via `ioctl(TUNSETIFF)` with NAT over `wlan0` or cellular.
- **Zero-copy `/dev/mdla0` NPU driver**: guest CMA DMA allocations share the same `/dev/apusys` DMA-BUF IOVA mapping as the host, delivering `91.2 GOPS` (`23 us`) from Arch Linux userspace.
- **Persistent daemon console**: `archctl start` keeps Arch Linux running in the background across USB/ADB disconnects; `archctl attach` reconnects anytime (`Ctrl-]` detaches without shutting down).
- **Fast-boot RV32IMA mode included**: boots Linux `6.1.14` + BusyBox nommu in `17.21 s` from a `7.5 KB` IMEM VM core.

---

## Architecture

MediaTek's MVPU 2.5 (two 1.45 GHz cores inside APU 790) is a Dual-ISA processor: an unprivileged hardware `RV32IMAC` scalar CPU running at `1449.6 MIPS` fused with a 4-slot 64-lane VLIW SIMD vector engine encoded in RISC-V extension space.

Because privileged CSRs trap with `sc=65`, mainline `arch/riscv` cannot take M/S-mode traps directly on MVPU 2.5. Instead, we compile a pure-C RISC-V VM directly into MVPU on-chip IMEM (`0x19604000`) and pair it with a 128 KB 2-way write-back L1 cache in Local SRAM (`0x19650000`), refilled and flushed in 256-byte bursts by the 64-lane VLIW vector unit (`v.ld1d.u32` / `v.st1d.u32`).

```mermaid
flowchart LR
  subgraph Host["Android ARM64 Host"]
    L["launcher"]
    F2FS["arch_riscv64.f2fs"]
    TAP["mvpu0 TAP 172.29.0.1 + NAT"]
  end

  subgraph APU["MT6989 APU 790"]
    MVPU["MVPU 2.5 \nIMEM VM + 128 KB SIMD L1 + TLB"]
    MDLA["MDLA 5.1"]
    RAM["Shared DMA-BUF (256 MB)\nAPU SMMU IOVA 0xb0000000"]
  end

  L -->|"/dev/apusys slices"| MVPU
  L <-->|"virtio-blk"| F2FS
  L <-->|"virtio-net"| TAP
  MVPU <-->|"256B VLIW bursts"| RAM
  MDLA <-->|"zero-copy DMA (/dev/mdla0)"| RAM
  L -->|"mdla5_emit.c submit"| MDLA
```

---

## Benchmarks

Measured on iQOO Neo9S Pro.

### Guest OS Performance

| Mode | Kernel / Rootfs | Cold Boot | Host CPU | Guest Speed | L1 Hit | TLB Hit |
| --- | --- | --- | --- | --- | --- | --- |
| `mvpu_arch` | Linux `7.4.0` / Arch Linux RV64GC (256 MB, 1 GiB F2FS) | 168 s | 0.3% | 0.74 MIPS (`cores=0x3`) | 99.28% | 98.62% |
| `mvpu_linux` | Linux `6.1.14` / BusyBox RV32IMA nommu (32 MB) | 17.21 s | 0.3% | 2.52 MIPS (2.68x vs uncached) | 99.45% | n/a |
| `mvpu_linux --demo` | Boot, login, `uname`, `cpuinfo`, `free`, `ls`, `poweroff` | 26.09 s | 2.1% | 2.38 MIPS | 99.38% | n/a |

### `/dev/mdla0` Zero-Copy NPU Offload

<table>
<colgroup><col width="172"><col width="281"><col width="172"><col width="144"><col width="187"><col width="121"><col width="184"></colgroup>
<thead>
<tr><th>Operation</th><th>Shape</th><th>CMA IOVA</th><th>IP Time</th><th>Throughput</th><th>Cores</th><th>Accuracy</th></tr>
</thead>
<tbody>
<tr><td>INT8 GEMM</td><td><code>[64x64] x [64x64]</code></td><td><code>0xb1211000</code></td><td>23 us</td><td>22.8 GOPS</td><td><code>0x1</code></td><td>4096/4096</td></tr>
<tr><td>INT8 GEMM</td><td><code>[128x64] x [64x128]</code></td><td><code>0xbdc00000</code></td><td>23 us</td><td>91.2 GOPS</td><td><code>0x1</code></td><td>16384/16384</td></tr>
</tbody>
</table>

### Networking

| Path | Result | RTT |
| --- | --- | --- |
| Android to Arch (`172.29.0.2`) | 0% loss | 29.9 to 76.6 ms |
| Arch to Android (`172.29.0.1`) | 0% loss | 1.03 to 3.31 ms |
| Arch to Internet (`223.5.5.5` via `wlan0` NAT) | 0% loss | 98.7 to 110 ms |
| Arch HTTP (`curl -sI http://www.baidu.com`) | `HTTP/1.1 200 OK` | verified |
| `pacman -Sy`  | `core` and `extra` sync | verified |

### MVPU 2.5 Hardware Probe

| Metric | Value |
| --- | --- |
| Native RV32IMAC in IMEM (`0x19604000`, >=60 KB) | 1449.6 MIPS (~1.00 IPC) |
| Local SRAM (`0x19645000..0x19680000+`, >236 KB) | 19.3 ns/lw |
| On-chip VLM TCM (`0x02000000`, 7 MB) | 76.0 ns/lw |
| Uncached LPDDR5X DRAM IOVA (256 MB contiguous) | 518.2 ns/lw |
| 64-lane SIMD 256B burst DRAM to Local SRAM | 963.9 ns/line |

---

## Boot Transcript

```text
mvpu25 arch-riscv64: imem=25152B ram=256MB@0xb0000000 disk=1024MB cache=128KB-SIMD
Linux version 7.4.0 (clang version 23.1.7, LLD 23.1.7) riscv64
Machine model: MediaTek MT6989 MVPU 2.5 NPU (Dimensity 9300+, RV64GC)
cma: Reserved 32 MiB at 0x000000008dc00000
landlock: Up and running.
virtio_blk virtio0: [vda] 2097152 512-byte logical blocks (1.07 GB/1.00 GiB)
F2FS-fs (vda): Mounted with checkpoint version = 128913e6
VFS: Mounted root (f2fs filesystem) on device 254:0.
mtk-mdla-virt 10020000.mdla5: MT6989 MDLA 5.1 NPU /dev/mdla0 ready (ver=0x00050001 ram_iova=0xb0000000)

[root@arch-mvpu ~]# /root/mdla_test
/dev/mdla0 info: magic=0x4d444c41 ver=0x00050001 ram_iova=0xb0000000
/dev/mdla0 gemm [64x64]x[64x64] cma zero-copy (iova=0xb1211000): status=0 ip=23us cores=0x1 (22.8 GOPS) match=4096/4096
/dev/mdla0 gemm [128x64]x[64x128] cma zero-copy (iova=0xbdc00000): status=0 ip=23us cores=0x1 (91.2 GOPS) match=16384/16384

[root@arch-mvpu ~]# ping -c 2 223.5.5.5
64 bytes from 223.5.5.5: icmp_seq=1 ttl=48 time=110 ms
64 bytes from 223.5.5.5: icmp_seq=2 ttl=48 time=98.7 ms

[root@arch-mvpu ~]# pacman -Sy
:: Synchronizing package databases...
 core
 extra
```

---

## Quick Start

### Prerequisites

Linux host with `clang`, `lld`, `llvm-objcopy` (`riscv32` and `riscv64` targets), `aarch64-linux-gnu-gcc`, `gcc`, `dtc`, `f2fs-tools`, and `adb`. Target device needs root access and `/dev/apusys`.

### 1. Build Linux 7.4 and Arch Linux F2FS Image

```sh
./scripts/fetch_guest.sh
```

Rebuild individual parts or the out-of-tree `/dev/mdla0` kernel module:

```sh
./scripts/fetch_guest.sh kernel
./scripts/fetch_guest.sh rootfs
make -C guest/driver KDIR=/path/to/linux-src
```

### 2. Build Launcher and VM Cores

```sh
make arch
```

Smoke-test the exact same VM core on your x86_64/ARM64 host CPU:

```sh
make test-arch-host
```

### 3. Deploy and Run on MT6989

```sh
./scripts/push_arch.sh
adb shell "su -c '/data/local/tmp/mvpu_arch/archctl start'"
adb shell -t "su -c '/data/local/tmp/mvpu_arch/archctl attach'"
```

Inside `attach`, `Ctrl-C` goes directly to Arch Linux `bash`. Press `Ctrl-]` to detach while Arch Linux stays alive inside MVPU 2.5.

```sh
adb shell "su -c '/data/local/tmp/mvpu_arch/archctl status'"
adb shell "su -c '/data/local/tmp/mvpu_arch/archctl log'"
adb shell "su -c '/data/local/tmp/mvpu_arch/archctl stop'"
```

Switch to full `systemd` + `systemd-udevd` + `systemd-networkd` boot mode:

```sh
adb shell "su -c '/data/local/tmp/mvpu_arch/archctl start --systemd'"
```

### 4. Expand or Mount the F2FS Disk Image

Offline expansion on the host:

```sh
./scripts/resize_arch_f2fs.sh guest/arch_riscv64.f2fs 4G
```

Offline expansion directly on Android (768 MB to 1024 MB verified in `0.027 s`):

```sh
su -c 'truncate -s 4G /data/local/tmp/arch_riscv64.f2fs && printf "y\n" | /system/bin/resize.f2fs /data/local/tmp/arch_riscv64.f2fs'
```

Direct loop mount on Android to copy files in or out of Arch Linux:

```sh
su -c 'mkdir -p /data/local/tmp/arch_mnt && mount -t f2fs -o loop /data/local/tmp/arch_riscv64.f2fs /data/local/tmp/arch_mnt'
```

### 5. Enable SSH from Android

Inside Arch Linux (after `pacman -Sy` completes):

```sh
pacman -S --noconfirm openssh
passwd root
echo "PermitRootLogin yes" >> /etc/ssh/sshd_config
ssh-keygen -A && /usr/bin/sshd
```

Then connect from Android (Termux or shell):

```sh
ssh root@172.29.0.2
```

### Fast-Boot RV32IMA BusyBox Mode

```sh
./scripts/fetch_guest.sh rv32
make
make test-host
./scripts/push_and_run.sh --demo
```

---

## Memory Map and Device Interfaces

### MVPU 2.5 On-Chip Memory

| Region | Address | Purpose |
| --- | --- | --- |
| IMEM | `0x19604000` (PC `0x4000`) | Entry stub (`0x4000`), `mvpu_simd_copy256` (`0x4040`), pure `.text` VM core (`0x4140+`) |
| Local SRAM | `0x19645000` | 4x128B uncached SIMD argument slots |
| Local SRAM | `0x19645400` | Active guest CPU and device state snapshot |
| Local SRAM | `0x19646000` | 2-way L1 cache tags and LRU bits |
| Local SRAM | `0x19647800` | 64-entry Sv39 TLB (RV64GC mode) |
| Local SRAM | `0x19650000` | 128 KB write-back L1 cache data |
| Local SRAM | `0x19670000` | 64 KB VM stack |

### Virtual Guest MMIO

| Address | Device | Notes |
| --- | --- | --- |
| `0x0c000000` | PLIC | 31 external IRQs, hart 0 S-mode context 1 |
| `0x10000000` | NS16550A UART | Console `ttyS0`, IRQ 10 |
| `0x10001000` | `virtio-blk` v2 | F2FS root disk `/dev/vda`, IRQ 1 |
| `0x10002000` | `virtio-net` v2 | Android `mvpu0` TAP bridge `eth0`, IRQ 2 |
| `0x10020000` | MDLA 5.1 NPU | Managed by `mtk_mdla_virt.ko` (`/dev/mdla0`) |

### `/dev/mdla0` MMIO Registers (`0x10020000`)

| Offset | Field | Description |
| --- | --- | --- |
| `0x00` / `0x04` | `magic` / `version` | `0x4d444c41` (`"MDLA"`) and `0x00050001` |
| `0x08` | `ram_iova` | Guest RAM base IOVA in APU SMMU |
| `0x0c` / `0x10` / `0x14` | `status` / `ip_us` / `cores` | Completion status, hardware time, executed core mask |
| `0x18` | `op` | `1` zero-copy GEMM, `2` host-packed GEMM, `3` raw MDLA5 cmdbuf |
| `0x20..0x34` | `src` / `wt` / `dst` | 64-bit guest physical addresses |
| `0x38..0x48` | `M` / `K` / `N` / `shift` / `mult` | Tensor shape and requantization parameters |
| `0x4c` | `doorbell` | Flushes MVPU L1 and submits command to MDLA 5.1 |

---

## Repository Layout

| Path | Description |
| --- | --- |
| `src/mvpu_rv64_core.c` | RV64GC VM, Sv39 MMU, SBI, PLIC, UART, virtio, MDLA MMIO |
| `src/mvpu_arch.c` | `/dev/apusys` RV64 launcher, daemon/attach, TAP, MDLA bridge |
| `src/mdla5_emit.c` | MT6989 MDLA 5.1 command-stream emitter |
| `src/mvpu_vm_core.c` | RV32IMA VM and 128 KB SIMD L1 cache |
| `src/mvpu_linux.c` | `/dev/apusys` RV32 launcher and UART bridge |
| `src/mvpu_vm.ld` | IMEM linker script (`0x4140` pure `.text`) |
| `src/mvpu_rv_probe.c` | MVPU 2.5 Dual-ISA hardware capability prober |
| `src/apusys_open.c` | Zero-dependency `/dev/apusys` V4 ioctl wrapper |
| `src/mvpu25_isa.c` | MVPU 2.5 VLIW and RV32 assembler/disassembler |
| `include/softfp.h` | Freestanding RV32 64-bit integer and IEEE-754 float math |
| `include/uapi_mdla_virt.h` | `/dev/mdla0` ioctl UAPI header |
| `guest/driver/mtk_mdla_virt.c` | Linux 7.4 CMA NPU platform/misc kernel module |
| `guest/mdla_guest_test.c` | `/dev/mdla0` zero-copy multi-page GEMM test |
| `guest/mvpu_rv64.config` | Linux 7.4 config (F2FS, Landlock, cgroups, DRM, virtio, CMA) |
| `guest/mvpu25_rv64.dts` | Device tree for fast-init mode |
| `guest/mvpu25_rv64_systemd.dts` | Device tree for full `systemd` mode |
| `scripts/archctl` | Android daemon, TAP+NAT setup, and attach CLI |
| `scripts/fetch_guest.sh` | Mainline Linux and Arch Linux RISC-V fetcher |
| `scripts/build_kernel.sh` | Reproducible `riscv64` kernel and module builder |
| `scripts/make_arch_f2fs.sh` | Arch RISC-V F2FS rootfs image builder |
| `scripts/resize_arch_f2fs.sh` | Offline F2FS expander |
| `scripts/push_arch.sh` | ADB deployment helper |
| `docs/MT6989_COPROCESSORS` | Silicon audit of MVPU quirks, GenieZone EL2, and Tinysys |

---

## Limitations and Roadmap

- **Current RV64GC speed is `0.74 MIPS`** because the guest runs in a pure-C interpreter on 1 of the 2 MVPU cores. Native unprivileged RV32IMAC in IMEM is `1449.6 MIPS`.
- **Full `systemd` boot** works on the host simulator (`systemd-udevd`, `systemd-networkd`), but takes much longer on a 0.74 MIPS interpreter than the default `mvpu-init` path.
- **Planned optimizations**:
  - L0 data-line / D-TLB fast path and 7 MB on-chip VLM (`76 ns/lw`) as L2 cache.
  - Dual-core MVPU 2.5 SMP (`CONFIG_SMP=y`, 2 guest harts).
  - Basic-block JIT compiling hot guest code into native 1.45 GHz `RV32IMAC` IMEM.
  - Display output via `virtio-gpu` / `simpledrm` (already enabled in `guest/mvpu_rv64.config`).
  - Full `op=3` raw MDLA 5.1 command-stream integration for arbitrary tensor operators.

---

## Hardware Notes

See [docs/MT6989_COPROCESSORS](docs/MT6989_COPROCESSORS) for silicon quirks discovered during bring-up:
- `u.ld1 [addr].arg` constant-cache staleness across calls and the uncached 4x128B halfword slot workaround.
- Asynchronous VLIW store ordering and the `v.ld1d` / `v.red.or` / `rv.u2x` scoreboard stall.
- IMEM fetch-only constraint requiring `-fno-jump-tables`.
- Disassembly proof that GenieZone EL2 `GZVM` HVC `0xbb0010xx` is hard-stubbed to `-24` (`ERR_NOT_SUPPORTED`) in signed `gz_a`.

## License

MIT License (`Copyright (c) 2026 OrionisLi`). RV32IMA ISA semantics reference Charles Lohr's `mini-rv32ima` (MIT). The Linux kernel module `guest/driver/mtk_mdla_virt.c` is dual-licensed under `GPL-2.0-only OR MIT`, and the UAPI headers (`include/uapi_mdla_virt.h`, `include/mdw_uapi.h`) are dual-licensed under `(GPL-2.0-only WITH Linux-syscall-note) OR MIT`.
