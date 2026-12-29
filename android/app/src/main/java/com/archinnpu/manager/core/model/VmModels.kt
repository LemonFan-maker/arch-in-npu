package com.archinnpu.manager.core.model

import org.json.JSONArray
import org.json.JSONObject

enum class PerfProfile(val label: String, val desc: String) {
    ECO("Eco", "UP 1-core, low heat"),
    BALANCED("Balanced", "SMP-2 + VLM L2"),
    TURBO("Turbo", "SMP-2 + 768MB + max budget")
}

enum class InitMode(val label: String, val dtbName: String) {
    MVPU_INIT("Fast Init", "mvpu25_rv64.dtb"),
    SYSTEMD("systemd", "mvpu25_rv64_systemd.dtb")
}

enum class VmState(val label: String) {
    STOPPED("Stopped"),
    STARTING("Starting"),
    RUNNING("Running"),
    STOPPING("Stopping"),
    ERROR("Error")
}

data class VmConfig(
    val ramMb: Int = 512,
    val smp: Int = 2,
    val vlmL2: Boolean = true,
    val jit: Boolean = true,
    val mdla: Boolean = true,
    val initMode: InitMode = InitMode.MVPU_INIT,
    val profile: PerfProfile = PerfProfile.BALANCED,
    val diskPath: String = "/data/local/tmp/arch_riscv64.f2fs",
    val autoNat: Boolean = true,
    val thermalGuardC: Int = 82,
    val useCustomBinary: Boolean = false,
    val customBinaryDir: String = "/data/local/tmp/mvpu_arch"
) {
    fun withProfile(p: PerfProfile): VmConfig = when (p) {
        PerfProfile.ECO -> copy(profile = p, smp = 1, ramMb = 256, vlmL2 = true, jit = true)
        PerfProfile.BALANCED -> copy(profile = p, smp = 2, ramMb = 512, vlmL2 = true, jit = true)
        PerfProfile.TURBO -> copy(profile = p, smp = 2, ramMb = 768, vlmL2 = true, jit = true)
    }

    fun buildCliArgs(
        binPath: String,
        kernelPath: String,
        dtbPath: String,
        logPath: String,
        sockPath: String,
        ctrlPort: Int,
        ctrlToken: String
    ): List<String> {
        val args = mutableListOf(
            binPath,
            "-f", kernelPath,
            "-b", dtbPath,
            "-d", diskPath,
            "-m", ramMb.coerceIn(128, 1024).toString(),
            "--smp", smp.coerceIn(1, 2).toString(),
            "--net", "mvpu0",
            "--daemon",
            "--sock", sockPath,
            "--log", logPath,
            "--ctrl-port", ctrlPort.toString(),
            "--ctrl-token", ctrlToken
        )
        if (profile == PerfProfile.TURBO) {
            args.addAll(listOf("-s", "1000000"))
        } else if (profile == PerfProfile.ECO) {
            args.addAll(listOf("-s", "500000"))
        }
        if (vlmL2) args.add("--vlm-l2")
        if (!jit) args.add("--no-jit")
        if (!mdla) args.add("--no-mdla")
        return args
    }

    fun toJson(): String {
        val o = JSONObject()
        o.put("ramMb", ramMb)
        o.put("smp", smp)
        o.put("vlmL2", vlmL2)
        o.put("jit", jit)
        o.put("mdla", mdla)
        o.put("initMode", initMode.name)
        o.put("profile", profile.name)
        o.put("diskPath", diskPath)
        o.put("autoNat", autoNat)
        o.put("thermalGuardC", thermalGuardC)
        o.put("useCustomBinary", useCustomBinary)
        o.put("customBinaryDir", customBinaryDir)
        return o.toString()
    }

    companion object {
        fun fromJson(raw: String?): VmConfig {
            if (raw.isNullOrBlank()) return VmConfig()
            return runCatching {
                val o = JSONObject(raw)
                VmConfig(
                    ramMb = o.optInt("ramMb", 512).coerceIn(128, 1024),
                    smp = o.optInt("smp", 2).coerceIn(1, 2),
                    vlmL2 = o.optBoolean("vlmL2", true),
                    jit = o.optBoolean("jit", true),
                    mdla = o.optBoolean("mdla", true),
                    initMode = runCatching { InitMode.valueOf(o.optString("initMode")) }.getOrDefault(InitMode.MVPU_INIT),
                    profile = runCatching { PerfProfile.valueOf(o.optString("profile")) }.getOrDefault(PerfProfile.BALANCED),
                    diskPath = o.optString("diskPath", "/data/local/tmp/arch_riscv64.f2fs"),
                    autoNat = o.optBoolean("autoNat", true),
                    thermalGuardC = o.optInt("thermalGuardC", 82).coerceIn(60, 95),
                    useCustomBinary = o.optBoolean("useCustomBinary", false),
                    customBinaryDir = o.optString("customBinaryDir", "/data/local/tmp/mvpu_arch")
                )
            }.getOrDefault(VmConfig())
        }
    }
}

