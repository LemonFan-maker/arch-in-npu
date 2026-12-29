package com.archinnpu.manager.ui.screens

import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.graphics.Bitmap
import android.graphics.Color as AndroidColor
import android.net.Uri
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.Image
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
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.rounded.Add
import androidx.compose.material.icons.rounded.Backup
import androidx.compose.material.icons.rounded.CloudDownload
import androidx.compose.material.icons.rounded.ContentCopy
import androidx.compose.material.icons.rounded.Delete
import androidx.compose.material.icons.rounded.FolderOpen
import androidx.compose.material.icons.rounded.QrCode2
import androidx.compose.material.icons.rounded.Restore
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Button
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Slider
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import com.archinnpu.manager.core.model.DiskImageEntry
import com.archinnpu.manager.core.model.InitMode
import com.archinnpu.manager.core.model.PortForwardRule
import com.archinnpu.manager.core.model.VmConfig
import com.archinnpu.manager.core.model.VmState
import com.archinnpu.manager.core.storage.ImageManager
import com.archinnpu.manager.core.storage.SnapshotItem
import com.archinnpu.manager.ui.components.GlassSegmentedCapsule
import com.archinnpu.manager.ui.components.LiquidGlassSurface
import com.google.zxing.BarcodeFormat
import com.google.zxing.qrcode.QRCodeWriter
import kotlinx.coroutines.launch
import java.util.UUID
import kotlin.math.roundToInt

