# ArchNPU Android Manager APK Design

## 1. Intent and Background

`arch-in-npu` currently runs Arch Linux RISC-V 64-bit on MediaTek MT6989 MVPU 2.5 (with MDLA 5.1 passthrough) via CLI binary `mvpu_arch` and shell script `scripts/archctl`. Daily usage and open-source onboarding require ADB or Termux shell commands for launching, re-applying NAT after Wi-Fi/5G handoffs, resizing F2FS images, monitoring live NPU telemetry, and connecting over SSH.

This project adds an Android Hypervisor Manager & Dashboard APK (`ArchNPU`, `com.archinnpu.manager`) inside `android/` of this repository. It wraps `mvpu_arch` behind a FlClash-inspired Material 3 + iOS 26 Liquid Glass interface with a built-in SSH terminal, emergency serial console, SFTP file browser, MDLA 5.1 benchmark/playground, and hardware resource manager.

## 2. Goals, Non-Goals, and Anti-Goals

### Goals
- Complete on-device lifecycle and hardware configuration: RAM sizing, SMP 1/2 MVPU cores, 4 MB VLM L2, JIT toggle, MDLA 5.1 passthrough toggle, `mvpu-init` vs `systemd` DTB, and quick performance profiles (`Eco`, `Balanced`, `Turbo`).
- Real-time telemetry dashboard (1 Hz push over authenticated local control channel): guest MIPS waveform, MVPU core load and `solo_fast` ratio, NPU vs host CPU comparison, JIT coverage/pool usage, L1/L2/TLB hit rates, DRAM writebacks, I/O counters, MDLA stats, thermal readings, and guest top/memory summary.
- Built-in multi-tab SSH2 terminal (PTY, truecolor, CJK, `vim`/`htop`/`tmux`, Liquid Glass extra-keys bar, Ed25519 auto-key provisioning + password fallback) plus a pinned Emergency Serial console tab connected to `mvpu_arch`.
- SFTP file manager for browsing/uploading/downloading files between Android storage and Arch Linux.
- Disk image manager: multi-image switching, first-run import/download wizard, offline lossless F2FS resize, and snapshot backup/restore.
- Automatic network management: `mvpu0` TAP + NAT setup, automatic uplink refresh on Android Wi-Fi/cellular switches, and LAN port forwarding with copyable SSH command and QR card.
- MDLA 5.1 Playground & Benchmark Center: 1-tap `mdla_test` and `bench_mips` execution with historical score tracking.
- Android system integration: ForegroundService notification (anti-kill + live stats + graceful stop), Quick Settings Tile, and optional floating Liquid Glass mini-HUD overlay.
- FlClash-grade theme customization (`themeMode`, `pureBlack` OLED, curated seed colors + custom hex + wallpaper dynamic color, `schemeVariant`, `textScale`, Liquid Glass refraction tuning) and spring-driven motion design.

### Non-Goals
- Privilege escalation or root exploits (relies on user-granted KernelSU/Magisk `su`).
- Cross-platform desktop/iOS builds (hardware target is strictly rooted Android on MT6989).
- Bundling the 1.5 GB `.f2fs` rootfs inside the APK.

### Anti-Goals
- Sending `SIGKILL` on normal stop (causes F2FS corruption; graceful `poweroff` + timeout must run first).
- Spawning `su` subprocesses every second for polling telemetry.
- Unreadable low-contrast glass over dense text or jittering non-tabular live metrics.
- Breaking existing CLI `scripts/archctl` or `--sock` behavior.

## 3. Constraints and System Boundaries

