package com.archinnpu.manager.core.ssh

import com.archinnpu.manager.core.model.GuestStats

class GuestProbe(private val ssh: SshSessionManager) {
    suspend fun sample(): GuestStats {
        val cmd = """
            awk '/MemTotal|MemAvailable/{print $1,$2}' /proc/meminfo;
            echo "---DF---";
            df -h / | tail -n 1;
            echo "---LOAD---";
            cat /proc/loadavg;
            echo "---PS---";
            ps -eo comm,%cpu,%mem --sort=-%cpu 2>/dev/null | head -n 6 | tail -n 5
        """.trimIndent()
        val res = ssh.execCommand(cmd, timeoutSec = 8L)
        val text = res.getOrNull() ?: return GuestStats(sshReachable = false)
        return parseOutput(text)
    }

    companion object {
        fun parseOutput(text: String): GuestStats {
            var memTotalKb = 0L
            var memAvailKb = 0L
            var diskUsed = "--"
            var diskTotal = "--"
            var diskPct = 0
            var loadAvg = "--"
            val procs = mutableListOf<String>()
            var section = "MEM"

            for (raw in text.lines()) {
                val line = raw.trim()
                if (line.isEmpty()) continue
                when (line) {
                    "---DF---" -> { section = "DF"; continue }
                    "---LOAD---" -> { section = "LOAD"; continue }
                    "---PS---" -> { section = "PS"; continue }
                }
                when (section) {
                    "MEM" -> {
                        val parts = line.split(Regex("\\s+"))
                        if (parts.size >= 2) {
                            when {
                                parts[0].startsWith("MemTotal") -> memTotalKb = parts[1].toLongOrNull() ?: 0L
                                parts[0].startsWith("MemAvailable") -> memAvailKb = parts[1].toLongOrNull() ?: 0L
                            }
                        }
                    }
                    "DF" -> {
                        val parts = line.split(Regex("\\s+"))
                        if (parts.size >= 5) {
                            diskTotal = parts[1]
                            diskUsed = parts[2]
                            diskPct = parts[4].removeSuffix("%").toIntOrNull() ?: 0
                        }
                    }
                    "LOAD" -> {
                        val parts = line.split(Regex("\\s+"))
                        if (parts.size >= 3) {
                            loadAvg = "${parts[0]} ${parts[1]} ${parts[2]}"
                        }
                    }
                    "PS" -> {
                        procs.add(line)
                    }
                }
            }
            val totalMb = (memTotalKb / 1024L).toInt()
            val usedMb = ((memTotalKb - memAvailKb).coerceAtLeast(0L) / 1024L).toInt()
            return GuestStats(
                memUsedMb = usedMb,
                memTotalMb = totalMb,
                diskUsed = diskUsed,
                diskTotal = diskTotal,
                diskPct = diskPct,
                loadAvg = loadAvg,
                topProcs = procs,
                sshReachable = true
            )
        }
    }
}
