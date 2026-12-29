package com.archinnpu.manager.ui.screens

import android.net.Uri
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.rounded.ArrowBack
import androidx.compose.material.icons.rounded.CreateNewFolder
import androidx.compose.material.icons.rounded.Delete
import androidx.compose.material.icons.rounded.Description
import androidx.compose.material.icons.rounded.Download
import androidx.compose.material.icons.rounded.Edit
import androidx.compose.material.icons.rounded.Folder
import androidx.compose.material.icons.rounded.Memory
import androidx.compose.material.icons.rounded.PlayArrow
import androidx.compose.material.icons.rounded.Refresh
import androidx.compose.material.icons.rounded.Speed
import androidx.compose.material.icons.rounded.Upload
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Button
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import com.archinnpu.manager.core.model.BenchRecord
import com.archinnpu.manager.core.model.TelemetrySample
import com.archinnpu.manager.core.ssh.RemoteEntry
import com.archinnpu.manager.core.ssh.SftpRepository
import com.archinnpu.manager.core.ssh.SshSessionManager
import com.archinnpu.manager.ui.components.GlassSegmentedCapsule
import com.archinnpu.manager.ui.components.LiquidGlassSurface
import com.archinnpu.manager.ui.components.MipsWaveformChart
import kotlinx.coroutines.launch

@Composable
fun FilesNpuScreen(
    sftp: SftpRepository,
    sshManager: SshSessionManager,
    telemetry: TelemetrySample?,
    benchHistory: List<BenchRecord>,
    onRecordBench: (BenchRecord) -> Unit,
    bottomNavPadding: Dp,
    modifier: Modifier = Modifier
) {
    var subTab by remember { mutableIntStateOf(0) }
    val scheme = MaterialTheme.colorScheme

    Column(
        modifier = modifier
            .fillMaxSize()
            .statusBarsPadding()
            .padding(horizontal = 14.dp)
            .padding(top = 10.dp)
    ) {
        Text(
            text = "Files & NPU Lab",
            style = MaterialTheme.typography.headlineMedium,
            color = scheme.onSurface,
            modifier = Modifier.padding(horizontal = 4.dp)
        )
        Spacer(Modifier.height(10.dp))
        GlassSegmentedCapsule(
            items = listOf("SFTP Explorer", "MDLA 5.1 & Bench"),
            selectedIndex = subTab,
            labelOf = { it },
            onSelect = { subTab = it },
            modifier = Modifier.fillMaxWidth()
        )
        Spacer(Modifier.height(10.dp))

        if (subTab == 0) {
            SftpExplorerPane(sftp = sftp, bottomNavPadding = bottomNavPadding)
        } else {
            MdlaBenchPane(
                sshManager = sshManager,
                telemetry = telemetry,
                benchHistory = benchHistory,
                onRecordBench = onRecordBench,
                bottomNavPadding = bottomNavPadding
            )
        }
    }
}

