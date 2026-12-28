# arch-in-npu

**Mainline Linux 7.4 and Arch Linux (riscv64, Sv39 MMU, F2FS, virtio-net, and a `/dev/mdla0` kernel driver) running inside a smartphone's AI NPU, with a locked bootloader, zero firmware signing.**

Tested on a rooted iQOO Neo9S Pro (`V2339FA`, MediaTek Dimensity 9300+ / MT6989, APU 790, Android GKI `6.1.172`, `verifiedbootstate=green`).

The Arch Linux guest running inside MVPU 2.5 even ships its own Linux 7.4 kernel module (`mtk_mdla_virt.ko`) that exposes the phone's 4-core MDLA 5.1 tensor engine as `/dev/mdla0` over zero-copy shared SMMU memory: Linux inside the NPU accelerates matrix math on the NPU.

---

## Highlights

- **Full Arch Linux inside MVPU 2.5**: boots mainline Linux `7.4.0` (`SMP PREEMPT`) with Sv39 virtual memory, Landlock LSM, `pacman`, `bash`, and optional `systemd` / `systemd-udevd`.
- **Dual-core MVPU 2.5 SMP (`--smp 2`)**: boots real 2-CPU Linux 7.4 SMP across both 1.45 GHz MVPU 2.5 cores (`cores=0x3`, `nproc=2`) to an interactive Arch Linux prompt in **`22.30 s` wall (`21.73 s` IP)** and completes the full cold-boot `--demo` (boot, `os-release`, `uname`, `nproc`, `mount`, `pacman --version`, dual MDLA 5.1 zero-copy GEMM, F2FS write + `sync`, `poweroff`) in **`47.91 s` wall (`46.87 s` IP, `4.14 MIPS`)**, down from `356.78 s` v1 (`7.45x`) and `197.90 s` previous baseline (`4.13x`). Built on a hand-tuned RV32IMAC fast interpreter (`src/mvpu_rv64_fast.S`), zero-trampoline IMEM JIT with Top-K repacking and NET chaining, 64 KB 2-way SMP L1 D-cache + coherent 1 MB/core private write-back VLM L2 (`pl2`), 512-entry O(1)-gen TLB, in-MVPU VLM `WFI`/`SBI_IPI` spin-wait with `stop_req` slice preemption, APU turbo OPP pinning (`boost=110`, `power_dtime=5000`), and a freestanding 3.6 KB `mvpu-init` (`guest/mvpu_init.c`).
- **4 MB on-chip VLM L2 victim cache (`--vlm-l2`)**: places a 16384-line exclusive victim L2 cache in MT6989's 7 MB on-chip VLM (`0x02000000`, `vlm_usage=7MB, vlm_force=1`), preserving contents across `RUN_STALE` slices; single-core UP boots to prompt in **`16.29 s` wall (`4.88 MIPS`, `wb=89,063`)** and completes full `--demo` in **`42.38 s` wall (`41.51 s` IP, `4.72 MIPS`, `62.2%` L2 hit, `1.1%` host CPU)**.
- **1.1% to 2.0% host CPU overhead**: the Android ARM64 process reuses a single kernel command via `MDW_CMD_IOCTL_RUN_STALE` and bridges UART, disk, network, and NPU ioctls.
- **Persistent, expandable F2FS disk with SSH preinstalled**: root filesystem lives in `/data/local/tmp/arch_riscv64.f2fs` (default `1.5 GiB`, auto-sized with `+512 MB` headroom), preinstalls `openssh` and 12 CLI tools (`nano`, `vim`, `htop`, `tmux`, `less`, `tree`, `jq`, `which`, `fastfetch`, `wget`, `git`, `python`), seeds Linux 7.4 CRNG via `chosen/rng-seed`, and expands offline on Android with `/system/bin/resize.f2fs`.
- **Android network sharing and SSH**: `virtio-net` (`eth0` at `172.29.0.2`) bridges to Android `mvpu0` (`172.29.0.1`) via `ioctl(TUNSETIFF)` with NAT over `wlan0` or cellular (`SSH-2.0-OpenSSH_10.6`, `9.08 ms` ping).
- **Dynamic IMEM Block JIT (`src/mvpu_jit.c`) + RV32IMAC fast interpreter (`src/mvpu_rv64_fast.S`) + native L1 `fast_mem`**: compiles hot kernel and userspace RV64I/C basic blocks into ~67 KB of 1.45 GHz `RV32IMAC` IMEM (`0x1960f900..0x1961ff7f`) with direct block chaining, zero-trampoline dispatch, packed 32-bit `VL` tags, and Top-K repacking; paired with `src/mvpu_rv64_fast.S` (register-pinned `sp`/`a0`/`a1`, universal L0 data cache, inline `VL`/TLB refill, inline SMP `M`-state `AMO` and write fences, inline `0xfe` cross-line fetch) and signature-scanned L1 `fast_mem`.
- **Zero-copy `/dev/mdla0` NPU driver**: guest CMA DMA allocations share the same `/dev/apusys` DMA-BUF IOVA mapping as the host, delivering up to `139.8 GOPS` (`15 us`) from Arch Linux userspace.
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

