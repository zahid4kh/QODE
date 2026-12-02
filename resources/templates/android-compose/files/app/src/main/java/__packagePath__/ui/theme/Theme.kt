package {{package}}.ui.theme

{{#if minSdk<31}}
import android.os.Build
{{/if}}
import androidx.compose.foundation.isSystemInDarkTheme
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.darkColorScheme
import androidx.compose.material3.dynamicDarkColorScheme
import androidx.compose.material3.dynamicLightColorScheme
import androidx.compose.material3.lightColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.ui.platform.LocalContext

private val LightColors = lightColorScheme(
    primary = Violet,
    secondary = Ocean,
    tertiary = Amber,
)

private val DarkColors = darkColorScheme(
    primary = VioletLight,
    secondary = OceanLight,
    tertiary = AmberLight,
)

// Material 3 theme of the app. dynamicColor = true takes the colours from the wallpaper instead (Android 12 and newer).
@Composable
fun {{className}}Theme(
    darkTheme: Boolean = isSystemInDarkTheme(),
    dynamicColor: Boolean = false,
    content: @Composable () -> Unit,
) {
    val colorScheme = when {
{{#if minSdk<31}}
        dynamicColor && Build.VERSION.SDK_INT >= Build.VERSION_CODES.S -> {
{{/if}}
{{#if minSdk>=31}}
        dynamicColor -> {
{{/if}}
            val context = LocalContext.current
            if (darkTheme) dynamicDarkColorScheme(context) else dynamicLightColorScheme(context)
        }
        darkTheme -> DarkColors
        else -> LightColors
    }

    MaterialTheme(colorScheme = colorScheme, content = content)
}
