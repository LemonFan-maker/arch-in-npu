package com.archinnpu.manager.core.vm

import com.archinnpu.manager.core.model.ActiveSession
import com.archinnpu.manager.core.model.PerfProfile
import com.archinnpu.manager.core.model.PortForwardRule
import com.archinnpu.manager.core.model.TelemetrySample
import com.archinnpu.manager.core.model.ThermalInfo
import com.archinnpu.manager.core.model.VmConfig
import com.archinnpu.manager.core.model.VmState
import com.archinnpu.manager.core.root.NetworkManager
import com.archinnpu.manager.core.root.RuntimeExtractor
import com.archinnpu.manager.core.root.RuntimePaths
import com.archinnpu.manager.core.root.ShellExecutor
import com.archinnpu.manager.core.root.shellQuote
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.launch
import java.security.SecureRandom

interface SessionStoreAdapter {
    suspend fun loadSession(): ActiveSession?
    suspend fun saveSession(session: ActiveSession?)
    suspend fun loadForwards(): List<PortForwardRule>
    suspend fun loadConfig(): VmConfig
    suspend fun saveConfig(config: VmConfig)
}

class VmController(
    private val shell: ShellExecutor,
    private val transport: CtrlTransport,
    private val sessionStore: SessionStoreAdapter,
    private val resolveRuntime: suspend (VmConfig) -> Result<RuntimePaths>,
    private val networkManager: NetworkManager? = null,
    private val thermalMonitor: ThermalMonitor? = null,
    private val scope: CoroutineScope = CoroutineScope(SupervisorJob() + Dispatchers.IO)
) {
    private val _state = MutableStateFlow(VmState.STOPPED)
    val state: StateFlow<VmState> = _state.asStateFlow()

    private val _latestTelemetry = MutableStateFlow<TelemetrySample?>(null)
    val latestTelemetry: StateFlow<TelemetrySample?> = _latestTelemetry.asStateFlow()

    private val _mipsHistory = MutableStateFlow<List<Float>>(emptyList())
    val mipsHistory: StateFlow<List<Float>> = _mipsHistory.asStateFlow()

    private val _thermal = MutableStateFlow(ThermalInfo())
    val thermal: StateFlow<ThermalInfo> = _thermal.asStateFlow()

    private val _netStatus = MutableStateFlow("Offline")
    val netStatus: StateFlow<String> = _netStatus.asStateFlow()

    private val _lastError = MutableStateFlow<String?>(null)
    val lastError: StateFlow<String?> = _lastError.asStateFlow()

    private val _forceStopAvailable = MutableStateFlow(false)
    val forceStopAvailable: StateFlow<Boolean> = _forceStopAvailable.asStateFlow()

    private val _activeSession = MutableStateFlow<ActiveSession?>(null)
    val activeSession: StateFlow<ActiveSession?> = _activeSession.asStateFlow()

    private val _rootGranted = MutableStateFlow(false)
    val rootGranted: StateFlow<Boolean> = _rootGranted.asStateFlow()

    private var telemetryJob: Job? = null
    private var thermalJob: Job? = null

    suspend fun refreshRootStatus(): Boolean {
        val ok = shell.isRootGranted()
        _rootGranted.value = ok
        return ok
    }

    suspend fun reconnectIfRunning(): Boolean {
        refreshRootStatus()
        val running = isDaemonProcessRunning()
        if (!running) {
            sessionStore.saveSession(null)
            _activeSession.value = null
            if (_state.value != VmState.STARTING) {
                _state.value = VmState.STOPPED
            }
            return false
        }
        val saved = sessionStore.loadSession()
        if (saved != null) {
            val ping = transport.sendCommand(saved.port, saved.token, "CMD PING")
            if (ping.isSuccess && ping.getOrNull() == "PONG") {
                _activeSession.value = saved
                _state.value = VmState.RUNNING
                _forceStopAvailable.value = false
                _lastError.value = null
                startTelemetryLoop(saved)
                startThermalLoop()
                startAutoNatIfEnabled()
                return true
            }
        }
        // orphan daemon without matching ctrl token (e.g. started via archctl)
        _state.value = VmState.RUNNING
        _forceStopAvailable.value = true
        _lastError.value = "Existing mvpu_arch process detected without app control token"
        startThermalLoop()
        return true
    }

    suspend fun startVm(config: VmConfig): Result<Unit> {
        if (_state.value == VmState.STARTING || _state.value == VmState.RUNNING) {
            return Result.success(Unit)
        }
        _lastError.value = null
        _forceStopAvailable.value = false
        _state.value = VmState.STARTING

        if (!refreshRootStatus()) {
            val err = "Root access not granted (KernelSU / Magisk required)"
            _lastError.value = err
            _state.value = VmState.ERROR
            return Result.failure(IllegalStateException(err))
        }

        if (isDaemonProcessRunning()) {
            if (reconnectIfRunning()) return Result.success(Unit)
        }

        val diskCheck = shell.exec("[ -f ${shellQuote(config.diskPath)} ]")
        if (!diskCheck.isSuccess) {
            val err = "Disk image not found: ${config.diskPath}"
            _lastError.value = err
            _state.value = VmState.ERROR
            return Result.failure(IllegalStateException(err))
        }

        val paths = resolveRuntime(config).getOrElse { ex ->
            _lastError.value = ex.message ?: "Failed to prepare runtime"
            _state.value = VmState.ERROR
            return Result.failure(ex)
        }

        val port = 17920 + SecureRandom().nextInt(900)
        val token = randomHexToken(32)
        val args = config.buildCliArgs(
            binPath = paths.binPath,
            kernelPath = paths.kernelPath,
            dtbPath = paths.dtbPath,
            logPath = paths.logPath,
            sockPath = paths.sockPath,
            ctrlPort = port,
            ctrlToken = token
        )
        val cmdLine = args.joinToString(" ") { shellQuote(it) } + " </dev/null"
        val launch = shell.exec(cmdLine)
        if (!launch.isSuccess) {
            val err = launch.stderrText.ifBlank { launch.stdoutText.ifBlank { "mvpu_arch launch failed" } }
            _lastError.value = err
            _state.value = VmState.ERROR
            return Result.failure(IllegalStateException(err))
        }

        val session = ActiveSession(port = port, token = token, startedAtMs = System.currentTimeMillis())
        var ready = false
        for (attempt in 0 until 30) {
            val pong = transport.sendCommand(port, token, "CMD PING")
            if (pong.isSuccess && pong.getOrNull() == "PONG") {
                ready = true
                break
            }
            delay(100L)
        }
        if (!ready) {
            val err = "Control socket did not respond on 127.0.0.1:$port"
            _lastError.value = err
            _state.value = VmState.ERROR
            return Result.failure(IllegalStateException(err))
        }

        sessionStore.saveSession(session)
        _activeSession.value = session
        _mipsHistory.value = emptyList()
        _state.value = VmState.RUNNING

        val forwards = sessionStore.loadForwards()
        refreshNetwork(forwards)
        startTelemetryLoop(session)
        startThermalLoop()
        startAutoNatIfEnabled()
        return Result.success(Unit)
    }

    suspend fun stopVmGraceful(timeoutMs: Long = 8000L): Result<Unit> {
        if (_state.value == VmState.STOPPED) return Result.success(Unit)
        _state.value = VmState.STOPPING
        _forceStopAvailable.value = false

        val session = _activeSession.value
        if (session != null) {
            transport.sendCommand(session.port, session.token, "CMD POWEROFF")
        } else {
            shell.exec("pkill -TERM -x mvpu_arch 2>/dev/null || true")
        }

        val deadline = System.currentTimeMillis() + timeoutMs
        while (System.currentTimeMillis() < deadline) {
            if (!isDaemonProcessRunning()) {
                finishStoppedCleanup()
                return Result.success(Unit)
            }
            delay(250L)
        }

        // guest ignored poweroff; expose explicit force-stop without wedging UI
        _forceStopAvailable.value = true
        _state.value = VmState.RUNNING
        _lastError.value = "Guest did not power off within ${timeoutMs / 1000}s (Force Stop available)"
        return Result.failure(IllegalStateException("Graceful poweroff timed out"))
    }

    suspend fun forceStopVm(): Result<Unit> {
        _state.value = VmState.STOPPING
        shell.exec(
            "pkill -TERM -x mvpu_arch 2>/dev/null || true",
            "sleep 0.5",
            "pkill -KILL -x mvpu_arch 2>/dev/null || true"
        )
        finishStoppedCleanup()
        return Result.success(Unit)
    }

    suspend fun applyProfile(profile: PerfProfile): VmConfig {
        val updated = sessionStore.loadConfig().withProfile(profile)
        sessionStore.saveConfig(updated)
        return updated
    }

    suspend fun refreshNetwork(forwards: List<PortForwardRule>): Result<String> {
        val nm = networkManager ?: return Result.success("uplink=none")
        val res = nm.setupNatAndForwards(forwards)
        _netStatus.value = res.fold(
            onSuccess = { it.removePrefix("uplink=").ifBlank { "local" } },
            onFailure = { "Error: ${it.message}" }
        )
        return res
    }

    private suspend fun isDaemonProcessRunning(): Boolean {
        val res = shell.exec("pgrep -f 'mvpu_arch.*--daemon' >/dev/null 2>&1")
        return res.isSuccess
    }

    private suspend fun finishStoppedCleanup() {
        telemetryJob?.cancel()
        telemetryJob = null
        thermalJob?.cancel()
        thermalJob = null
        networkManager?.stopAutoUplinkObserver()
        networkManager?.cleanupRules()
        sessionStore.saveSession(null)
        _activeSession.value = null
        _forceStopAvailable.value = false
        _netStatus.value = "Offline"
        _latestTelemetry.value = _latestTelemetry.value?.copy(state = "stopped", mipsInst = 0.0)
        _state.value = VmState.STOPPED
    }

    private fun startTelemetryLoop(session: ActiveSession) {
        telemetryJob?.cancel()
        telemetryJob = scope.launch {
            while (_state.value == VmState.RUNNING || _state.value == VmState.STOPPING) {
                transport.streamTelemetry(session.port, session.token) { sample ->
                    _latestTelemetry.value = sample
                    if (sample.state == "stopped") {
                        scope.launch { finishStoppedCleanup() }
                    } else {
                        val next = (_mipsHistory.value + sample.mipsInst.toFloat()).takeLast(60)
                        _mipsHistory.value = next
                    }
                }
                if (!isDaemonProcessRunning()) {
                    finishStoppedCleanup()
                    break
                }
                delay(1000L)
            }
        }
    }

    private fun startThermalLoop() {
        val mon = thermalMonitor ?: return
        thermalJob?.cancel()
        thermalJob = scope.launch {
            while (_state.value == VmState.RUNNING || _state.value == VmState.STOPPING) {
                _thermal.value = mon.sample()
                delay(2000L)
            }
        }
    }

    private suspend fun startAutoNatIfEnabled() {
        val nm = networkManager ?: return
        val cfg = sessionStore.loadConfig()
        if (!cfg.autoNat) return
        nm.startAutoUplinkObserver(scope) {
            if (_state.value == VmState.RUNNING) {
                val fwds = sessionStore.loadForwards()
                refreshNetwork(fwds)
            }
        }
    }

    companion object {
        fun randomHexToken(bytes: Int): String {
            val raw = ByteArray(bytes)
            SecureRandom().nextBytes(raw)
            return raw.joinToString("") { "%02x".format(it) }
        }
    }
}
