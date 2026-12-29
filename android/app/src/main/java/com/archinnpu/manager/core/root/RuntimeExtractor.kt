package com.archinnpu.manager.core.root

import android.content.Context
import com.archinnpu.manager.BuildConfig
import com.archinnpu.manager.core.model.InitMode
import com.archinnpu.manager.core.model.VmConfig
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import java.io.File

data class RuntimePaths(
    val binPath: String,
    val kernelPath: String,
    val dtbPath: String,
    val logPath: String,
    val sockPath: String
)

class RuntimeExtractor(private val context: Context) {
    private val runtimeDir = File(context.filesDir, "runtime")
    private val assetFiles = listOf(
        "mvpu_arch",
        "Image-rv64",
        "mvpu25_rv64.dtb",
        "mvpu25_rv64_systemd.dtb"
    )

    suspend fun ensureExtracted(): Result<File> = withContext(Dispatchers.IO) {
        runCatching {
            if (!runtimeDir.exists()) runtimeDir.mkdirs()
            val stampFile = File(runtimeDir, ".stamp")
            val expectedStamp = "${BuildConfig.VERSION_CODE}_${BuildConfig.VERSION_NAME}"
            val needExtract = !stampFile.exists() || stampFile.readText().trim() != expectedStamp

            val available = context.assets.list("runtime")?.toSet().orEmpty()
            for (name in assetFiles) {
                if (name !in available) continue
                val target = File(runtimeDir, name)
                if (needExtract || !target.exists() || target.length() == 0L) {
                    val tmp = File(runtimeDir, "$name.tmp")
                    context.assets.open("runtime/$name").use { input ->
                        tmp.outputStream().use { output -> input.copyTo(output) }
                    }
                    tmp.renameTo(target)
                }
                if (name == "mvpu_arch") {
                    target.setExecutable(true, false)
                }
            }
            stampFile.writeText(expectedStamp)
            runtimeDir
        }
    }

    suspend fun resolvePaths(config: VmConfig, shell: ShellExecutor): Result<RuntimePaths> {
        val dir = ensureExtracted().getOrElse { return Result.failure(it) }
        val logPath = File(dir, "console.log").absolutePath
        val sockPath = File(dir, "console.sock").absolutePath
        if (config.useCustomBinary) {
            val base = config.customBinaryDir.trimEnd('/')
            val dtb = "$base/${config.initMode.dtbName}"
            val check = shell.exec("[ -x ${shellQuote("$base/mvpu_arch")} ] && [ -f ${shellQuote("$base/Image-rv64")} ] && [ -f ${shellQuote(dtb)} ]")
            if (check.isSuccess) {
                return Result.success(
                    RuntimePaths(
                        binPath = "$base/mvpu_arch",
                        kernelPath = "$base/Image-rv64",
                        dtbPath = dtb,
                        logPath = logPath,
                        sockPath = sockPath
                    )
                )
            }
        }
        val bin = File(dir, "mvpu_arch")
        val img = File(dir, "Image-rv64")
        val dtb = File(dir, config.initMode.dtbName).let {
            if (it.exists()) it else File(dir, InitMode.MVPU_INIT.dtbName)
        }
        if (!bin.exists() || !img.exists() || !dtb.exists()) {
            return Result.failure(IllegalStateException("Runtime assets missing in ${dir.absolutePath}"))
        }
        bin.setExecutable(true, false)
        return Result.success(
            RuntimePaths(
                binPath = bin.absolutePath,
                kernelPath = img.absolutePath,
                dtbPath = dtb.absolutePath,
                logPath = logPath,
                sockPath = sockPath
            )
        )
    }
}