@Composable
fun SystemScreen(
    vmConfig: VmConfig,
    vmState: VmState,
    images: List<DiskImageEntry>,
    forwards: List<PortForwardRule>,
    lanIp: String?,
    imageManager: ImageManager,
    onUpdateConfig: (VmConfig) -> Unit,
    onSaveImages: (List<DiskImageEntry>) -> Unit,
    onSaveForwards: (List<PortForwardRule>) -> Unit,
    bottomNavPadding: Dp,
    modifier: Modifier = Modifier
) {
    val scope = rememberCoroutineScope()
    val context = LocalContext.current
    val scheme = MaterialTheme.colorScheme
    val isStopped = vmState == VmState.STOPPED || vmState == VmState.ERROR

    var snapshots by remember { mutableStateOf<List<SnapshotItem>>(emptyList()) }
    var opStatus by remember { mutableStateOf<String?>(null) }
    var opProgress by remember { mutableFloatStateOf(-1f) }
    var showDownloadDialog by remember { mutableStateOf(false) }
    var showResizeDialog by remember { mutableStateOf(false) }
    var showAddForward by remember { mutableStateOf(false) }
    var showQrDialog by remember { mutableStateOf(false) }

    LaunchedEffect(Unit) {
        snapshots = imageManager.listSnapshots()
    }

    val importLauncher = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri: Uri? ->
        if (uri == null) return@rememberLauncherForActivityResult
        scope.launch {
            opProgress = 0f
            opStatus = "Importing F2FS image..."
            val name = uri.lastPathSegment?.substringAfterLast('/') ?: "imported.f2fs"
            imageManager.importFromUri(uri, name) { p -> opProgress = p }.fold(
                onSuccess = { entry ->
                    onSaveImages(images + entry)
                    onUpdateConfig(vmConfig.copy(diskPath = entry.path))
                    opStatus = "Imported ${entry.name}"
                },
                onFailure = { opStatus = "Import failed: ${it.message}" }
            )
            opProgress = -1f
        }
    }

    val sshForwardPort = forwards.firstOrNull { it.guestPort == 22 && it.enabled }?.hostPort ?: 2222
    val sshLanCmd = "ssh -p $sshForwardPort root@${lanIp ?: "192.168.x.x"}"

    LazyColumn(
        contentPadding = PaddingValues(
            start = 14.dp,
            end = 14.dp,
            top = 10.dp,
            bottom = bottomNavPadding + 16.dp
        ),
        verticalArrangement = Arrangement.spacedBy(12.dp),
        modifier = modifier.fillMaxSize().statusBarsPadding()
    ) {
        item {
            Column(modifier = Modifier.padding(horizontal = 4.dp)) {
                Text("System & Hardware", style = MaterialTheme.typography.headlineMedium)
                Text(
                    text = if (isStopped) "Changes apply on next VM boot" else "Stop VM to modify disk or resize",
                    style = MaterialTheme.typography.labelMedium,
                    color = scheme.onSurfaceVariant
                )
            }
        }

        item {
            LiquidGlassSurface(shape = RoundedCornerShape(22.dp), modifier = Modifier.fillMaxWidth()) {
                Column(verticalArrangement = Arrangement.spacedBy(10.dp), modifier = Modifier.padding(16.dp)) {
                    Text("MVPU 2.5 Hardware Allocation", style = MaterialTheme.typography.titleMedium)

                    Row(horizontalArrangement = Arrangement.SpaceBetween, modifier = Modifier.fillMaxWidth()) {
                        Text("Guest RAM", style = MaterialTheme.typography.bodyMedium)
                        Text(
                            "${vmConfig.ramMb} MB",
                            style = MaterialTheme.typography.titleMedium.copy(fontFeatureSettings = "tnum"),
                            color = scheme.primary
                        )
                    }
                    Slider(
                        value = vmConfig.ramMb.toFloat(),
                        onValueChange = {
                            val snapped = ((it / 64f).roundToInt() * 64).coerceIn(128, 1024)
                            onUpdateConfig(vmConfig.copy(ramMb = snapped))
                        },
                        valueRange = 128f..1024f,
                        steps = 13
                    )

                    Text("MVPU Cores (SMP)", style = MaterialTheme.typography.labelLarge)
                    GlassSegmentedCapsule(
                        items = listOf(1, 2),
                        selectedIndex = (vmConfig.smp - 1).coerceIn(0, 1),
                        labelOf = { if (it == 1) "1 Core (UP)" else "2 Cores (SMP-2)" },
                        onSelect = { onUpdateConfig(vmConfig.copy(smp = it + 1)) },
                        modifier = Modifier.fillMaxWidth()
                    )

                    Text("Boot DTB / Init", style = MaterialTheme.typography.labelLarge)
                    val modes = InitMode.entries
                    GlassSegmentedCapsule(
                        items = modes,
                        selectedIndex = modes.indexOf(vmConfig.initMode).coerceAtLeast(0),
                        labelOf = { it.label },
                        onSelect = { onUpdateConfig(vmConfig.copy(initMode = modes[it])) },
                        modifier = Modifier.fillMaxWidth()
                    )

                    SettingToggleRow("4 MB VLM L2 Cache", "High-speed APU SRAM cache", vmConfig.vlmL2) {
                        onUpdateConfig(vmConfig.copy(vlmL2 = it))
                    }
                    SettingToggleRow("Dynamic RV32 JIT", "Compile hot blocks into MVPU SRAM", vmConfig.jit) {
                        onUpdateConfig(vmConfig.copy(jit = it))
                    }
                    SettingToggleRow("MDLA 5.1 Accelerator", "Expose 4-core NPU /dev/mtk_mdla", vmConfig.mdla) {
                        onUpdateConfig(vmConfig.copy(mdla = it))
                    }

                    Row(horizontalArrangement = Arrangement.SpaceBetween, modifier = Modifier.fillMaxWidth()) {
                        Text("Thermal Guard Threshold", style = MaterialTheme.typography.bodyMedium)
                        Text("${vmConfig.thermalGuardC}°C", style = MaterialTheme.typography.labelLarge, color = scheme.tertiary)
                    }
                    Slider(
                        value = vmConfig.thermalGuardC.toFloat(),
                        onValueChange = { onUpdateConfig(vmConfig.copy(thermalGuardC = it.roundToInt())) },
                        valueRange = 65f..92f
                    )
                }
            }
        }

        item {
            LiquidGlassSurface(shape = RoundedCornerShape(22.dp), modifier = Modifier.fillMaxWidth()) {
                Column(verticalArrangement = Arrangement.spacedBy(10.dp), modifier = Modifier.padding(16.dp)) {
                    Text("Disk Images & Offline Snapshots", style = MaterialTheme.typography.titleMedium)

                    images.forEach { img ->
                        val active = img.path == vmConfig.diskPath
                        Row(
                            verticalAlignment = Alignment.CenterVertically,
                            modifier = Modifier
                                .fillMaxWidth()
                                .clip(RoundedCornerShape(14.dp))
                                .background(
                                    if (active) scheme.primaryContainer.copy(alpha = 0.65f)
                                    else scheme.surfaceContainerHigh.copy(alpha = 0.55f)
                                )
                                .clickable { onUpdateConfig(vmConfig.copy(diskPath = img.path)) }
                                .padding(12.dp)
                        ) {
                            Column(modifier = Modifier.weight(1f)) {
                                Text(img.name, style = MaterialTheme.typography.titleMedium)
                                Text(
                                    img.path,
                                    style = MaterialTheme.typography.labelSmall,
                                    color = scheme.onSurfaceVariant,
                                    maxLines = 1,
                                    overflow = TextOverflow.Ellipsis
                                )
                            }
                            if (active) {
                                Text("ACTIVE", style = MaterialTheme.typography.labelSmall, color = scheme.primary, fontWeight = FontWeight.Bold)
                            }
                        }
                    }

                    Row(horizontalArrangement = Arrangement.spacedBy(8.dp), modifier = Modifier.fillMaxWidth()) {
                        OutlinedButton(
                            onClick = { importLauncher.launch(arrayOf("*/*")) },
                            modifier = Modifier.weight(1f)
                        ) {
                            Icon(Icons.Rounded.FolderOpen, null, modifier = Modifier.size(16.dp))
                            Spacer(Modifier.width(4.dp))
                            Text("Import")
                        }
                        OutlinedButton(
                            onClick = { showDownloadDialog = true },
                            modifier = Modifier.weight(1f)
                        ) {
                            Icon(Icons.Rounded.CloudDownload, null, modifier = Modifier.size(16.dp))
                            Spacer(Modifier.width(4.dp))
                            Text("Download")
                        }
                    }

                    Row(horizontalArrangement = Arrangement.spacedBy(8.dp), modifier = Modifier.fillMaxWidth()) {
                        Button(
                            enabled = isStopped,
                            onClick = {
                                scope.launch {
                                    opStatus = "Creating sparse snapshot..."
                                    imageManager.createSnapshot(vmConfig.diskPath, "arch").fold(
                                        onSuccess = {
                                            snapshots = imageManager.listSnapshots()
                                            opStatus = "Snapshot saved: ${it.name}"
                                        },
                                        onFailure = { opStatus = it.message }
                                    )
                                }
                            },
                            modifier = Modifier.weight(1f)
                        ) {
                            Icon(Icons.Rounded.Backup, null, modifier = Modifier.size(16.dp))
                            Spacer(Modifier.width(4.dp))
                            Text("Snapshot")
                        }
                        OutlinedButton(
                            enabled = isStopped,
                            onClick = { showResizeDialog = true },
                            modifier = Modifier.weight(1f)
                        ) {
                            Text("Resize F2FS")
                        }
                    }

                    if (opProgress >= 0f) {
                        LinearProgressIndicator(progress = { opProgress }, modifier = Modifier.fillMaxWidth())
                    }
                    if (!opStatus.isNullOrBlank()) {
                        Text(opStatus!!, style = MaterialTheme.typography.labelMedium, color = scheme.primary)
                    }

                    if (snapshots.isNotEmpty()) {
                        Text("Saved Snapshots (${snapshots.size})", style = MaterialTheme.typography.labelLarge)
                        snapshots.forEach { snap ->
                            Row(
                                verticalAlignment = Alignment.CenterVertically,
                                modifier = Modifier
                                    .fillMaxWidth()
                                    .clip(RoundedCornerShape(12.dp))
                                    .background(scheme.surfaceContainerHigh.copy(alpha = 0.45f))
                                    .padding(horizontal = 10.dp, vertical = 6.dp)
                            ) {
                                Text(
                                    snap.name,
                                    style = MaterialTheme.typography.labelMedium,
                                    maxLines = 1,
                                    overflow = TextOverflow.Ellipsis,
                                    modifier = Modifier.weight(1f)
                                )
                                IconButton(
                                    enabled = isStopped,
                                    onClick = {
                                        scope.launch {
                                            opStatus = "Restoring ${snap.name}..."
                                            imageManager.restoreSnapshot(snap.path, vmConfig.diskPath).fold(
                                                onSuccess = { opStatus = "Restored ${snap.name}" },
                                                onFailure = { opStatus = it.message }
                                            )
                                        }
                                    },
                                    modifier = Modifier.size(32.dp)
                                ) {
                                    Icon(Icons.Rounded.Restore, contentDescription = "Restore", modifier = Modifier.size(18.dp))
                                }
                                IconButton(
                                    onClick = {
                                        scope.launch {
                                            imageManager.deleteSnapshot(snap.path)
                                            snapshots = imageManager.listSnapshots()
                                        }
                                    },
                                    modifier = Modifier.size(32.dp)
                                ) {
                                    Icon(Icons.Rounded.Delete, contentDescription = "Delete", tint = scheme.error, modifier = Modifier.size(18.dp))
                                }
                            }
                        }
                    }
                }
            }
        }

        item {
            LiquidGlassSurface(shape = RoundedCornerShape(22.dp), modifier = Modifier.fillMaxWidth()) {
                Column(verticalArrangement = Arrangement.spacedBy(10.dp), modifier = Modifier.padding(16.dp)) {
                    Row(
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.SpaceBetween,
                        modifier = Modifier.fillMaxWidth()
                    ) {
                        Text("Network & LAN Port Forwarding", style = MaterialTheme.typography.titleMedium)
                        IconButton(onClick = { showAddForward = true }, modifier = Modifier.size(32.dp)) {
                            Icon(Icons.Rounded.Add, contentDescription = "Add forward")
                        }
                    }

                    SettingToggleRow("Auto-Track Uplink NAT", "Re-apply rules on Wi-Fi / 5G handoff", vmConfig.autoNat) {
                        onUpdateConfig(vmConfig.copy(autoNat = it))
                    }

                    Row(
                        verticalAlignment = Alignment.CenterVertically,
                        modifier = Modifier
                            .fillMaxWidth()
                            .clip(RoundedCornerShape(14.dp))
                            .background(scheme.surfaceContainerHigh.copy(alpha = 0.6f))
                            .padding(horizontal = 12.dp, vertical = 10.dp)
                    ) {
                        Column(modifier = Modifier.weight(1f)) {
                            Text("LAN SSH Access", style = MaterialTheme.typography.labelSmall, color = scheme.onSurfaceVariant)
                            Text(
                                sshLanCmd,
                                style = MaterialTheme.typography.bodyMedium.copy(fontFamily = FontFamily.Monospace)
                            )
                        }
                        IconButton(onClick = {
                            val cm = context.getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager
                            cm.setPrimaryClip(ClipData.newPlainText("ssh", sshLanCmd))
                            opStatus = "Copied LAN SSH command"
                        }) {
                            Icon(Icons.Rounded.ContentCopy, contentDescription = "Copy")
                        }
                        IconButton(onClick = { showQrDialog = true }) {
                            Icon(Icons.Rounded.QrCode2, contentDescription = "QR")
                        }
                    }

                    forwards.forEach { rule ->
                        Row(
                            verticalAlignment = Alignment.CenterVertically,
                            modifier = Modifier.fillMaxWidth()
                        ) {
                            Column(modifier = Modifier.weight(1f)) {
                                Text(rule.name, style = MaterialTheme.typography.titleMedium)
                                Text(
                                    "${rule.proto.uppercase()} :${rule.hostPort} -> 172.29.0.2:${rule.guestPort}",
                                    style = MaterialTheme.typography.labelSmall.copy(fontFeatureSettings = "tnum"),
                                    color = scheme.onSurfaceVariant
                                )
                            }
                            Switch(
                                checked = rule.enabled,
                                onCheckedChange = { en ->
                                    onSaveForwards(forwards.map { if (it.id == rule.id) it.copy(enabled = en) else it })
                                }
                            )
                            IconButton(
                                onClick = { onSaveForwards(forwards.filterNot { it.id == rule.id }) },
                                modifier = Modifier.size(32.dp)
                            ) {
                                Icon(Icons.Rounded.Delete, contentDescription = "Delete rule", modifier = Modifier.size(18.dp))
                            }
                        }
                    }
                }
            }
        }
    }

    if (showDownloadDialog) {
        var url by remember { mutableStateOf("") }
        var name by remember { mutableStateOf("arch_riscv64") }
        AlertDialog(
            onDismissRequest = { showDownloadDialog = false },
            title = { Text("Download F2FS Image") },
            text = {
                Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                    OutlinedTextField(value = name, onValueChange = { name = it }, label = { Text("Name") }, singleLine = true)
                    OutlinedTextField(value = url, onValueChange = { url = it }, label = { Text("HTTP/HTTPS URL") }, singleLine = true)
                }
            },
            confirmButton = {
                TextButton(onClick = {
                    val u = url.trim()
                    if (u.startsWith("http")) {
                        showDownloadDialog = false
                        scope.launch {
                            opProgress = 0f
                            opStatus = "Downloading $name..."
                            imageManager.downloadImage(u, name) { opProgress = it }.fold(
                                onSuccess = { entry ->
                                    onSaveImages(images + entry)
                                    onUpdateConfig(vmConfig.copy(diskPath = entry.path))
                                    opStatus = "Downloaded ${entry.name}"
                                },
                                onFailure = { opStatus = "Download failed: ${it.message}" }
                            )
                            opProgress = -1f
                        }
                    }
                }) { Text("Download") }
            },
            dismissButton = { TextButton(onClick = { showDownloadDialog = false }) { Text("Cancel") } }
        )
    }

    if (showResizeDialog) {
        var targetGb by remember { mutableIntStateOf(8) }
        AlertDialog(
            onDismissRequest = { showResizeDialog = false },
            title = { Text("Resize Offline F2FS Image") },
            text = {
                Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                    Text("Expand image size to $targetGb GB (offline only, VM must be stopped).")
                    Slider(
                        value = targetGb.toFloat(),
                        onValueChange = { targetGb = it.roundToInt() },
                        valueRange = 4f..32f
                    )
                }
            },
            confirmButton = {
                TextButton(onClick = {
                    showResizeDialog = false
                    scope.launch {
                        opStatus = "Resizing image to ${targetGb}G..."
                        imageManager.resizeOffline(vmConfig.diskPath, targetGb).fold(
                            onSuccess = { opStatus = it },
                            onFailure = { opStatus = it.message }
                        )
                    }
                }) { Text("Resize") }
            },
            dismissButton = { TextButton(onClick = { showResizeDialog = false }) { Text("Cancel") } }
        )
    }

    if (showAddForward) {
        var name by remember { mutableStateOf("Service") }
        var hostPort by remember { mutableStateOf("3000") }
        var guestPort by remember { mutableStateOf("3000") }
        AlertDialog(
            onDismissRequest = { showAddForward = false },
            title = { Text("Add Port Forward") },
            text = {
                Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                    OutlinedTextField(value = name, onValueChange = { name = it }, label = { Text("Label") }, singleLine = true)
                    OutlinedTextField(value = hostPort, onValueChange = { hostPort = it }, label = { Text("Phone Port (1024-65535)") }, singleLine = true)
                    OutlinedTextField(value = guestPort, onValueChange = { guestPort = it }, label = { Text("Guest Port (1-65535)") }, singleLine = true)
                }
            },
            confirmButton = {
                TextButton(onClick = {
                    val hp = hostPort.toIntOrNull()
                    val gp = guestPort.toIntOrNull()
                    if (hp != null && gp != null && hp in 1024..65535 && gp in 1..65535) {
                        onSaveForwards(
                            forwards + PortForwardRule(
                                id = UUID.randomUUID().toString(),
                                name = name.ifBlank { "Port $hp" },
                                hostPort = hp,
                                guestPort = gp,
                                proto = "tcp",
                                enabled = true
                            )
                        )
                    }
                    showAddForward = false
                }) { Text("Add") }
            },
            dismissButton = { TextButton(onClick = { showAddForward = false }) { Text("Cancel") } }
        )
    }

    if (showQrDialog) {
        val qrBmp = remember(sshLanCmd) { generateQrBitmap(sshLanCmd, 480) }
        AlertDialog(
            onDismissRequest = { showQrDialog = false },
            title = { Text("LAN SSH QR Code") },
            text = {
                Column(horizontalAlignment = Alignment.CenterHorizontally, modifier = Modifier.fillMaxWidth()) {
                    if (qrBmp != null) {
                        Image(
                            bitmap = qrBmp.asImageBitmap(),
                            contentDescription = "SSH QR",
                            modifier = Modifier.size(210.dp).clip(RoundedCornerShape(14.dp))
                        )
                    }
                    Spacer(Modifier.height(10.dp))
                    Text(sshLanCmd, style = MaterialTheme.typography.labelLarge.copy(fontFamily = FontFamily.Monospace))
                }
            },
            confirmButton = { TextButton(onClick = { showQrDialog = false }) { Text("Done") } }
        )
    }
}

@Composable
fun SettingToggleRow(
    title: String,
    subtitle: String,
    checked: Boolean,
    onCheckedChange: (Boolean) -> Unit
) {
    Row(
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.SpaceBetween,
        modifier = Modifier.fillMaxWidth()
    ) {
        Column(modifier = Modifier.weight(1f).padding(end = 12.dp)) {
            Text(title, style = MaterialTheme.typography.bodyMedium, fontWeight = FontWeight.Medium)
            Text(subtitle, style = MaterialTheme.typography.labelSmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
        }
        Switch(checked = checked, onCheckedChange = onCheckedChange)
    }
}

private fun generateQrBitmap(text: String, sizePx: Int): Bitmap? = runCatching {
    val matrix = QRCodeWriter().encode(text, BarcodeFormat.QR_CODE, sizePx, sizePx)
    val bmp = Bitmap.createBitmap(sizePx, sizePx, Bitmap.Config.ARGB_8888)
    for (y in 0 until sizePx) {
        for (x in 0 until sizePx) {
            bmp.setPixel(x, y, if (matrix[x, y]) AndroidColor.BLACK else AndroidColor.WHITE)
        }
    }
    bmp
}.getOrNull()