@Composable
private fun SftpExplorerPane(
    sftp: SftpRepository,
    bottomNavPadding: Dp
) {
    val context = LocalContext.current
    val scope = rememberCoroutineScope()
    val scheme = MaterialTheme.colorScheme

    var cwd by remember { mutableStateOf("/root") }
    var entries by remember { mutableStateOf<List<RemoteEntry>>(emptyList()) }
    var loading by remember { mutableStateOf(false) }
    var statusMsg by remember { mutableStateOf<String?>(null) }
    var showMkdir by remember { mutableStateOf(false) }
    var editingPath by remember { mutableStateOf<String?>(null) }
    var editingContent by remember { mutableStateOf("") }
    var pendingDownload by remember { mutableStateOf<RemoteEntry?>(null) }
    var renamingEntry by remember { mutableStateOf<RemoteEntry?>(null) }

    fun reload(path: String = cwd) {
        scope.launch {
            loading = true
            statusMsg = null
            val res = sftp.listDir(path)
            res.fold(
                onSuccess = {
                    cwd = path
                    entries = it
                },
                onFailure = { statusMsg = it.message ?: "SFTP connection failed" }
            )
            loading = false
        }
    }

    LaunchedEffect(Unit) { reload("/root") }

    val uploadPicker = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri: Uri? ->
        if (uri == null) return@rememberLauncherForActivityResult
        scope.launch {
            loading = true
            val name = uri.lastPathSegment?.substringAfterLast('/') ?: "upload.bin"
            val remote = if (cwd.endsWith("/")) "$cwd$name" else "$cwd/$name"
            val res = context.contentResolver.openInputStream(uri)?.use { inp ->
                sftp.upload(inp, remote)
            } ?: Result.failure(IllegalStateException("Cannot open local file"))
            statusMsg = res.fold(
                onSuccess = { "Uploaded $name (${formatBytes(it)})" },
                onFailure = { "Upload error: ${it.message}" }
            )
            reload(cwd)
        }
    }

    val downloadSaver = rememberLauncherForActivityResult(ActivityResultContracts.CreateDocument("*/*")) { uri: Uri? ->
        val entry = pendingDownload ?: return@rememberLauncherForActivityResult
        pendingDownload = null
        if (uri == null) return@rememberLauncherForActivityResult
        scope.launch {
            loading = true
            val res = context.contentResolver.openOutputStream(uri)?.use { out ->
                sftp.download(entry.path, out)
            } ?: Result.failure(IllegalStateException("Cannot write destination"))
            statusMsg = res.fold(
                onSuccess = { "Saved ${entry.name} (${formatBytes(it)})" },
                onFailure = { "Download error: ${it.message}" }
            )
            loading = false
        }
    }

    Column(modifier = Modifier.fillMaxSize()) {
        LiquidGlassSurface(shape = RoundedCornerShape(18.dp), modifier = Modifier.fillMaxWidth()) {
            Row(
                verticalAlignment = Alignment.CenterVertically,
                modifier = Modifier.fillMaxWidth().padding(horizontal = 8.dp, vertical = 4.dp)
            ) {
                IconButton(onClick = {
                    val parent = cwd.trimEnd('/').substringBeforeLast('/', "")
                    reload(if (parent.isBlank()) "/" else parent)
                }) {
                    Icon(Icons.AutoMirrored.Rounded.ArrowBack, contentDescription = "Up")
                }
                Text(
                    text = cwd,
                    style = MaterialTheme.typography.titleMedium,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                    modifier = Modifier.weight(1f)
                )
                IconButton(onClick = { uploadPicker.launch(arrayOf("*/*")) }) {
                    Icon(Icons.Rounded.Upload, contentDescription = "Upload")
                }
                IconButton(onClick = { showMkdir = true }) {
                    Icon(Icons.Rounded.CreateNewFolder, contentDescription = "New Folder")
                }
                IconButton(onClick = { reload(cwd) }) {
                    Icon(Icons.Rounded.Refresh, contentDescription = "Refresh")
                }
            }
        }

        if (!statusMsg.isNullOrBlank()) {
            Text(
                text = statusMsg!!,
                style = MaterialTheme.typography.labelMedium,
                color = scheme.primary,
                modifier = Modifier.padding(horizontal = 6.dp, vertical = 6.dp)
            )
        }

        if (loading) {
            Box(modifier = Modifier.fillMaxWidth().padding(24.dp), contentAlignment = Alignment.Center) {
                CircularProgressIndicator(modifier = Modifier.size(28.dp))
            }
        }

        LazyColumn(
            contentPadding = PaddingValues(top = 8.dp, bottom = bottomNavPadding + 16.dp),
            verticalArrangement = Arrangement.spacedBy(8.dp),
            modifier = Modifier.weight(1f)
        ) {
            items(entries, key = { it.path }) { item ->
                LiquidGlassSurface(
                    shape = RoundedCornerShape(16.dp),
                    modifier = Modifier
                        .fillMaxWidth()
                        .clickable {
                            if (item.isDirectory) {
                                reload(item.path)
                            } else if (item.sizeBytes <= 256 * 1024) {
                                scope.launch {
                                    loading = true
                                    sftp.readText(item.path).fold(
                                        onSuccess = {
                                            editingPath = item.path
                                            editingContent = it
                                        },
                                        onFailure = { statusMsg = it.message }
                                    )
                                    loading = false
                                }
                            } else {
                                statusMsg = "File too large for text editor; use Download"
                            }
                        }
                ) {
                    Row(
                        verticalAlignment = Alignment.CenterVertically,
                        modifier = Modifier.fillMaxWidth().padding(horizontal = 12.dp, vertical = 10.dp)
                    ) {
                        Icon(
                            imageVector = if (item.isDirectory) Icons.Rounded.Folder else Icons.Rounded.Description,
                            contentDescription = null,
                            tint = if (item.isDirectory) scheme.primary else scheme.onSurfaceVariant,
                            modifier = Modifier.size(22.dp)
                        )
                        Spacer(Modifier.width(10.dp))
                        Column(modifier = Modifier.weight(1f)) {
                            Text(
                                text = item.name,
                                style = MaterialTheme.typography.titleMedium,
                                maxLines = 1,
                                overflow = TextOverflow.Ellipsis
                            )
                            Text(
                                text = if (item.isDirectory) "Directory" else formatBytes(item.sizeBytes),
                                style = MaterialTheme.typography.labelSmall,
                                color = scheme.onSurfaceVariant
                            )
                        }
                        if (!item.isDirectory) {
                            IconButton(
                                onClick = {
                                    pendingDownload = item
                                    downloadSaver.launch(item.name)
                                },
                                modifier = Modifier.size(34.dp)
                            ) {
                                Icon(Icons.Rounded.Download, contentDescription = "Download", modifier = Modifier.size(18.dp))
                            }
                        }
                        IconButton(
                            onClick = { renamingEntry = item },
                            modifier = Modifier.size(34.dp)
                        ) {
                            Icon(Icons.Rounded.Edit, contentDescription = "Rename", modifier = Modifier.size(18.dp))
                        }
                        IconButton(
                            onClick = {
                                scope.launch {
                                    sftp.delete(item.path, item.isDirectory).fold(
                                        onSuccess = { reload(cwd) },
                                        onFailure = { statusMsg = it.message }
                                    )
                                }
                            },
                            modifier = Modifier.size(34.dp)
                        ) {
                            Icon(Icons.Rounded.Delete, contentDescription = "Delete", tint = scheme.error, modifier = Modifier.size(18.dp))
                        }
                    }
                }
            }
        }
    }

    if (showMkdir) {
        var name by remember { mutableStateOf("") }
        AlertDialog(
            onDismissRequest = { showMkdir = false },
            title = { Text("Create Directory") },
            text = {
                OutlinedTextField(
                    value = name,
                    onValueChange = { name = it },
                    label = { Text("Folder name") },
                    singleLine = true
                )
            },
            confirmButton = {
                TextButton(onClick = {
                    val clean = name.trim()
                    if (clean.isNotEmpty()) {
                        val target = if (cwd.endsWith("/")) "$cwd$clean" else "$cwd/$clean"
                        scope.launch {
                            sftp.mkdir(target).onFailure { statusMsg = it.message }
                            reload(cwd)
                        }
                    }
                    showMkdir = false
                }) { Text("Create") }
            },
            dismissButton = { TextButton(onClick = { showMkdir = false }) { Text("Cancel") } }
        )
    }

    renamingEntry?.let { entry ->
        var newName by remember { mutableStateOf(entry.name) }
        AlertDialog(
            onDismissRequest = { renamingEntry = null },
            title = { Text("Rename") },
            text = {
                OutlinedTextField(
                    value = newName,
                    onValueChange = { newName = it },
                    label = { Text("New name") },
                    singleLine = true
                )
            },
            confirmButton = {
                TextButton(onClick = {
                    val parent = entry.path.substringBeforeLast('/', "")
                    val dst = if (parent.isEmpty()) "/${newName.trim()}" else "$parent/${newName.trim()}"
                    scope.launch {
                        sftp.rename(entry.path, dst).onFailure { statusMsg = it.message }
                        reload(cwd)
                    }
                    renamingEntry = null
                }) { Text("Save") }
            },
            dismissButton = { TextButton(onClick = { renamingEntry = null }) { Text("Cancel") } }
        )
    }

    editingPath?.let { path ->
        AlertDialog(
            onDismissRequest = { editingPath = null },
            title = { Text(path.substringAfterLast('/')) },
            text = {
                OutlinedTextField(
                    value = editingContent,
                    onValueChange = { editingContent = it },
                    textStyle = MaterialTheme.typography.bodyMedium.copy(fontFamily = FontFamily.Monospace),
                    modifier = Modifier.fillMaxWidth().height(280.dp)
                )
            },
            confirmButton = {
                TextButton(onClick = {
                    scope.launch {
                        sftp.writeText(path, editingContent).fold(
                            onSuccess = { statusMsg = "Saved ${path.substringAfterLast('/')}" },
                            onFailure = { statusMsg = "Save failed: ${it.message}" }
                        )
                        reload(cwd)
                    }
                    editingPath = null
                }) { Text("Save") }
            },
            dismissButton = { TextButton(onClick = { editingPath = null }) { Text("Close") } }
        )
    }
}