- **Platform**: Android 13+ (`minSdk = 33`, `targetSdk = 35`), ARM64-v8a only (AGSL `RuntimeShader` requires API 33+, and MT6989 devices ship with Android 14+).
- **Root model (Mode 1 — Standard Root App)**: App runs as an unprivileged UID and uses `libsu` (`su` via KernelSU/Magisk) strictly for privileged actions: starting/stopping `mvpu_arch --daemon`, running `ip`/`iptables`/`sysctl` NAT and port-forward rules, reading restricted thermal sysfs nodes if needed, and performing offline `.f2fs` snapshot/resize operations.
- **SELinux-safe IPC**: Enforcing Android SELinux blocks `untrusted_app` from connecting directly to filesystem Unix sockets under `/data/local/tmp`. Therefore `mvpu_arch --daemon` adds an authenticated `127.0.0.1` loopback TCP control/console endpoint (`--ctrl-port` + `--ctrl-token` random 256-bit hex secret per launch) alongside the existing `--sock` Unix socket. Normal app connections authenticate with `AUTH <token>\n` over loopback with zero `su` overhead and zero SELinux denials.
- **Runtime packaging**: APK bundles `mvpu_arch` (`jniLibs/arm64-v8a/libmvpu_arch.so` or `assets/bin/mvpu_arch`), `Image-rv64`, and both `.dtb` files (~5.5 MB total), extracting them to `/data/local/tmp/mvpu_arch/` on first run or version bump. Settings provides a developer toggle to prefer an externally pushed `/data/local/tmp/mvpu_arch/mvpu_arch` binary.
- **Zero MVPU core IMEM cost**: All backend changes live exclusively in host-side `src/mvpu_arch.c` / `src/mvpu_arch_io.c`; MVPU RV32 core IMEM (`42,550 B`) is untouched.

## 4. Approaches Considered

| Dimension | Approach A: Native Kotlin + Jetpack Compose (Selected) | Approach B: Flutter (FlClash stack) |
|---|---|---|
| Liquid Glass | `Kyant0/AndroidLiquidGlass` (`io.github.kyant0:backdrop:2.0.1`) using native Android 13+ AGSL `RuntimeShader` + SDF refraction/dispersion/rim lighting at 120 fps | `liquid_glass_renderer` / `liquid_glass_widgets` using Impeller multi-pass GLSL shaders (higher risk of GPU quirks on Mali/Immortalis) |
| Embedded SSH Terminal | ConnectBot `org.connectbot:termlib` (Compose-native `libvterm` JNI) + `SSHJ` (PTY, Ed25519, SFTP, port forwarding) | `xterm.dart` + `dartssh2` |
| Android Integration | Direct native `ForegroundService`, `TileService`, `ConnectivityManager.NetworkCallback`, `WindowManager` HUD overlay, `libsu` | Requires Kotlin MethodChannel bridges for all Android system services |
| Local Toolchain & Fit | JDK 21, Gradle, Android SDK, and NDK are ready locally; hardware is Android-only | Local `/usr/bin/flutter` snapshot is broken; cross-platform overhead unused |

**Decision**: Approach A was selected by the user.

## 5. Architecture Overview

### 5.1 Backend Control & Telemetry Protocol (`src/mvpu_arch.c`)

Add two optional CLI flags to `mvpu_arch`:
- `--ctrl-port <port>`: listen on `127.0.0.1:<port>` (non-blocking `poll()` integrated into the existing host loop).
- `--ctrl-token <hex>`: required shared secret.
- `--no-mdla`: optional flag to disable MDLA MMIO exposure when toggled off in UI.

Connection protocol (line-delimited commands after `AUTH <token>\n`):
1. `SUB_STATS`: server pushes one compact JSON line every ~1000 ms (and on state transitions):
   ```json
   {"ts":1735512345,"state":"running","smp":2,"ram_mb":256,"vlm_l2":1,"jit":1,"mdla_en":1,"wall_s":42.1,"npu_ip_s":38.4,"host_cpu_s":2.8,"slices":1240,"solo":910,"cores":3,"mips_inst":5.42,"mips_avg":4.91,"jit_pct":48.6,"jit_blocks":2038,"jit_code_b":544260,"jit_hits":1390686,"jit_wf":12,"l1_pct":98.0,"l2_pct":93.2,"tlb_pct":99.3,"wb":146017,"fmem":155282,"blk_r":706,"blk_w":277,"net_tx":12,"net_rx":34,"mdla_calls":2,"mdla_last_us":410}
   ```
