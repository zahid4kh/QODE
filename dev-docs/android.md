# Android

Native Android apps (Kotlin, Gradle, the Android Gradle Plugin). Code lives in `src/android/`.

## Naming and brand rules

These follow Google's Android brand guidelines and apply to all user-visible text:

- "Android" is only a descriptor: "Android app", "Android SDK", "Android lint". A QODE feature, panel or menu item is never named "Android X" or "QODE Android".
- "Android" is always capitalised, and never plural or possessive.
- The robot logo (`resources/new-icons/android.svg`, Simple Icons' head, no fill) is tinted like the other brand logos. Where it shows in its brand colour (`#3DDC84`), that colour comes from the theme, never from a literal in a widget.
- Wherever the logo is credited (THIRD_PARTY_NOTICES.md, the template's info button), use both lines below. The Android wordmark and its typeface are never used.
  - "The Android robot is reproduced or modified from work created and shared by Google and used according to terms described in the Creative Commons 3.0 Attribution License."
  - "Android is a trademark of Google LLC."

## SDK

`android/AndroidSdk` (Qt Core) finds the SDK. `root(projectRoot)` takes the first folder that exists from this list:

1. `sdk.dir` in the project's `local.properties` (unescaped: Android Studio writes `C\:\\Users\\…`)
2. `ANDROID_HOME`
3. `ANDROID_SDK_ROOT`
4. The SDK Android Studio records: `options/android.sdk.path.xml` in its newest `AndroidStudio<version>` settings folder under `Platform::androidStudioConfigRoot()`, with `$USER_HOME$` expanded. This finds an SDK in a non-default folder, such as `~/Android/SDK`.
5. `Platform::androidSdkDirs()`, Android Studio's default install folder.

`propertiesValue(path)` escapes a path for `local.properties` the way Android Studio does. `jvm/GradleProperties` uses `root()` to suggest values for `sdk.dir`, `ndk.dir` and `cmake.dir`.

## Template

File > New Project > Kotlin > **Android App (Compose)** (`resources/templates/android-compose`). It is based on Android Studio's Empty Activity project (AGP 9 with its built-in Kotlin, the Compose compiler plugin, a version catalog, the `keepRules/` R8 folder), with these changes:

- **Versions.** Every version comes from `_shared/versions.json`: `agpVersion`, `androidCompileSdk` (compileSdk and targetSdk), the AndroidX libraries, `composeBomVersion`, the test libraries, the shared `kotlinVersion` and `gradleVersion`. Android Studio's own template ships outdated library versions.
- **Compose Preview task (AGP 9.5).** AGP registers `generate<Variant>ComposePreviewRunfiles` for every Compose variant, with no switch to turn it off. Creating the task fails unless that variant has unit tests that see the Android resources. Android Studio's own Empty Activity project has neither, so anything that creates every task fails: `gradlew tasks` (QODE's Gradle panel) and the Kotlin server's Gradle import. The import then fails with *"Unable to import a Gradle project: BuildActionFailureException"* and the server knows no classes (no definitions, no completion). The cause is only in its own log (`~/.cache/QODE-AGENTIC/lsp/kotlin/<hash>/system/log/intellij-server.log`, "Compose Preview failed for ':app'"). The template therefore sets `testOptions { unitTests.isIncludeAndroidResources = true }` and, in gradle.properties, `android.onlyEnableUnitTestForTheTestedBuildType=false`, so `test` also runs the release unit tests.
- **Daemon JVM.** `gradle-daemon-jvm.properties` (pinned toolchain download URLs) is left out, so Gradle runs on the JDK QODE picks.
- **Lint.** A new project gives no lint warnings: the activity's redundant label and the unused `colors.xml` entries were removed.
- **Dynamic colour.** The `Build.VERSION.SDK_INT >= S` check is only written when minSdk is below 31 (`{{#if minSdk<31}}`); otherwise lint reports it as obsolete.
- **Options:** app name (written into `strings.xml` as `{{appNameRes}}`, escaped for aapt), package (also the applicationId), minimum SDK (24 to 36, shown as "API 26: Android 8.0"), version name and app icon.
- **Adaptive icons.** `mipmap-anydpi/` is used when minSdk ≥ 26, otherwise `mipmap-anydpi-v26/`: aapt rejects `<adaptive-icon>` below API 26.
- **Without an icon:** Android Studio's vector icon and `.webp` mipmaps.
- **With an icon:**
  - legacy `ic_launcher.png` / `ic_launcher_round.png` (circle) for each density
  - an adaptive foreground `ic_launcher_foreground.png` (108 dp, a 1/6 inset per side) on a white `ic_launcher_background` colour
  - no monochrome layer: the adaptive icon carries `tools:ignore="MonochromeLauncherIcon"`, since a picture has no single-colour version for themed icons
- **local.properties** is written with `sdk.dir` when an SDK is found (`{{androidSdkDir}}`, as Android Studio does). The project's `.gitignore` keeps it out of git.
- **Requirements:** `requires: ["jdk17", "android-sdk{{androidCompileSdk}}"]`. The New Project dialog shows the SDK it found, and warns when there is no SDK or when the compileSdk platform is not installed.

Template engine additions made for this template are described in [app.md](app.md#project-templates).

Checked on Linux: the template was instantiated with minSdk 26 / 24 / 33, with and without an icon, and with an app name containing `' & <`. Each project passed `./gradlew assembleDebug lintDebug testDebugUnitTest` (and `tasks --all`) with 0 lint warnings, on AGP 9.5.1, Gradle 9.9.1, Kotlin 2.4.21 and compileSdk 37.

## Linux and Windows

- **SDK folders:** Android Studio installs the SDK to `~/Android/Sdk` on Linux and `%LOCALAPPDATA%\Android\Sdk` on Windows. Its settings live under `~/.config/Google` (`$XDG_CONFIG_HOME`) on Linux and `%APPDATA%\Google` on Windows.
- **local.properties:** a Windows `sdk.dir` is written with escaped backslashes and colon.
- **Not yet tried on Windows:** SDK discovery and the template build.
