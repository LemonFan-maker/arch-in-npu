package com.archinnpu.manager.ui.screens

import android.content.Intent
import android.net.Uri
import android.provider.Settings
import androidx.compose.foundation.background
import androidx.compose.foundation.border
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
import androidx.compose.material.icons.rounded.Check
import androidx.compose.material.icons.rounded.ColorLens
import androidx.compose.material.icons.rounded.Palette
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.FilterChip
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Slider
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import com.archinnpu.manager.core.model.VmConfig
import com.archinnpu.manager.ui.components.GlassSegmentedCapsule
import com.archinnpu.manager.ui.components.LiquidGlassSurface
import com.archinnpu.manager.ui.theme.ThemeSwatches
import com.archinnpu.manager.ui.theme.SchemeVariant
import com.archinnpu.manager.ui.theme.TerminalTheme
import com.archinnpu.manager.ui.theme.ThemeConfig
import com.archinnpu.manager.ui.theme.ThemeMode
import kotlin.math.roundToInt

@Composable
fun SettingsThemeScreen(
    themeConfig: ThemeConfig,
    vmConfig: VmConfig,
    hudEnabled: Boolean,
    onUpdateTheme: (ThemeConfig) -> Unit,
    onUpdateVmConfig: (VmConfig) -> Unit,
    onToggleHud: (Boolean) -> Unit,
    onShowWizard: () -> Unit,
    onReplayLockRing: () -> Unit = {},
    bottomNavPadding: Dp,
    modifier: Modifier = Modifier
) {
    val context = LocalContext.current
    val scheme = MaterialTheme.colorScheme
    var showHexPicker by remember { mutableStateOf(false) }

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
                Text("Theme & Studio", style = MaterialTheme.typography.headlineMedium)
                Text(
                    text = "Dynamic Material 3 palette + AGSL Liquid Glass",
                    style = MaterialTheme.typography.labelMedium,
                    color = scheme.onSurfaceVariant
                )
            }
        }

        item {
            LiquidGlassSurface(
                shape = RoundedCornerShape(24.dp),
                elevatedChrome = true,
                modifier = Modifier.fillMaxWidth()
            ) {
                Row(
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.SpaceBetween,
                    modifier = Modifier.fillMaxWidth().padding(18.dp)
                ) {
                    Column(verticalArrangement = Arrangement.spacedBy(4.dp)) {
                        Text("Live Preview", style = MaterialTheme.typography.labelSmall, color = scheme.primary)
                        Text("ArchNPU Liquid Glass", style = MaterialTheme.typography.titleLarge)
                        Text(
                            "${themeConfig.schemeVariant.label} · ${themeConfig.themeMode.name}",
                            style = MaterialTheme.typography.labelMedium,
                            color = scheme.onSurfaceVariant
                        )
                    }
                    Box(
                        contentAlignment = Alignment.Center,
                        modifier = Modifier
                            .size(48.dp)
                            .clip(CircleShape)
                            .background(scheme.primaryContainer)
                    ) {
                        Icon(Icons.Rounded.Palette, null, tint = scheme.onPrimaryContainer)
                    }
                }
            }
        }

        item {
            LiquidGlassSurface(shape = RoundedCornerShape(22.dp), modifier = Modifier.fillMaxWidth()) {
                Column(verticalArrangement = Arrangement.spacedBy(12.dp), modifier = Modifier.padding(16.dp)) {
                    Text("Appearance Mode", style = MaterialTheme.typography.titleMedium)
                    val modes = ThemeMode.entries
                    GlassSegmentedCapsule(
                        items = modes,
                        selectedIndex = modes.indexOf(themeConfig.themeMode).coerceAtLeast(0),
                        labelOf = { it.name.lowercase().replaceFirstChar { c -> c.uppercase() } },
                        onSelect = { onUpdateTheme(themeConfig.copy(themeMode = modes[it])) },
                        modifier = Modifier.fillMaxWidth()
                    )

                    SettingToggleRow("Pure Black (AMOLED)", "True #000000 background in Dark mode", themeConfig.pureBlack) {
                        onUpdateTheme(themeConfig.copy(pureBlack = it))
                    }
                    SettingToggleRow("Material You Wallpaper", "Use Android system dynamic palette", themeConfig.useDynamicColor) {
                        onUpdateTheme(themeConfig.copy(useDynamicColor = it))
                    }

                    Text("Seed Colors", style = MaterialTheme.typography.labelLarge)
                    Row(
                        horizontalArrangement = Arrangement.spacedBy(10.dp),
                        modifier = Modifier.fillMaxWidth().horizontalScroll(rememberScrollState())
                    ) {
                        ThemeSwatches.presets.forEach { sw ->
                            val selected = !themeConfig.useDynamicColor && themeConfig.seedColorArgb == sw.argb
                            Box(
                                contentAlignment = Alignment.Center,
                                modifier = Modifier
                                    .size(40.dp)
                                    .clip(CircleShape)
                                    .background(Color(sw.argb))
                                    .border(
                                        width = if (selected) 2.5.dp else 1.dp,
                                        color = if (selected) Color.White else Color.White.copy(alpha = 0.25f),
                                        shape = CircleShape
                                    )
                                    .clickable {
                                        onUpdateTheme(themeConfig.copy(seedColorArgb = sw.argb, useDynamicColor = false))
                                    }
                            ) {
                                if (selected) {
                                    Icon(Icons.Rounded.Check, null, tint = Color.White, modifier = Modifier.size(18.dp))
                                }
                            }
                        }
                        Box(
                            contentAlignment = Alignment.Center,
                            modifier = Modifier
                                .size(40.dp)
                                .clip(CircleShape)
                                .background(scheme.surfaceContainerHighest)
                                .clickable { showHexPicker = true }
                        ) {
                            Icon(Icons.Rounded.ColorLens, contentDescription = "Custom Hex", modifier = Modifier.size(20.dp))
                        }
                    }

                    Text("Palette Variant", style = MaterialTheme.typography.labelLarge)
                    Row(
                        horizontalArrangement = Arrangement.spacedBy(8.dp),
                        modifier = Modifier.fillMaxWidth().horizontalScroll(rememberScrollState())
                    ) {
                        SchemeVariant.entries.forEach { variant ->
                            FilterChip(
                                selected = themeConfig.schemeVariant == variant,
                                onClick = { onUpdateTheme(themeConfig.copy(schemeVariant = variant, useDynamicColor = false)) },
                                label = { Text(variant.label) }
                            )
                        }
                    }

                    Row(horizontalArrangement = Arrangement.SpaceBetween, modifier = Modifier.fillMaxWidth()) {
                        Text("Text Scale", style = MaterialTheme.typography.bodyMedium)
                        Text("${(themeConfig.textScale * 100).roundToInt()}%", style = MaterialTheme.typography.labelLarge)
                    }
                    Slider(
                        value = themeConfig.textScale,
                        onValueChange = { onUpdateTheme(themeConfig.copy(textScale = it)) },
                        valueRange = 0.85f..1.25f
                    )
                }
            }
        }

        item {
            LiquidGlassSurface(shape = RoundedCornerShape(22.dp), modifier = Modifier.fillMaxWidth()) {
                Column(verticalArrangement = Arrangement.spacedBy(10.dp), modifier = Modifier.padding(16.dp)) {
                    Text("Apple Liquid Glass Optics", style = MaterialTheme.typography.titleMedium)
                    SettingToggleRow("AGSL Real-Time Refraction", "SDF lens distortion + chromatic dispersion", themeConfig.liquidGlassEnabled) {
                        onUpdateTheme(themeConfig.copy(liquidGlassEnabled = it))
                    }
                    Row(horizontalArrangement = Arrangement.SpaceBetween, modifier = Modifier.fillMaxWidth()) {
                        Text("Lens Refraction", style = MaterialTheme.typography.bodyMedium)
                        Text("${(themeConfig.glassRefraction * 100).roundToInt()}%", style = MaterialTheme.typography.labelLarge)
                    }
                    Slider(
                        value = themeConfig.glassRefraction,
                        enabled = themeConfig.liquidGlassEnabled,
                        onValueChange = { onUpdateTheme(themeConfig.copy(glassRefraction = it)) },
                        valueRange = 0.0f..1.0f
                    )
                    Row(horizontalArrangement = Arrangement.SpaceBetween, modifier = Modifier.fillMaxWidth()) {
                        Text("Backdrop Blur", style = MaterialTheme.typography.bodyMedium)
                        Text("${themeConfig.glassBlurDp.roundToInt()} dp", style = MaterialTheme.typography.labelLarge)
                    }
                    Slider(
                        value = themeConfig.glassBlurDp,
                        enabled = themeConfig.liquidGlassEnabled,
                        onValueChange = { onUpdateTheme(themeConfig.copy(glassBlurDp = it)) },
                        valueRange = 4f..28f
                    )
                }
            }
        }

        item {
            LiquidGlassSurface(shape = RoundedCornerShape(22.dp), modifier = Modifier.fillMaxWidth()) {
                Column(verticalArrangement = Arrangement.spacedBy(10.dp), modifier = Modifier.padding(16.dp)) {
                    Text("Terminal Style", style = MaterialTheme.typography.titleMedium)
                    Row(
                        horizontalArrangement = Arrangement.spacedBy(8.dp),
                        modifier = Modifier.fillMaxWidth().horizontalScroll(rememberScrollState())
                    ) {
                        TerminalTheme.entries.forEach { tt ->
                            FilterChip(
                                selected = themeConfig.terminalTheme == tt,
                                onClick = { onUpdateTheme(themeConfig.copy(terminalTheme = tt)) },
                                label = { Text(tt.label) }
                            )
                        }
                    }
                    Row(horizontalArrangement = Arrangement.SpaceBetween, modifier = Modifier.fillMaxWidth()) {
                        Text("Terminal Font Size", style = MaterialTheme.typography.bodyMedium)
                        Text("${themeConfig.terminalFontSp.roundToInt()} sp", style = MaterialTheme.typography.labelLarge)
                    }
                    Slider(
                        value = themeConfig.terminalFontSp,
                        onValueChange = { onUpdateTheme(themeConfig.copy(terminalFontSp = it)) },
                        valueRange = 9f..22f
                    )
                    SettingToggleRow("Translucent Terminal Backdrop", "Subtle ambient bleed behind terminal", themeConfig.terminalGlassBackdrop) {
                        onUpdateTheme(themeConfig.copy(terminalGlassBackdrop = it))
                    }
                }
            }
        }

        item {
            LiquidGlassSurface(shape = RoundedCornerShape(22.dp), modifier = Modifier.fillMaxWidth()) {
                Column(verticalArrangement = Arrangement.spacedBy(10.dp), modifier = Modifier.padding(16.dp)) {
                    Text("Runtime & Overlay", style = MaterialTheme.typography.titleMedium)
                    SettingToggleRow("Floating Performance HUD", "Draggable Liquid Glass pill over other apps", hudEnabled) { en ->
                        if (en && !Settings.canDrawOverlays(context)) {
                            val intent = Intent(
                                Settings.ACTION_MANAGE_OVERLAY_PERMISSION,
                                Uri.parse("package:${context.packageName}")
                            )
                            context.startActivity(intent)
                        } else {
                            onToggleHud(en)
                        }
                    }
                    SettingToggleRow(
                        "Developer Binary Override",
                        "Prefer /data/local/tmp/mvpu_arch over bundled assets",
                        vmConfig.useCustomBinary
                    ) {
                        onUpdateVmConfig(vmConfig.copy(useCustomBinary = it))
                    }
                    OutlinedButton(onClick = onReplayLockRing, modifier = Modifier.fillMaxWidth()) {
                        Text("Preview Permission Ring Animation")
                    }
                    OutlinedButton(onClick = onShowWizard, modifier = Modifier.fillMaxWidth()) {
                        Text("Open First-Run Setup Wizard")
                    }
                }
            }
        }
    }

    if (showHexPicker) {
        var hexInput by remember { mutableStateOf("%06X".format(themeConfig.seedColorArgb and 0xFFFFFFL)) }
        AlertDialog(
            onDismissRequest = { showHexPicker = false },
            title = { Text("Custom Seed Color") },
            text = {
                OutlinedTextField(
                    value = hexInput,
                    onValueChange = { hexInput = it.filter { c -> c.isDigit() || c in 'a'..'f' || c in 'A'..'F' }.take(6) },
                    label = { Text("Hex RRGGBB") },
                    prefix = { Text("#") },
                    singleLine = true
                )
            },
            confirmButton = {
                TextButton(onClick = {
                    if (hexInput.length == 6) {
                        val rgb = hexInput.toLongOrNull(16)
                        if (rgb != null) {
                            onUpdateTheme(themeConfig.copy(seedColorArgb = 0xFF000000L or rgb, useDynamicColor = false))
                        }
                    }
                    showHexPicker = false
                }) { Text("Apply") }
            },
            dismissButton = { TextButton(onClick = { showHexPicker = false }) { Text("Cancel") } }
        )
    }
}