data class TelemetrySample(
    val ts: Long = 0L,
    val state: String = "stopped",
    val smp: Int = 1,
    val ramMb: Int = 256,
    val vlmL2: Boolean = false,
    val jit: Boolean = true,
    val mdlaEn: Boolean = true,
    val wallS: Double = 0.0,
    val npuIpS: Double = 0.0,
    val hostCpuS: Double = 0.0,
    val slices: Long = 0L,
    val solo: Long = 0L,
    val cores: Int = 0,
    val mipsInst: Double = 0.0,
    val mipsAvg: Double = 0.0,
    val jitPct: Double = 0.0,
    val jitBlocks: Int = 0,
    val jitCodeB: Int = 0,
    val jitHits: Long = 0L,
    val jitWf: Int = 0,
    val l1Pct: Double = 0.0,
    val l2Pct: Double = 0.0,
    val tlbPct: Double = 0.0,
    val wb: Long = 0L,
    val fmem: Long = 0L,
    val blkR: Long = 0L,
    val blkW: Long = 0L,
    val netTx: Long = 0L,
    val netRx: Long = 0L,
    val mdlaCalls: Long = 0L,
    val mdlaLastUs: Int = 0
) {
    val hostCpuPct: Double
        get() = if (wallS > 0.0) (hostCpuS * 100.0 / wallS).coerceIn(0.0, 400.0) else 0.0

    val npuUtilPct: Double
        get() = if (wallS > 0.0) (npuIpS * 100.0 / wallS).coerceIn(0.0, 100.0) else 0.0

    companion object {
        fun fromJson(line: String): TelemetrySample? {
            if (!line.startsWith("{")) return null
            return runCatching {
                val o = JSONObject(line)
                TelemetrySample(
                    ts = o.optLong("ts", 0L),
                    state = o.optString("state", "running"),
                    smp = o.optInt("smp", 1),
                    ramMb = o.optInt("ram_mb", 256),
                    vlmL2 = o.optInt("vlm_l2", 0) != 0,
                    jit = o.optInt("jit", 1) != 0,
                    mdlaEn = o.optInt("mdla_en", 1) != 0,
                    wallS = o.optDouble("wall_s", 0.0),
                    npuIpS = o.optDouble("npu_ip_s", 0.0),
                    hostCpuS = o.optDouble("host_cpu_s", 0.0),
                    slices = o.optLong("slices", 0L),
                    solo = o.optLong("solo", 0L),
                    cores = o.optInt("cores", 0),
                    mipsInst = o.optDouble("mips_inst", 0.0),
                    mipsAvg = o.optDouble("mips_avg", 0.0),
                    jitPct = o.optDouble("jit_pct", 0.0),
                    jitBlocks = o.optInt("jit_blocks", 0),
                    jitCodeB = o.optInt("jit_code_b", 0),
                    jitHits = o.optLong("jit_hits", 0L),
                    jitWf = o.optInt("jit_wf", 0),
                    l1Pct = o.optDouble("l1_pct", 0.0),
                    l2Pct = o.optDouble("l2_pct", 0.0),
                    tlbPct = o.optDouble("tlb_pct", 0.0),
                    wb = o.optLong("wb", 0L),
                    fmem = o.optLong("fmem", 0L),
                    blkR = o.optLong("blk_r", 0L),
                    blkW = o.optLong("blk_w", 0L),
                    netTx = o.optLong("net_tx", 0L),
                    netRx = o.optLong("net_rx", 0L),
                    mdlaCalls = o.optLong("mdla_calls", 0L),
                    mdlaLastUs = o.optInt("mdla_last_us", 0)
                )
            }.getOrNull()
        }
    }
}

