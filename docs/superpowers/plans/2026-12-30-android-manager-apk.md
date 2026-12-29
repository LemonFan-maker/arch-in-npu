# ArchNPU Android Manager APK Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use executing-plans (inline execution — subagents are disabled by user preference) to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Build the `ArchNPU` (`com.archinnpu.manager`) Android 13+ Hypervisor Manager & Dashboard APK with a FlClash-inspired Material 3 theme studio, real AGSL Liquid Glass (`io.github.kyant0:backdrop`), built-in multi-tab SSH2 + emergency serial terminal (`org.connectbot:termlib` + `SSHJ`), SFTP file browser, MDLA 5.1 playground, disk/snapshot/resize manager, auto-NAT networking, and a SELinux-safe loopback control/telemetry server inside `mvpu_arch`.

**Architecture:** `mvpu_arch --daemon` adds an authenticated `127.0.0.1` loopback TCP control/console server (`--ctrl-port`, `--ctrl-token`, `--no-mdla`) streaming 1 Hz JSON telemetry and raw UART console while keeping existing `--sock` untouched. The Android app in `android/` runs as an unprivileged UID using `libsu` only for privileged start/stop, NAT/iptables, and offline F2FS operations, connecting directly to loopback TCP for telemetry/serial and to `172.29.0.2:22` via `SSHJ` for multi-tab PTY terminals and SFTP.

**Tech Stack:** C11 (`mvpu_arch`), Kotlin 2.x, Jetpack Compose Material 3, `io.github.kyant0:backdrop:2.0.2`, `com.materialkolor:material-kolor-material3:6.1.0`, `org.connectbot:termlib:0.3.15`, `com.hierynomus:sshj:0.50.0`, `com.github.topjohnwu.libsu:core:6.0.0`, AndroidX DataStore, Gradle 9 / AGP 8.x, Android SDK 35 (`minSdk = 33`, `arm64-v8a`).

**Spec:** `docs/superpowers/specs/2026-12-30-android-manager-apk-design.md`

## Global Constraints

- `minSdk = 33`, `targetSdk = 35`, `compileSdk = 35`, ABI filter `arm64-v8a` only.
- Display name `ArchNPU`, applicationId `com.archinnpu.manager`.
- Zero MVPU RV32 core IMEM changes (`build/mvpu_rv64_core.bin` stays `42,550 B`, `data=0, bss=0`).
- Mode 1 root boundary: `libsu` (`su`) only for daemon launch/stop, NAT/port-forward `ip`/`iptables`, thermal sysfs fallback, and offline `.f2fs` ops; zero per-second `su` polling.
- Existing `scripts/archctl` and `--sock` Unix socket CLI behavior must remain 100% compatible.
- Normal VM stop must send `CMD POWEROFF` and wait up to 8 seconds before offering/running force-stop.
- Code style: single spaces (no column alignment/padding), minimal blunt comments (no divider bars or numbered comments), no decorative banners or exclamation marks in logs/CLI output.

## Review Focus

1. **Unauthenticated or malformed loopback control clients**: non-matching `AUTH <token>`, partial reads, or sudden client disconnects must never crash or stall `mvpu_arch`'s main slice loop. (Tested in Task 1.)
2. **Stale/orphan daemon recovery**: if the Android app is killed and relaunched while `mvpu_arch --daemon` is still running, `VmController` must re-attach using persisted port/token metadata instead of spawning a second conflicting daemon. (Tested in Task 3.)
3. **Graceful shutdown timeout & F2FS safety**: if guest hangs and ignores `CMD POWEROFF`, `VmController.stopVm()` must transition cleanly after 8s and allow explicit force-kill without wedging UI state. (Tested in Task 3.)
4. **Wi-Fi to cellular handoff while guest is running**: `ConnectivityManager.NetworkCallback` must debounce and re-apply `ip rule` / `iptables` NAT without dropping the `mvpu0` TAP interface or active local SSH sessions. (Tested in Task 3.)
5. **High-throughput terminal / SFTP + Liquid Glass legibility**: burst output (`dmesg`, `pacman -Qi`) into `termlib` must not block the Compose main thread, and Liquid Glass surfaces must remain readable across all FlClash theme variants including `pureBlack` OLED and Light mode. (Tested in Tasks 5, 6.)

