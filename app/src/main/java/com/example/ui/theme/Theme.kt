package com.example.ui.theme

import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.darkColorScheme
import androidx.compose.material3.lightColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.ui.graphics.Color

private val DarkColorScheme = darkColorScheme(
    primary = StudioCyan,
    onPrimary = StudioCyanOn,
    primaryContainer = StudioCyanDim,
    onPrimaryContainer = Color(0xFFE0F2FE),
    secondary = SignalAmber,
    onSecondary = Color(0xFF1F1300),
    secondaryContainer = SignalAmberContainer,
    onSecondaryContainer = SignalAmberOn,
    tertiary = TelemetryEmerald,
    onTertiary = Color(0xFF022C22),
    tertiaryContainer = TelemetryEmeraldContainer,
    onTertiaryContainer = Color(0xFFD1FAE5),
    background = ObsidianCanvas,
    onBackground = InkPrimary,
    surface = SlateSurface,
    onSurface = InkPrimary,
    surfaceVariant = SlateSurfaceHigh,
    onSurfaceVariant = InkSecondary,
    surfaceContainerLowest = ObsidianCanvas,
    surfaceContainerLow = SlateSurface,
    surfaceContainer = SlateSurfaceHigh,
    surfaceContainerHigh = SlateSurfaceHighest,
    outline = SlateOutline,
    outlineVariant = SlateOutlineVariant,
    error = AlertCrimson,
    onError = Color(0xFF2B0608),
    errorContainer = AlertCrimsonContainer,
    onErrorContainer = Color(0xFFFEE2E2),
)

private val LightColorScheme = lightColorScheme(
    primary = LightCyan,
    onPrimary = Color.White,
    primaryContainer = LightCyanContainer,
    onPrimaryContainer = Color(0xFF082F49),
    secondary = LightAmber,
    onSecondary = Color.White,
    secondaryContainer = LightAmberContainer,
    onSecondaryContainer = Color(0xFF451A03),
    tertiary = Color(0xFF059669),
    onTertiary = Color.White,
    background = LightCanvas,
    onBackground = LightInkPrimary,
    surface = LightSurface,
    onSurface = LightInkPrimary,
    surfaceVariant = LightSurfaceHigh,
    onSurfaceVariant = LightInkSecondary,
    outline = LightOutline,
    error = Color(0xFFDC2626),
    onError = Color.White,
)

@Composable
fun PsxAvEncTheme(
    darkTheme: Boolean = true,
    content: @Composable () -> Unit,
) {
    val colorScheme = if (darkTheme) DarkColorScheme else LightColorScheme
    MaterialTheme(
        colorScheme = colorScheme,
        typography = Typography,
        content = content,
    )
}
