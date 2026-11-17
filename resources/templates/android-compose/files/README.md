# {{appName}}

An Android app written in Kotlin with Jetpack Compose and Material 3.

## Build and run

- **Run on a device or emulator:** `./gradlew installDebug`, then open the app on the device (on Windows: `.\gradlew.bat installDebug`).
- **Build an APK:** `./gradlew assembleDebug` writes `app/build/outputs/apk/debug/app-debug.apk`.
- **Tests:** `./gradlew test` (unit tests on this machine), `./gradlew connectedAndroidTest` (on a connected device).
- **Lint:** `./gradlew lint` writes its report to `app/build/reports/`.

The build needs a JDK 17 or newer and the Android SDK. `local.properties` holds the SDK folder (`sdk.dir`) for this machine
only and is kept out of git; without it Gradle uses `ANDROID_HOME`.

## Layout

- `app/src/main/java/{{packagePath}}/MainActivity.kt`: the activity and its first composable.
- `app/src/main/java/{{packagePath}}/ui/theme/`: colours, type and the Material 3 theme.
- `app/src/main/res/`: strings, the launcher icon and other resources.
- `gradle/libs.versions.toml`: every library and plugin version in one place.
