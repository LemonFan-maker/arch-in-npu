package com.archinnpu.manager.ui.screens

import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.core.RepeatMode
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.infiniteRepeatable
import androidx.compose.animation.core.rememberInfiniteTransition
import androidx.compose.animation.core.tween
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.horizontalScroll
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
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.rounded.Bolt
import androidx.compose.material.icons.rounded.Memory
import androidx.compose.material.icons.rounded.PlayArrow
import androidx.compose.material.icons.rounded.PowerSettingsNew
import androidx.compose.material.icons.rounded.Refresh
import androidx.compose.material.icons.rounded.Speed
import androidx.compose.material.icons.rounded.Stop
import androidx.compose.material.icons.rounded.Thermostat
import androidx.compose.material.icons.rounded.Wifi
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import com.archinnpu.manager.core.model.GuestStats
import com.archinnpu.manager.core.model.PerfProfile
import com.archinnpu.manager.core.model.SnippetItem
import com.archinnpu.manager.core.model.VmConfig
import com.archinnpu.manager.core.model.VmState
import com.archinnpu.manager.core.ssh.GuestProbe
import com.archinnpu.manager.core.vm.VmController
import com.archinnpu.manager.ui.components.AnimatedMetricText
import com.archinnpu.manager.ui.components.CacheRingGauge
import com.archinnpu.manager.ui.components.GlassSegmentedCapsule
import com.archinnpu.manager.ui.components.LiquidGlassPill
import com.archinnpu.manager.ui.components.LiquidGlassSurface
import com.archinnpu.manager.ui.components.MipsWaveformChart
import com.archinnpu.manager.ui.components.NpuVsHostRatioBar
import com.archinnpu.manager.ui.components.SpringPressable
import kotlinx.coroutines.delay

