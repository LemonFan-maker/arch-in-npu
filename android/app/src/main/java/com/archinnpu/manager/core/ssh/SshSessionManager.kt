package com.archinnpu.manager.core.ssh

import android.os.Looper
import com.archinnpu.manager.core.model.ActiveSession
import com.archinnpu.manager.core.vm.SerialClient
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import net.schmizz.sshj.SSHClient
import net.schmizz.sshj.connection.channel.direct.Session
import net.schmizz.sshj.transport.verification.PromiscuousVerifier
import net.schmizz.sshj.userauth.UserAuthException
import org.connectbot.terminal.TerminalEmulator
import org.connectbot.terminal.TerminalEmulatorFactory
import java.io.OutputStream
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicInteger

enum class TabKind {
    SSH,
    SERIAL
}

enum class TabConnState(val label: String) {
    DISCONNECTED("Offline"),
    CONNECTING("Connecting"),
    CONNECTED("Connected"),
    ERROR("Error")
}

data class TerminalTab(
    val id: String,
    val title: String,
    val kind: TabKind,
    val state: TabConnState,
    val statusNote: String = "",
    val emulator: TerminalEmulator
)

private class SshHandle(
    val client: SSHClient,
    val session: Session,
    val shell: Session.Shell,
    val out: OutputStream,
    val readerJob: Job
)