---

### Task 1: Backend Loopback Control, Telemetry, and Console Server in `mvpu_arch`

**Files:**
- Modify: `src/mvpu_arch_internal.h`
- Modify: `src/mvpu_arch_io.c`
- Modify: `src/mvpu_arch.c`
- Test: host smoke test with `build/mvpu_arch_host --ctrl-port ... --ctrl-token ...`

**Interfaces:**
- Produces CLI flags on `mvpu_arch` and `mvpu_arch_host`:
  - `--ctrl-port <uint16>`
  - `--ctrl-token <string>`
  - `--no-mdla`
- Produces TCP loopback protocol on `127.0.0.1:<port>`:
  - Client sends `AUTH <token>\n` followed by `SUB_STATS\n`, `CONSOLE\n`, `CMD POWEROFF\n`, or `CMD PING\n`.
  - `SUB_STATS` receives 1 Hz JSON lines with keys: `ts, state, smp, ram_mb, vlm_l2, jit, mdla_en, wall_s, npu_ip_s, host_cpu_s, slices, solo, cores, mips_inst, mips_avg, jit_pct, jit_blocks, jit_code_b, jit_hits, jit_wf, l1_pct, l2_pct, tlb_pct, wb, fmem, blk_r, blk_w, net_tx, net_rx, mdla_calls, mdla_last_us`.
  - `CONSOLE` receives a replay of the last 16 KB UART TX ring buffer followed by live UART TX bytes; incoming bytes are pushed into UART RX.

- [ ] **Step 1: Add ctrl server declarations and ring buffer helpers in `src/mvpu_arch_internal.h` and `src/mvpu_arch_io.c`**
  - Define `ctrl_srv_init(uint16_t port, const char *token)`, `ctrl_srv_poll(struct mvpu_rv64_ctrl *ctrl, int *poweroff_req)`, `ctrl_srv_push_tx(const uint8_t *buf, size_t n)`, `ctrl_srv_emit_stats(const char *json, size_t n)`, `ctrl_srv_close(void)`.
  - Support up to 8 concurrent non-blocking clients (`CTRL_ST_AUTH`, `CTRL_ST_STATS`, `CTRL_ST_CONSOLE`), 16 KB TX ring buffer, `MSG_NOSIGNAL` writes, disconnect on auth failure or EPIPE.
- [ ] **Step 2: Wire `--ctrl-port`, `--ctrl-token`, `--no-mdla`, 1 Hz sliding-window telemetry, and `CMD POWEROFF` injection in `src/mvpu_arch.c`**
  - Compute `mips_inst` from 1-second delta instructions / delta `npu_ip_us` (fallback 0 when idle/WFI).
  - Emit stats every >= 1000 ms (and once on clean exit with `"state":"stopped"`).
  - On `poweroff_req`, inject `"sync; poweroff -f\n"` into `ctrl->rx_buf`.
  - When `--no-mdla` is set, gate `handle_mdla` (return status error without opening MDLA device).
- [ ] **Step 3: Build and verify on host (`make all -j4` + Python loopback auth/bad-token/stats/console/poweroff test)**
  - Run `make all -j4`, verify `build/mvpu_rv64_core.bin` unchanged at `42,550 B`.
  - Run automated Python test verifying: wrong token disconnects cleanly, `CMD PING` returns `PONG`, `SUB_STATS` receives valid JSON with all required fields, `CONSOLE` receives boot output, `CMD POWEROFF` shuts guest down cleanly.
