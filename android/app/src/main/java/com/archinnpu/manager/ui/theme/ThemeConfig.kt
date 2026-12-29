package com.archinnpu.manager.ui.theme

import org.json.JSONObject

enum class ThemeMode {
    SYSTEM,
    LIGHT,
    DARK
}

enum class SchemeVariant(val label: String) {
    TONAL_SPOT("Tonal Spot"),
    VIBRANT("Vibrant"),
    EXPRESSIVE("Expressive"),
    FIDELITY("Fidelity"),
    NEUTRAL("Neutral"),
    MONOCHROME("Monochrome")
}

enum class TerminalTheme(val label: String, val bgArgb: Long, val fgArgb: Long) {
    OLED_ARCH("OLED Arch", 0xFF000000L, 0xFFE6EDF3L),
    TOKYO_NIGHT("Tokyo Night", 0xFF1A1B26L, 0xFFC0CAF5L),
    NORD("Nord", 0xFF2E3440L, 0xFFD8DEE9L),
    CATPPUCCIN("Catppuccin", 0xFF1E1E2EL, 0xFFCDD6F4L),
    SOLARIZED_LIGHT("Solarized Light", 0xFFFDF6E3L, 0xFF586E75L)
}

data class FlClashSwatch(
    val name: String,
    val argb: Long
)

object FlClashSwatches {
    val presets = listOf(
        FlClashSwatch("FlClash Blue", 0xFF1E64F0L),
        FlClashSwatch("Arch Cyan", 0xFF1793D1L),
        FlClashSwatch("Periwinkle", 0xFF5B6AF0L),
        FlClashSwatch("Emerald", 0xFF10B981L),
        FlClashSwatch("Rose Quartz", 0xFFE11D48L),
        FlClashSwatch("Amber Glow", 0xFFF59E0BL),
        FlClashSwatch("Slate Mono", 0xFF64748BL)
    )
}

data class ThemeConfig(
    val themeMode: ThemeMode = ThemeMode.DARK,
    val pureBlack: Boolean = false,
    val seedColorArgb: Long = 0xFF1E64F0L,
    val useDynamicColor: Boolean = false,
    val schemeVariant: SchemeVariant = SchemeVariant.TONAL_SPOT,
    val textScale: Float = 1.0f,
    val liquidGlassEnabled: Boolean = true,
    val glassRefraction: Float = 0.72f,
    val glassBlurDp: Float = 16f,
    val terminalTheme: TerminalTheme = TerminalTheme.TOKYO_NIGHT,
    val terminalFontSp: Float = 13f,
    val terminalGlassBackdrop: Boolean = false
) {
    fun toJson(): String {
        val o = JSONObject()
        o.put("themeMode", themeMode.name)
        o.put("pureBlack", pureBlack)
        o.put("seedColorArgb", seedColorArgb)
        o.put("useDynamicColor", useDynamicColor)
        o.put("schemeVariant", schemeVariant.name)
        o.put("textScale", textScale.toDouble())
        o.put("liquidGlassEnabled", liquidGlassEnabled)
        o.put("glassRefraction", glassRefraction.toDouble())
        o.put("glassBlurDp", glassBlurDp.toDouble())
        o.put("terminalTheme", terminalTheme.name)
        o.put("terminalFontSp", terminalFontSp.toDouble())
        o.put("terminalGlassBackdrop", terminalGlassBackdrop)
        return o.toString()
    }

    companion object {
        fun fromJson(raw: String?): ThemeConfig {
            if (raw.isNullOrBlank()) return ThemeConfig()
            return runCatching {
                val o = JSONObject(raw)
                ThemeConfig(
                    themeMode = runCatching {
                        ThemeMode.valueOf(o.optString("themeMode", ThemeMode.DARK.name))
                    }.getOrDefault(ThemeMode.DARK),
                    pureBlack = o.optBoolean("pureBlack", false),
                    seedColorArgb = o.optLong("seedColorArgb", 0xFF1E64F0L),
                    useDynamicColor = o.optBoolean("useDynamicColor", false),
                    schemeVariant = runCatching {
                        SchemeVariant.valueOf(o.optString("schemeVariant", SchemeVariant.TONAL_SPOT.name))
                    }.getOrDefault(SchemeVariant.TONAL_SPOT),
                    textScale = o.optDouble("textScale", 1.0).toFloat().coerceIn(0.85f, 1.25f),
                    liquidGlassEnabled = o.optBoolean("liquidGlassEnabled", true),
                    glassRefraction = o.optDouble("glassRefraction", 0.72).toFloat().coerceIn(0.0f, 1.0f),
                    glassBlurDp = o.optDouble("glassBlurDp", 16.0).toFloat().coerceIn(4f, 28f),
                    terminalTheme = runCatching {
                        TerminalTheme.valueOf(o.optString("terminalTheme", TerminalTheme.TOKYO_NIGHT.name))
                    }.getOrDefault(TerminalTheme.TOKYO_NIGHT),
                    terminalFontSp = o.optDouble("terminalFontSp", 13.0).toFloat().coerceIn(9f, 24f),
                    terminalGlassBackdrop = o.optBoolean("terminalGlassBackdrop", false)
                )
            }.getOrDefault(ThemeConfig())
        }
    }
}