| Mode | Kernel / Rootfs | Time | Host CPU | Guest Speed | L1 Hit | TLB Hit |
| --- | --- | --- | --- | --- | --- | --- |
| `mvpu_arch --smp 2` (`-s 500000`, boot to prompt) | Dual-core SMP + `mvpu_rv64_fast.S` + zero-trampoline JIT + 64 KB D-cache + 1 MB/core write-back `pl2` + VLM `WFI`/`IPI` + `mvpu-init` | **22.30 s** (21.73 s IP) | 1.9% | **3.63 MIPS** (78.8M instrs, 306 slices, `solo=151`, `wb=288.7K`, `l2=51.3%`) | 98.68% | 99.69% |
| `mvpu_arch --smp 2` (`-s 500000 --demo`) | Full dual-core cold-boot `--demo` (`cores=0x3`, `nproc=2`, `mdla_test`, F2FS `sync`, `poweroff`) | **47.91 s** (46.87 s IP) | 3.8% | **4.14 MIPS** (194.0M instrs, 720 slices, `solo=237`, `wb=460.5K`, `l2=49.3%`, `jit=26.0M`) | 98.73% | 99.53% |
| `mvpu_arch --smp 1 --vlm-l2` (`-s 2000000`, boot to prompt) | Single-core + 4 MB VLM L2 + `mvpu_rv64_fast.S` + zero-trampoline JIT + `mvpu-init` | **16.29 s** (15.97 s IP) | 1.5% | **4.88 MIPS** (77.9M instrs, 212 slices, `wb=89.1K`, `l2=45.0%`) | 98.78% | 99.73% |
| `mvpu_arch --smp 1 --vlm-l2` (`-s 2000000 --demo`) | Full single-core cold-boot `--demo` (`mdla=139.8 GOPS`, F2FS `sync`, `poweroff`) | **42.38 s** (41.51 s IP) | 1.1% | **4.72 MIPS** (195.8M instrs, 589 slices, `wb=189.9K`, `l2=62.2%`, `jit=26.2M`) | 98.78% | 99.55% |
| `mvpu_arch --smp 2` (`-s 500000 --demo`, prev baseline) | Dual-core SMP + VLM locks + 32 KB D-cache + `fast_mem` + dual-core JIT + `icount` + `solo_fast` | 197.90 s (194.61 s IP) | 0.6% | 1.34 MIPS (260.4M instrs, 3365 slices, `solo=1108`, `fmem=211.8K`, `jit=146/5.70M`) | 95.29% | 99.14% |
| `mvpu_arch --smp 2 --no-jit` (`-s 500000 --demo`) | Same dual-core stack without JIT | 206.71 s (200.72 s IP) | 0.9% | 1.46 MIPS (292.2M instrs, 6048 slices, `solo=2791`, `fmem=215.0K`) | 95.34% | 99.18% |
| `mvpu_arch --smp 2` (`-s 500000 --demo`, no `solo_fast`) | Dual-core + VLM locks + 32 KB D-cache + `fast_mem` + dual-core JIT (wall-clock timer) | 339.07 s (330.57 s IP) | 0.7% | 1.45 MIPS (478.7M instrs, `fmem=297.3K`, `jit=133/19.2M`) | 93.50% | 99.21% |
| `mvpu_arch --smp 2` (`-s 200000 --demo`, v1) | Dual-core MVPU 2.5 SMP baseline (`cores=0x3`, `nproc=2`, `mdla_test`, F2FS, `poweroff`) | 356.78 s (347.83 s IP) | 0.7% | 1.30 MIPS (450.7M instrs) | 92.91% | 99.19% |
| `mvpu_arch --smp 1 --vlm-l2` (SMP kernel, no `fmem`) | Full cold-boot `--demo` with 4 MB VLM L2 (`l2=687K/2.30M`, 23.0%) | 87.13 s (85.14 s IP) | 0.7% | 3.04 MIPS (wb=215,290, -65.0%) | 99.15% | 99.41% |
| `mvpu_arch --smp 1` (SMP kernel, no L2, no `fmem`) | Full cold-boot `--demo` baseline for VLM L2 comparison | 90.78 s (89.71 s IP) | 0.5% | 3.07 MIPS (wb=614,760) | 99.16% | 99.42% |
| `mvpu_arch --smp 1 --vlm-l2` (SMP kernel + `fmem`) | Full cold-boot `--demo` (`l2=642K/2.38M`, 21.3%, `fmem=212,709`) | 89.12 s (88.02 s IP) | 0.5% | 2.97 MIPS (wb=233,577, -62.0%) | 99.13% | 99.38% |
| `mvpu_arch` (UP kernel, JIT v5 + `fast_mem` `--demo`) | Full cold boot, login, `uname`, `pacman --version`, `mdla_test`, F2FS write, `poweroff` | 77.37 s (76.49 s IP) | 0.6% | 3.21 MIPS eq. (3.04 MIPS / 232.8M + 204.5K `fmem`) | 99.12% | 99.36% |
| `mvpu_arch` (JIT v5 `--demo`) | Full cold boot, login, `uname`, `pacman --version`, `mdla_test`, F2FS write, `poweroff` | 79.93 s (78.07 s IP) | 0.8% | 3.15 MIPS (245.7M instrs) | 99.19% | 99.40% |
| `mvpu_arch` (JIT v4 `--demo`) | Full cold boot, login, `uname`, `pacman --version`, `mdla_test`, F2FS write, `poweroff` | 80.38 s (78.55 s IP) | 0.8% | 3.13 MIPS (245.8M instrs) | 99.15% | 99.40% |
| `mvpu_arch` (pre-JIT `RUN_STALE` `--demo`) | Full cold boot, login, `uname`, `pacman --version`, `mdla_test`, F2FS write, `poweroff` | 84.57 s (83.59 s IP) | 0.4% | 2.94 MIPS (245.9M instrs) | 99.19% | 99.41% |
| `mvpu_arch` (Iter 7 `--no-jit`) | Linux `7.4.0` / Arch Linux RV64GC (20M boot slice bench) | 6.57 s (6.55 s IP) | 1.5% | 3.05 MIPS (3.86x vs 0.79 MIPS) | 99.24% | 99.74% |
| `mvpu_arch` (baseline) | Linux `7.4.0` / Arch Linux RV64GC (20M boot slice bench) | 25.24 s | n/a | 0.79 MIPS | 99.47% | 99.27% |
| `mvpu_linux` | Linux `6.1.14` / BusyBox RV32IMA nommu (32 MB) | 17.21 s | 0.3% | 2.52 MIPS (2.68x vs uncached) | 99.45% | n/a |
| `mvpu_linux --demo` | Boot, login, `uname`, `cpuinfo`, `free`, `ls`, `poweroff` | 26.09 s | 2.1% | 2.38 MIPS | 99.38% | n/a |

