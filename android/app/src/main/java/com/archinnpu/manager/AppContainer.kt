package com.archinnpu.manager

import android.content.Context
import com.archinnpu.manager.core.model.ActiveSession
import com.archinnpu.manager.core.model.PortForwardRule
import com.archinnpu.manager.core.model.VmConfig
import com.archinnpu.manager.core.root.LibSuShellExecutor
import com.archinnpu.manager.core.root.NetworkManager
import com.archinnpu.manager.core.root.RuntimeExtractor
import com.archinnpu.manager.core.root.ShellExecutor
import com.archinnpu.manager.core.ssh.GuestProbe
import com.archinnpu.manager.core.ssh.SftpRepository
import com.archinnpu.manager.core.ssh.SshKeyManager
import com.archinnpu.manager.core.ssh.SshSessionManager
import com.archinnpu.manager.core.storage.ImageManager
import com.archinnpu.manager.core.storage.SettingsStore
import com.archinnpu.manager.core.vm.SessionStoreAdapter
import com.archinnpu.manager.core.vm.TelemetryClient
import com.archinnpu.manager.core.vm.ThermalMonitor
import com.archinnpu.manager.core.vm.VmController
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.flow.first
import java.io.File

class AppContainer(context: Context) {
    val appScope = CoroutineScope(SupervisorJob() + Dispatchers.IO)
    val settings = SettingsStore(context)
    val shell: ShellExecutor = LibSuShellExecutor()
    val extractor = RuntimeExtractor(context)
    val network = NetworkManager(context, shell)
    val thermal = ThermalMonitor(shell)
    val transport = TelemetryClient()

    private val storeAdapter = object : SessionStoreAdapter {
        override suspend fun loadSession(): ActiveSession? = settings.loadSession()
        override suspend fun saveSession(session: ActiveSession?) = settings.saveSession(session)
        override suspend fun loadForwards(): List<PortForwardRule> = settings.forwardsFlow.first()
        override suspend fun loadConfig(): VmConfig = settings.vmConfigFlow.first()
        override suspend fun saveConfig(config: VmConfig) = settings.saveVmConfig(config)
    }

    val vmController = VmController(
        shell = shell,
        transport = transport,
        sessionStore = storeAdapter,
        resolveRuntime = { cfg -> extractor.resolvePaths(cfg, shell) },
        networkManager = network,
        thermalMonitor = thermal,
        scope = appScope
    )

    val sshKeyManager = SshKeyManager(File(context.filesDir, "ssh"))
    val sshManager = SshSessionManager(
        keyManager = sshKeyManager,
        passwordProvider = { settings.sshPasswordFlow.first() },
        scope = appScope
    )
    val sftp = SftpRepository(sshManager)
    val guestProbe = GuestProbe(sshManager)
    val imageManager = ImageManager(context, shell)
}