2. `CONSOLE`: switches the socket into raw bidirectional UART console mode (first replays the last 16 KB console ring buffer so boot `dmesg` is immediately visible).
3. `CMD POWEROFF`: injects `sync; poweroff -f\n` (or clean `poweroff\n`) into UART RX and replies `OK\n`.
4. `CMD PING`: replies `PONG\n`.

### 5.2 Android Application Architecture (`android/`)

Clean single-module Gradle project (`android/app`) using MVVM + Unidirectional Data Flow (`StateFlow` / Kotlin Coroutines):

- `core/root/`: `RootShell` (`libsu` wrapper), `RuntimeExtractor` (extracts bundled `mvpu_arch`/kernel/DTBs or respects custom path), `NetworkManager` (`mvpu0` TAP NAT setup, uplink detection, `iptables` port forwarding, `ConnectivityManager.NetworkCallback` auto-refresh).
- `core/vm/`: `VmController` (build CLI args from `VmConfig`, generate per-launch token, start/graceful-stop/force-stop daemon, track `VmState`), `TelemetryClient` (loopback `SUB_STATS` reader -> rolling 60-sample ring buffer), `SerialClient` (loopback `CONSOLE` stream), `ThermalMonitor` (reads SoC/APU/battery `/sys/class/thermal` + triggers optional auto-throttle/notification).
- `core/ssh/`: `SshKeyManager` (generates Ed25519 keypair in app storage, 1-tap injection into `/root/.ssh/authorized_keys` over `SerialClient`), `SshSessionManager` (multi-tab `SSHJ` PTY shells feeding `termlib` `TerminalEmulator`, dynamic `SIGWINCH` resize), `SftpRepository` (list/upload/download/mkdir/rename/delete/read-write text), `GuestProbe` (lightweight periodic SSH command for guest RAM/F2FS/top processes when SSH is active).
- `core/storage/`: `ImageManager` (multi-`.f2fs` registry, SAF import, download manager with progress, offline snapshot copy/restore, offline F2FS resize via `truncate` + `resize.f2fs`), `SettingsStore` (`DataStore` for `ThemeConfig`, `VmConfig`, `PortForwardRule` list, `Snippet` list, `BenchRecord` history).
- `service/`:
  - `VmForegroundService`: persistent notification with live MIPS/temperature, Pause/Graceful Stop action, keeps network callback and optional HUD alive.
  - `VmQuickTileService`: Quick Settings Tile for 1-tap start/graceful-stop from Android shade.
  - `FloatingHudService`: `TYPE_APPLICATION_OVERLAY` Compose view rendered with Liquid Glass pill showing live MIPS, Core 0/1 activity dots, and temperature; draggable with snap-to-edge spring animation.

### 5.3 UI, Navigation, Theme Engine, and Motion Design

#### Navigation Layout (FlClash-Inspired + Liquid Glass Chrome)
A floating Liquid Glass bottom navigation capsule (`io.github.kyant0:backdrop`) with an animated sliding glass indicator spans 5 destinations:

```
+------------------------------------------+
|  ArchNPU        [172.29.0.2]  [● Online] |
+------------------------------------------+
|  [ Hero: 5.32 MIPS  |  ( Power )  ]      |
|  [  Eco  | (Balanced) |  Turbo  ]  glass |
|                                          |
|  +------------------------------------+  |
|  |  Live MVPU MIPS Waveform (60s)     |  |
|  |  NPU 93% [===========] Host 7% [=] |  |
|  +------------------------------------+  |
|  +----------------+ +-----------------+  |
|  | JIT 48.6%      | | Cache & TLB     |  |
|  | 2038 blk 544KB | | L1 98% L2 93%   |  |
|  +----------------+ +-----------------+  |
|  +----------------+ +-----------------+  |
|  | Thermal 38.5C  | | Net wlan0 -> ok |  |
|  | Core 0/1 active| | TX 12  RX 34    |  |
|  +----------------+ +-----------------+  |
|  [pacman -Syu] [bench_mips] [mdla_test]  |
|                                          |
|    ( [Dash]  Term  Files  Sys  Set )     | <- Floating Liquid Glass pill
+------------------------------------------+
```