### RV64GC VM Optimization Progress (`-s 2000000 -n 10` on MT6989)

| Stage | Change | Host-sim (200 slices) | MT6989 (20M instrs) | Speedup |
| --- | --- | --- | --- | --- |
| Baseline | Original MVPU RV64GC interpreter | 49.66 MIPS (2.14 s) | 0.79 MIPS (25.24 s) | 1.00x |
| Iter 1 | 128-entry TLB, L0 DR/DW pointers, `noinline` slow paths, single `cache_lookup` for `ld8`/`st8` | 56.58 MIPS (1.88 s) | 1.40 MIPS (14.27 s) | 1.77x |
| Iter 2a | Register-buffered `pc`/`cycle`, `always_inline vmem_write`, `noinline exec_{amo,system,m64,m32}` | 59.52 MIPS (1.80 s) | 2.23 MIPS (9.01 s) | 2.82x |
| Iter 2b | Direct inline RV64C execution, register-cached `l0_pc` | 75.19 MIPS (1.42 s) | 2.52 MIPS (7.96 s) | 3.19x |
| Iter 3 | `noinline fetch_inst_slow`, `pc_hits = done - pc_slow` | 74.33 MIPS (1.44 s) | 2.53 MIPS (7.95 s) | 3.20x |
| Iter 4 | 512-entry O(1) SoftMMU virtual-line cache in 27 KB Local SRAM (`0x19648000..0x1964ebff`) | 89.84 MIPS (1.19 s) | 2.87 MIPS (6.99 s) | 3.63x |
| Iter 6 | Hot-first RV64C ordering (`q==2` first), precomputed `vl_cur_gen` | 94.05 MIPS (1.14 s) | 3.03 MIPS (6.64 s) | 3.84x |
| Iter 7 | Packed `vl_entry.tag0 = (va_lo & ~0xff) \| gen`, compile-time SRAM constants, `noinline vl_bump_data_pc` | 94.88 MIPS (0.21 s / 20M) | 3.05 MIPS (6.55 s) | 3.86x |

