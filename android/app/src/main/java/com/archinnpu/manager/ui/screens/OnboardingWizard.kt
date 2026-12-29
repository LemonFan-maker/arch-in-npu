package com.archinnpu.manager.ui.screens

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.rounded.CheckCircle
import androidx.compose.material.icons.rounded.ErrorOutline
import androidx.compose.material3.Button
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.unit.dp
import com.archinnpu.manager.AppContainer
import com.archinnpu.manager.core.model.VmConfig
import com.archinnpu.manager.core.root.shellQuote
import com.archinnpu.manager.ui.components.LiquidGlassSurface
import kotlinx.coroutines.launch

@Composable
fun OnboardingWizard(
    container: AppContainer,
    vmConfig: VmConfig,
    onFinish: () -> Unit,
    modifier: Modifier = Modifier
) {
    val scope = rememberCoroutineScope()
    val scheme = MaterialTheme.colorScheme

    var rootOk by remember { mutableStateOf(false) }
    var runtimeOk by remember { mutableStateOf(false) }
    var diskOk by remember { mutableStateOf(false) }
    var checkNote by remember { mutableStateOf("Checking KernelSU root and bundled runtime...") }

    suspend fun runChecks() {
        checkNote = "Checking KernelSU root..."
        rootOk = container.vmController.refreshRootStatus()
        runtimeOk = container.extractor.ensureExtracted().isSuccess
        diskOk = if (rootOk) {
            container.shell.exec("[ -f ${shellQuote(vmConfig.diskPath)} ]").isSuccess
        } else false
        checkNote = when {
            !rootOk -> "Grant root to ArchNPU in KernelSU / Magisk Manager"
            !diskOk -> "Disk image not found at ${vmConfig.diskPath}; import or download in System tab"
            else -> "MT6989 runtime and Arch Linux image ready"
        }
    }

    LaunchedEffect(Unit) { runChecks() }

    Box(
        contentAlignment = Alignment.Center,
        modifier = modifier.fillMaxSize().statusBarsPadding().padding(18.dp)
    ) {
        LiquidGlassSurface(
            shape = RoundedCornerShape(28.dp),
            elevatedChrome = true,
            modifier = Modifier.fillMaxWidth()
        ) {
            Column(
                verticalArrangement = Arrangement.spacedBy(14.dp),
                modifier = Modifier.fillMaxWidth().padding(22.dp)
            ) {
                Text("Welcome to ArchNPU", style = MaterialTheme.typography.headlineMedium)
                Text(
                    "Manage your MT6989 MVPU 2.5 + MDLA 5.1 Arch Linux hypervisor with live telemetry, SSH2 terminal, and Liquid Glass UI.",
                    style = MaterialTheme.typography.bodyMedium,
                    color = scheme.onSurfaceVariant
                )

                Spacer(Modifier.height(4.dp))
                CheckRow("KernelSU / Magisk Root Access", rootOk)
                CheckRow("Bundled mvpu_arch + RV64 Kernel", runtimeOk)
                CheckRow("Arch F2FS Image (${vmConfig.diskPath.substringAfterLast('/')})", diskOk)

                Text(
                    text = checkNote,
                    style = MaterialTheme.typography.labelMedium,
                    color = if (rootOk && runtimeOk) scheme.primary else scheme.error
                )

                Row(horizontalArrangement = Arrangement.spacedBy(10.dp), modifier = Modifier.fillMaxWidth()) {
                    OutlinedButton(
                        onClick = { scope.launch { runChecks() } },
                        modifier = Modifier.weight(1f)
                    ) {
                        Text("Re-check")
                    }
                    Button(
                        onClick = onFinish,
                        modifier = Modifier.weight(1f)
                    ) {
                        Text("Enter Dashboard")
                    }
                }
            }
        }
    }
}

@Composable
private fun CheckRow(label: String, ok: Boolean) {
    Row(verticalAlignment = Alignment.CenterVertically) {
        Icon(
            imageVector = if (ok) Icons.Rounded.CheckCircle else Icons.Rounded.ErrorOutline,
            contentDescription = null,
            tint = if (ok) Color(0xFF10B981) else MaterialTheme.colorScheme.error,
            modifier = Modifier.size(20.dp)
        )
        Spacer(Modifier.width(10.dp))
        Text(label, style = MaterialTheme.typography.bodyMedium)
    }
}