class SshSessionManager(
    private val keyManager: SshKeyManager,
    private val passwordProvider: suspend () -> String,
    private val scope: CoroutineScope = CoroutineScope(SupervisorJob() + Dispatchers.IO)
) {
    private val tabCounter = AtomicInteger(1)
    private val sshHandles = mutableMapOf<String, SshHandle>()
    private val serialClient = SerialClient()
    private var serialJob: Job? = null
    @Volatile
    private var currentSession: ActiveSession? = null
    @Volatile
    private var shellReadySessionPort: Int = -1
    @Volatile
    private var provisionedSessionPort: Int = -1

    private val _tabs = MutableStateFlow<List<TerminalTab>>(emptyList())
    val tabs: StateFlow<List<TerminalTab>> = _tabs.asStateFlow()

    private val _activeTabId = MutableStateFlow("serial")
    val activeTabId: StateFlow<String> = _activeTabId.asStateFlow()

    init {
        ensureSerialTab()
    }

    private fun ensureSerialTab() {
        if (_tabs.value.any { it.id == "serial" }) return
        val emu = TerminalEmulatorFactory.create(
            looper = Looper.getMainLooper(),
            initialRows = 28,
            initialCols = 96,
            onKeyboardInput = { bytes ->
                scope.launch { serialClient.writeBytes(bytes) }
            }
        )
        val tab = TerminalTab(
            id = "serial",
            title = "Serial",
            kind = TabKind.SERIAL,
            state = TabConnState.DISCONNECTED,
            statusNote = "UART Console",
            emulator = emu
        )
        _tabs.value = listOf(tab)
        _activeTabId.value = "serial"
    }

    fun selectTab(id: String) {
        if (_tabs.value.any { it.id == id }) {
            _activeTabId.value = id
        }
    }

    fun attachSerial(session: ActiveSession?) {
        ensureSerialTab()
        serialJob?.cancel()
        serialClient.close()
        currentSession = session
        val tab = _tabs.value.firstOrNull { it.id == "serial" } ?: return
        if (session == null) {
            shellReadySessionPort = -1
            provisionedSessionPort = -1
            updateTab("serial") { it.copy(state = TabConnState.DISCONNECTED, statusNote = "VM stopped") }
            return
        }
        updateTab("serial") { it.copy(state = TabConnState.CONNECTING, statusNote = "127.0.0.1:${session.port}") }
        serialJob = scope.launch {
            val tailBuf = StringBuilder()
            serialClient.connectAndStream(
                port = session.port,
                token = session.token,
                onBytes = { buf, len ->
                    tab.emulator.writeInput(buf, 0, len)
                    if (provisionedSessionPort != session.port) {
                        tailBuf.append(String(buf, 0, len, Charsets.ISO_8859_1))
                        if (tailBuf.length > 512) tailBuf.delete(0, tailBuf.length - 512)
                        if (tailBuf.contains("[root@arch-mvpu")) {
                            shellReadySessionPort = session.port
                            provisionedSessionPort = session.port
                            scope.launch {
                                delay(350L)
                                writePacedLines(
                                    serialClient,
                                    SshKeyManager.buildSerialProvisionLines(keyManager.getPublicKeyLine())
                                )
                            }
                        }
                    }
                },
                onConnected = {
                    updateTab("serial") { it.copy(state = TabConnState.CONNECTED, statusNote = "UART live") }
                },
                onDisconnected = { err ->
                    updateTab("serial") {
                        it.copy(
                            state = if (err == null) TabConnState.DISCONNECTED else TabConnState.ERROR,
                            statusNote = err ?: "Disconnected"
                        )
                    }
                }
            )
        }
    }

    fun openSshTab(
        host: String = "172.29.0.2",
        port: Int = 22,
        user: String = "root",
        passwordOverride: String? = null,
        initialCmd: String? = null
    ): String {
        val num = tabCounter.getAndIncrement()
        val id = "ssh_$num"
        lateinit var emu: TerminalEmulator
        emu = TerminalEmulatorFactory.create(
            looper = Looper.getMainLooper(),
            initialRows = 28,
            initialCols = 96,
            onKeyboardInput = { bytes ->
                scope.launch { writeToSsh(id, bytes) }
            },
            onResize = { dims ->
                scope.launch { resizeSsh(id, dims.columns, dims.rows) }
            }
        )
        val newTab = TerminalTab(
            id = id,
            title = "SSH #$num",
            kind = TabKind.SSH,
            state = TabConnState.CONNECTING,
            statusNote = "$user@$host",
            emulator = emu
        )
        _tabs.value = _tabs.value + newTab
        _activeTabId.value = id
        connectSshTab(id, emu, host, port, user, passwordOverride, initialCmd)
        return id
    }

    fun reconnectTab(
        id: String,
        session: ActiveSession?,
        host: String = "172.29.0.2",
        port: Int = 22,
        user: String = "root",
        passwordOverride: String? = null
    ) {
        val tab = _tabs.value.firstOrNull { it.id == id } ?: return
        if (tab.kind == TabKind.SERIAL) {
            attachSerial(session)
        } else {
            disconnectSshHandle(id)
            updateTab(id) { it.copy(state = TabConnState.CONNECTING, statusNote = "$user@$host") }
            connectSshTab(id, tab.emulator, host, port, user, passwordOverride, null)
        }
    }

    fun closeTab(id: String) {
        if (id == "serial") return
        disconnectSshHandle(id)
        val target = _tabs.value.firstOrNull { it.id == id }
        target?.emulator?.close()
        val remaining = _tabs.value.filterNot { it.id == id }
        _tabs.value = remaining
        if (_activeTabId.value == id) {
            _activeTabId.value = remaining.lastOrNull()?.id ?: "serial"
        }
    }

    fun sendBytes(tabId: String, bytes: ByteArray) {
        val tab = _tabs.value.firstOrNull { it.id == tabId } ?: return
        if (tab.kind == TabKind.SERIAL) {
            scope.launch { serialClient.writeBytes(bytes) }
        } else {
            scope.launch { writeToSsh(tabId, bytes) }
        }
    }

    fun sendText(tabId: String, text: String) {
        sendBytes(tabId, text.toByteArray(Charsets.UTF_8))
    }

    suspend fun openAuthenticatedClient(
        host: String = "172.29.0.2",
        port: Int = 22,
        user: String = "root",
        passwordOverride: String? = null,
        connectTimeoutMs: Int = 5000
    ): SSHClient = withContext(Dispatchers.IO) {
        try {
            connectAndAuthOnce(host, port, user, passwordOverride, connectTimeoutMs)
        } catch (firstErr: Throwable) {
            val sess = currentSession
            val isAuthFail = firstErr is UserAuthException || firstErr.cause is UserAuthException
            if (isAuthFail && sess != null && host == "172.29.0.2" && shellReadySessionPort == sess.port) {
                val prov = provisionKeyViaSerial(sess)
                if (prov.isSuccess) {
                    delay(1200L)
                    return@withContext connectAndAuthOnce(host, port, user, passwordOverride, connectTimeoutMs)
                }
            }
            throw firstErr
        }
    }

    private suspend fun connectAndAuthOnce(
        host: String,
        port: Int,
        user: String,
        passwordOverride: String?,
        connectTimeoutMs: Int
    ): SSHClient {
        val client = SSHClient()
        client.addHostKeyVerifier(PromiscuousVerifier())
        client.connectTimeout = connectTimeoutMs
        client.timeout = 15000
        client.connect(host, port)
        try {
            try {
                client.authPublickey(user, keyManager.toSshjKeyProvider())
            } catch (_: Throwable) {
                val pwd = passwordOverride ?: passwordProvider()
                if (pwd.isNotEmpty()) {
                    client.authPassword(user, pwd)
                } else {
                    client.authPassword(user, "")
                }
            }
            return client
        } catch (t: Throwable) {
            try { client.close() } catch (_: Throwable) {}
            throw t
        }
    }

    suspend fun execCommand(
        command: String,
        timeoutSec: Long = 60L,
        host: String = "172.29.0.2",
        port: Int = 22,
        user: String = "root"
    ): Result<String> = withContext(Dispatchers.IO) {
        runCatching {
            openAuthenticatedClient(host, port, user).use { client ->
                client.startSession().use { sess ->
                    val cmd = sess.exec(command)
                    val outText = cmd.inputStream.bufferedReader().readText()
                    val errText = cmd.errorStream.bufferedReader().readText()
                    cmd.join(timeoutSec, TimeUnit.SECONDS)
                    if (errText.isNotBlank() && outText.isBlank()) errText else outText
                }
            }
        }
    }

    suspend fun provisionKeyViaSerial(session: ActiveSession): Result<Unit> = withContext(Dispatchers.IO) {
        runCatching {
            val helper = SerialClient()
            val lines = SshKeyManager.buildSerialProvisionLines(keyManager.getPublicKeyLine())
            val job = launch {
                helper.connectAndStream(
                    port = session.port,
                    token = session.token,
                    onBytes = { _, _ -> }
                )
            }
            var waited = 0
            while (!helper.isConnected && waited < 20) {
                delay(100L)
                waited++
            }
            if (!helper.isConnected) {
                job.cancel()
                error("Serial console not ready")
            }
            writePacedLines(helper, lines)
            delay(400L)
            helper.close()
            job.cancel()
        }
    }

    // pace serial writes under mvpu_arch's 256-byte UART RX ring buffer
    private suspend fun writePacedLines(client: SerialClient, lines: List<String>) {
        client.writeBytes("\n".toByteArray(Charsets.UTF_8))
        delay(80L)
        for (line in lines) {
            val data = (line + "\n").toByteArray(Charsets.UTF_8)
            var off = 0
            while (off < data.size) {
                val end = (off + 48).coerceAtMost(data.size)
                client.writeBytes(data.copyOfRange(off, end)).getOrThrow()
                off = end
                delay(45L)
            }
            delay(180L)
        }
    }

    private fun connectSshTab(
        id: String,
        emulator: TerminalEmulator,
        host: String,
        port: Int,
        user: String,
        passwordOverride: String?,
        initialCmd: String?
    ) {
        scope.launch {
            try {
                val client = openAuthenticatedClient(host, port, user, passwordOverride)
                val sess = client.startSession()
                val dims = emulator.dimensions
                sess.allocatePTY("xterm-256color", dims.columns.coerceAtLeast(40), dims.rows.coerceAtLeast(16), 0, 0, emptyMap())
                val shell = sess.startShell()
                val out = shell.outputStream
                val inp = shell.inputStream

                val readerJob = launch(Dispatchers.IO) {
                    val buf = ByteArray(8192)
                    try {
                        while (isActive) {
                            val n = inp.read(buf)
                            if (n <= 0) break
                            emulator.writeInput(buf, 0, n)
                        }
                    } catch (_: Throwable) {
                    } finally {
                        updateTab(id) {
                            if (it.state == TabConnState.CONNECTED) {
                                it.copy(state = TabConnState.DISCONNECTED, statusNote = "Closed")
                            } else it
                        }
                    }
                }

                synchronized(sshHandles) {
                    sshHandles[id] = SshHandle(client, sess, shell, out, readerJob)
                }
                updateTab(id) { it.copy(state = TabConnState.CONNECTED, statusNote = "$user@$host") }
                if (!initialCmd.isNullOrBlank()) {
                    delay(200L)
                    writeToSsh(id, (initialCmd + "\n").toByteArray(Charsets.UTF_8))
                }
            } catch (t: Throwable) {
                val msg = t.message ?: "SSH connection failed"
                val notice = "\r\n[ArchNPU SSH] $msg\r\n"
                val bytes = notice.toByteArray(Charsets.UTF_8)
                emulator.writeInput(bytes, 0, bytes.size)
                updateTab(id) { it.copy(state = TabConnState.ERROR, statusNote = msg) }
            }
        }
    }

    private fun writeToSsh(id: String, bytes: ByteArray) {
        val h = synchronized(sshHandles) { sshHandles[id] } ?: return
        try {
            synchronized(h.out) {
                h.out.write(bytes)
                h.out.flush()
            }
        } catch (_: Throwable) {
        }
    }

    private fun resizeSsh(id: String, cols: Int, rows: Int) {
        val h = synchronized(sshHandles) { sshHandles[id] } ?: return
        if (cols <= 0 || rows <= 0) return
        try {
            h.shell.changeWindowDimensions(cols, rows, 0, 0)
        } catch (_: Throwable) {
        }
    }

    private fun disconnectSshHandle(id: String) {
        val h = synchronized(sshHandles) { sshHandles.remove(id) } ?: return
        h.readerJob.cancel()
        try { h.shell.close() } catch (_: Throwable) {}
        try { h.session.close() } catch (_: Throwable) {}
        try { h.client.close() } catch (_: Throwable) {}
    }

    private fun updateTab(id: String, transform: (TerminalTab) -> TerminalTab) {
        _tabs.value = _tabs.value.map { if (it.id == id) transform(it) else it }
    }
}