### Dynamic IMEM Block JIT (`src/mvpu_jit.c`) on MT6989

| Version | Change | `n=10` (20M instrs) | `n=40` (44.2M instrs) | JIT Stats |
| --- | --- | --- | --- | --- |
| `--no-jit` | Iter 7 interpreter baseline | 3.05 MIPS (6.55 s) | 3.04 MIPS (14.54 s) | `0/0/0` |
| JIT v1 | Basic translator, 13-reg trampoline, `jc` struct | 2.83 MIPS (7.06 s) | n/a | `16/36163/229166` |
| JIT v2 | 4-slot RV32 reg cache, packed `tag0`, `SLT`/`SHIFT`/`BLT` | 2.95 MIPS (6.79 s) | n/a | `46/72290/380833` |
| JIT v3 | Per-block `miss_tail`, `VL` reuse, direct chaining, stride sampling | 2.99 MIPS (6.69 s) | 3.01 MIPS (14.68 s) | `118/434496/3612024` |
| JIT v4 | Zero-`jc` ABI, 5-reg trampoline, caller-saved reg cache | 3.05 MIPS (6.55 s) | **3.09 MIPS (14.29 s)** | `141/423818/3757799` |

Full `--demo` with JIT v4 (`526` slices, `245.8M` instrs): **`78.55 s` IP / `3.13 MIPS`** (`jit=135/825778/8906727`, `-5.04 s` vs `83.59 s` pre-JIT `RUN_STALE`). Between `n=10` and `n=40`, the `2.48M` JIT-executed instructions ran at an effective **`4.37 MIPS`**.

