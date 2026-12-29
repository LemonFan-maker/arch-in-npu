package com.archinnpu.manager.core.vm

import com.archinnpu.manager.core.model.TelemetrySample
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.isActive
import kotlinx.coroutines.withContext
import java.io.BufferedReader
import java.io.InputStreamReader
import java.net.InetSocketAddress
import java.net.Socket

interface CtrlTransport {
    suspend fun sendCommand(port: Int, token: String, command: String): Result<String>
    suspend fun streamTelemetry(
        port: Int,
        token: String,
        onSample: (TelemetrySample) -> Unit
    ): Result<Unit>
}

class TelemetryClient : CtrlTransport {
    override suspend fun sendCommand(port: Int, token: String, command: String): Result<String> =
        withContext(Dispatchers.IO) {
            runCatching {
                Socket().use { sock ->
                    sock.connect(InetSocketAddress("127.0.0.1", port), 1500)
                    sock.soTimeout = 2000
                    val out = sock.getOutputStream()
                    val reader = BufferedReader(InputStreamReader(sock.getInputStream()))
                    out.write("AUTH $token\n$command\n".toByteArray(Charsets.UTF_8))
                    out.flush()
                    val authLine = reader.readLine() ?: error("EOF during auth")
                    if (authLine.trim() != "OK") error("Auth rejected: $authLine")
                    val respLine = reader.readLine() ?: error("EOF waiting response")
                    respLine.trim()
                }
            }
        }

    override suspend fun streamTelemetry(
        port: Int,
        token: String,
        onSample: (TelemetrySample) -> Unit
    ): Result<Unit> = withContext(Dispatchers.IO) {
        runCatching {
            Socket().use { sock ->
                sock.connect(InetSocketAddress("127.0.0.1", port), 2000)
                sock.soTimeout = 5000
                val out = sock.getOutputStream()
                val reader = BufferedReader(InputStreamReader(sock.getInputStream()))
                out.write("AUTH $token\nSUB_STATS\n".toByteArray(Charsets.UTF_8))
                out.flush()
                val authLine = reader.readLine() ?: error("EOF during auth")
                if (authLine.trim() != "OK") error("Auth rejected: $authLine")
                val subLine = reader.readLine() ?: error("EOF during SUB_STATS")
                if (subLine.trim() != "OK") error("SUB_STATS failed: $subLine")
                sock.soTimeout = 0
                while (currentCoroutineContext().isActive) {
                    val line = reader.readLine() ?: break
                    val sample = TelemetrySample.fromJson(line)
                    if (sample != null) {
                        onSample(sample)
                        if (sample.state == "stopped") break
                    }
                }
            }
        }
    }
}
