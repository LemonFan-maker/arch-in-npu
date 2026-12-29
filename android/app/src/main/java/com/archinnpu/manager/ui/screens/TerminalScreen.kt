package com.archinnpu.manager.ui.screens

import android.content.ClipboardManager
import android.content.Context
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.isImeVisible
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.rounded.Add
import androidx.compose.material.icons.rounded.Bolt
import androidx.compose.material.icons.rounded.Close
import androidx.compose.material.icons.rounded.ContentPaste
import androidx.compose.material.icons.rounded.Key
import androidx.compose.material.icons.rounded.Keyboard
import androidx.compose.material.icons.rounded.Refresh
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalSoftwareKeyboardController
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.archinnpu.manager.core.model.ActiveSession
import com.archinnpu.manager.core.model.SnippetItem
import com.archinnpu.manager.core.ssh.SshSessionManager
import com.archinnpu.manager.core.ssh.TabConnState
import com.archinnpu.manager.core.ssh.TabKind
import com.archinnpu.manager.ui.components.LiquidGlassPill
import com.archinnpu.manager.ui.components.LiquidGlassSurface
import com.archinnpu.manager.ui.theme.LocalThemeConfig
import kotlinx.coroutines.launch
import org.connectbot.terminal.Terminal

@OptIn(ExperimentalLayoutApi::class)
@Composable
fun TerminalScreen(
    sshManager: SshSessionManager,
    activeSession: ActiveSession?,
    snippets: List<SnippetItem>,
    savedPassword: String,
    onSavePassword: (String) -> Unit,
    bottomNavPadding: androidx.compose.ui.unit.Dp,
    modifier: Modifier = Modifier
) {
    val tabs by sshManager.tabs.collectAsState()
    val activeTabId by sshManager.activeTabId.collectAsState()
    val theme = LocalThemeConfig.current
    val scheme = MaterialTheme.colorScheme
    val context = LocalContext.current
    val keyboardController = LocalSoftwareKeyboardController.current
    val scope = rememberCoroutineScope()

    var ctrlSticky by remember { mutableStateOf(false) }
    var altSticky by remember { mutableStateOf(false) }
    var showSnippets by remember { mutableStateOf(false) }
    var showAuthDialog by remember { mutableStateOf(false) }
    var authStatusMsg by remember { mutableStateOf<String?>(null) }
    var showKeyboard by remember { mutableStateOf(true) }
    val imeVisible = WindowInsets.isImeVisible
    val focusRequester = remember { FocusRequester() }

    val activeTab = tabs.firstOrNull { it.id == activeTabId } ?: tabs.firstOrNull()
    val termBg = if (theme.terminalGlassBackdrop) {
        Color(theme.terminalTheme.bgArgb).copy(alpha = 0.78f)
    } else {
        Color(theme.terminalTheme.bgArgb)
    }
    val termFg = Color(theme.terminalTheme.fgArgb)

    Column(
        modifier = modifier
            .fillMaxSize()
            .statusBarsPadding()
            .imePadding()
            .padding(bottom = if (imeVisible) 0.dp else bottomNavPadding)
    ) {
        Row(
            verticalAlignment = Alignment.CenterVertically,
            modifier = Modifier
                .fillMaxWidth()
                .padding(horizontal = 12.dp, vertical = 8.dp)
        ) {
            Row(
                horizontalArrangement = Arrangement.spacedBy(8.dp),
                modifier = Modifier
                    .weight(1f)
                    .horizontalScroll(rememberScrollState())
            ) {
                tabs.forEach { tab ->
                    val selected = tab.id == activeTab?.id
                    val dotColor = when (tab.state) {
                        TabConnState.CONNECTED -> Color(0xFF10B981)
                        TabConnState.CONNECTING -> Color(0xFFF59E0B)
                        TabConnState.ERROR -> scheme.error
                        TabConnState.DISCONNECTED -> scheme.outline
                    }
                    LiquidGlassPill(
                        elevatedChrome = selected,
                        tintAlpha = if (selected) 0.78f else 0.48f,
                        modifier = Modifier.clickable { sshManager.selectTab(tab.id) }
                    ) {
                        Row(
                            verticalAlignment = Alignment.CenterVertically,
                            modifier = Modifier.padding(horizontal = 12.dp, vertical = 8.dp)
                        ) {
                            Box(
                                modifier = Modifier
                                    .size(7.dp)
                                    .clip(CircleShape)
                                    .background(dotColor)
                            )
                            Spacer(Modifier.width(7.dp))
                            Text(
                                text = tab.title,
                                style = MaterialTheme.typography.labelLarge.copy(
                                    fontWeight = if (selected) FontWeight.SemiBold else FontWeight.Medium
                                ),
                                color = if (selected) scheme.onSurface else scheme.onSurfaceVariant
                            )
                            if (tab.kind == TabKind.SSH) {
                                Spacer(Modifier.width(4.dp))
                                Icon(
                                    imageVector = Icons.Rounded.Close,
                                    contentDescription = "Close tab",
                                    tint = scheme.onSurfaceVariant,
                                    modifier = Modifier
                                        .size(16.dp)
                                        .clickable { sshManager.closeTab(tab.id) }
                                )
                            }
                        }
                    }
                }
            }

            Spacer(Modifier.width(6.dp))
            LiquidGlassPill(elevatedChrome = true) {
                Row(verticalAlignment = Alignment.CenterVertically) {
                    IconButton(
                        onClick = { sshManager.openSshTab() },
                        modifier = Modifier.size(36.dp)
                    ) {
                        Icon(Icons.Rounded.Add, contentDescription = "New SSH tab", modifier = Modifier.size(19.dp))
                    }
                    IconButton(
                        onClick = {
                            if (activeTab != null) {
                                sshManager.reconnectTab(activeTab.id, activeSession)
                            }
                        },
                        modifier = Modifier.size(36.dp)
                    ) {
                        Icon(Icons.Rounded.Refresh, contentDescription = "Reconnect", modifier = Modifier.size(18.dp))
                    }
                    IconButton(
                        onClick = { showAuthDialog = true },
                        modifier = Modifier.size(36.dp)
                    ) {
                        Icon(Icons.Rounded.Key, contentDescription = "SSH Key & Auth", modifier = Modifier.size(18.dp))
                    }
                }
            }
        }

        if (activeTab != null) {
            Box(
                modifier = Modifier
                    .weight(1f)
                    .fillMaxWidth()
                    .padding(horizontal = 10.dp)
                    .clip(RoundedCornerShape(20.dp))
                    .background(termBg)
            ) {
                Terminal(
                    terminalEmulator = activeTab.emulator,
                    modifier = Modifier.fillMaxSize().padding(4.dp),
                    initialFontSize = theme.terminalFontSp.sp,
                    minFontSize = 9.sp,
                    maxFontSize = 24.sp,
                    backgroundColor = termBg,
                    foregroundColor = termFg,
                    keyboardEnabled = true,
                    showSoftKeyboard = showKeyboard,
                    focusRequester = focusRequester,
                    onTerminalTap = {
                        showKeyboard = true
                        try { focusRequester.requestFocus() } catch (_: Throwable) {}
                        keyboardController?.show()
                    },
                    onImeVisibilityChanged = { visible ->
                        if (visible) showKeyboard = true
                    },
                    onPasteRequest = {
                        val cm = context.getSystemService(Context.CLIPBOARD_SERVICE) as? ClipboardManager
                        val clip = cm?.primaryClip?.getItemAt(0)?.coerceToText(context)?.toString()
                        if (!clip.isNullOrEmpty()) {
                            sshManager.sendText(activeTab.id, clip)
                        }
                    }
                )
            }
        } else {
            Box(modifier = Modifier.weight(1f).fillMaxWidth(), contentAlignment = Alignment.Center) {
                Text("No active session", color = scheme.onSurfaceVariant)
            }
        }

        LiquidGlassSurface(
            shape = RoundedCornerShape(18.dp),
            elevatedChrome = true,
            modifier = Modifier
                .fillMaxWidth()
                .padding(horizontal = 10.dp, vertical = 8.dp)
        ) {
            Row(
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.spacedBy(6.dp),
                modifier = Modifier
                    .fillMaxWidth()
                    .horizontalScroll(rememberScrollState())
                    .padding(horizontal = 8.dp, vertical = 6.dp)
            ) {
                val tabId = activeTab?.id
                fun emitKey(raw: ByteArray) {
                    if (tabId == null) return
                    sshManager.sendBytes(tabId, raw)
                }
                fun emitLetter(ch: Char) {
                    if (tabId == null) return
                    val out = when {
                        ctrlSticky -> byteArrayOf((ch.uppercaseChar().code and 0x1f).toByte())
                        altSticky -> byteArrayOf(0x1b, ch.code.toByte())
                        else -> ch.toString().toByteArray(Charsets.UTF_8)
                    }
                    ctrlSticky = false
                    altSticky = false
                    sshManager.sendBytes(tabId, out)
                }

                ExtraKeyChip("ESC") { emitKey(byteArrayOf(0x1b)) }
                ExtraKeyChip("TAB") { emitKey(byteArrayOf(0x09)) }
                ExtraKeyChip("CTRL", active = ctrlSticky) { ctrlSticky = !ctrlSticky }
                ExtraKeyChip("ALT", active = altSticky) { altSticky = !altSticky }
                ExtraKeyChip("C-c") { emitKey(byteArrayOf(0x03)) }
                ExtraKeyChip("C-d") { emitKey(byteArrayOf(0x04)) }
                ExtraKeyChip("C-z") { emitKey(byteArrayOf(0x1a)) }
                ExtraKeyChip("↑") { emitKey("\u001b[A".toByteArray()) }
                ExtraKeyChip("↓") { emitKey("\u001b[B".toByteArray()) }
                ExtraKeyChip("←") { emitKey("\u001b[D".toByteArray()) }
                ExtraKeyChip("→") { emitKey("\u001b[C".toByteArray()) }
                ExtraKeyChip("HOME") { emitKey("\u001b[H".toByteArray()) }
                ExtraKeyChip("END") { emitKey("\u001b[F".toByteArray()) }
                ExtraKeyChip("PGUP") { emitKey("\u001b[5~".toByteArray()) }
                ExtraKeyChip("PGDN") { emitKey("\u001b[6~".toByteArray()) }
                ExtraKeyChip("/") { emitLetter('/') }
                ExtraKeyChip("|") { emitLetter('|') }
                ExtraKeyChip("-") { emitLetter('-') }
                IconButton(
                    onClick = {
                        if (tabId != null) {
                            val cm = context.getSystemService(Context.CLIPBOARD_SERVICE) as? ClipboardManager
                            val clip = cm?.primaryClip?.getItemAt(0)?.coerceToText(context)?.toString()
                            if (!clip.isNullOrEmpty()) sshManager.sendText(tabId, clip)
                        }
                    },
                    modifier = Modifier.size(30.dp)
                ) {
                    Icon(Icons.Rounded.ContentPaste, contentDescription = "Paste", modifier = Modifier.size(16.dp))
                }
                IconButton(
                    onClick = {
                        showKeyboard = !showKeyboard
                        if (showKeyboard) {
                            try { focusRequester.requestFocus() } catch (_: Throwable) {}
                            keyboardController?.show()
                        } else {
                            keyboardController?.hide()
                        }
                    },
                    modifier = Modifier.size(30.dp)
                ) {
                    Icon(
                        Icons.Rounded.Keyboard,
                        contentDescription = "Toggle Keyboard",
                        tint = if (showKeyboard) scheme.primary else scheme.onSurface,
                        modifier = Modifier.size(17.dp)
                    )
                }
                IconButton(
                    onClick = { showSnippets = true },
                    modifier = Modifier.size(30.dp)
                ) {
                    Icon(Icons.Rounded.Bolt, contentDescription = "Snippets", modifier = Modifier.size(17.dp))
                }
            }
        }
    }

    if (showSnippets) {
        AlertDialog(
            onDismissRequest = { showSnippets = false },
            title = { Text("Quick Snippets") },
            text = {
                LazyColumn(
                    verticalArrangement = Arrangement.spacedBy(8.dp),
                    contentPadding = PaddingValues(vertical = 4.dp),
                    modifier = Modifier.height(260.dp)
                ) {
                    items(snippets) { s ->
                        Column(
                            modifier = Modifier
                                .fillMaxWidth()
                                .clip(RoundedCornerShape(12.dp))
                                .background(scheme.surfaceContainerHigh)
                                .clickable {
                                    activeTab?.let { sshManager.sendText(it.id, s.command + "\n") }
                                    showSnippets = false
                                }
                                .padding(12.dp)
                        ) {
                            Text(s.title, style = MaterialTheme.typography.titleMedium)
                            Text(
                                s.command,
                                style = MaterialTheme.typography.labelSmall,
                                color = scheme.onSurfaceVariant
                            )
                        }
                    }
                }
            },
            confirmButton = {
                TextButton(onClick = { showSnippets = false }) { Text("Close") }
            }
        )
    }

    if (showAuthDialog) {
        var pwdDraft by remember { mutableStateOf(savedPassword) }
        AlertDialog(
            onDismissRequest = { showAuthDialog = false },
            title = { Text("SSH Key & Password") },
            text = {
                Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
                    Text(
                        "Auto-inject ArchNPU's Ed25519 key into guest /root/.ssh/authorized_keys via serial console, or set a fallback root password.",
                        style = MaterialTheme.typography.bodyMedium
                    )
                    OutlinedTextField(
                        value = pwdDraft,
                        onValueChange = { pwdDraft = it },
                        label = { Text("Fallback root password") },
                        singleLine = true,
                        modifier = Modifier.fillMaxWidth()
                    )
                    if (authStatusMsg != null) {
                        Text(
                            authStatusMsg!!,
                            style = MaterialTheme.typography.labelMedium,
                            color = scheme.primary
                        )
                    }
                }
            },
            dismissButton = {
                TextButton(
                    enabled = activeSession != null,
                    onClick = {
                        val sess = activeSession ?: return@TextButton
                        scope.launch {
                            authStatusMsg = "Injecting Ed25519 key via serial..."
                            val r = sshManager.provisionKeyViaSerial(sess)
                            authStatusMsg = r.fold(
                                onSuccess = { "Ed25519 key injected into /root/.ssh/authorized_keys" },
                                onFailure = { "Inject failed: ${it.message}" }
                            )
                        }
                    }
                ) {
                    Text("Inject Key via Serial")
                }
            },
            confirmButton = {
                TextButton(onClick = {
                    onSavePassword(pwdDraft)
                    showAuthDialog = false
                }) {
                    Text("Save")
                }
            }
        )
    }
}

@Composable
private fun ExtraKeyChip(
    label: String,
    active: Boolean = false,
    onClick: () -> Unit
) {
    val scheme = MaterialTheme.colorScheme
    Box(
        contentAlignment = Alignment.Center,
        modifier = Modifier
            .clip(RoundedCornerShape(10.dp))
            .background(
                if (active) scheme.primary else scheme.surfaceContainerHighest.copy(alpha = 0.72f)
            )
            .clickable(onClick = onClick)
            .padding(horizontal = 10.dp, vertical = 6.dp)
    ) {
        Text(
            text = label,
            style = MaterialTheme.typography.labelMedium.copy(fontWeight = FontWeight.SemiBold),
            color = if (active) scheme.onPrimary else scheme.onSurface
        )
    }
}