@Composable
fun DashboardScreen(
    vmController: VmController,
    guestProbe: GuestProbe,
    vmConfig: VmConfig,
    snippets: List<SnippetItem>,
    onStartVm: () -> Unit,
    onStopVm: () -> Unit,
    onForceStopVm: () -> Unit,
    onSelectProfile: (PerfProfile) -> Unit,
    onRefreshNet: () -> Unit,
    onRunSnippet: (SnippetItem) -> Unit,
    bottomNavPadding: Dp,
    modifier: Modifier = Modifier
) {
    val state by vmController.state.collectAsState()
    val stats by vmController.latestTelemetry.collectAsState()
    val mipsHistory by vmController.mipsHistory.collectAsState()
    val thermal by vmController.thermal.collectAsState()
    val netStatus by vmController.netStatus.collectAsState()
    val lastError by vmController.lastError.collectAsState()
    val forceStopAvail by vmController.forceStopAvailable.collectAsState()
    val rootGranted by vmController.rootGranted.collectAsState()

    var guestStats by remember { mutableStateOf(GuestStats()) }
    LaunchedEffect(state) {
        if (state != VmState.RUNNING) {
            guestStats = GuestStats()
            return@LaunchedEffect
        }
        delay(2500L)
        while (state == VmState.RUNNING) {
            guestStats = guestProbe.sample()
            delay(3500L)
        }
    }

    val scheme = MaterialTheme.colorScheme
    val statusColor by animateColorAsState(
        targetValue = when (state) {
            VmState.RUNNING -> Color(0xFF10B981)
            VmState.STARTING, VmState.STOPPING -> Color(0xFFF59E0B)
            VmState.ERROR -> scheme.error
            VmState.STOPPED -> scheme.outline
        },
        label = "status_col"
    )
    val pulse = rememberInfiniteTransition(label = "pulse").animateFloat(
        initialValue = 0.45f,
        targetValue = 1f,
        animationSpec = infiniteRepeatable(tween(900), RepeatMode.Reverse),
        label = "pulse_alpha"
    )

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
            Row(
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.SpaceBetween,
                modifier = Modifier.fillMaxWidth().padding(horizontal = 4.dp)
            ) {
                Column {
                    Text(
                        text = "ArchNPU",
                        style = MaterialTheme.typography.headlineMedium,
                        color = scheme.onSurface
                    )
                    Text(
                        text = if (rootGranted) "MT6989 MVPU 2.5 + MDLA 5.1" else "Root permission required",
                        style = MaterialTheme.typography.labelMedium,
                        color = if (rootGranted) scheme.onSurfaceVariant else scheme.error
                    )
                }
                LiquidGlassPill(elevatedChrome = false) {
                    Row(
                        verticalAlignment = Alignment.CenterVertically,
                        modifier = Modifier.padding(horizontal = 12.dp, vertical = 6.dp)
                    ) {
                        Box(
                            modifier = Modifier
                                .size(8.dp)
                                .clip(CircleShape)
                                .background(
                                    statusColor.copy(
                                        alpha = if (state == VmState.RUNNING || state == VmState.STARTING) pulse.value else 1f
                                    )
                                )
                        )
                        Spacer(Modifier.width(7.dp))
                        Text(
                            text = state.label,
                            style = MaterialTheme.typography.labelLarge,
                            color = scheme.onSurface
                        )
                    }
                }
            }
        }

        item {
            LiquidGlassSurface(
                shape = RoundedCornerShape(26.dp),
                elevatedChrome = true,
                modifier = Modifier.fillMaxWidth()
            ) {
                Column(
                    verticalArrangement = Arrangement.spacedBy(14.dp),
                    modifier = Modifier.fillMaxWidth().padding(18.dp)
                ) {
                    Row(
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.SpaceBetween,
                        modifier = Modifier.fillMaxWidth()
                    ) {
                        Column {
                            Text(
                                text = "LIVE THROUGHPUT",
                                style = MaterialTheme.typography.labelSmall,
                                color = scheme.onSurfaceVariant
                            )
                            Row(verticalAlignment = Alignment.Bottom) {
                                AnimatedMetricText(
                                    value = "%.2f".format(stats?.mipsInst ?: 0.0),
                                    style = MaterialTheme.typography.displaySmall,
                                    color = scheme.onSurface
                                )
                                Spacer(Modifier.width(6.dp))
                                Text(
                                    text = "MIPS",
                                    style = MaterialTheme.typography.titleMedium,
                                    color = scheme.primary,
                                    modifier = Modifier.padding(bottom = 4.dp)
                                )
                            }
                            Text(
                                text = "Avg ${"%.2f".format(stats?.mipsAvg ?: 0.0)} MIPS · Wall ${"%.0f".format(stats?.wallS ?: 0.0)}s",
                                style = MaterialTheme.typography.labelMedium.copy(fontFeatureSettings = "tnum"),
                                color = scheme.onSurfaceVariant
                            )
                        }

                        SpringPressable(
                            onClick = {
                                when (state) {
                                    VmState.STOPPED, VmState.ERROR -> onStartVm()
                                    VmState.RUNNING -> onStopVm()
                                    else -> Unit
                                }
                            },
                            enabled = state != VmState.STARTING && state != VmState.STOPPING
                        ) {
                            Box(
                                contentAlignment = Alignment.Center,
                                modifier = Modifier
                                    .size(62.dp)
                                    .clip(CircleShape)
                                    .background(
                                        if (state == VmState.RUNNING) scheme.errorContainer else scheme.primary
                                    )
                            ) {
                                Icon(
                                    imageVector = when (state) {
                                        VmState.RUNNING -> Icons.Rounded.PowerSettingsNew
                                        VmState.STARTING, VmState.STOPPING -> Icons.Rounded.Stop
                                        else -> Icons.Rounded.PlayArrow
                                    },
                                    contentDescription = "Toggle VM",
                                    tint = if (state == VmState.RUNNING) scheme.onErrorContainer else scheme.onPrimary,
                                    modifier = Modifier.size(30.dp)
                                )
                            }
                        }
                    }

                    Row(
                        horizontalArrangement = Arrangement.spacedBy(8.dp),
                        modifier = Modifier.fillMaxWidth()
                    ) {
                        val cores = stats?.cores ?: 0
                        CoreBadge("C0", (cores and 1) != 0, scheme.primary)
                        CoreBadge("C1", (cores and 2) != 0, scheme.secondary)
                        CoreBadge("SMP-${stats?.smp ?: vmConfig.smp}", state == VmState.RUNNING, scheme.tertiary)
                        CoreBadge("MDLA ${stats?.mdlaCalls ?: 0}", (stats?.mdlaEn ?: vmConfig.mdla), scheme.primary)
                    }

                    if (forceStopAvail) {
                        Row(
                            verticalAlignment = Alignment.CenterVertically,
                            horizontalArrangement = Arrangement.SpaceBetween,
                            modifier = Modifier
                                .fillMaxWidth()
                                .clip(RoundedCornerShape(14.dp))
                                .background(scheme.errorContainer.copy(alpha = 0.8f))
                                .padding(horizontal = 12.dp, vertical = 8.dp)
                        ) {
                            Text(
                                text = "Graceful stop timed out",
                                style = MaterialTheme.typography.labelLarge,
                                color = scheme.onErrorContainer
                            )
                            Text(
                                text = "Force Stop",
                                style = MaterialTheme.typography.labelLarge.copy(fontWeight = FontWeight.Bold),
                                color = scheme.error,
                                modifier = Modifier
                                    .clip(CircleShape)
                                    .background(scheme.surface)
                                    .clickable { onForceStopVm() }
                                    .padding(horizontal = 12.dp, vertical = 5.dp)
                            )
                        }
                    }

                    if (!lastError.isNullOrBlank()) {
                        Text(
                            text = lastError!!,
                            style = MaterialTheme.typography.labelMedium,
                            color = scheme.error
                        )
                    }
                }
            }
        }

        item {
            val profiles = PerfProfile.entries
            GlassSegmentedCapsule(
                items = profiles,
                selectedIndex = profiles.indexOf(vmConfig.profile).coerceAtLeast(0),
                labelOf = { it.label },
                onSelect = { onSelectProfile(profiles[it]) },
                modifier = Modifier.fillMaxWidth()
            )
        }

        item {
            LiquidGlassSurface(
                shape = RoundedCornerShape(24.dp),
                modifier = Modifier.fillMaxWidth()
            ) {
                Column(
                    verticalArrangement = Arrangement.spacedBy(10.dp),
                    modifier = Modifier.fillMaxWidth().padding(16.dp)
                ) {
                    Row(
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.SpaceBetween,
                        modifier = Modifier.fillMaxWidth()
                    ) {
                        Row(verticalAlignment = Alignment.CenterVertically) {
                            Icon(Icons.Rounded.Speed, null, tint = scheme.primary, modifier = Modifier.size(18.dp))
                            Spacer(Modifier.width(6.dp))
                            Text("MIPS Waveform (60s)", style = MaterialTheme.typography.titleMedium)
                        }
                        Text(
                            text = "Peak ${"%.1f".format(mipsHistory.maxOrNull() ?: 0f)}",
                            style = MaterialTheme.typography.labelMedium.copy(fontFeatureSettings = "tnum"),
                            color = scheme.onSurfaceVariant
                        )
                    }
                    MipsWaveformChart(
                        samples = mipsHistory,
                        accentColor = scheme.primary,
                        modifier = Modifier.fillMaxWidth().height(112.dp)
                    )
                    NpuVsHostRatioBar(
                        npuPct = (stats?.npuUtilPct ?: 0.0).toFloat(),
                        hostPct = (stats?.hostCpuPct ?: 0.0).toFloat()
                    )
                }
            }
        }

        item {
            Row(
                horizontalArrangement = Arrangement.spacedBy(12.dp),
                modifier = Modifier.fillMaxWidth()
            ) {
                LiquidGlassSurface(
                    shape = RoundedCornerShape(22.dp),
                    modifier = Modifier.weight(1f)
                ) {
                    Column(
                        verticalArrangement = Arrangement.spacedBy(6.dp),
                        modifier = Modifier.padding(14.dp)
                    ) {
                        Row(verticalAlignment = Alignment.CenterVertically) {
                            Icon(Icons.Rounded.Bolt, null, tint = scheme.primary, modifier = Modifier.size(17.dp))
                            Spacer(Modifier.width(5.dp))
                            Text("JIT Engine", style = MaterialTheme.typography.titleMedium)
                        }
                        AnimatedMetricText(
                            value = "${"%.1f".format(stats?.jitPct ?: 0.0)}%",
                            style = MaterialTheme.typography.headlineMedium,
                            color = scheme.primary
                        )
                        MetricLine("Blocks", "${stats?.jitBlocks ?: 0}")
                        MetricLine("Code", "${(stats?.jitCodeB ?: 0) / 1024} KB")
                        MetricLine("Solo / WF", "${stats?.solo ?: 0} / ${stats?.jitWf ?: 0}")
                    }
                }

                LiquidGlassSurface(
                    shape = RoundedCornerShape(22.dp),
                    modifier = Modifier.weight(1f)
                ) {
                    Column(
                        verticalArrangement = Arrangement.spacedBy(6.dp),
                        modifier = Modifier.padding(14.dp)
                    ) {
                        Row(verticalAlignment = Alignment.CenterVertically) {
                            Icon(Icons.Rounded.Thermostat, null, tint = scheme.tertiary, modifier = Modifier.size(17.dp))
                            Spacer(Modifier.width(5.dp))
                            Text("Thermal", style = MaterialTheme.typography.titleMedium)
                        }
                        val hot = thermal.peakC >= vmConfig.thermalGuardC
                        AnimatedMetricText(
                            value = if (thermal.apuC > 0f) "${"%.1f".format(thermal.apuC)}°C" else "--",
                            style = MaterialTheme.typography.headlineMedium,
                            color = if (hot) scheme.error else scheme.onSurface
                        )
                        MetricLine("CPU SoC", if (thermal.cpuC > 0f) "${"%.1f".format(thermal.cpuC)}°C" else "--")
                        MetricLine("Battery", if (thermal.batteryC > 0f) "${"%.1f".format(thermal.batteryC)}°C" else "--")
                        MetricLine("Guard", "${vmConfig.thermalGuardC}°C")
                    }
                }
            }
        }

        item {
            LiquidGlassSurface(
                shape = RoundedCornerShape(22.dp),
                modifier = Modifier.fillMaxWidth()
            ) {
                Column(
                    verticalArrangement = Arrangement.spacedBy(10.dp),
                    modifier = Modifier.fillMaxWidth().padding(16.dp)
                ) {
                    Row(
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.SpaceBetween,
                        modifier = Modifier.fillMaxWidth()
                    ) {
                        Row(verticalAlignment = Alignment.CenterVertically) {
                            Icon(Icons.Rounded.Memory, null, tint = scheme.secondary, modifier = Modifier.size(18.dp))
                            Spacer(Modifier.width(6.dp))
                            Text("Cache & Memory Subsystem", style = MaterialTheme.typography.titleMedium)
                        }
                        Text(
                            text = "WB ${stats?.wb ?: 0} · FM ${stats?.fmem ?: 0}",
                            style = MaterialTheme.typography.labelSmall.copy(fontFeatureSettings = "tnum"),
                            color = scheme.onSurfaceVariant
                        )
                    }
                    Row(
                        horizontalArrangement = Arrangement.SpaceEvenly,
                        modifier = Modifier.fillMaxWidth()
                    ) {
                        CacheRingGauge("L1 SIMD", (stats?.l1Pct ?: 0.0).toFloat(), scheme.primary)
                        CacheRingGauge("VLM L2", (stats?.l2Pct ?: 0.0).toFloat(), scheme.secondary)
                        CacheRingGauge("Sv39 TLB", (stats?.tlbPct ?: 0.0).toFloat(), scheme.tertiary)
                    }
                }
            }
        }

        item {
            LiquidGlassSurface(
                shape = RoundedCornerShape(22.dp),
                modifier = Modifier.fillMaxWidth()
            ) {
                Column(
                    verticalArrangement = Arrangement.spacedBy(8.dp),
                    modifier = Modifier.fillMaxWidth().padding(16.dp)
                ) {
                    Row(
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.SpaceBetween,
                        modifier = Modifier.fillMaxWidth()
                    ) {
                        Row(verticalAlignment = Alignment.CenterVertically) {
                            Icon(Icons.Rounded.Wifi, null, tint = scheme.primary, modifier = Modifier.size(18.dp))
                            Spacer(Modifier.width(6.dp))
                            Text("Network & VirtIO I/O", style = MaterialTheme.typography.titleMedium)
                        }
                        IconButton(onClick = onRefreshNet, modifier = Modifier.size(32.dp)) {
                            Icon(Icons.Rounded.Refresh, contentDescription = "Refresh NAT", modifier = Modifier.size(18.dp))
                        }
                    }
                    Row(
                        horizontalArrangement = Arrangement.SpaceBetween,
                        modifier = Modifier.fillMaxWidth()
                    ) {
                        MetricLine("Guest IP", "172.29.0.2")
                        MetricLine("Uplink", netStatus)
                    }
                    Row(
                        horizontalArrangement = Arrangement.SpaceBetween,
                        modifier = Modifier.fillMaxWidth()
                    ) {
                        MetricLine("Disk R/W", "${stats?.blkR ?: 0} / ${stats?.blkW ?: 0}")
                        MetricLine("Net TX/RX", "${stats?.netTx ?: 0} / ${stats?.netRx ?: 0}")
                    }
                }
            }
        }

        if (state == VmState.RUNNING) {
            item {
                LiquidGlassSurface(
                    shape = RoundedCornerShape(22.dp),
                    modifier = Modifier.fillMaxWidth()
                ) {
                    Column(
                        verticalArrangement = Arrangement.spacedBy(8.dp),
                        modifier = Modifier.fillMaxWidth().padding(16.dp)
                    ) {
                        Row(
                            horizontalArrangement = Arrangement.SpaceBetween,
                            modifier = Modifier.fillMaxWidth()
                        ) {
                            Text("Guest Arch Linux", style = MaterialTheme.typography.titleMedium)
                            Text(
                                text = if (guestStats.sshReachable) "Load ${guestStats.loadAvg}" else "Waiting SSH...",
                                style = MaterialTheme.typography.labelMedium,
                                color = scheme.onSurfaceVariant
                            )
                        }
                        val memFrac = if (guestStats.memTotalMb > 0) {
                            (guestStats.memUsedMb.toFloat() / guestStats.memTotalMb).coerceIn(0f, 1f)
                        } else 0f
                        MetricLine("RAM", "${guestStats.memUsedMb} / ${guestStats.memTotalMb} MB")
                        LinearProgressIndicator(
                            progress = { memFrac },
                            modifier = Modifier.fillMaxWidth().height(6.dp).clip(CircleShape)
                        )
                        MetricLine("F2FS /", "${guestStats.diskUsed} / ${guestStats.diskTotal} (${guestStats.diskPct}%)")
                        LinearProgressIndicator(
                            progress = { (guestStats.diskPct / 100f).coerceIn(0f, 1f) },
                            color = scheme.secondary,
                            modifier = Modifier.fillMaxWidth().height(6.dp).clip(CircleShape)
                        )
                        if (guestStats.topProcs.isNotEmpty()) {
                            Text(
                                text = guestStats.topProcs.take(4).joinToString("  |  "),
                                style = MaterialTheme.typography.labelSmall,
                                color = scheme.onSurfaceVariant,
                                maxLines = 2,
                                overflow = TextOverflow.Ellipsis
                            )
                        }
                    }
                }
            }
        }

        item {
            Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                Text(
                    text = "Quick Actions",
                    style = MaterialTheme.typography.titleMedium,
                    modifier = Modifier.padding(horizontal = 4.dp)
                )
                Row(
                    horizontalArrangement = Arrangement.spacedBy(8.dp),
                    modifier = Modifier
                        .fillMaxWidth()
                        .horizontalScroll(rememberScrollState())
                ) {
                    snippets.forEach { snippet ->
                        LiquidGlassPill(
                            elevatedChrome = false,
                            modifier = Modifier.clickable { onRunSnippet(snippet) }
                        ) {
                            Text(
                                text = snippet.title,
                                style = MaterialTheme.typography.labelLarge,
                                color = scheme.onSurface,
                                modifier = Modifier.padding(horizontal = 14.dp, vertical = 9.dp)
                            )
                        }
                    }
                }
            }
        }
    }
}

