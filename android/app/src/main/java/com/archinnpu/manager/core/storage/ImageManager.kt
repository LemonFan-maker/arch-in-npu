package com.archinnpu.manager.core.storage

import android.content.Context
import android.net.Uri
import com.archinnpu.manager.core.model.DiskImageEntry
import com.archinnpu.manager.core.root.ShellExecutor
import com.archinnpu.manager.core.root.shellQuote
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import java.io.File
import java.net.HttpURLConnection
import java.net.URL
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import java.util.UUID

data class SnapshotItem(
    val name: String,
    val path: String,
    val sizeBytes: Long
)

class ImageManager(
    private val context: Context,
    private val shell: ShellExecutor
) {
    private val imagesDir = File(context.filesDir, "images")
    private val snapshotsDir = File(context.filesDir, "snapshots")

    suspend fun probeFileSize(path: String): Long {
        val f = File(path)
        if (f.exists() && f.canRead()) return f.length()
        val res = shell.exec("stat -c %s ${shellQuote(path)} 2>/dev/null || echo 0")
        return res.stdoutText.trim().toLongOrNull() ?: 0L
    }

    suspend fun importFromUri(
        uri: Uri,
        displayName: String,
        onProgress: (Float) -> Unit
    ): Result<DiskImageEntry> = withContext(Dispatchers.IO) {
        runCatching {
            if (!imagesDir.exists()) imagesDir.mkdirs()
            val safeName = displayName.replace(Regex("[^a-zA-Z0-9._-]"), "_")
                .let { if (it.endsWith(".f2fs")) it else "$it.f2fs" }
            val dst = File(imagesDir, safeName)
            val total = context.contentResolver.openAssetFileDescriptor(uri, "r")?.use { it.length } ?: -1L
            context.contentResolver.openInputStream(uri)?.use { inp ->
                dst.outputStream().use { out ->
                    val buf = ByteArray(131072)
                    var copied = 0L
                    while (true) {
                        val n = inp.read(buf)
                        if (n <= 0) break
                        out.write(buf, 0, n)
                        copied += n
                        if (total > 0L) onProgress((copied.toFloat() / total).coerceIn(0f, 1f))
                    }
                }
            } ?: error("Cannot open URI")
            onProgress(1f)
            DiskImageEntry(
                id = UUID.randomUUID().toString(),
                name = displayName.removeSuffix(".f2fs"),
                path = dst.absolutePath,
                sizeBytes = dst.length(),
                createdAtMs = System.currentTimeMillis()
            )
        }
    }

    suspend fun downloadImage(
        urlStr: String,
        name: String,
        onProgress: (Float) -> Unit
    ): Result<DiskImageEntry> = withContext(Dispatchers.IO) {
        runCatching {
            if (!imagesDir.exists()) imagesDir.mkdirs()
            val safe = name.ifBlank { "arch_downloaded" }
                .replace(Regex("[^a-zA-Z0-9._-]"), "_")
                .let { if (it.endsWith(".f2fs")) it else "$it.f2fs" }
            val tmp = File(imagesDir, "$safe.part")
            val dst = File(imagesDir, safe)

            val conn = (URL(urlStr).openConnection() as HttpURLConnection).apply {
                connectTimeout = 15000
                readTimeout = 30000
                instanceFollowRedirects = true
            }
            try {
                if (conn.responseCode !in 200..299) {
                    error("HTTP ${conn.responseCode}")
                }
                val total = conn.contentLengthLong
                conn.inputStream.use { inp ->
                    tmp.outputStream().use { out ->
                        val buf = ByteArray(131072)
                        var copied = 0L
                        while (true) {
                            val n = inp.read(buf)
                            if (n <= 0) break
                            out.write(buf, 0, n)
                            copied += n
                            if (total > 0L) onProgress((copied.toFloat() / total).coerceIn(0f, 1f))
                        }
                    }
                }
                if (dst.exists()) dst.delete()
                tmp.renameTo(dst)
                onProgress(1f)
                DiskImageEntry(
                    id = UUID.randomUUID().toString(),
                    name = safe.removeSuffix(".f2fs"),
                    path = dst.absolutePath,
                    sizeBytes = dst.length(),
                    createdAtMs = System.currentTimeMillis()
                )
            } finally {
                conn.disconnect()
            }
        }
    }

    suspend fun listSnapshots(): List<SnapshotItem> = withContext(Dispatchers.IO) {
        if (!snapshotsDir.exists()) return@withContext emptyList()
        snapshotsDir.listFiles()
            ?.filter { it.isFile && it.name.endsWith(".f2fs") }
            ?.sortedByDescending { it.lastModified() }
            ?.map { SnapshotItem(it.name, it.absolutePath, it.length()) }
            .orEmpty()
    }

    suspend fun createSnapshot(srcPath: String, tag: String): Result<SnapshotItem> {
        if (!snapshotsDir.exists()) snapshotsDir.mkdirs()
        val stamp = SimpleDateFormat("yyyyMMdd_HHmmss", Locale.US).format(Date())
        val safeTag = tag.ifBlank { "snap" }.replace(Regex("[^a-zA-Z0-9_-]"), "_")
        val dst = File(snapshotsDir, "${safeTag}_$stamp.f2fs")
        val res = shell.exec(
            "cp --sparse=auto ${shellQuote(srcPath)} ${shellQuote(dst.absolutePath)} 2>/dev/null || cp ${shellQuote(srcPath)} ${shellQuote(dst.absolutePath)}",
            "chmod 0644 ${shellQuote(dst.absolutePath)}"
        )
        return if (res.isSuccess) {
            Result.success(SnapshotItem(dst.name, dst.absolutePath, probeFileSize(dst.absolutePath)))
        } else {
            Result.failure(IllegalStateException(res.stderrText.ifBlank { "Snapshot copy failed" }))
        }
    }

    suspend fun restoreSnapshot(snapPath: String, targetPath: String): Result<Unit> {
        val res = shell.exec(
            "cp --sparse=auto ${shellQuote(snapPath)} ${shellQuote(targetPath)} 2>/dev/null || cp ${shellQuote(snapPath)} ${shellQuote(targetPath)}"
        )
        return if (res.isSuccess) Result.success(Unit)
        else Result.failure(IllegalStateException(res.stderrText.ifBlank { "Restore failed" }))
    }

    suspend fun deleteSnapshot(snapPath: String): Result<Unit> = withContext(Dispatchers.IO) {
        runCatching {
            val f = File(snapPath)
            if (f.exists()) f.delete()
            Unit
        }
    }

    suspend fun resizeOffline(diskPath: String, targetGb: Int): Result<String> {
        val safeGb = targetGb.coerceIn(2, 64)
        val cmd = """
            truncate -s ${safeGb}G ${shellQuote(diskPath)} &&
            if command -v resize.f2fs >/dev/null 2>&1; then
              resize.f2fs ${shellQuote(diskPath)}
            else
              echo "image expanded to ${safeGb}G (run resize.f2fs on host/recovery to grow fs)"
            fi
        """.trimIndent()
        val res = shell.exec(cmd)
        return if (res.isSuccess) Result.success(res.stdoutText.ifBlank { "Resized to ${safeGb}G" })
        else Result.failure(IllegalStateException(res.stderrText.ifBlank { "Resize failed" }))
    }
}