JIT v5 excludes dead `.init.text` (`jit_text_hi = 0x803dd000`) and skips `< 4`-op non-loop blocks (`78.07 s` IP / `3.15 MIPS`). Adding signature-scanned L1-backed `memset`/`memcpy`/`strlen` (`fast_mem`, with `cache_zero_line` avoiding DRAM reads on 256B zero fills) brings full `--demo` to **`76.49 s` IP / `77.37 s` wall** (`jit=111/77600B/537984/6822247`, `fmem=204515`, `wb=517894`, `-7.10 s` IP / **`-7.20 s` wall** vs pre-JIT `RUN_STALE`).

### Dual-Core MVPU 2.5 SMP & 4 MB VLM L2 on MT6989

| Test | Configuration | Result | Notes |
| --- | --- | --- | --- |
| `--smp 1 -n 5` (10M) | 128 KB L1 only | 3.10 s IP (3.23 MIPS) | `wb=51,338` |
| `--smp 1 --vlm-l2 -n 5` (10M) | 128 KB L1 + 4 MB VLM L2 | 3.05 s IP (3.28 MIPS) | `wb=11,660` (-77.3%), `l2=28,453/48,934` (36.8%) |
| `--smp 2 -n 20` | Dual-core, direct DRAM data | 13.00 s IP (0.79 MIPS) | `cores=0x3`, `Brought up 1 node, 2 CPUs` |
| `--smp 2 -n 20` | Dual-core + 16 KB O(1) SRAM D-cache | 9.59 s IP (1.06 MIPS, +34.2%) | `cores=0x3`, `cache=95.95%`, `tlb=99.75%` |
| `--smp 2 -n 20` | Dual-core + VLM lock (`667 ns`) + 32 KB write-update D-cache | 7.05 s IP (1.40 MIPS, +77.2%) | `cores=0x3`, `cache=98.10%`, `tlb=99.76%` |
| `--smp 2 -s 500000 -n 1400` | v3 baseline (VLM lock + 32 KB D-cache) | 63.94 s wall (`61.78 s` IP, `86.98M`) | `blk_r=651`, `clk: Disabling unused clocks` |
| `--smp 2 --no-jit -s 500000 -n 1400` | v3 + `fast_mem` + `i_page_bm` | 62.38 s wall (`60.23 s` IP, `84.03M`) | `fmem=155,118`, `blk_r=939` (+44.2%) |
| `--smp 2 -s 500000 -n 1400` | v3 + `fast_mem` + `i_page_bm` + dual-core JIT (`seen=2`) | 74.02 s wall (`71.80 s` IP, `102.0M`) | `jit=139/65376B/5.10M`, `blk_r=1594` (+144.9%), reached `/sbin/mvpu-init` |
| `--smp 2 -s 500000 -n 1400` | + `icount` + `solo_fast` (`15ms` -> `2ms`) | 50.53 s wall (`49.13 s` IP, `64.97M`) | `solo=56`, `cache=95.95%`, `blk_r=1562` (-31.7% wall vs `74.02 s`) |
| `--smp 2 -s 200000 --demo` | Full dual-core cold boot (v1 baseline) | 347.83 s IP / 356.78 s wall | `cores=0x3`, `nproc=2`, `450.7M` instrs, `mdla=95.3 GOPS` |
| `--smp 2 -s 500000 --demo` | Full dual-core cold boot (v3 + `fast_mem` + JIT + `icount` + `solo_fast`) | 194.61 s IP / 197.90 s wall | `3365` slices, `solo=1108`, `260.4M` instrs, `jit=146/5.70M`, `mdla=139.8 GOPS` |
| `--smp 2 -s 500000` (boot) | + `mvpu_rv64_fast.S` + 64 KB D-cache + write-back `pl2` + VLM `WFI`/`IPI` + zero-trampoline JIT + `mvpu-init` | **21.73 s IP / 22.30 s wall** | `306` slices, `solo=151`, `78.8M` instrs, `3.63 MIPS`, `wb=288.7K`, `l2=51.3%` |
| `--smp 2 -s 500000 --demo` | Full dual-core cold boot (latest stack, 3/3 consecutive passes: `47.91 s`, `49.94 s`, `51.30 s`) | **46.87 s IP / 47.91 s wall** | `720` slices, `solo=237`, `194.0M` instrs, **`4.14 MIPS`**, `wb=460.5K`, `l2=49.3%`, `jit=26.0M` |
| `--smp 1 --vlm-l2 -s 2000000 --demo` | Full single-core cold boot (latest stack + 4 MB VLM L2) | **41.51 s IP / 42.38 s wall** | `589` slices, `195.8M` instrs, **`4.72 MIPS`**, `wb=189.9K`, `l2=62.2%`, `mdla=139.8 GOPS` |