data class ThermalInfo(
    val apuC: Float = 0f,
    val cpuC: Float = 0f,
    val batteryC: Float = 0f
) {
    val peakC: Float get() = maxOf(apuC, cpuC, batteryC)
}

data class GuestStats(
    val memUsedMb: Int = 0,
    val memTotalMb: Int = 0,
    val diskUsed: String = "--",
    val diskTotal: String = "--",
    val diskPct: Int = 0,
    val loadAvg: String = "--",
    val topProcs: List<String> = emptyList(),
    val sshReachable: Boolean = false
)

data class PortForwardRule(
    val id: String,
    val name: String,
    val hostPort: Int,
    val guestPort: Int,
    val proto: String = "tcp",
    val enabled: Boolean = true
) {
    fun toJsonObj(): JSONObject = JSONObject().apply {
        put("id", id)
        put("name", name)
        put("hostPort", hostPort)
        put("guestPort", guestPort)
        put("proto", proto)
        put("enabled", enabled)
    }

    companion object {
        fun listToJson(list: List<PortForwardRule>): String =
            JSONArray().apply { list.forEach { put(it.toJsonObj()) } }.toString()

        fun listFromJson(raw: String?): List<PortForwardRule> {
            if (raw.isNullOrBlank()) return defaults()
            return runCatching {
                val arr = JSONArray(raw)
                (0 until arr.length()).map { idx ->
                    val o = arr.getJSONObject(idx)
                    PortForwardRule(
                        id = o.optString("id", "fwd_$idx"),
                        name = o.optString("name", "Port"),
                        hostPort = o.optInt("hostPort", 2222),
                        guestPort = o.optInt("guestPort", 22),
                        proto = o.optString("proto", "tcp"),
                        enabled = o.optBoolean("enabled", true)
                    )
                }
            }.getOrDefault(defaults())
        }

        fun defaults(): List<PortForwardRule> = listOf(
            PortForwardRule("ssh_lan", "SSH LAN", 2222, 22, "tcp", true),
            PortForwardRule("http_dev", "Web Dev", 8080, 8080, "tcp", false)
        )
    }
}

data class SnippetItem(
    val id: String,
    val title: String,
    val command: String,
    val openInTerminal: Boolean = true
) {
    fun toJsonObj(): JSONObject = JSONObject().apply {
        put("id", id)
        put("title", title)
        put("command", command)
        put("openInTerminal", openInTerminal)
    }

    companion object {
        fun listToJson(list: List<SnippetItem>): String =
            JSONArray().apply { list.forEach { put(it.toJsonObj()) } }.toString()

        fun listFromJson(raw: String?): List<SnippetItem> {
            if (raw.isNullOrBlank()) return defaults()
            return runCatching {
                val arr = JSONArray(raw)
                (0 until arr.length()).map { idx ->
                    val o = arr.getJSONObject(idx)
                    SnippetItem(
                        id = o.optString("id", "s_$idx"),
                        title = o.optString("title", "Cmd"),
                        command = o.optString("command", ""),
                        openInTerminal = o.optBoolean("openInTerminal", true)
                    )
                }
            }.getOrDefault(defaults())
        }

        fun defaults(): List<SnippetItem> = listOf(
            SnippetItem("pacman", "pacman -Syu", "pacman -Syu --noconfirm", true),
            SnippetItem("bench", "bench_mips", "/root/bench_mips", true),
            SnippetItem("mdla", "mdla_test", "/root/mdla_test", true),
            SnippetItem("dmesg", "dmesg tail", "dmesg | tail -n 40", true),
            SnippetItem("htop", "System Info", "uname -a && free -m && df -h /", true)
        )
    }
}

