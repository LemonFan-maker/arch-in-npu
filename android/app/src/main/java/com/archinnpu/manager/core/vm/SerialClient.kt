package com.archinnpu.manager.core.vm

import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import java.io.InputStream
import java.io.OutputStream
import java.net.InetSocketAddress
import java.net.Socket

class SerialClient {
    @Volatile
    private var socket: Socket? = null
    @Volatile
    private var outStream: OutputStream? = null

    val isConnected: Boolean
        get() = socket?.let { it.isConnected && !it.isClosed } == true

    suspend fun connectAndStream(
        port: Int,
        token: String,
        onBytes: (ByteArray, Int) -> Unit,
        onConnected: () -> Unit = {},
        onDisconnected: (String?) -> Unit = {}
    ) = withContext(Dispatchers.IO) {
        close()
        var errMsg: String? = null
        try {
            val s = Socket()
            s.connect(InetSocketAddress("127.0.0.1", port), 2000)
            s.tcpNoDelay = true
            val out = s.getOutputStream()
            val inp = s.getInputStream()
            out.write("AUTH $token\nCONSOLE\n".toByteArray(Charsets.UTF_8))
            out.flush()
            val r1 = readLineRaw(inp) ?: error("EOF on auth")
            if (r1 != "OK") error("Serial auth failed: $r1")
            val r2 = readLineRaw(inp) ?: error("EOF on CONSOLE")
            if (r2 != "OK") error("CONSOLE failed: $r2")

            socket = s
            outStream = out
            onConnected()

            val buf = ByteArray(4096)
            while (!s.isClosed) {
                val n = inp.read(buf)
                if (n <= 0) break
                onBytes(buf.copyOf(n), n)
            }
        } catch (t: Throwable) {
            errMsg = t.message
        } finally {
            close()
            onDisconnected(errMsg)
        }
    }

    suspend fun writeBytes(data: ByteArray): Result<Unit> = withContext(Dispatchers.IO) {
        runCatching {
            val os = outStream ?: error("Serial not connected")
            synchronized(os) {
                os.write(data)
                os.flush()
            }
        }
    }

    fun close() {
        outStream = null
        try {
            socket?.close()
        } catch (_: Throwable) {
        }
        socket = null
    }

    private fun readLineRaw(inp: InputStream): String? {
        val sb = StringBuilder()
        while (true) {
            val b = inp.read()
            if (b < 0) return if (sb.isEmpty()) null else sb.toString().trim()
            if (b == '\n'.code) return sb.toString().trim()
            if (b != '\r'.code) sb.append(b.toChar())
            if (sb.length > 128) error("Header line too long")
        }
    }
}