MT6989 dual-core VLM hardware note: `0x02000000` is physically shared across both MVPU 2.5 cores only when both subcommands specify the same non-zero `vlm_ctx_id` (here `vlm_usage=3MB, vlm_force=1, vlm_ctx_id=1`). Peterson locking in shared VLM measures `667.4 ns/lock` vs `4490.8 ns/lock` in DRAM (`6.73x`). The experimental 2 MB shared VLM L2 path stays gated behind `--smp 2 --vlm-l2` due to sporadic MT6989 `APU_CID1_MVPU_AXI_0` translation faults near `virtio_blk` probing.

In `--smp 2` mode, keep single-slice IP time well under 5 s to avoid MT6989 `mtk-smmu-v3` abort/timeout handling on long single subcommands.

### `/dev/mdla0` Zero-Copy NPU Offload

<table>
<colgroup><col width="172"><col width="281"><col width="172"><col width="144"><col width="187"><col width="121"><col width="184"></colgroup>
<thead>
<tr><th>Operation</th><th>Shape</th><th>CMA IOVA</th><th>IP Time</th><th>Throughput</th><th>Cores</th><th>Accuracy</th></tr>
</thead>
<tbody>
<tr><td>INT8 GEMM</td><td><code>[64x64] x [64x64]</code></td><td><code>0xb20cd000</code></td><td>15 us</td><td>35.0 GOPS</td><td><code>0x1</code></td><td>4096/4096</td></tr>
<tr><td>INT8 GEMM</td><td><code>[128x64] x [64x128]</code></td><td><code>0xbdc00000</code></td><td>22 us</td><td>95.3 GOPS</td><td><code>0x1</code></td><td>16384/16384</td></tr>
</tbody>
</table>

### Networking

| Path | Result | RTT |
| --- | --- | --- |
| Android to Arch (`172.29.0.2`) | 0% loss (`SSH-2.0-OpenSSH_10.6`) | 9.08 to 19.8 ms |
| Arch to Android (`172.29.0.1`) | 0% loss | 1.03 to 3.31 ms |
| Arch to Internet (`223.5.5.5` via `wlan0` NAT) | 0% loss | 98.7 to 110 ms |
| Arch HTTP (`curl -sI http://www.baidu.com`) | `HTTP/1.1 200 OK` | verified |
| `pacman -Sy`  | `core` and `extra` sync | verified |

### MVPU 2.5 Hardware Probe

| Metric | Value |
| --- | --- |
| Native RV32IMAC in IMEM (`0x19604000`, `112 KB` usable `0x4000..0x1ffff`) | 1449.6 MIPS (~1.00 IPC) |
| Dual-core MVPU 2.5 parallel (`affinity=1` and `affinity=2`, 2x200M RV32 instrs) | 1901.3 MIPS aggregate (`210.4 ms` vs `210.3 ms` single) |
| IMEM ALU loop (`addi`+`bne`) | 3.0 cyc/iter (`2.08 ns`) |
| Local SRAM (`0x19645000..0x19680000+`, >236 KB) | 27.0 cyc/iter (`18.63 ns`, ~24 cyc/lw, ~17 cyc/sw, strict blocking) |
| On-chip VLM TCM (`0x02000000`, 7 MB) | 76.0 ns/lw |
| Uncached LPDDR5X DRAM IOVA (256 MB contiguous) | 743.4 cyc/iter (`512.67 ns`, no scalar D-cache) |
| 64-lane SIMD 256B burst DRAM to Local SRAM | 963.9 ns/line |
| `MDW_CMD_IOCTL_RUN_STALE` vs `RUN` (empty slice) | `1165.6 us` vs `1765.1 us` (`600 us` saved/slice) |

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