@Composable
private fun CoreBadge(label: String, active: Boolean, color: Color) {
    val scheme = MaterialTheme.colorScheme
    Box(
        modifier = Modifier
            .clip(CircleShape)
            .background(if (active) color.copy(alpha = 0.22f) else scheme.surfaceVariant.copy(alpha = 0.45f))
            .padding(horizontal = 10.dp, vertical = 4.dp)
    ) {
        Text(
            text = label,
            style = MaterialTheme.typography.labelSmall.copy(
                fontWeight = FontWeight.SemiBold,
                fontFeatureSettings = "tnum"
            ),
            color = if (active) color else scheme.onSurfaceVariant
        )
    }
}

@Composable
private fun MetricLine(label: String, value: String) {
    val scheme = MaterialTheme.colorScheme
    Row(
        horizontalArrangement = Arrangement.SpaceBetween,
        modifier = Modifier.fillMaxWidth()
    ) {
        Text(label, style = MaterialTheme.typography.labelMedium, color = scheme.onSurfaceVariant)
        Spacer(Modifier.width(8.dp))
        Text(
            text = value,
            style = MaterialTheme.typography.labelMedium.copy(
                fontWeight = FontWeight.Medium,
                fontFeatureSettings = "tnum"
            ),
            color = scheme.onSurface,
            maxLines = 1,
            overflow = TextOverflow.Ellipsis
        )
    }
}
