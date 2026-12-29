package com.archinnpu.manager.ui.theme

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class ThemeConfigTest {
    @Test
    fun roundTripSerializationPreservesAllFields() {
        val orig = ThemeConfig(
            themeMode = ThemeMode.LIGHT,
            pureBlack = true,
            seedColorArgb = 0xFF1793D1L,
            useDynamicColor = true,
            schemeVariant = SchemeVariant.EXPRESSIVE,
            textScale = 1.15f,
            liquidGlassEnabled = false,
            glassRefraction = 0.42f,
            glassBlurDp = 20f,
            terminalTheme = TerminalTheme.CATPPUCCIN,
            terminalFontSp = 15.5f,
            terminalGlassBackdrop = true
        )
        val parsed = ThemeConfig.fromJson(orig.toJson())
        assertEquals(orig, parsed)
    }

    @Test
    fun invalidJsonAndOutOfRangeValuesClampSafely() {
        val bad = ThemeConfig.fromJson("{not-json")
        assertEquals(ThemeConfig(), bad)

        val extreme = ThemeConfig.fromJson(
            """{"textScale":9.0,"glassRefraction":-2.0,"glassBlurDp":999.0,"terminalFontSp":1.0}"""
        )
        assertEquals(1.25f, extreme.textScale)
        assertEquals(0.0f, extreme.glassRefraction)
        assertEquals(28f, extreme.glassBlurDp)
        assertEquals(9f, extreme.terminalFontSp)
        assertTrue(FlClashSwatches.presets.size == 7)
    }
}
