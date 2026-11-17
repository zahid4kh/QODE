# Android

Native Android apps (Kotlin, Gradle, the Android Gradle Plugin). Code lives in `src/android/`, wired by `window/MainWindowAndroid.cpp`.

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

`root(projectRoot, &source)` also says where the SDK came from ("local.properties", "ANDROID_HOME", "Android Studio", "default folder"). `propertiesValue(path)` escapes a path for `local.properties` the way Android Studio does. `jvm/GradleProperties` uses `root()` to suggest values for `sdk.dir`, `ndk.dir` and `cmake.dir`.

**Inventory.** `packages(sdk)` lists the installed packages: every folder with a `package.xml` (`<localPackage path="…">`, `<display-name>`, `<revision>` major / minor / micro / preview), or, for a package unpacked by hand, a `source.properties` (`Pkg.Path`, `Pkg.Desc`, `Pkg.Revision`). It does not descend into a package (an NDK has thousands of files) and stops 4 levels down (`system-images;android-36;google_apis_playstore;x86_64`). It is read again on every call: a few dozen small files.

- **Platform names.** From API 37 on, a platform's folder and package carry the minor level: compileSdk 37 is `platforms;android-37.0`, while 36 stayed `android-36` and 36.1 is `android-36.1`. `AndroidProject::platformPackage` writes `37.0` for 37, and `hasPackage` takes `android-37` and `android-37.0` as the same platform.
- **Tools.** `tool(sdk, name)`: `adb` (platform-tools), `emulator`, `sdkmanager` / `avdmanager` from `cmdline-tools/latest/bin`, else the newest `cmdline-tools/<version>/bin`, else the old `tools/bin`. It tries `name + Platform::exeSuffix()`, `name.bat`, then `name`, so the same code finds `adb.exe` and `sdkmanager.bat` on Windows.
- **Licences.** `licencesAccepted(sdk)` checks for `licenses/android-sdk-license`: sdkmanager and Gradle install nothing until it exists.

## Build model

`android/AndroidProject::detect(root)` (Qt Core) reads what an Android build declares, from its build files only: nothing runs and nothing is written. Kotlin DSL and Groovy are both read. Comments are blanked first, with strings respected (`"…"`, `"""…"""`, Groovy `'…'`), so `// compileSdk 99` or a URL containing `//` changes nothing. The result is cached until a file it read changes, or a build file appears where there was none (each file it opened is stamped with its size and time).