### 5. Connect via SSH from Android

`scripts/make_arch_f2fs.sh` preinstalls `openssh` (with RSA/ECDSA/Ed25519 host keys) and starts `sshd` automatically in `mvpu-init` (and enables `sshd.service` in systemd mode). Default root password is `root` (override with `ARCH_ROOT_PASS`, `ARCH_SSH_PUBKEY`, or `ARCH_PKGS`).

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
| IMEM | `0x19604000` (PC `0x4000`) | Entry stub (`0x4000`), `mvpu_simd_copy256` (`0x4040`), pure `.text` VM core (`0x4140..0xca23`) |
| IMEM | `0x1960d000` (PC `0xd000`) | Dynamic JIT code pool (~76 KB, `0x1960d000..0x1961ff7f`) |
| Local SRAM | `0x19645000` | 4x128B uncached SIMD argument slots |
| Local SRAM | `0x19645400` | Active guest CPU and device state snapshot |
| Local SRAM | `0x19646000` | 2-way L1 cache tags and LRU bits |
| Local SRAM | `0x19647800` | 128-entry Sv39 TLB (RV64GC mode) |
| Local SRAM | `0x19648000` | 512-entry O(1) SoftMMU virtual-line cache (`VL_DR`/`VL_DW`/`VL_PC`, packed `tag0`) + reverse maps (27 KB) |
| Local SRAM | `0x19650000` | 128 KB write-back L1 cache data |
| Local SRAM | `0x19670000` | 16 KB JIT dispatch table (2048 slots) |
| Local SRAM | `0x19674000` | 48 KB VM stack (`sp = 0x19680000`) |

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
| `src/mvpu_rv64_core.c` | RV64GC VM, Sv39 MMU, SBI, PLIC, UART, virtio, MDLA MMIO, JIT dispatch |
| `src/mvpu_jit.c` | Dynamic RV64I/C to RV32I IMEM block JIT with chaining and `VL` reuse |
| `src/mvpu_arch.c` | `/dev/apusys` RV64 launcher (`RUN_STALE`), daemon/attach, TAP, MDLA bridge |
| `include/mvpu_jit.h` | JIT pool geometry and API header |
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

- **Current RV64GC speed is `3.21 MIPS` equivalent** (`76.49 s` IP / `77.37 s` wall for full `--demo`, `3.15 MIPS` pure JIT v5, `3.05 MIPS` `--no-jit` at `n=10`) on 1 of the 2 MVPU cores. Native unprivileged RV32IMAC in IMEM is `1449.6 MIPS` (`1901.3 MIPS` aggregate across both cores).
- **Full `systemd` boot** works on the host simulator (`systemd-udevd`, `systemd-networkd`), but takes longer on the interpreter than the default `mvpu-init` path.
- **Planned optimizations**:
  - Dual-core MVPU 2.5 SMP (`CONFIG_SMP=y`, 2 guest harts on `affinity=1` and `affinity=2`; raw hardware already shows `2.00x` scaling with `0.04%` overhead).
  - Higher JIT IMEM coverage (evicting cold blocks, covering userspace hot loops, and optimizing `memset`/`__riscv_copy_bytes_unaligned`).
  - 7 MB on-chip VLM (`76 ns/lw`) as an L2 cache behind the 128 KB SIMD L1.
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
