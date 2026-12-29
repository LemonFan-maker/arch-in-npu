package com.archinnpu.manager.ui.components

import android.graphics.RenderEffect
import android.graphics.RuntimeShader
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.scaleIn
import androidx.compose.animation.scaleOut
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.rounded.LockOpen
import androidx.compose.material.icons.rounded.Palette
import androidx.compose.material.icons.rounded.Security
import androidx.compose.material3.Button
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.asComposeRenderEffect
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp

private const val RADIAL_LOCK_AGSL = """
uniform shader content;
uniform float2 uCenter;
uniform float uRadius;
uniform float uRingWidth;
uniform float uRingAlpha;

half4 main(float2 fragCoord) {
    float2 delta = fragCoord - uCenter;
    float dist = length(delta);
    float2 sampleCoord = fragCoord;

    float ringDist = abs(dist - uRadius);
    float ringMask = 1.0 - smoothstep(0.0, uRingWidth, ringDist);

    if (uRadius > 1.0 && ringMask > 0.001) {
        float2 dir = delta / max(dist, 0.001);
        sampleCoord = fragCoord - dir * (ringMask * 4.5 * uRingAlpha);
    }

    half4 col = content.eval(sampleCoord);
    float luma = dot(col.rgb, half3(0.299, 0.587, 0.114));
    half3 gray = half3(luma * 0.88 + 0.03);

    float feather = max(uRingWidth * 0.55, 2.0);
    float inside = 1.0 - smoothstep(uRadius - feather, uRadius + feather, dist);
    float grayWeight = (uRadius > 0.5) ? inside : 0.0;
    half3 mixed = mix(col.rgb, gray, half(grayWeight));

    float rimCore = exp(-pow(ringDist / max(uRingWidth * 0.24, 1.0), 2.0));
    float rimGlow = exp(-pow(ringDist / max(uRingWidth * 0.95, 1.5), 2.0)) * 0.32;
    float rim = (rimCore * 0.62 + rimGlow) * uRingAlpha * step(1.0, uRadius);
    mixed = mix(mixed, half3(1.0, 1.0, 1.0), half(clamp(rim, 0.0, 0.72)));

    return half4(mixed, col.a);
}
"""

@Composable
fun Modifier.radialGrayscaleRing(
    radiusFraction: Float,
    ringWidthPx: Float = 14f
): Modifier {
    val shader = remember { RuntimeShader(RADIAL_LOCK_AGSL) }
    val clamped = radiusFraction.coerceIn(0f, 1.4f)
    if (clamped <= 0.001f) return this
    return this.graphicsLayer {
        val cx = size.width * 0.5f
        val cy = size.height * 0.5f
        val radiusPx = clamped * minOf(size.width, size.height)
        val ringAlpha = (clamped / 0.12f).coerceIn(0f, 1f)
        shader.setFloatUniform("uCenter", cx, cy)
        shader.setFloatUniform("uRadius", radiusPx)
        shader.setFloatUniform("uRingWidth", ringWidthPx)
        shader.setFloatUniform("uRingAlpha", ringAlpha)
        renderEffect = RenderEffect
            .createRuntimeShaderEffect(shader, "content")
            .asComposeRenderEffect()
    }
}

@Composable
fun RootLockShieldOverlay(
    visible: Boolean,
    showActionCard: Boolean,
    checking: Boolean,
    onRequestRoot: () -> Unit,
    onOpenTheme: () -> Unit,
    modifier: Modifier = Modifier
) {
    if (!visible) return
    val scheme = MaterialTheme.colorScheme
    val blockerInteraction = remember { MutableInteractionSource() }

    Box(
        contentAlignment = Alignment.Center,
        modifier = modifier
            .fillMaxSize()
            .clickable(
                interactionSource = blockerInteraction,
                indication = null,
                onClick = {}
            )
            .pointerInput(Unit) {
                awaitPointerEventScope {
                    while (true) {
                        val ev = awaitPointerEvent()
                        ev.changes.forEach { it.consume() }
                    }
                }
            }
    ) {
        AnimatedVisibility(
            visible = showActionCard,
            enter = fadeIn() + scaleIn(initialScale = 0.92f),
            exit = fadeOut() + scaleOut(targetScale = 0.92f)
        ) {
            LiquidGlassSurface(
                shape = RoundedCornerShape(26.dp),
                elevatedChrome = true,
                modifier = Modifier.padding(horizontal = 28.dp)
            ) {
                Column(
                    horizontalAlignment = Alignment.CenterHorizontally,
                    verticalArrangement = Arrangement.spacedBy(12.dp),
                    modifier = Modifier.padding(horizontal = 22.dp, vertical = 20.dp)
                ) {
                    Icon(
                        imageVector = Icons.Rounded.Security,
                        contentDescription = null,
                        tint = scheme.primary,
                        modifier = Modifier.size(30.dp)
                    )
                    Text(
                        text = "等待 Root 授权",
                        style = MaterialTheme.typography.titleLarge.copy(fontWeight = FontWeight.SemiBold),
                        color = scheme.onSurface
                    )
                    Text(
                        text = "请在 KernelSU / Magisk 授予 ArchNPU Root 权限，授权返回后将自动解锁并恢复色彩。",
                        style = MaterialTheme.typography.bodyMedium,
                        color = scheme.onSurfaceVariant
                    )
                    Row(horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                        Button(
                            enabled = !checking,
                            onClick = onRequestRoot
                        ) {
                            Icon(Icons.Rounded.LockOpen, null, modifier = Modifier.size(16.dp))
                            Spacer(Modifier.width(6.dp))
                            Text(if (checking) "检测中..." else "请求授权")
                        }
                        OutlinedButton(onClick = onOpenTheme) {
                            Icon(Icons.Rounded.Palette, null, modifier = Modifier.size(16.dp))
                            Spacer(Modifier.width(6.dp))
                            Text("主题预览")
                        }
                    }
                }
            }
        }
    }
}