- [ ] **Step 4: Verify on MT6989 silicon and commit**
  - Push `build/mvpu_arch`, test `--ctrl-port 17921 --ctrl-token testtok --daemon` + `SUB_STATS` + `CMD POWEROFF` on real device.
  - Commit `feat(daemon): add authenticated loopback control, 1Hz JSON telemetry, and console server`.

---

### Task 2: Android Gradle Project Scaffold, FlClash Theme Engine, and Liquid Glass Primitives

**Files:**
- Create: `android/settings.gradle.kts`, `android/build.gradle.kts`, `android/gradle.properties`, `android/local.properties` (gitignored), `android/app/build.gradle.kts`, `android/app/proguard-rules.pro`
- Create: `android/app/src/main/AndroidManifest.xml`
- Create: `android/app/src/main/res/values/strings.xml`, `android/app/src/main/res/values/themes.xml`, adaptive app icon drawables
- Create: `android/app/src/main/java/com/archinnpu/manager/ArchNpuApp.kt`
- Create: `android/app/src/main/java/com/archinnpu/manager/ui/theme/ThemeConfig.kt`
- Create: `android/app/src/main/java/com/archinnpu/manager/ui/theme/ArchNpuTheme.kt`
- Create: `android/app/src/main/java/com/archinnpu/manager/ui/components/LiquidGlass.kt`
- Create: `android/app/src/main/java/com/archinnpu/manager/ui/components/MotionComponents.kt`
- Modify: `.gitignore` (ignore `android/local.properties`, `android/.gradle/`, `android/**/build/`, `android/app/src/main/assets/runtime/`)

**Interfaces:**
- Produces `ThemeConfig` data class (`themeMode`, `pureBlack`, `seedColorArgb`, `useDynamicColor`, `schemeVariant`, `textScale`, `liquidGlassEnabled`, `glassRefraction`, `glassBlurDp`, `terminalTheme`, `terminalFontSp`).
- Produces `@Composable ArchNpuTheme(config: ThemeConfig, content: @Composable () -> Unit)` backed by MaterialKolor `PaletteStyle` and FlClash curated seed presets.
- Produces `@Composable LiquidGlassSurface(...)`, `@Composable LiquidGlassPill(...)`, `@Composable AnimatedMetricText(...)`, `@Composable GlassSegmentedCapsule(...)` using `io.github.kyant0:backdrop:2.0.2` (`rememberLayerBackdrop`, `layerBackdrop`, `drawBackdrop`, `vibrancy`, `blur`, `lens`) with spring animations and automatic frosted fallback when `liquidGlassEnabled == false`.

- [ ] **Step 1: Create Gradle configuration and verify dependency resolution**
  - Configure AGP, Kotlin 2.x, Compose compiler plugin, `minSdk = 33`, `targetSdk = 35`, `compileSdk = 35`, `abiFilters += "arm64-v8a"`, Maven Central + Google + JitPack repos.
  - Add dependencies: Compose BOM, Material 3, Material Icons Extended, `io.github.kyant0:backdrop:2.0.2`, `com.materialkolor:material-kolor-material3:6.1.0`, `org.connectbot:termlib:0.3.15`, `com.hierynomus:sshj:0.50.0`, `com.github.topjohnwu.libsu:core:6.0.0`, DataStore Preferences, ZXing core (for lightweight QR code rendering).
  - Add a Gradle task `syncRuntimeAssets` that copies `../build/mvpu_arch`, `../guest/Image-rv64`, `../build/mvpu25_rv64.dtb`, `../build/mvpu25_rv64_systemd.dtb` into `app/src/main/assets/runtime/` if present.
- [ ] **Step 2: Implement `ThemeConfig`, `ArchNpuTheme`, `LiquidGlass.kt`, and `MotionComponents.kt`**
  - Include all 7 FlClash curated seed swatches, 6 `SchemeVariant` mappings, `pureBlack` OLED surface overrides, `CompositionLocalProvider(LocalDensity)` for `textScale`, and `LocalBackdrop` composition local so any nested screen shares the active `LayerBackdrop`.
