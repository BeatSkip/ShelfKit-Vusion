package dev.shelfkit.portable.ui

import androidx.compose.foundation.isSystemInDarkTheme
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.darkColorScheme
import androidx.compose.material3.lightColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.ui.graphics.Color

/** The tag's own materials: pale plastic, black ink, and red only for what needs attention. */
private val Light = lightColorScheme(
    primary = Color(0xFF1E1E1D), onPrimary = Color(0xFFF7F8F4),
    secondaryContainer = Color(0xFFDCDED7), onSecondaryContainer = Color(0xFF1E1E1D),
    background = Color(0xFFF1F2EF), onBackground = Color(0xFF1E1E1D),
    surface = Color(0xFFF1F2EF), onSurface = Color(0xFF1E1E1D),
    surfaceVariant = Color(0xFFE3E5DF), onSurfaceVariant = Color(0xFF55584F),
    surfaceContainerLow = Color(0xFFFAFBF8), surfaceContainerHigh = Color(0xFFFFFFFF),
    outline = Color(0xFF83877C), outlineVariant = Color(0xFFCDD0C8),
    error = Color(0xFFA5221A), onError = Color.White,
)

private val Dark = darkColorScheme(
    primary = Color(0xFFE8E9E3), onPrimary = Color(0xFF1E1E1D),
    secondaryContainer = Color(0xFF3B3E3A), onSecondaryContainer = Color(0xFFE8E9E3),
    background = Color(0xFF161817), onBackground = Color(0xFFE8E9E3),
    surface = Color(0xFF161817), onSurface = Color(0xFFE8E9E3),
    surfaceVariant = Color(0xFF2A2D2A), onSurfaceVariant = Color(0xFFB0B4AB),
    surfaceContainerLow = Color(0xFF1F2220), surfaceContainerHigh = Color(0xFF2A2D2A),
    outline = Color(0xFF8D9188), outlineVariant = Color(0xFF444843),
    error = Color(0xFFFF8A7D), onError = Color(0xFF3B0703),
)

@Composable
fun PortableTheme(content: @Composable () -> Unit) {
    MaterialTheme(colorScheme = if (isSystemInDarkTheme()) Dark else Light, content = content)
}
