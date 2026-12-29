package com.archinnpu.manager.core.vm

import com.archinnpu.manager.core.model.ActiveSession
import com.archinnpu.manager.core.model.InitMode
import com.archinnpu.manager.core.model.PerfProfile
import com.archinnpu.manager.core.model.PortForwardRule
import com.archinnpu.manager.core.model.TelemetrySample
import com.archinnpu.manager.core.model.VmConfig
import com.archinnpu.manager.core.model.VmState
import com.archinnpu.manager.core.root.RuntimePaths
import com.archinnpu.manager.core.root.ShellExecResult
import com.archinnpu.manager.core.root.ShellExecutor
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertTrue
import org.junit.Test

private class FakeShell(var daemonRunning: Boolean = false) : ShellExecutor {
    val executed = mutableListOf<String>()

    override suspend fun isRootGranted(): Boolean = true

    override suspend fun exec(vararg cmds: String): ShellExecResult {
        val joined = cmds.joinToString(" ; ")
        executed.add(joined)
        if (joined.contains("pgrep")) {
            return ShellExecResult(if (daemonRunning) 0 else 1, emptyList(), emptyList())
        }
        if (joined.contains("pkill -KILL")) {
            daemonRunning = false
        }
        return ShellExecResult(0, emptyList(), emptyList())
    }
}

private class FakeTransport(var pingOk: Boolean = true) : CtrlTransport {
    val sentCommands = mutableListOf<String>()

    override suspend fun sendCommand(port: Int, token: String, command: String): Result<String> {
        sentCommands.add(command)
        return when (command) {
            "CMD PING" -> if (pingOk) Result.success("PONG") else Result.failure(RuntimeException("refused"))
            "CMD POWEROFF" -> Result.success("OK")
            else -> Result.success("OK")
        }
    }

    override suspend fun streamTelemetry(
        port: Int,
        token: String,
        onSample: (TelemetrySample) -> Unit
    ): Result<Unit> {
        onSample(TelemetrySample(state = "running", mipsInst = 12.5, mipsAvg = 8.4))
        return Result.success(Unit)
    }
}

private class FakeSessionStore(var session: ActiveSession? = null) : SessionStoreAdapter {
    var cfg = VmConfig()
    override suspend fun loadSession(): ActiveSession? = session
    override suspend fun saveSession(session: ActiveSession?) { this.session = session }
    override suspend fun loadForwards(): List<PortForwardRule> = emptyList()
    override suspend fun loadConfig(): VmConfig = cfg
    override suspend fun saveConfig(config: VmConfig) { cfg = config }
}

class VmControllerTest {
    @Test
    fun cliArgBuilderEmitsAllExpectedFlags() {
        val cfg = VmConfig(
            ramMb = 768,
            smp = 2,
            vlmL2 = true,
            jit = false,
            mdla = false,
            initMode = InitMode.SYSTEMD,
            profile = PerfProfile.TURBO,
            diskPath = "/data/local/tmp/test.f2fs"
        )
        val args = cfg.buildCliArgs(
            binPath = "/app/mvpu_arch",
            kernelPath = "/app/Image-rv64",
            dtbPath = "/app/mvpu25_rv64_systemd.dtb",
            logPath = "/app/console.log",
            sockPath = "/app/console.sock",
            ctrlPort = 18001,
            ctrlToken = "abc123"
        )
        assertTrue(args.contains("--vlm-l2"))
        assertTrue(args.contains("--no-jit"))
        assertTrue(args.contains("--no-mdla"))
        assertTrue(args.contains("--ctrl-port"))
        assertEquals("18001", args[args.indexOf("--ctrl-port") + 1])
        assertEquals("768", args[args.indexOf("-m") + 1])
        assertEquals("1000000", args[args.indexOf("-s") + 1])
    }

    @Test
    fun telemetryParserHandlesValidAndMalformedLines() {
        val json = """{"ts":1700000000,"state":"running","smp":2,"ram_mb":512,"vlm_l2":1,"jit":1,"mdla_en":1,"wall_s":10.5,"npu_ip_s":8.2,"host_cpu_s":1.1,"slices":420,"solo":180,"cores":3,"mips_inst":18.4,"mips_avg":9.7,"jit_pct":74.2,"jit_blocks":312,"jit_code_b":28400,"jit_hits":9000,"jit_wf":2,"l1_pct":96.4,"l2_pct":68.1,"tlb_pct":98.9,"wb":1200,"fmem":88,"blk_r":40,"blk_w":12,"net_tx":5,"net_rx":9,"mdla_calls":3,"mdla_last_us":412}"""
        val s = TelemetrySample.fromJson(json)
        assertNotNull(s)
        assertEquals(2, s!!.smp)
        assertEquals(18.4, s.mipsInst, 0.01)
        assertEquals(74.2, s.jitPct, 0.01)
        assertEquals(412, s.mdlaLastUs)
        assertEquals(null, TelemetrySample.fromJson("not-json"))
    }

    @Test
    fun reconnectsToOrphanRunningDaemonUsingPersistedSession() = runBlocking {
        val shell = FakeShell(daemonRunning = true)
        val transport = FakeTransport(pingOk = true)
        val store = FakeSessionStore(ActiveSession(18022, "tok_saved", 100L))
        val scope = CoroutineScope(SupervisorJob() + Dispatchers.Unconfined)
        val ctrl = VmController(
            shell = shell,
            transport = transport,
            sessionStore = store,
            resolveRuntime = { Result.success(RuntimePaths("/b", "/k", "/d", "/l", "/s")) },
            scope = scope
        )

        val attached = ctrl.reconnectIfRunning()
        assertTrue(attached)
        assertEquals(VmState.RUNNING, ctrl.state.value)
        assertEquals(18022, ctrl.activeSession.value?.port)
        assertFalse(ctrl.forceStopAvailable.value)
    }

    @Test
    fun gracefulStopTimeoutExposesForceStopAndRecoversCleanly() = runBlocking {
        val shell = FakeShell(daemonRunning = true)
        val transport = FakeTransport(pingOk = true)
        val store = FakeSessionStore(ActiveSession(18022, "tok_saved", 100L))
        val scope = CoroutineScope(SupervisorJob() + Dispatchers.Unconfined)
        val ctrl = VmController(
            shell = shell,
            transport = transport,
            sessionStore = store,
            resolveRuntime = { Result.success(RuntimePaths("/b", "/k", "/d", "/l", "/s")) },
            scope = scope
        )
        ctrl.reconnectIfRunning()

        val stopRes = ctrl.stopVmGraceful(timeoutMs = 400L)
        assertTrue(stopRes.isFailure)
        assertTrue(transport.sentCommands.contains("CMD POWEROFF"))
        assertTrue(ctrl.forceStopAvailable.value)
        assertEquals(VmState.RUNNING, ctrl.state.value)

        val forceRes = ctrl.forceStopVm()
        assertTrue(forceRes.isSuccess)
        assertEquals(VmState.STOPPED, ctrl.state.value)
        assertFalse(ctrl.forceStopAvailable.value)
    }
}