- [ ] **Step 3: Write unit tests for `ThemeConfig` presets/serialization and compile debug APK**
  - Run `./gradlew :app:testDebugUnitTest :app:assembleDebug` (using `gradle` wrapper or system `gradle`).
  - Verify clean zero-error build.
- [ ] **Step 4: Commit**
  - Commit `feat(android): scaffold ArchNPU Compose app with FlClash theme and Liquid Glass`.

---

### Task 3: Root Runtime, VM Lifecycle Controller, Telemetry/Serial Clients, Thermal & Auto-NAT Network

**Files:**
- Create: `android/app/src/main/java/com/archinnpu/manager/core/model/VmModels.kt`
- Create: `android/app/src/main/java/com/archinnpu/manager/core/storage/SettingsStore.kt`
- Create: `android/app/src/main/java/com/archinnpu/manager/core/root/RootShell.kt`
- Create: `android/app/src/main/java/com/archinnpu/manager/core/root/RuntimeExtractor.kt`
- Create: `android/app/src/main/java/com/archinnpu/manager/core/root/NetworkManager.kt`
- Create: `android/app/src/main/java/com/archinnpu/manager/core/vm/TelemetryClient.kt`
- Create: `android/app/src/main/java/com/archinnpu/manager/core/vm/SerialClient.kt`
- Create: `android/app/src/main/java/com/archinnpu/manager/core/vm/ThermalMonitor.kt`
- Create: `android/app/src/main/java/com/archinnpu/manager/core/vm/VmController.kt`
- Test: `android/app/src/test/java/com/archinnpu/manager/core/vm/VmControllerTest.kt`

**Interfaces:**
- Produces `VmConfig`, `PerfProfile` (`ECO`, `BALANCED`, `TURBO`), `VmState` (`STOPPED`, `STARTING`, `RUNNING`, `STOPPING`, `ERROR`), `TelemetrySample`, `PortForwardRule`, `SnippetItem`, `BenchRecord`, `DiskImageEntry`.
- Produces `VmController`:
  - `state: StateFlow<VmState>`
  - `latestTelemetry: StateFlow<TelemetrySample?>`
  - `mipsHistory: StateFlow<List<Float>>` (60-point ring)
  - `thermal: StateFlow<ThermalInfo>`
  - `suspend fun startVm(config: VmConfig): Result<Unit>`
  - `suspend fun stopVmGraceful(timeoutMs: Long = 8000L): Result<Unit>`
  - `suspend fun forceStopVm(): Result<Unit>`
  - `suspend fun applyProfile(profile: PerfProfile)`
  - `suspend fun reconnectIfRunning()` (re-attaches to existing daemon via saved `session.json` token/port)
  - `suspend fun refreshNetwork(forwards: List<PortForwardRule>): Result<String>`

- [ ] **Step 1: Implement `VmModels.kt` and `SettingsStore.kt` (DataStore JSON persistence)**
  - Persist `VmConfig`, `ThemeConfig`, `DiskImageEntry` list, `PortForwardRule` list, default `SnippetItem` list, `BenchRecord` list, active session metadata (`port`, `token`, `pid`), and developer custom-binary override flag.
- [ ] **Step 2: Implement `RootShell`, `RuntimeExtractor`, `NetworkManager`, `ThermalMonitor`**
  - `NetworkManager`: mirrors `scripts/archctl`'s `setup_net` (`mvpu0`, `172.29.0.1/24`, uplink detection across `wlan*`/`ccmni*`/`rmnet*`, `ip rule`, `MASQUERADE`), plus `iptables -t nat` DNAT/SNAT rules for `PortForwardRule` entries and debounced `ConnectivityManager.NetworkCallback`.
  - `ThermalMonitor`: reads `/sys/class/thermal/thermal_zone*` (filtering APU/CPU/battery zones) every 2s.