1. **Dashboard**: Hero card with morphing Start/Stop button, profile glass capsule (`Eco` = UP + 256MB, `Balanced` = UP + 4MB VLM L2, `Turbo` = SMP-2 + 4MB VLM L2), live cubic-Bezier MIPS chart, NPU-vs-Host ratio bar, modular 2-column telemetry cards (JIT, Cache/TLB, Thermal, Network/I/O, Guest Top/RAM), and scrollable Snippet chips.
2. **Terminal**: Multi-tab bar (`SSH #1`, `+`, pinned `Serial`), `termlib` emulator view, pinch-to-zoom font size, floating Liquid Glass extra-keys bar (`Esc`, `Tab`, `Ctrl`, `Alt`, arrows, `Home`/`End`, `PgUp`/`PgDn`, snippets, paste).
3. **Files & NPU**: Segmented switch between **SFTP Explorer** (breadcrumb path, upload/download via Android SAF, quick text viewer/editor) and **MDLA 5.1 & Bench** (4-core MDLA status, 1-tap `mdla_test` speedup gauge, 1-tap `bench_mips` runner with history comparison chart).
4. **System**: VM hardware settings (RAM slider, SMP, VLM L2, JIT, MDLA, init DTB, thermal guard), Disk & Snapshot manager (switch/import/download/resize/snapshot `.f2fs`), and Network & Port Forwarding (auto uplink toggle, LAN forward table, copyable `ssh root@<wifi_ip> -p <port>` + QR dialog).
5. **Appearance & Settings**: Full FlClash theme studio (`ThemeMode`, `Pure Black` OLED, curated seed swatches + custom hex + wallpaper Dynamic Color, `SchemeVariant` via MaterialKolor, `TextScale`, Liquid Glass intensity/refraction/toggle, terminal theme/font), runtime binary source toggle, Floating HUD toggle, Quick Tile & first-run wizard triggers.

#### FlClash Color System & Motion Standards
- Curated FlClash-inspired seed presets: Indigo/Violet (`#6750A4`), Sky Blue (`#03A9F4`), Amber (`#FFB300`), Forest (`#2E7D32`), Rose (`#E91E63`), Terracotta (`#795548`), Coral (`#FF5722`), plus custom hex and Android 12+ wallpaper dynamic color.
- Generated via MaterialKolor `PaletteStyle`: `TonalSpot` (default), `Vibrant`, `Expressive`, `Fidelity`, `Neutral`, `Monochrome`; `pureBlack = true` sets dark surfaces to `#000000` with subtle 1 dp hairline borders.
- Motion: Spring physics (`dampingRatio = 0.80f`, `stiffness = 380f`) for glass tab indicator slide, profile pill morph, card expand/collapse (`animateContentSize`), and floating HUD edge-snap; `fontFeatureSettings = "tnum"` on every numeric metric; graceful degradation to frosted blur if user disables Liquid Glass.

## 6. Decisions Made by Builder (For Review)

- **App identity**: Display name `ArchNPU`, package `com.archinnpu.manager` (renameable before scaffolding).
- **Loopback IPC vs `/data/local/tmp` socket**: Using authenticated `127.0.0.1` loopback TCP for `--ctrl-port` / `CONSOLE` avoids Android SELinux `avc` denials across OEM ROMs while keeping `--sock` intact for `archctl`.
- **Charts**: Custom Compose Canvas cubic-Bezier waveforms rather than a heavy charting library, ensuring 120 fps smoothness and exact Liquid Glass visual cohesion.
- **Graceful shutdown**: Default stop sends `CMD POWEROFF` and waits up to 8 seconds for clean F2FS unmount before offering/executing force-stop.
- **SSH library**: `SSHJ` + `eddsa` (mature SFTP + port-forwarding + Ed25519 support on Android) paired with ConnectBot `termlib` for terminal rendering.
- **Builder-check note**: Verified offline that `android/` build depends on JDK 21 + Android SDK (both installed); first Gradle sync will fetch Maven Central / JitPack artifacts (`termlib`, `backdrop`, `material-kolor`, `sshj`, `libsu`).