data class BenchRecord(
    val timestampMs: Long,
    val label: String,
    val integerMips: Double,
    val copyMips: Double,
    val getpidMips: Double,
    val mdlaUs: Int = 0,
    val mdlaSpeedup: Double = 0.0
) {
    fun toJsonObj(): JSONObject = JSONObject().apply {
        put("ts", timestampMs)
        put("label", label)
        put("intMips", integerMips)
        put("copyMips", copyMips)
        put("getpidMips", getpidMips)
        put("mdlaUs", mdlaUs)
        put("mdlaSpeedup", mdlaSpeedup)
    }

    companion object {
        fun listToJson(list: List<BenchRecord>): String =
            JSONArray().apply { list.takeLast(24).forEach { put(it.toJsonObj()) } }.toString()

        fun listFromJson(raw: String?): List<BenchRecord> {
            if (raw.isNullOrBlank()) return emptyList()
            return runCatching {
                val arr = JSONArray(raw)
                (0 until arr.length()).map { idx ->
                    val o = arr.getJSONObject(idx)
                    BenchRecord(
                        timestampMs = o.optLong("ts", 0L),
                        label = o.optString("label", "Run"),
                        integerMips = o.optDouble("intMips", 0.0),
                        copyMips = o.optDouble("copyMips", 0.0),
                        getpidMips = o.optDouble("getpidMips", 0.0),
                        mdlaUs = o.optInt("mdlaUs", 0),
                        mdlaSpeedup = o.optDouble("mdlaSpeedup", 0.0)
                    )
                }
            }.getOrDefault(emptyList())
        }
    }
}

data class DiskImageEntry(
    val id: String,
    val name: String,
    val path: String,
    val sizeBytes: Long,
    val createdAtMs: Long
) {
    fun toJsonObj(): JSONObject = JSONObject().apply {
        put("id", id)
        put("name", name)
        put("path", path)
        put("sizeBytes", sizeBytes)
        put("createdAtMs", createdAtMs)
    }

    companion object {
        fun listToJson(list: List<DiskImageEntry>): String =
            JSONArray().apply { list.forEach { put(it.toJsonObj()) } }.toString()

        fun listFromJson(raw: String?): List<DiskImageEntry> {
            if (raw.isNullOrBlank()) return defaults()
            return runCatching {
                val arr = JSONArray(raw)
                (0 until arr.length()).map { idx ->
                    val o = arr.getJSONObject(idx)
                    DiskImageEntry(
                        id = o.optString("id", "img_$idx"),
                        name = o.optString("name", "Arch RV64"),
                        path = o.optString("path", "/data/local/tmp/arch_riscv64.f2fs"),
                        sizeBytes = o.optLong("sizeBytes", 0L),
                        createdAtMs = o.optLong("createdAtMs", 0L)
                    )
                }
            }.getOrDefault(defaults())
        }

        fun defaults(): List<DiskImageEntry> = listOf(
            DiskImageEntry(
                id = "default_f2fs",
                name = "Arch RV64 Default",
                path = "/data/local/tmp/arch_riscv64.f2fs",
                sizeBytes = 0L,
                createdAtMs = 0L
            )
        )
    }
}

data class ActiveSession(
    val port: Int,
    val token: String,
    val startedAtMs: Long
) {
    fun toJson(): String = JSONObject().apply {
        put("port", port)
        put("token", token)
        put("startedAtMs", startedAtMs)
    }.toString()

    companion object {
        fun fromJson(raw: String?): ActiveSession? {
            if (raw.isNullOrBlank()) return null
            return runCatching {
                val o = JSONObject(raw)
                val port = o.optInt("port", 0)
                val token = o.optString("token", "")
                if (port <= 0 || token.isBlank()) null
                else ActiveSession(port, token, o.optLong("startedAtMs", 0L))
            }.getOrNull()
        }
    }
}