@Composable
private fun MdlaBenchPane(
    sshManager: SshSessionManager,
    telemetry: TelemetrySample?,
    benchHistory: List<BenchRecord>,
    onRecordBench: (BenchRecord) -> Unit,
    bottomNavPadding: Dp
) {
    val scope = rememberCoroutineScope()
    val scheme = MaterialTheme.colorScheme
    var runningMdla by remember { mutableStateOf(false) }
    var runningBench by remember { mutableStateOf(false) }
    var outputLog by remember { mutableStateOf("Run mdla_test or bench_mips to benchmark MT6989 MVPU + MDLA 5.1.") }

    LazyColumn(
        contentPadding = PaddingValues(bottom = bottomNavPadding + 16.dp),
        verticalArrangement = Arrangement.spacedBy(12.dp),
        modifier = Modifier.fillMaxSize()
    ) {
        item {
            LiquidGlassSurface(shape = RoundedCornerShape(22.dp), elevatedChrome = true, modifier = Modifier.fillMaxWidth()) {
                Column(verticalArrangement = Arrangement.spacedBy(10.dp), modifier = Modifier.padding(16.dp)) {
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        Icon(Icons.Rounded.Memory, null, tint = scheme.primary)
                        Spacer(Modifier.width(8.dp))
                        Column(modifier = Modifier.weight(1f)) {
                            Text("MDLA 5.1 NPU Accelerator", style = MaterialTheme.typography.titleMedium)
                            Text(
                                text = "Calls: ${telemetry?.mdlaCalls ?: 0} · Last IP: ${telemetry?.mdlaLastUs ?: 0} us",
                                style = MaterialTheme.typography.labelMedium.copy(fontFeatureSettings = "tnum"),
                                color = scheme.onSurfaceVariant
                            )
                        }
                    }
                    Row(horizontalArrangement = Arrangement.spacedBy(10.dp), modifier = Modifier.fillMaxWidth()) {
                        Button(
                            enabled = !runningMdla && !runningBench,
                            onClick = {
                                scope.launch {
                                    runningMdla = true
                                    outputLog = "Running /root/mdla_test over SSH..."
                                    val res = sshManager.execCommand("/root/mdla_test", timeoutSec = 45L)
                                    val txt = res.getOrElse { "Error: ${it.message}" }
                                    outputLog = txt
                                    val speedup = Regex("([0-9]+\\.?[0-9]*)x").find(txt)?.groupValues?.get(1)?.toDoubleOrNull() ?: 0.0
                                    val us = Regex("([0-9]+)\\s*us").find(txt)?.groupValues?.get(1)?.toIntOrNull() ?: (telemetry?.mdlaLastUs ?: 0)
                                    if (res.isSuccess) {
                                        onRecordBench(
                                            BenchRecord(
                                                timestampMs = System.currentTimeMillis(),
                                                label = "MDLA",
                                                integerMips = 0.0,
                                                copyMips = 0.0,
                                                getpidMips = 0.0,
                                                mdlaUs = us,
                                                mdlaSpeedup = speedup
                                            )
                                        )
                                    }
                                    runningMdla = false
                                }
                            },
                            modifier = Modifier.weight(1f)
                        ) {
                            Icon(Icons.Rounded.PlayArrow, null, modifier = Modifier.size(18.dp))
                            Spacer(Modifier.width(4.dp))
                            Text(if (runningMdla) "Running..." else "MDLA GEMM")
                        }
                        Button(
                            enabled = !runningMdla && !runningBench,
                            onClick = {
                                scope.launch {
                                    runningBench = true
                                    outputLog = "Running /root/bench_mips over SSH..."
                                    val res = sshManager.execCommand("/root/bench_mips", timeoutSec = 90L)
                                    val txt = res.getOrElse { "Error: ${it.message}" }
                                    outputLog = txt
                                    if (res.isSuccess) {
                                        val intM = parseBenchMetric(txt, "integer")
                                        val copyM = parseBenchMetric(txt, "copy")
                                        val pidM = parseBenchMetric(txt, "getpid")
                                        onRecordBench(
                                            BenchRecord(
                                                timestampMs = System.currentTimeMillis(),
                                                label = "SMP-${telemetry?.smp ?: 2}",
                                                integerMips = intM,
                                                copyMips = copyM,
                                                getpidMips = pidM
                                            )
                                        )
                                    }
                                    runningBench = false
                                }
                            },
                            modifier = Modifier.weight(1f)
                        ) {
                            Icon(Icons.Rounded.Speed, null, modifier = Modifier.size(18.dp))
                            Spacer(Modifier.width(4.dp))
                            Text(if (runningBench) "Running..." else "bench_mips")
                        }
                    }
                }
            }
        }

        if (benchHistory.isNotEmpty()) {
            item {
                LiquidGlassSurface(shape = RoundedCornerShape(22.dp), modifier = Modifier.fillMaxWidth()) {
                    Column(verticalArrangement = Arrangement.spacedBy(8.dp), modifier = Modifier.padding(16.dp)) {
                        Text("Benchmark History (Integer MIPS)", style = MaterialTheme.typography.titleMedium)
                        val series = benchHistory.mapNotNull { if (it.integerMips > 0) it.integerMips.toFloat() else null }
                        if (series.isNotEmpty()) {
                            MipsWaveformChart(
                                samples = series,
                                accentColor = scheme.secondary,
                                modifier = Modifier.fillMaxWidth().height(92.dp)
                            )
                        }
                        benchHistory.takeLast(5).reversed().forEach { rec ->
                            Row(
                                horizontalArrangement = Arrangement.SpaceBetween,
                                modifier = Modifier.fillMaxWidth()
                            ) {
                                Text(rec.label, style = MaterialTheme.typography.labelMedium, fontWeight = FontWeight.SemiBold)
                                val summary = if (rec.mdlaSpeedup > 0 || rec.mdlaUs > 0) {
                                    "MDLA ${rec.mdlaUs}us (${"%.1f".format(rec.mdlaSpeedup)}x)"
                                } else {
                                    "int ${"%.1f".format(rec.integerMips)} · copy ${"%.1f".format(rec.copyMips)} · pid ${"%.1f".format(rec.getpidMips)}"
                                }
                                Text(
                                    summary,
                                    style = MaterialTheme.typography.labelMedium.copy(fontFeatureSettings = "tnum"),
                                    color = scheme.onSurfaceVariant
                                )
                            }
                        }
                    }
                }
            }
        }

        item {
            LiquidGlassSurface(shape = RoundedCornerShape(20.dp), modifier = Modifier.fillMaxWidth()) {
                Box(
                    modifier = Modifier
                        .fillMaxWidth()
                        .clip(RoundedCornerShape(16.dp))
                        .background(scheme.surfaceContainerLowest.copy(alpha = 0.65f))
                        .padding(14.dp)
                ) {
                    Text(
                        text = outputLog,
                        style = MaterialTheme.typography.bodyMedium.copy(fontFamily = FontFamily.Monospace),
                        color = scheme.onSurface
                    )
                }
            }
        }
    }
}

private fun parseBenchMetric(text: String, keyword: String): Double {
    val line = text.lines().firstOrNull { it.lowercase().contains(keyword) } ?: return 0.0
    val m = Regex("([0-9]+\\.[0-9]+)\\s*MIPS", RegexOption.IGNORE_CASE).find(line)
        ?: Regex("([0-9]+\\.[0-9]+)").find(line)
    return m?.groupValues?.get(1)?.toDoubleOrNull() ?: 0.0
}

private fun formatBytes(bytes: Long): String = when {
    bytes >= 1L shl 30 -> "%.2f GB".format(bytes / (1024.0 * 1024.0 * 1024.0))
    bytes >= 1L shl 20 -> "%.1f MB".format(bytes / (1024.0 * 1024.0))
    bytes >= 1L shl 10 -> "%.1f KB".format(bytes / 1024.0)
    else -> "$bytes B"
}