- [ ] **Step 3: Implement `TelemetryClient`, `SerialClient`, and `VmController`**
  - `VmController.startVm()` generates a 256-bit random token, persists session info, spawns `mvpu_arch --daemon --ctrl-port <p> --ctrl-token <tok> ...`, configures `mvpu0` NAT, and starts `TelemetryClient`.
  - `VmController.stopVmGraceful()` sends `CMD POWEROFF`, awaits process exit up to 8s, cleans up `ip rule` / port forwards, and exposes `forceStopVm()` if timeout occurs.
  - `VmController.reconnectIfRunning()` checks `pgrep -f mvpu_arch.*--daemon` and saved token on app startup so killing/reopening the app seamlessly resumes live telemetry.
- [ ] **Step 4: Write unit tests for CLI arg builder, JSON telemetry parser, orphan session reconnect logic, and graceful-stop timeout**
  - Run `./gradlew :app:testDebugUnitTest`.
- [ ] **Step 5: Commit**
  - Commit `feat(android): implement root runtime, VmController, telemetry client, and auto-NAT`.

---

### Task 4: SSH2 Engine, Auto Ed25519 Key Provisioning, Multi-Tab Terminal (`termlib`), SFTP & Guest Probe

**Files:**
- Create: `android/app/src/main/java/com/archinnpu/manager/core/ssh/SshKeyManager.kt`
- Create: `android/app/src/main/java/com/archinnpu/manager/core/ssh/SshSessionManager.kt`
- Create: `android/app/src/main/java/com/archinnpu/manager/core/ssh/SftpRepository.kt`
- Create: `android/app/src/main/java/com/archinnpu/manager/core/ssh/GuestProbe.kt`
- Create: `android/app/src/main/java/com/archinnpu/manager/ui/screens/TerminalScreen.kt`
- Test: `android/app/src/test/java/com/archinnpu/manager/core/ssh/SshKeyManagerTest.kt`

