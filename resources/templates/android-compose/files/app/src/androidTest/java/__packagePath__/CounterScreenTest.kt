package {{package}}

import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onNodeWithContentDescription
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import {{package}}.ui.theme.{{className}}Theme
import org.junit.Rule
import org.junit.Test

// Runs on a device or emulator: ./gradlew connectedDebugAndroidTest
class CounterScreenTest {
    @get:Rule
    val compose = createComposeRule()

    @Test
    fun buttonsChangeTheCount() {
        val counter = CounterViewModel()
        compose.setContent {
            {{className}}Theme {
                CounterApp(counter)
            }
        }
        compose.onNodeWithContentDescription("Increase").performClick()
        compose.onNodeWithContentDescription("Increase").performClick()
        compose.onNodeWithContentDescription("Decrease").performClick()
        compose.onNodeWithText("1").assertIsDisplayed()
    }
}
