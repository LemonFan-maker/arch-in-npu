package com.archinnpu.manager.ui.components

import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.PathEffect
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp

@Composable
fun MipsWaveformChart(
    samples: List<Float>,
    accentColor: Color,
    modifier: Modifier = Modifier
) {
    val gridColor = MaterialTheme.colorScheme.outlineVariant.copy(alpha = 0.35f)
    val pts = if (samples.size >= 2) samples else listOf(0f, 0f)
    val peak = (pts.maxOrNull() ?: 10f).coerceAtLeast(10f) * 1.15f

    Canvas(modifier = modifier) {
        val w = size.width
        val h = size.height
        val padY = 8.dp.toPx()
        val plotH = (h - padY * 2f).coerceAtLeast(1f)

        val dash = PathEffect.dashPathEffect(floatArrayOf(8f, 8f), 0f)
        for (i in 1..2) {
            val y = padY + plotH * (i / 3f)
            drawLine(
                color = gridColor,
                start = Offset(0f, y),
                end = Offset(w, y),
                strokeWidth = 1.dp.toPx(),
                pathEffect = dash
            )
        }

        val stepX = w / (pts.size - 1).coerceAtLeast(1)
        val coords = pts.mapIndexed { idx, v ->
            val x = idx * stepX
            val norm = (v / peak).coerceIn(0f, 1f)
            val y = padY + plotH * (1f - norm)
            Offset(x, y)
        }

        val strokePath = Path()
        val fillPath = Path()
        coords.forEachIndexed { idx, pt ->
            if (idx == 0) {
                strokePath.moveTo(pt.x, pt.y)
                fillPath.moveTo(pt.x, h)
                fillPath.lineTo(pt.x, pt.y)
            } else {
                val prev = coords[idx - 1]
                val midX = (prev.x + pt.x) * 0.5f
                strokePath.cubicTo(midX, prev.y, midX, pt.y, pt.x, pt.y)
                fillPath.cubicTo(midX, prev.y, midX, pt.y, pt.x, pt.y)
            }
        }
        fillPath.lineTo(coords.last().x, h)
        fillPath.close()

        drawPath(
            path = fillPath,
            brush = Brush.verticalGradient(
                colors = listOf(accentColor.copy(alpha = 0.34f), accentColor.copy(alpha = 0.02f)),
                startY = padY,
                endY = h
            )
        )
        drawPath(
            path = strokePath,
            color = accentColor,
            style = Stroke(width = 2.4.dp.toPx(), cap = StrokeCap.Round)
        )

        val last = coords.last()
        drawCircle(
            color = accentColor.copy(alpha = 0.25f),
            radius = 7.dp.toPx(),
            center = last
        )
        drawCircle(
            color = accentColor,
            radius = 3.5.dp.toPx(),
            center = last
        )
    }
}

@Composable
fun NpuVsHostRatioBar(
    npuPct: Float,
    hostPct: Float,
    modifier: Modifier = Modifier
) {
    val scheme = MaterialTheme.colorScheme
    val animNpu by animateFloatAsState(
        targetValue = (npuPct / 100f).coerceIn(0f, 1f),
        animationSpec = GentleSpringFloat,
        label = "npu_bar"
    )
    val animHost by animateFloatAsState(
        targetValue = (hostPct / 100f).coerceIn(0f, 1f),
        animationSpec = GentleSpringFloat,
        label = "host_bar"
    )

    Column(modifier = modifier, verticalArrangement = Arrangement.spacedBy(6.dp)) {
        Row(modifier = Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween) {
            Text(
                text = "NPU Active ${"%.0f".format(npuPct)}%",
                style = MaterialTheme.typography.labelMedium.copy(fontFeatureSettings = "tnum"),
                color = scheme.primary
            )
            Text(
                text = "Host CPU ${"%.1f".format(hostPct)}%",
                style = MaterialTheme.typography.labelMedium.copy(fontFeatureSettings = "tnum"),
                color = scheme.tertiary
            )
        }
        Box(
            modifier = Modifier
                .fillMaxWidth()
                .height(8.dp)
                .clip(CircleShape)
                .background(scheme.surfaceVariant.copy(alpha = 0.5f))
        ) {
            Box(
                modifier = Modifier
                    .fillMaxWidth(animNpu.coerceAtLeast(0.02f))
                    .fillMaxHeight()
                    .clip(CircleShape)
                    .background(
                        Brush.horizontalGradient(listOf(scheme.primary, scheme.secondary))
                    )
            )
        }
        Box(
            modifier = Modifier
                .fillMaxWidth()
                .height(5.dp)
                .clip(CircleShape)
                .background(scheme.surfaceVariant.copy(alpha = 0.4f))
        ) {
            Box(
                modifier = Modifier
                    .fillMaxWidth(animHost.coerceAtLeast(0.01f))
                    .fillMaxHeight()
                    .clip(CircleShape)
                    .background(scheme.tertiary)
            )
        }
    }
}

@Composable
fun CacheRingGauge(
    label: String,
    pct: Float,
    accent: Color,
    modifier: Modifier = Modifier
) {
    val track = MaterialTheme.colorScheme.surfaceVariant.copy(alpha = 0.55f)
    val sweep by animateFloatAsState(
        targetValue = (pct / 100f).coerceIn(0f, 1f) * 270f,
        animationSpec = GentleSpringFloat,
        label = "ring_$label"
    )
    Column(horizontalAlignment = Alignment.CenterHorizontally, modifier = modifier) {
        Box(contentAlignment = Alignment.Center, modifier = Modifier.size(58.dp)) {
            Canvas(modifier = Modifier.size(54.dp)) {
                val stroke = 5.dp.toPx()
                val arcSize = Size(size.width - stroke, size.height - stroke)
                val topLeft = Offset(stroke / 2f, stroke / 2f)
                drawArc(
                    color = track,
                    startAngle = 135f,
                    sweepAngle = 270f,
                    useCenter = false,
                    topLeft = topLeft,
                    size = arcSize,
                    style = Stroke(stroke, cap = StrokeCap.Round)
                )
                drawArc(
                    color = accent,
                    startAngle = 135f,
                    sweepAngle = sweep,
                    useCenter = false,
                    topLeft = topLeft,
                    size = arcSize,
                    style = Stroke(stroke, cap = StrokeCap.Round)
                )
            }
            Text(
                text = "${"%.0f".format(pct)}%",
                style = MaterialTheme.typography.labelMedium.copy(
                    fontWeight = FontWeight.SemiBold,
                    fontFeatureSettings = "tnum"
                ),
                color = MaterialTheme.colorScheme.onSurface
            )
        }
        Spacer(Modifier.height(2.dp))
        Text(
            text = label,
            style = MaterialTheme.typography.labelSmall,
            color = MaterialTheme.colorScheme.onSurfaceVariant
        )
    }
}
