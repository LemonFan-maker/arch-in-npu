package com.archinnpu.manager.ui.theme

import androidx.compose.foundation.isSystemInDarkTheme
import androidx.compose.material3.ColorScheme
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Typography
import androidx.compose.material3.dynamicDarkColorScheme
import androidx.compose.material3.dynamicLightColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.staticCompositionLocalOf
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.Density
import androidx.compose.ui.unit.sp
import com.materialkolor.PaletteStyle
import com.materialkolor.material3.rememberDynamicColorScheme

val LocalThemeConfig = staticCompositionLocalOf { ThemeConfig() }
val LocalIsDarkTheme = staticCompositionLocalOf { true }

private fun SchemeVariant.toPaletteStyle(): PaletteStyle = when (this) {
    SchemeVariant.TONAL_SPOT -> PaletteStyle.TonalSpot
    SchemeVariant.VIBRANT -> PaletteStyle.Vibrant
    SchemeVariant.EXPRESSIVE -> PaletteStyle.Expressive
    SchemeVariant.FIDELITY -> PaletteStyle.Fidelity
    SchemeVariant.NEUTRAL -> PaletteStyle.Neutral
    SchemeVariant.MONOCHROME -> PaletteStyle.Monochrome
}

private fun ColorScheme.withPureBlack(): ColorScheme = copy(
    background = Color.Black,
    surface = Color.Black,
    surfaceDim = Color.Black,
    surfaceContainerLowest = Color.Black,
    surfaceContainerLow = Color(0xFF0A0A0D),
    surfaceContainer = Color(0xFF101116),
    surfaceContainerHigh = Color(0xFF171820),
    surfaceContainerHighest = Color(0xFF1F212B)
)

private val ArchTypography = Typography(
    displaySmall = TextStyle(
        fontFamily = FontFamily.SansSerif,
        fontWeight = FontWeight.SemiBold,
        fontSize = 32.sp,
        lineHeight = 38.sp,
        letterSpacing = (-0.5).sp
    ),
    headlineMedium = TextStyle(
        fontFamily = FontFamily.SansSerif,
        fontWeight = FontWeight.SemiBold,
        fontSize = 24.sp,
        lineHeight = 30.sp,
        letterSpacing = (-0.25).sp
    ),
    titleLarge = TextStyle(
        fontFamily = FontFamily.SansSerif,
        fontWeight = FontWeight.SemiBold,
        fontSize = 19.sp,
        lineHeight = 25.sp
    ),
    titleMedium = TextStyle(
        fontFamily = FontFamily.SansSerif,
        fontWeight = FontWeight.Medium,
        fontSize = 15.sp,
        lineHeight = 21.sp
    ),
    bodyMedium = TextStyle(
        fontFamily = FontFamily.SansSerif,
        fontWeight = FontWeight.Normal,
        fontSize = 13.5.sp,
        lineHeight = 19.sp
    ),
    labelLarge = TextStyle(
        fontFamily = FontFamily.SansSerif,
        fontWeight = FontWeight.Medium,
        fontSize = 13.sp,
        lineHeight = 17.sp
    ),
    labelMedium = TextStyle(
        fontFamily = FontFamily.SansSerif,
        fontWeight = FontWeight.Medium,
        fontSize = 11.5.sp,
        lineHeight = 15.sp
    ),
    labelSmall = TextStyle(
        fontFamily = FontFamily.SansSerif,
        fontWeight = FontWeight.Medium,
        fontSize = 10.5.sp,
        lineHeight = 13.sp
    )
)

@Composable
fun ArchNpuTheme(
    config: ThemeConfig,
    content: @Composable () -> Unit
) {
    val isDark = when (config.themeMode) {
        ThemeMode.SYSTEM -> isSystemInDarkTheme()
        ThemeMode.LIGHT -> false
        ThemeMode.DARK -> true
    }
    val context = LocalContext.current
    val baseScheme = if (config.useDynamicColor) {
        if (isDark) dynamicDarkColorScheme(context) else dynamicLightColorScheme(context)
    } else {
        rememberDynamicColorScheme(
            seedColor = Color(config.seedColorArgb),
            isDark = isDark,
            isAmoled = isDark && config.pureBlack,
            style = config.schemeVariant.toPaletteStyle()
        )
    }
    val colorScheme = if (isDark && config.pureBlack) baseScheme.withPureBlack() else baseScheme
    val baseDensity = LocalDensity.current
    val scaledDensity = Density(
        density = baseDensity.density,
        fontScale = baseDensity.fontScale * config.textScale
    )

    CompositionLocalProvider(
        LocalThemeConfig provides config,
        LocalIsDarkTheme provides isDark,
        LocalDensity provides scaledDensity
    ) {
        MaterialTheme(
            colorScheme = colorScheme,
            typography = ArchTypography,
            content = content
        )
    }
}