**Interfaces:**
- Produces `SshSessionManager`:
  - `tabs: StateFlow<List<TerminalTab>>` (multi-tab SSH + pinned `Serial` tab)
  - `activeTabId: StateFlow<String>`
  - `fun openSshTab(host: String = "172.29.0.2", port: Int = 22, user: String = "root", password: String? = null)`
  - `fun closeTab(id: String)`
  - `fun sendBytes(tabId: String, bytes: ByteArray)`
  - `fun resizeTab(tabId: String, cols: Int, rows: Int)`
  - `suspend fun execCommand(cmd: String): Result<String>` (one-shot SSH exec for snippets/benchmarks/guest probe)
  - `suspend fun provisionKeyViaSerial(serial: SerialClient): Result<Unit>` (injects app's Ed25519 public key into `/root/.ssh/authorized_keys` cleanly)
- Produces `SftpRepository`: `listDir(path)`, `upload(uri, remotePath)`, `download(remotePath, destUri)`, `mkdir(path)`, `delete(path)`, `rename(from, to)`, `readText(path)`, `writeText(path, content)`.

- [ ] **Step 1: Implement `SshKeyManager` (Ed25519 OpenSSH keypair generation/storage + serial provisioning)**
- [ ] **Step 2: Implement `SshSessionManager` bridging `SSHJ` PTY shells and `SerialClient` into `org.connectbot.terminal.TerminalEmulator`**
  - Background `Dispatchers.IO` reader loops with coalesced byte chunks (prevents main-thread stall on `dmesg`/`pacman -Qi` bursts).
  - Automatic PTY `changeWindowDimensions` on `onResize` callback.
- [ ] **Step 3: Implement `SftpRepository` and `GuestProbe` (reads `/proc/meminfo`, `df -h /`, top 5 processes over SSH every 3s when Dashboard is visible)**
- [ ] **Step 4: Implement `TerminalScreen.kt`**
  - Sleek Liquid Glass multi-tab bar (`SSH #1`, `+`, `Serial`), `Terminal(...)` Compose view, pinch-to-zoom font scaling, floating Liquid Glass extra-keys bar (`Esc`, `Tab`, `Ctrl` sticky, `Alt` sticky, `↑↓←→`, `Home`, `End`, `PgUp`, `PgDn`, snippet sheet, paste), connection/key-setup dialog, and OLED vs translucent glass terminal backdrop toggle.
- [ ] **Step 5: Run unit tests + `:app:assembleDebug` and commit**
  - Commit `feat(android): add multi-tab SSH/serial termlib terminal, Ed25519 auto-auth, and SFTP`.

---

### Task 5: FlClash-Style Liquid Glass Dashboard, Live Bezier Charts, and Android System Services

**Files:**
- Create: `android/app/src/main/java/com/archinnpu/manager/ui/components/TelemetryCharts.kt`
- Create: `android/app/src/main/java/com/archinnpu/manager/ui/screens/DashboardScreen.kt`
- Create: `android/app/src/main/java/com/archinnpu/manager/service/VmForegroundService.kt`
- Create: `android/app/src/main/java/com/archinnpu/manager/service/VmQuickTileService.kt`
- Create: `android/app/src/main/java/com/archinnpu/manager/service/FloatingHudService.kt`

**Interfaces:**
- Produces `@Composable MipsWaveformChart(samples: List<Float>, accentColor: Color, modifier: Modifier)` (120 fps Compose Canvas cubic-Bezier curve with smooth gradient fill and tabular axis labels).
- Produces `@Composable DashboardScreen(...)` wired to `VmController`, `SshSessionManager`, and `GuestProbe`.
- Produces `VmForegroundService`, `VmQuickTileService`, and `FloatingHudService` registered in `AndroidManifest.xml`.

- [ ] **Step 1: Implement `TelemetryCharts.kt` (smooth cubic-Bezier MIPS chart + animated NPU-vs-Host split bar + radial hit-rate rings)**
- [ ] **Step 2: Implement `DashboardScreen.kt`**
  - Hero status card with spring-morphing Start / Graceful-Stop FAB and live MIPS rolling counter (`tnum`).
  - Liquid Glass segmented `Eco` / `Balanced` / `Turbo` profile capsule.
  - Modular 2-column FlClash-style telemetry cards (JIT Engine, L1/L2/TLB Cache, Thermal & Core 0/1, Network & I/O with 1-tap NAT refresh, Guest RAM/F2FS/Top processes).
  - Horizontal quick-snippet bar (`pacman -Syu`, `bench_mips`, `mdla_test`, `dmesg`) that executes via SSH or opens Terminal tab.
- [ ] **Step 3: Implement `VmForegroundService`, `VmQuickTileService`, and `FloatingHudService`**
  - Foreground notification shows live MIPS, temperature, IP `172.29.0.2`, and "Graceful Stop" action.
  - `FloatingHudService` renders a draggable Liquid Glass mini-pill (`MIPS | C0/C1 | °C`) that snaps to screen edges with spring physics.
- [ ] **Step 4: Build debug APK and commit**
  - Run `./gradlew :app:assembleDebug`.
  - Commit `feat(android): build FlClash Liquid Glass dashboard, charts, HUD, and system services`.

---

### Task 6: Files & MDLA 5.1 Playground, Disk/Snapshot/Network System Screen, and Theme Studio

**Files:**
- Create: `android/app/src/main/java/com/archinnpu/manager/core/storage/ImageManager.kt`
- Create: `android/app/src/main/java/com/archinnpu/manager/ui/screens/FilesNpuScreen.kt`
- Create: `android/app/src/main/java/com/archinnpu/manager/ui/screens/SystemScreen.kt`
- Create: `android/app/src/main/java/com/archinnpu/manager/ui/screens/SettingsThemeScreen.kt`
- Create: `android/app/src/main/java/com/archinnpu/manager/ui/screens/OnboardingWizard.kt`
- Create: `android/app/src/main/java/com/archinnpu/manager/MainActivity.kt`

**Interfaces:**
- Produces `ImageManager`: `importImage(uri)`, `downloadImage(url, onProgress)`, `createSnapshot(img)`, `restoreSnapshot(snap)`, `resizeOffline(img, targetGb)`.
- Produces `FilesNpuScreen`, `SystemScreen`, `SettingsThemeScreen`, `OnboardingWizard`, and `MainActivity` hosting the 5-tab floating Liquid Glass navigation scaffold with spring page transitions.

- [ ] **Step 1: Implement `ImageManager.kt` (multi-image registry, SAF import, HTTP download with progress, offline snapshot copy/restore, offline F2FS resize)**
- [ ] **Step 2: Implement `FilesNpuScreen.kt`**
  - Segmented toggle: **SFTP Explorer** (breadcrumb navigation, SAF upload/download, mkdir/rename/delete, text viewer/editor) and **MDLA 5.1 & Bench** (4-core status card, 1-tap `mdla_test` speedup gauge, 1-tap `bench_mips` runner with parsed scores saved to history chart).
- [ ] **Step 3: Implement `SystemScreen.kt`**
  - Hardware config card (RAM slider 128..1024 MB, SMP 1/2, VLM L2, JIT, MDLA, DTB init mode, thermal auto-guard).
  - Disk & Snapshot management card.
  - Network & Port Forwarding card (auto uplink toggle, forward rule editor, LAN SSH card with copy button and ZXing QR dialog).
- [ ] **Step 4: Implement `SettingsThemeScreen.kt`, `OnboardingWizard.kt`, and `MainActivity.kt`**
  - Full FlClash theme studio: live preview card, `ThemeMode`, `Pure Black` OLED, 7 FlClash swatches + custom hex + Dynamic Color, 6 `SchemeVariant` chips, `TextScale` slider, Liquid Glass enable/refraction/blur sliders, Terminal palette/font picker.
  - Runtime settings (bundled vs custom `/data/local/tmp/mvpu_arch` override, Floating HUD permission/toggle, Quick Tile helper, re-run setup wizard).
  - `MainActivity` ties all 5 tabs together under `rememberLayerBackdrop`, `layerBackdrop`, and a floating Liquid Glass navigation capsule with sliding glass pill indicator and haptic feedback.
- [ ] **Step 5: Build debug APK, verify unit tests, and commit**
  - Run `./gradlew :app:testDebugUnitTest :app:assembleDebug`.
  - Commit `feat(android): add SFTP/MDLA playground, system/image/network manager, and FlClash theme studio`.

---

### Task 7: End-to-End Real MT6989 Silicon Verification & Polish

**Files:**
- Modify: `Makefile` (optional `make apk` target syncing `build/mvpu_arch` + DTBs + running Gradle)
- Verify on connected MT6989 device `10AE5402MK000D5`

- [ ] **Step 1: Bundle fresh `mvpu_arch` + `Image-rv64` + DTBs into APK and install on MT6989**
  - Run `make all -j4`, sync runtime assets, run `./gradlew :app:assembleDebug`, and `adb install -r android/app/build/outputs/apk/debug/app-debug.apk`.
- [ ] **Step 2: End-to-end real-device verification**
  - Launch `ArchNPU`, verify zero crashes in `adb logcat`, grant KernelSU root, start Arch Linux via app, verify live 1 Hz MIPS/JIT/L2/thermal telemetry updating smoothly on Dashboard.
  - Verify multi-tab SSH auto-connect (`termlib`) + Emergency Serial tab (`dmesg` visible), SFTP file list/upload, `mdla_test` / `bench_mips` run, theme switching (`Pure Black`, `Vibrant`, seed colors, Liquid Glass refraction), and graceful `POWEROFF` stopping cleanly with F2FS unmounted.
- [ ] **Step 3: Fix any real-device visual, SELinux, or protocol edge cases discovered**
- [ ] **Step 4: Final commit and push to `origin/main`**
  - Verify `git status` clean, zero binaries/images/temp files staged, push to `origin/main`.
