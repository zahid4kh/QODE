# {{appName}}

An Android app written in Kotlin with Jetpack Compose and Material 3: a counter with buttons to increase and decrease it.

## Build and run

- **Run on a device or emulator:** `./gradlew installDebug`, then open the app on the device (on Windows: `.\gradlew.bat installDebug`).
- **Build an APK:** `./gradlew assembleDebug` writes `app/build/outputs/apk/debug/app-debug.apk`.
- **Tests:** `./gradlew test` (unit tests on this machine), `./gradlew connectedAndroidTest` (on a connected device).
- **Lint:** `./gradlew lint` writes its report to `app/build/reports/`.

The build needs a JDK 17 or newer and the Android SDK. `local.properties` holds the SDK folder (`sdk.dir`) for this machine
only and is kept out of git; without it Gradle uses `ANDROID_HOME`.

## Layout

- `app/src/main/java/{{packagePath}}/MainActivity.kt`: the activity and the counter screen.
- `app/src/main/java/{{packagePath}}/CounterViewModel.kt`: the count, kept across screen rotation.
- `app/src/main/java/{{packagePath}}/ui/theme/`: the colours and the Material 3 theme.
- `app/src/main/res/`: strings, the button icons and the launcher icon (`mipmap-*/ic_launcher.png`).
- `app/src/test/`: a unit test of the ViewModel; `app/src/androidTest/`: a Compose UI test of the screen.
- `gradle/libs.versions.toml`: every library and plugin version in one place.
