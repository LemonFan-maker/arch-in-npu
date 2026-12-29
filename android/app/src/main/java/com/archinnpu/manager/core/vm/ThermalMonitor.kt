package com.archinnpu.manager.core.vm

import com.archinnpu.manager.core.model.ThermalInfo
import com.archinnpu.manager.core.root.ShellExecutor
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import java.io.File

class ThermalMonitor(private val shell: ShellExecutor) {
    private var directReadable: Boolean? = null

    suspend fun sample(): ThermalInfo = withContext(Dispatchers.IO) {
        if (directReadable != false) {
            val direct = readDirect()
            if (direct != null) {
                directReadable = true
                return@withContext direct
            }
            directReadable = false
        }
        readViaSu()
    }

    private fun readDirect(): ThermalInfo? {
        val dir = File("/sys/class/thermal")
        val zones = dir.listFiles { f -> f.name.startsWith("thermal_zone") } ?: return null
        if (zones.isEmpty()) return null
        var apu = 0f
        var cpu = 0f
        var bat = 0f
        var anyRead = false
        for (z in zones) {
            val type = runCatching { File(z, "type").readText().trim().lowercase() }.getOrNull() ?: continue
            val raw = runCatching { File(z, "temp").readText().trim().toFloat() }.getOrNull() ?: continue
            val c = normalizeCelsius(raw)
            if (c <= 0f || c > 130f) continue
            anyRead = true
            when {
                type.contains("apu") || type.contains("mdla") || type.contains("mvpu") || type.contains("npu") ->
                    if (c > apu) apu = c
                type.contains("cpu") || type.contains("soc") || type.contains("big") ->
                    if (c > cpu) cpu = c
                type.contains("batt") || type.contains("battery") ->
                    if (c > bat) bat = c
            }
        }
        if (!anyRead) return null
        if (apu == 0f) apu = cpu
        return ThermalInfo(apuC = apu, cpuC = cpu, batteryC = bat)
    }

    private suspend fun readViaSu(): ThermalInfo {
        val res = shell.exec(
            "for z in /sys/class/thermal/thermal_zone*; do [ -r \"\$z/type\" ] && [ -r \"\$z/temp\" ] && printf '%s=%s\\n' \"\$(cat \$z/type)\" \"\$(cat \$z/temp)\"; done 2>/dev/null"
        )
        var apu = 0f
        var cpu = 0f
        var bat = 0f
        for (line in res.out) {
            val parts = line.split("=", limit = 2)
            if (parts.size != 2) continue
            val type = parts[0].trim().lowercase()
            val raw = parts[1].trim().toFloatOrNull() ?: continue
            val c = normalizeCelsius(raw)
            if (c <= 0f || c > 130f) continue
            when {
                type.contains("apu") || type.contains("mdla") || type.contains("mvpu") || type.contains("npu") ->
                    if (c > apu) apu = c
                type.contains("cpu") || type.contains("soc") || type.contains("big") ->
                    if (c > cpu) cpu = c
                type.contains("batt") || type.contains("battery") ->
                    if (c > bat) bat = c
            }
        }
        if (apu == 0f) apu = cpu
        return ThermalInfo(apuC = apu, cpuC = cpu, batteryC = bat)
    }

    private fun normalizeCelsius(raw: Float): Float =
        if (raw > 200f) raw / 1000f else raw
}