- **Modules.** It reads the settings file's `include(":app", ":feature:home")` (Kotlin, also spread over several lines) and `include ':app', ':lib'` (Groovy, continued after a trailing comma). It honours `project(":x").projectDir = file("…")` (also `new File(rootDir, …)`) and also looks at the root and every direct sub-folder with a build file, so `listOf(…).forEach { include(it) }` still works. A module counts as Android when its build file applies one of these:
  - `com.android.application` / `library` / `test` / `dynamic-feature` / `kotlin.multiplatform.library`, through `id("…")`, `id '…'`, `apply plugin: '…'`, `apply(plugin = "…")`, `alias(libs.plugins.x)` or `id(libs.plugins.x.get().pluginId)` (the alias is resolved through the catalog).
  - A convention plugin whose id ends in `android.application`, `android-library` and so on (nowinandroid style).

  A reference with `apply false` (the root build's plugin list) does not make a module.
- **AGP version**, in this order:
  1. `version "…"` on an Android plugin in settings (`pluginManagement { plugins { … } }`), the root build or a module.
  2. An alias whose catalog plugin has a version. The location is the `[versions]` line its `version.ref` names.
  3. `com.android.tools.build:gradle:x` in a buildscript classpath, a `resolutionStrategy` `useModule`, or a convention build's dependencies.
  4. The catalog's Android plugin or `com.android.tools.build:gradle` library alone.
- **SDK levels.**
  - `compileSdk = 37`, `compileSdk 37`, `compileSdkVersion(37)` and `compileSdkVersion "android-37"`.
  - AGP 9's block `compileSdk { version = release(36) { minorApiLevel = 1 } }` gives `36.1`, and `version = preview("…")` gives the codename.
  - `compileSdkPreview`, `compileSdkExtension`, and the same forms for `minSdk` and `targetSdk`.
  - `buildToolsVersion`, `ndkVersion`, `namespace` and `applicationId` are read too.
  - `compose` is set by `buildFeatures { compose = true }` (Groovy `compose true`), the Compose compiler plugin or Compose Multiplatform.
  - A value missing from the module's own file is looked up in the root build (`subprojects { }`) and the convention sources (`buildSrc`, `build-logic`, `includeBuild(…)`; up to 400 `.kt` / `.kts` / `.gradle` / `.java` files).
- **Values** are followed to the literal behind them, and the location reported is that literal's line:
  - catalog versions: `libs.versions.compileSdk.get().toInt()`, `libs.versions.android.compileSdk`
  - templates: `"$agpVersion"`, `"${…}"`
  - properties: `property("x")`, `findProperty("x") as String`, `providers.gradleProperty("x")`, then `gradle.properties`
  - extra properties: `extra["x"]`, `rootProject.ext.x`, `ext { x = 33 }`, `val x by extra(…)`, a Groovy map `[compileSdk: 34]`
  - constants: `const val COMPILE_SDK = 36` in buildSrc or build-logic, `val x = …` in the settings, root or module file
  - `val agpVersion: String by settings`, resolved through `gradle.properties`

  An expression is cut at a bracket it did not open, so one-liners such as `defaultConfig { minSdk 19 }` work.
- **Checked** with a harness against the Android App template, Android Studio's Empty Activity project, and four hand-written builds:
  - old Groovy: buildscript classpath, `ext { }`, `apply plugin`, `compileSdkVersion rootProject.ext.…`
  - Kotlin DSL: AGP version from `gradle.properties`, catalog values, a moved module, `release(36) { minorApiLevel = 1 }`, `compileSdkExtension`
  - nowinandroid style: `build-logic` convention plugins, the AGP version only in the catalog
  - Kotlin Multiplatform: `alias(libs.plugins.androidApplication)`, `libs.versions.android.compileSdk`

  A Compose Desktop build is not taken for Android.

**AGP compatibility** (`Agp` in the same header, from developer.android.com/build/releases/about-agp, checked November 2026 up to AGP 9.5):

- `minGradle(agp)`: the minimum Gradle per AGP release, e.g. 9.5 → 9.6.0, 9.0 → 9.1.0, 8.13 → 8.13, 7.4 → 7.5.
- `minJava(agp)`: 17 from AGP 8, 11 for AGP 7, 8 before that.
- `minForApi(api)`: the oldest AGP for a compileSdk or targetSdk, e.g. 37 → 9.1.1, 36.1 → 8.13.0, 36 → 8.9.1, 35 → 8.6.0, 34 → 8.1.1, 33 → 7.2.

A release newer than the table gets its newest row. Update the tables when a new AGP comes out.

## SDK dialog and status bar

**Project > Android SDK…** (`android/AndroidSdkDialog`, not modal):

- the SDK and where it came from
- *This project needs*: each package of `AndroidProject::sdkPackages()` (compileSdk platforms, plus build-tools and NDK when the build pins them) and `platform-tools` (adb), each with ✓ / ✗ and the modules that use it
- the installed packages, grouped

The buttons:

- **Install Missing**, **Install** (the packages typed into the field; double-clicking a package fills it in) and **Accept Licences…** run `sdkmanager` visibly in the QODE terminal (`runInTerminal`), so its licence questions are answered there by the user. Each package is shell-quoted, because `platforms;android-37.0` contains a `;`.
- **Use Another SDK…** picks a folder that looks like an SDK. On the user's confirmation it writes `sdk.dir` (escaped like Android Studio) to the project's `local.properties`: it replaces an existing `sdk.dir` line and leaves the other lines as they are. Then the Java / Kotlin servers restart, because their Gradle import reads it.

The list is read again whenever the dialog becomes active (back from the terminal) and on Refresh. Without `sdkmanager`, the dialog explains how to get the command-line tools. Downloading the command-line tools from QODE is not done yet.

**Status bar** (next to Kotlin / Java / Gradle, Android builds only; `window/MainWindowAndroid.cpp`, called from `updateJvmStatus`):

- **AGP x** (the robot in `Theme::brandAndroid`) opens the declaration. It shows ⚠ when:
  - the wrapper's Gradle is older than `Agp::minGradle`. A click then offers **Update Wrapper**, which rewrites `distributionUrl` through `JvmTools::setWrapperVersion`.
  - a module's compileSdk or targetSdk needs a newer AGP
  - the project JDK is older than `Agp::minJava`. The Java button warns about this too.
- **API x** shows the main module's compileSdk (the first application module), lists every module's compileSdk / minSdk / targetSdk with locations, the SDK, and what it lacks. It shows ⚠ when there is no SDK or a needed package is missing, and a click opens the SDK dialog.

Both refresh when a build file, version catalog, `gradle.properties`, `local.properties` or the wrapper properties are saved, and when the SDK dialog closes. Tooltips end with "Android is a trademark of Google LLC.".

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
- **Tools:** `AndroidSdk::tool` finds `adb.exe`, `emulator.exe`, `sdkmanager.bat` and `avdmanager.bat` with no `#ifdef`. The sdkmanager line is written for sh and translated for the Windows shell by `runInTerminal`.
- **Not yet tried on Windows:** SDK discovery, the inventory, the SDK dialog (sdkmanager through cmd / PowerShell) and the template build.
