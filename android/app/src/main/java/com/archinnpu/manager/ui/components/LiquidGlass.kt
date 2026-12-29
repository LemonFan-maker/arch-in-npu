package com.archinnpu.manager.ui.components

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxScope
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.MaterialTheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.compositionLocalOf
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Shape
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import com.archinnpu.manager.ui.theme.LocalIsDarkTheme
import com.archinnpu.manager.ui.theme.LocalThemeConfig
import com.kyant.backdrop.backdrops.LayerBackdrop
import com.kyant.backdrop.drawBackdrop
import com.kyant.backdrop.effects.blur
import com.kyant.backdrop.effects.lens
import com.kyant.backdrop.effects.vibrancy

val LocalGlassBackdrop = compositionLocalOf<LayerBackdrop?> { null }

@Composable
fun AmbientMeshBackground(
    modifier: Modifier = Modifier
) {
    val scheme = MaterialTheme.colorScheme
    val isDark = LocalIsDarkTheme.current
    val cfg = LocalThemeConfig.current

    if (isDark && cfg.pureBlack) {
        Box(modifier = modifier.fillMaxSize().background(Color.Black))
        return
    }

    Canvas(modifier = modifier.fillMaxSize()) {
        drawRect(scheme.background)
        val alphaTop = if (isDark) 0.22f else 0.14f
        val alphaBot = if (isDark) 0.16f else 0.11f
        drawCircle(
            brush = Brush.radialGradient(
                colors = listOf(scheme.primary.copy(alpha = alphaTop), Color.Transparent),
                center = Offset(size.width * 0.16f, size.height * 0.10f),
                radius = size.minDimension * 0.78f
            ),
            radius = size.minDimension * 0.78f,
            center = Offset(size.width * 0.16f, size.height * 0.10f)
        )
        drawCircle(
            brush = Brush.radialGradient(
                colors = listOf(scheme.tertiary.copy(alpha = alphaBot), Color.Transparent),
                center = Offset(size.width * 0.88f, size.height * 0.42f),
                radius = size.minDimension * 0.70f
            ),
            radius = size.minDimension * 0.70f,
            center = Offset(size.width * 0.88f, size.height * 0.42f)
        )
        drawCircle(
            brush = Brush.radialGradient(
                colors = listOf(scheme.secondary.copy(alpha = alphaBot * 0.85f), Color.Transparent),
                center = Offset(size.width * 0.30f, size.height * 0.92f),
                radius = size.minDimension * 0.72f
            ),
            radius = size.minDimension * 0.72f,
            center = Offset(size.width * 0.30f, size.height * 0.92f)
        )
    }
}

@Composable
fun LiquidGlassSurface(
    modifier: Modifier = Modifier,
    shape: Shape = RoundedCornerShape(24.dp),
    elevatedChrome: Boolean = false,
    tintAlpha: Float? = null,
    borderWidth: Dp = 1.dp,
    content: @Composable BoxScope.() -> Unit
) {
    val backdrop = LocalGlassBackdrop.current
    val cfg = LocalThemeConfig.current
    val isDark = LocalIsDarkTheme.current
    val scheme = MaterialTheme.colorScheme

    val rimBrush = Brush.linearGradient(
        colors = if (isDark) {
            listOf(
                Color.White.copy(alpha = if (elevatedChrome) 0.28f else 0.18f),
                Color.White.copy(alpha = 0.05f),
                scheme.primary.copy(alpha = 0.18f)
            )
        } else {
            listOf(
                Color.White.copy(alpha = 0.78f),
                Color.White.copy(alpha = 0.24f),
                scheme.primary.copy(alpha = 0.16f)
            )
        }
    )

    val fillTint = if (isDark) {
        val base = if (cfg.pureBlack) Color(0xFF141824) else scheme.surfaceContainerHigh
        base.copy(alpha = tintAlpha ?: if (elevatedChrome) 0.68f else 0.80f)
    } else {
        scheme.surface.copy(alpha = tintAlpha ?: if (elevatedChrome) 0.68f else 0.82f)
    }

    val glassModifier = if (cfg.liquidGlassEnabled && elevatedChrome && backdrop != null) {
        val blurDp = cfg.glassBlurDp.dp
        val refrHeight = (10f + 10f * cfg.glassRefraction).dp
        val refrAmount = (14f + 22f * cfg.glassRefraction).dp
        modifier
            .drawBackdrop(
                backdrop = backdrop,
                shape = { shape },
                effects = {
                    vibrancy()
                    blur(blurDp.toPx())
                    if (cfg.glassRefraction > 0.05f) {
                        lens(
                            refractionHeight = refrHeight.toPx(),
                            refractionAmount = refrAmount.toPx(),
                            depthEffect = true,
                            chromaticAberration = cfg.glassRefraction >= 0.45f
                        )
                    }
                },
                onDrawSurface = {
                    drawRect(fillTint)
                }
            )
            .border(borderWidth, rimBrush, shape)
    } else {
        modifier
            .clip(shape)
            .background(fillTint)
            .border(borderWidth, rimBrush, shape)
    }

    Box(modifier = glassModifier, content = content)
}

@Composable
fun LiquidGlassPill(
    modifier: Modifier = Modifier,
    elevatedChrome: Boolean = true,
    tintAlpha: Float? = null,
    content: @Composable BoxScope.() -> Unit
) {
    LiquidGlassSurface(
        modifier = modifier,
        shape = CircleShape,
        elevatedChrome = elevatedChrome,
        tintAlpha = tintAlpha,
        content = content
    )
}
