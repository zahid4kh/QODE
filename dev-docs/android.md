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
2. The SDK chosen in QODE: `SettingsManager::androidSdk()`, the project's choice (key `androidSdk` in the project file), else the global one (`android/sdk`)
3. `ANDROID_HOME`, as it was when QODE started (`originalEnvironment`, not what `exportRoot` set)
4. `ANDROID_SDK_ROOT`, likewise
5. The SDK Android Studio records: `options/android.sdk.path.xml` in its newest `AndroidStudio<version>` settings folder under `Platform::androidStudioConfigRoot()`, with `$USER_HOME$` expanded. This finds an SDK in a non-default folder, such as `~/Android/SDK`.
6. `Platform::androidSdkDirs()`, Android Studio's default install folder.

`root(projectRoot, &source)` also says where the SDK came from ("local.properties", "QODE (project)", "QODE", "ANDROID_HOME", "Android Studio", "default folder").

**Handing the SDK to Gradle.** Gradle (AGP) finds an SDK only through `local.properties` or `ANDROID_HOME` / `ANDROID_SDK_ROOT`, so an SDK QODE found elsewhere (its own setting, Android Studio's settings, the default folder) would build nowhere. `MainWindow::applyAndroidEnvironment` (on project open before the language servers and terminals start, on close, and in every `updateJvmStatus`) calls `AndroidSdk::exportRoot`: it sets `ANDROID_HOME` in QODE's own environment (and `ANDROID_SDK_ROOT` when that was set at start: AGP refuses two different paths), which new terminals, Gradle tasks, language servers and the chat's commands inherit. For an SDK Gradle already sees (`gradleSeesSource`), or with no project open, both go back to their start values. It applies to every project, not only Android builds: React Native, Expo and Flutter look up the SDK the same way. Running terminals keep their old environment (the SDK dialog says so in the status bar). Nothing is written into the project for this; a QODE choice cannot beat a `sdk.dir` in `local.properties`, which Gradle reads first. `propertiesValue(path)` escapes a path for `local.properties` the way Android Studio does. `jvm/GradleProperties` uses `root()` to suggest values for `sdk.dir`, `ndk.dir` and `cmake.dir`.

**Inventory.** `packages(sdk)` lists the installed packages: every folder with a `package.xml` (`<localPackage path="…">`, `<display-name>`, `<revision>` major / minor / micro / preview), or, for a package unpacked by hand, a `source.properties` (`Pkg.Path`, `Pkg.Desc`, `Pkg.Revision`). It does not descend into a package (an NDK has thousands of files) and stops 4 levels down (`system-images;android-36;google_apis_playstore;x86_64`). It skips the top folders that never hold packages (`licenses`, `icons`, `skins`, `fonts`, `.temp`, `.downloadIntermediates`) and folders with more than 256 sub-folders: Android Studio's material icons in `icons/` are 22 000 folders, which took 630 ms on the UI thread at every project open (seconds with a cold disk cache: the freeze when an Android project opened). The result is kept per SDK with the modification times of every folder it looked at (a package installed or removed changes its parent's, one updated its own), so a later call costs a few dozen stats.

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
  - `compose` is set by `buildFeatures { compose = true }` (Groovy `compose true`), the Compose compiler plugin or Compose Multiplatform. `composeFeature` is the build file's own switch, `composeCompiler` the `org.jetbrains.kotlin.plugin.compose` plugin (or a `*.compose` convention plugin), `conventionPlugin` an Android plugin that comes from a convention plugin (which may apply the Compose compiler itself). `composeProblems(kotlin)` reports a module that turns Compose on without the compiler plugin while Kotlin is 2.0 or newer (builds fail); the Kotlin version comes from `JvmTools::detectVersions`.
  - `applicationId` is defaultConfig's: one inside a flavor is not taken for it.
  - A value missing from the module's own file is looked up in the root build (`subprojects { }`) and the convention sources (`buildSrc`, `build-logic`, `includeBuild(…)`; up to 400 `.kt` / `.kts` / `.gradle` / `.java` files).
- **Build types and flavors** (module's own build file only; a convention plugin that adds flavors is not followed):
  - `buildTypes { … }`: debug (debuggable) and release always exist; entries are `release { }` / `debug { }`, `getByName("x")`, `create` / `register` / `maybeCreate` / `named("x")` (also with `.configure`), and Groovy `staging { }`. Per type: `applicationIdSuffix` and `isDebuggable = true` / `debuggable true`.
  - `productFlavors { … }`: each flavor's `dimension` (`dimension = "x"`, `dimension "x"`, `setDimension("x")`), `applicationId` and `applicationIdSuffix`. `flavorDimensions` is read from `flavorDimensions("a", "b")`, `flavorDimensions "a", "b"`, `+= listOf(…)`, `.add(…)`, `.addAll(…)`; a flavor without a dimension takes the only one there is, and a dimension a flavor names that the list lacks is appended.
  - `Module::variants()` combines them the way AGP names variants: flavors in dimension order, then the build type (`freeStagingDebug`). `applicationIdOf(variant)` = the first flavor's `applicationId`, else defaultConfig's, else the namespace (else the manifest's `package`), plus the flavors' and the build type's suffixes. Variant filters (`beforeVariants { enable = false }`, `variantFilter`) are not read, so a filtered-out variant is still offered.
  - `AndroidProject::variants()` is the union over the application modules (the main module's order first); `pickVariant(wanted)` keeps a known variant, else `debug`, else the first; `task("assemble", "freeDebug")` = `assembleFreeDebug`, `task("test", v, "UnitTest")`, `task("compile", v, "Kotlin")`.
- **Manifest** (`Module::manifest`): `src/main/AndroidManifest.xml` (`src/androidMain/` for a KMP library, or `sourceSets`' `manifest.srcFile '…'`), read with `QXmlStreamReader`, so comments are ignored. It gives the `package` attribute, the activities and activity aliases with their lines (names resolved against the namespace: `.Main` and `Main` go below it), the launcher (the first enabled one with MAIN + LAUNCHER, else MAIN + LEANBACK_LAUNCHER for a TV app; `tools:node="remove"` entries are skipped), the `uses-permission` / `uses-permission-sdk-23` names and `<application>`'s attributes. The manifest is stamped like the build files, so editing it refreshes the model. Merged manifests (build-type / flavor source sets, libraries) are not read.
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

  A Compose Desktop build is not taken for Android. Variants and manifests were checked against three more builds (Kotlin DSL with two flavor dimensions, a custom build type and suffixes; old Groovy with `manifest.srcFile`, a `package` attribute and a relative activity name; a TV app with a LEANBACK_LAUNCHER alias) and the 21 Android Studio projects on the development machine (each launcher activity found).

`AndroidProject::isFresh(root)` tells, by stats only, whether `detect` would read the build again. QODE checks it when its window becomes active and after each git refresh, so a checkout or an edit in another program updates the status bar; saving a build file, catalog, properties file or `AndroidManifest.xml` in QODE refreshes it at once.

## Run configurations and build variant

`project/JvmProject::detect(root, androidVariant)` asks `AndroidProject` for the Android modules. Their sources are not scanned for `main` functions (an Android module does not run on the desktop JVM), and the editor shows no ▶ Run / Debug marker or lens on a `main` in a file of an Android module (`MainWindow::inAndroidModule`: the deepest Android module holding the file; a non-Android sub-module of an Android root project is not one). For each application module, with the chosen variant (a module without it uses its own first debug variant):

- **Run the app** (when the manifest has a launcher activity and the application id is known) and **Install the app**: `gradlew --init-script <qode-deploy.init.gradle> -Pqode.deploy.module=:app -Pqode.deploy.task=:app:assemble<Variant> -Pqode.deploy.apkDir=… -Pqode.deploy.adb=… [-Pqode.deploy.component=<appId>/<activity>] :app:qodeDeploy`: the same build and install as the Android bar's Run (below; one-shot, no live reload). Not `install<Variant>`: that installs for every user on the device.

and for the build: Assemble (the variant, and its release counterpart, `freeStagingDebug` → `freeStagingRelease`, when the module has it), Bundle (the release counterpart, else the variant: a bundle is what Google Play takes), Run unit tests (`test<Variant>UnitTest`), Run instrumented tests on a device (`connected<Variant>AndroidTest`), Uninstall the app and Clean. The names carry the variant, and the module when there is more than one application module (or it is not `:app`). The stored commands name no device: when the project command runs (`runFile`), `MainWindow::withAndroidDevice` puts `ANDROID_SERIAL=<serial>` before Gradle and `-s <serial>` after `adb` for the chosen device (or the only one online; nothing when neither is known, or the command already names one).

The **build variant** button (status bar, next to API) shows the chosen variant, with the application id and launcher activity in its tooltip (or a note that the app has no launcher activity), and a click lists `AndroidProject::variants()` with each one's application id and whether its build type is debuggable. The choice is stored per project (`SettingsManager::androidVariant`, default `debug`). Choosing another one also updates the project's run command when it was one of the detected configurations (the same entry for the new variant); a command the user wrote stays as it is.

Debug (Shift+F9 / the Debug action) in an Android project never adds QODE's JDWP agent to an install or launch command (it would go to Gradle's JVM, not the app on the device): it debugs the app on the device (below).

## Devices, run and debug

**Devices** (`android/AndroidDevices`, Qt Core), while the Android bar shows and QODE's window is active (`QGuiApplication::applicationState`): `adb track-devices` runs as a tracked child, and each report it prints (the whole list, length-prefixed) makes QODE list the devices again with `adb devices -l` at once (simpler than reading the report, and it brings model / product). Then a plugged-in phone or a starting emulator shows within a moment; a listing every 15 s stays as a safety net. When track-devices cannot start or ends, `adb devices -l` every 3 s, and tracking is tried again 30 s later. A report that comes in while a listing runs lists once more after it (`m_again`). Also on demand: the device menu opening, Run asking `whenListed`. It parses serial, state (`device`, `offline`, `unauthorized`, `no permissions …`, …), model, product and device; an emulator's AVD name comes from `adb -s emulator-N emu avd name`, asked once per serial, kept while that emulator is offline (it restarts) and forgotten when the serial goes away (the next emulator may get the same port). The first listing starts adb's server when it is not running, as Android Studio does; that server is adb's own and keeps running after QODE (decided in Phase 5: Android Studio leaves it running too, and stopping it would cut off other tools using it). `AndroidDevices::run` is the shared helper for one adb call (no shell, timeout, output decoded, callback dropped when the owner is being destroyed).

**Booting:** an online device is asked `getprop sys.boot_completed` once it is listed, and every 2 s while that is not `1` (`Device::booting`; the bar and the menu say "(starting)"). Installing fails until Android has started, so Run / Debug / Stop / Restart on a booting device, or on an emulator that is still `offline` (it shows so for a while when it comes up), wait (`whenBooted`, "Waiting for … to finish starting…" in the status bar) and then go on. A device that goes offline for a moment during the wait (adbd restarts while booting) is still waited for; the wait ends when the device is ready, gone, or after 3 minutes. Tried on the emulator: F5 right after a reboot waited about 20 s and then deployed.

**Emulators** (`android/AndroidEmulators`, Qt Core; the device menu's Start Emulator submenu): `emulator -list-avds` (the SDK's emulator, `AndroidSdk::tool`), refreshed when the device menu opens; running AVDs (an online emulator with that AVD name) and starting ones are greyed. Start: `emulator -avd <name>` with `QProcess::startDetached`, so it keeps running after QODE ends, like one started from a shell (QODE has no reason to end someone's emulator; the menu's Stop Emulator does). Its stdout and stderr go to `AppPaths::cache("android/emulator-<avd>.log")` (both appended to one file, removed first: `startDetached` ignores `MergedChannels`). While it starts, `Platform::processAlive(pid)` every second: if the process ends before adb lists the emulator, the status bar says why from the log (`failureLine`: its PANIC / FATAL line, else its last ERROR line, skipping "Setting read-only feature …", which every start prints) and names the log. Watching stops when adb lists it (`appeared`) or after 5 minutes. The emulator started from the menu becomes the device in use (`SettingsManager::androidDevice`) once adb lists it with that AVD name. The emulator launcher execs qemu (same pid), so the pid check holds. Creating AVDs is not in QODE (the menu says to use Android Studio's Device Manager or avdmanager; an AVD manager is an open question in the plan). Tried with an AVD in a scratch `ANDROID_AVD_HOME`: start, boot, chosen as device; an AVD without its config folder reports "CPU Architecture 'arm' is not supported by the QEMU2 emulator".

**Device actions** (the device menu, for the device in use: the chosen one, else the only one online; `MainWindowAndroidDevices.cpp`):

- **Install APK…**: a file dialog starting in the variant's APK folder; `adb install -r -t --user current <apk>` (the current user only, as Run).
- **Uninstall the App**: asks first; `adb uninstall <appId>` (every user of the device: it also removes a Secure Folder copy left by an older install). A live reload is stopped first, since it would install the app again on the next save.
- **Clear App Data**: asks first; `adb shell pm clear <appId>` (also stops the app).
- **Take Screenshot**: `adb exec-out screencap -p` written straight to a file (`QProcess::setStandardOutputFile`; the PNG signature is checked), `AppPaths::cache("android/screenshots/<device>-<time>.png")`, the newest 30 kept; opened in the media panel (its Show in Folder / Copy Path) and copied to the clipboard.
- **Open Shell in Terminal**: a new terminal tab running `adb -s <serial> shell` (an sh line, translated by the terminal for other shells).
- **Reboot**: asks first; `adb reboot`.
- **Stop Emulator** (emulators only): `adb emu kill`.

All tried on the emulator in QODE (Xephyr), November 2026.

**Android bar** (`android/AndroidBar`, in the main toolbar like `KtorBar` / `ExpoBar`; shown when the project has an application module, `MainWindow::updateAndroidBar` from `updateJvmStatus`; the generic Run / Debug / Run Configuration buttons leave the toolbar, `updateRunToolbar`, and the Run action is called "Run App"): the application module (only with several; `SettingsManager::androidModule`, default the main module), the variant (the same choice as the status bar button), the device (`SettingsManager::androidDevice`, per project; label = AVD name or model, a warning colour when the chosen one is offline / not connected or none is), Run (green), Debug (green; checked while a session for the app runs, a click then stops it), the live reload switch (zap, yellow when on; `SettingsManager::androidLive`, per project, on by default), Stop (red) and Restart (green), what the Run is doing ("Building…", "Installing…", "Live"), the Logcat panel button and the outputs button. Stop and Restart show only while the app has a process on the device (`pollAndroidApp`: `adb shell pidof <appId>` every 2 s while the bar shows and QODE is in front, and right after a start or stop); Stop also shows while a Run / live reload build goes. The colours are `Theme::success` / `danger` / `warning` (`Icons::tinted`), the device and live choices come back when the project's settings load (`projectSettingsChanged`). The bar only shows and asks; `MainWindowAndroid.cpp` does the work.

**Which device** (`withAndroidTarget`): the chosen one when online; the chosen one offline or unauthorized → a status message ("allow USB debugging on the device"); chosen but not connected → message and the device menu opens; none chosen → the only online device, the device menu when there are several, or a message (the unauthorized / no-permissions device named when there is one) when there are none. A booting device is waited for (above).

**Run** (F5 when `androidOwns`: an Android bar, no command of the file's own type outside the Android modules, and the project command empty or one that deploys the app (`qodeDeploy`, or an older stored `am start` line); a chosen Assemble / tests command still runs as it is) goes through `android/AndroidRunner`: a Gradle process QODE starts itself (`Platform::setCommand` on the wrapper, `ProcessTree::track`, `ANDROID_SERIAL` in its environment), not the terminal, so it can be stopped, restarted and followed:

    gradlew --console=plain [--continuous] --init-script <qode-deploy.init.gradle> --init-script <events> -Pqode.deploy.…=… :app:qodeDeploy

`AndroidRunner::deployInitScript()` writes `~/.cache/QODE-AGENTIC/android/qode-deploy.init.gradle` (QODE's cache, never the project). With `-Pqode.deploy.module` it registers `qodeDeploy` (a task class in the script, so the configuration cache keeps working; checked: "Configuration cache entry reused" on later runs) in that module: it depends on `assemble<Variant>`, reads the APKs the build wrote from `output-metadata.json` in the variant's APK folder (`androidApkDir`; splits go to `install-multiple`), runs `adb [-s <serial>] install -r -t --user current <apk>` and then `am start -S [-D] -n <appId>/<activity>`, and prints `QODE-DEPLOY installed …` / `QODE-DEPLOY started …`, which the runner watches for. Why not `install<Variant>`: AGP's install task installs for every user on the device, so a phone with a work profile or Samsung's Secure Folder got a second copy of the app (a user's report from a Galaxy Z Flip5); Android Studio builds with `assemble<Variant>` and installs for the current user only, and so does this. An install failure (`Failure [INSTALL_FAILED_…]`) or an `am` error fails the task.

The runner's output goes to the Logcat panel's Run page (`SpringLogView`: Gradle lines as build output, compiler errors as links) and through a `ProblemScanner` to Tasks > Problems and the Gradle panel's Build tab (the events init script, so task timings work too). The first Run opens the panel on its Run page when the island is closed (never replacing another panel); once the app started it turns to the Logcat page. No launcher activity: install only, and the status bar says so.

**Live reload** (the zap switch, on by default): Run adds `--continuous`. After the first deploy Gradle prints "Waiting for changes to input files…" (state `Watching`, the bar says "Live"); a saved change to any input of the build (Kotlin / Java sources, resources, the manifest, assets) starts the next build ("Change detected, executing build…", a "Change saved: rebuilding" divider in the Run page), which recompiles incrementally, reinstalls and restarts the app. Measured on the emulator: about 2-3 s from save to the restarted app for a one-line change in a composable. A failed build keeps watching: the next save that fixes it deploys again. The app restarts (its state is lost): Android Studio's Apply Changes and Compose Live Edit swap code into the running process through its own agent on the device, which QODE does not have. Turning the switch off while live stops the watching Gradle (the app keeps running). Debug always builds once, without `--continuous` (every rebuild would end the session).

**Stop**: ends a running Run / live reload (`AndroidRunner::stop`: `ProcessTree::stop`, a kill after 3 s) and force-stops the app (`am force-stop`). **Restart** (in place of the plan's "Apply and restart"): `am start -S -n …`, the installed build started fresh without building; `am` prints `Error: Activity class … does not exist` (exit code 1 on recent Android, 0 on old) when the app is not installed, shown in the status bar.

**Debug** (`android/AndroidAppDebug` + the JVM debugger in `debug/`): the variant must be debuggable and have a launcher activity.

1. `am force-stop <appId>`, so the process found next is the new one; then `prepared()`.
2. QODE starts the `DebugSession` (connecting to `127.0.0.1:<free port>`, retrying, up to 10 minutes like a desktop debug) and `AndroidRunner` with `waitForDebugger` (one build, `qodeDeploy` starts the app with `am start -S -D`): `-D` makes the app wait for a debugger.
3. `adb shell pidof <appId>` every 700 ms (Android 6 and older, which have no pidof: `adb shell ps`) until the process appears, then `adb forward tcp:<port> jdwp:<pid>`; the session's next attempt gets through.
4. The forward is removed when the session ends (`DebugSession::finished`), and by a detached `adb forward --remove` when QODE closes during a session. A failed build stops the waiting session (the existing `GradleBuildView::buildFinished` handler).

Tried on the Pixel 9 emulator (Android 16, API 36), November 2026: ART answers as "Dalvik 8"; the worker's `ClassPrepare` + `SourceNameMatch` requests and line breakpoints work as on a desktop JVM (a breakpoint in `MainActivity.onCreate`, one inside a composable reached through Compose's lambdas), resume, Stop (`VirtualMachine.Exit` ends the app's process) and the forward's removal. ART waits a moment after the debugger attaches (`Debug.waitForDebugger` watches for JDWP traffic to settle) before the app goes on, so the breakpoints are set in time. Not handled: a launcher activity in another process (`android:process`), since `pidof` looks for the application id. Also tried from the Android bar in QODE (Xephyr): Debug stops at a breakpoint in `onCreate` with frames and variables, and Stop Debugging removes the forward.

**Tests** (`runAndroidTest`, before `JvmProject::testCommand` in `runTest`; the ▶ Run / Debug lenses over tests are unchanged): a file under `src/androidTest*/` of an Android module runs as an instrumented test on the device, any other as a JVM unit test.

- Unit: `./gradlew :mod:cleanTest<Variant>UnitTest :mod:test<Variant>UnitTest --tests '<class>[.<method>]'` (Gradle's `clean<Task>` rule, so an up-to-date task still runs); Debug adds QODE's test init script, as for any Gradle test (AGP's unit test tasks are `Test` tasks).
- Instrumented: `ANDROID_SERIAL=… ./gradlew :mod:connected<TestVariant>AndroidTest -Pandroid.testInstrumentationRunnerArguments.class='<class>[#<method>]'`. AGP makes that task only for the test build type, so a release variant's flavors with `Debug` (`testBuildType` is not read). Debug adds `-Pandroid.testInstrumentationRunnerArguments.debug=true` (AndroidJUnitRunner waits for a debugger) and attaches through `AndroidAppDebug` to the app's process (a library module's test APK: `<namespace>.test`). Tried on the emulator: one test method runs alone, and a breakpoint in it stops on the "Instr: androidx.test.runner.AndroidJUnitRunner" thread. `connectedAndroidTest` uninstalls the app when it ends.

**Outputs**: the outputs button lists the variant's files under `<module>/build/outputs/`: `apk/<flavors>/<buildType>/*.apk` (`apk/<buildType>/` without flavors) and `bundle/<variant>/*.aab`, newest first, each with Show in File Manager / Copy Path. When an assemble or bundle that `runInTerminal` started (`m_androidBuildSince`) finishes without failure and wrote a file, the status bar names it and its size.

## Logcat panel

`android/Logcat` (Qt Core) runs `adb -s <serial> logcat -v threadtime -v uid -T 5000` while the Android bar shows and a device is known (`updateAndroidLogcat`, on device and project changes). Before each start one `adb shell "getprop ro.build.version.sdk; date +%m-%d_%H:%M:%S"` asks the device's API level and clock:

- `-v uid` only on Android 7 (API 24) and newer: an older logcat refuses it and would end at once, again and again. The uid column is numeric on recent devices and a name (`u0_a190`, `system`, `gps`) on some; `Logcat::sameUid` reads both.
- Lines older than the device's clock at the start are `history` (the replayed last 5000): shown, never announced (no crash notice or panel opening for a crash from before QODE looked).
- `-T 5000`, not 500: the emulator's GPS service alone logs hundreds of lines a minute, which pushed the app's last crash out of 500.

It is started again 3 s after it ends (a reboot, a cable pulled); the replayed lines up to the newest one already handed out are dropped then, so the view does not get them twice. Each line is parsed (date, time, uid, pid, tid, level, tag, message; other lines kept as they are) and batches go out ten times a second. `Logcat::listProcesses` (`ps -A -o PID,NAME`, plain `ps` before Android 8) names the processes started before the log's first line: once per start and when the filter asks for a `package:` (at most every 5 s; a request inside the 5 s runs when they are up).

**One message, one entry.** logcat prints each line of a message (a stack trace, ActivityManager's ANR report) with the same header, so a line with the same date, time, uid, pid, tid, level and tag as the entry before it is added to that entry (`Logcat::continues`). Two log calls of one thread with one tag in the same millisecond join as well: `-v threadtime` has no message boundaries (Android Studio reads logcat's binary format, which has them). The view draws the further lines under the first, indented by two spaces; a line that arrives in a later batch is drawn under its entry when that entry is the last one shown, else the whole entry is drawn once it matches the filter. A frame's tab becomes two spaces and "at" is joined to the frame with a non-breaking space, so a wrapped frame keeps its "at" (copying gives a plain space).

`android/LogcatPanel` is a panel of the right-hand island (a decision of the user, instead of the plan's tab in the terminal panel): View > Logcat (Ctrl+Alt+L, enabled in Android projects) and the Android bar's log button toggle it. Its Logcat page (`LogcatView`, a read-only `QPlainTextEdit`) shows by default only the app's lines:

- by uid: `refreshAndroidAppUid` asks `pm list packages -U --user current <appId>` (the current user's uid, not Secure Folder's or a work profile's) when the device or app changes and for each new process `pollAndroidApp` finds (a reinstall can change the uid). So the lines of a process QODE never saw start (an earlier run, one started from the launcher) show too. Older devices without `-U` / `-v uid`: -1, the pids alone decide;
- by pid: from ActivityManager's `Start proc <pid>:<appId>` lines as they arrive (`Logcat::startedProcess`, so the first lines of a fresh process show at once) and from `pollAndroidApp` (`pidof`; a device without it, Android 6 and older, gets `ps` from then on); pids seen once stay;
- ActivityManager's `ANR in <appId>` report (logged by system_server) counts as the app's (`Entry::aboutApp`).

"This app" off shows everything with the pid. Then a minimum level, the filter field, pause (keeps collecting), follow, and clear (`adb logcat -c` too). Colours per level come from the theme (V `textMuted`, D `editorFg`, I `success`, W `warning`, E / F / A `danger`, the tag in `type`).

**Filter** (`android/LogcatQuery`, Qt Core; the syntax is in the field's tooltip), after Android Studio's: plain words must each occur in the message or tag; `tag:`, `message:` (`msg:`), `package:` (`mine` = the app; else the process name, from `Start proc` lines and `ps`), `pid:`, `tid:`, `level:` (that level and above, on top of the level box), `is:crash`, `is:anr`, `is:stacktrace`. `key:` contains, `key=:` is exact, `key~:` a regular expression (case ignored), `-key:` excludes; the same key twice is either, different keys are all, exclusions always apply; quotes keep spaces. A query with `package:` takes the place of "This app". A regular expression that does not compile turns the field `danger` and its tooltip says why; that term is left out. Not taken from Android Studio: `age:`, `process:`, `&` / `|` / parentheses, saved filters.

**Crashes and ANRs.** An app crash (AndroidRuntime's `FATAL EXCEPTION`) has its first line bold and a "Fix with QODE" link after it; once its lines stop coming (400 ms), the status bar names the exception and the panel opens when the island is closed. Stack frames `at pkg.Class.method(File.kt:12)` that `resolveSource` finds in the project are links to the line. Fix with QODE (the link, or Fix the Last Crash with QODE in the context menu) runs `MainWindow::fixAndroidCrash`: the trace quoted (its first 120 lines), the project frames' files pointed at with the lines around each, and a request that names the exception and the first project frame (MainWindowFix.cpp, like the other Fix with QODE entries). The app's ANR is bold, the status bar says "The app is not responding (ANR)" with the reason's first part ("Input dispatching timed out") and the panel opens the same way. Native crashes (the `DEBUG` tombstone lines of `crash_dump`) are not recognised.

The last 50 000 entries are kept (a filter change draws the newest 20 000). The context menu adds Copy All Shown and Save Shown Lines…. The Run page holds the Run / live reload output (above).

Tried in QODE on the Pixel 9 emulator (API 36) with a test app that throws `IllegalStateException` caused by `IllegalArgumentException` and one that sleeps 20 s on the main thread: the trace as one entry with its `MainActivity.kt:36` / `:40` / `:42` frames as links, Fix with QODE filling the chat with the trace and MainActivity.kt, the ANR notice, an old crash shown but not announced after a restart of QODE, `is:crash`, `is:anr`, `tag:Demo -message:crash`, `tag=:Demo freeze`, `package:nexuslauncher level:I` (a process started at boot, named by `ps`) and a bad `message~:(`.

**AGP compatibility** (`Agp` in the same header, from developer.android.com/build/releases/about-agp, checked November 2026 up to AGP 9.5):

- `minGradle(agp)`: the minimum Gradle per AGP release, e.g. 9.5 → 9.6.0, 9.0 → 9.1.0, 8.13 → 8.13, 7.4 → 7.5.
- `minJava(agp)`: 17 from AGP 8, 11 for AGP 7, 8 before that.
- `minForApi(api)`: the oldest AGP for a compileSdk or targetSdk, e.g. 37 → 9.1.1, 36.1 → 8.13.0, 36 → 8.9.1, 35 → 8.6.0, 34 → 8.1.1, 33 → 7.2.

A release newer than the table gets its newest row. Update the tables when a new AGP comes out.

## Diagnostics

What the editor and Tasks > Problems say about Android code comes from three places: the Kotlin language server while typing, the **Android build check** after a save, and Android lint when it is run (see Lint below). Findings on kotlin-lsp itself are in [lsp.md](lsp.md) ("kotlin-lsp in Android projects").

**Build check** (`android/AndroidCheck`, wired in `window/MainWindowAndroidCheck.cpp`). A save of a Kotlin / Java file in an Android module, a resource XML under `res/`, a manifest, a build script, `gradle.properties` or the version catalog starts it (700 ms debounce: Save All is one check). It runs, in a Gradle process nobody sees:

```
gradlew --console=plain --continue :app:compile<Variant>JavaWithJavac :app:process<Variant>Resources
```

for the chosen application module (`AndroidProject::appModule`; it compiles the libraries it uses, so their errors come too) and variant. `compile…JavaWithJavac` depends on `compile…Kotlin` and on `generate<Variant>RFile`; `process…Resources` merges the manifest and links the resources (AAPT), so the check covers Kotlin, Java, Compose, resources and the manifest. Only compile tasks would not see AAPT errors: compiling uses the R class AGP generates without linking. With a warm daemon and the configuration cache an incremental check takes about a second (measured: 0.8 s); the first one is a full build.

- **Only errors.** After a failed build, Kotlin's incremental compile reports every file's errors again (measured: fixing one of two broken files re-reports the other), so each check's list replaces the last one. Warnings are printed only for the files compiled again, so they would come and go between saves: they are left to the language server.
- **Not during a build of the user's.** No check while Run / live reload runs (live reload compiles on each save anyway), or while a Gradle build QODE started in the terminal has not ended (the GradleEvents file's last build has no end and a terminal command runs). The save is remembered and checked when that build ends. A new save stops a running check (`ProcessTree::stop`; the daemon cancels the build).
- **Results** go to Tasks > Problems (source object `AndroidCheck`; the chat's `get_problems` names them `android build check`) and to the editor (`MainWindow::androidCheckDiagnostics`, merged in `applyDiagnostics`): an error the server already shows on that line with the same text is not drawn twice, and a file edited since the check shows none of the check's squiggles until it is saved again. A check that compiles nothing (Gradle failed before compiling: no JDK, a broken settings file) keeps the last list and says why in the status bar. After a check, Run's own problems are cleared (the check is newer).
- **Setting:** Project > Check Android Build on Save (`SettingsManager::androidBuildCheck`, on by default, global with a per-project override). Turning it off clears its problems.

**The server's false errors** (`MainWindow::hideAndroidDiagnostic`, installed with `LspManager::setDiagnosticFilter`; only the Kotlin server's diagnostics in `.kt` files of Android modules, `inAndroidModule` cached per path until a build file is saved):

- "Unresolved reference 'R'" (not qualified, so `foo.R` stays) and "Unresolved reference 'x'" right after `R.<type>.` (not `android.R.`): the server's R class is missing or old. The build check reports the real ones.
- "Function name 'X' should start with a lowercase letter" when `@Composable` is on the function's line or above it (other annotations, their arguments over several lines and comments may sit between; the previous declaration ends the search). Composables start with a capital letter.

**R and the server.** The server reads `R.jar` only when it imports the build, and keeps its contents in its own index from then on. When the first check writes the R class for a project whose server started without one (and the filter hid an unresolved R), QODE restarts the Kotlin server once (`restartKotlinForResources`; tried: R and `R.string.app_name` resolve after it). Later changes to the resources do not reach the server, restarted or not (see lsp.md): completion and navigation do not know resources added since, the filter hides their "unresolved" errors and the build check reports a real typo.

**Compose Preview task.** AGP 9.5 (see Template below) breaks the Kotlin server's import in projects Android Studio made. `composePreviewGaps` finds, from the build files alone, a Compose module without `includeAndroidResources = true` under AGP ≥ 9.5, plus `gradle.properties` without `android.onlyEnableUnitTestForTheTestedBuildType=false`; `LspManager::buildImportFailed` + the server's log ("Compose Preview failed for ':app'") confirm it on any AGP version and put a message in the status bar. The AGP button then shows ⚠, and a click explains it and offers **Add It**: `testOptions { unitTests.isIncludeAndroidResources = true }` (Groovy: `includeAndroidResources`) at the end of `android { }` (inside an existing `testOptions { }` when there is one) and the property in `gradle.properties` (created if missing), written with `FileManager::writeText`, then the JVM servers restart. Tried on Android Studio's own Empty Activity project: after Add It the import worked and the server reported again.

**What was tried** (Linux, Xephyr, the user's Android Studio project): Compose Preview detection and fix; the check listing a type mismatch and a missing string with squiggles, an error in a file that was never opened, a fixed build clearing the list, the composable-name warnings gone. The QODE chat reading the check through `get_problems` was not tried live (in Xephyr the keyboard focus stayed in the editor).

**Not done:** warnings from the build; data binding errors; checking a module that the application module does not use (a lone library is checked only when it is the only module); AAPT's resource *compile* errors (a bad value such as `<color>notacolor</color>`) point AGP's blame at the wrong file (a library's `values.xml`) and are not shown.

**UI freezes while an Android project opens.** The Kotlin server's log (LSP > Kotlin > Show Server Log) showed "UI thread was blocked for 119 ms" and "… 370 ms" while every reply handler took 0 ms: the time goes to QODE's own UI work, not to the server's answers. Not found yet.

## Lint

Android lint runs through Gradle (`lint<Variant>`) and QODE reads the report it writes (`android/AndroidLint`, wired in `window/MainWindowAndroidLint.cpp`).

**Running it.** Project > Run Android Lint, the list-checks button in the Android bar, or the command palette: saves all files, then runs `gradlew :app:lint<Variant>` in the terminal (`runInTerminal`, so the Gradle Build tab and task timings follow it) for the application module and variant the bar shows. AGP lints the libraries the app uses with it (`checkDependencies`) into the app's one report. An incremental run takes a few seconds (measured: 3 s; the first one about 30 s).

**The report.** AGP writes `<module>/build/reports/lint-results-<variant>.sarif` (SARIF 2.1), `.xml`, `.html` and `.txt`, also when lint then fails the build on an error (`abortOnError`). `AndroidLint::read` takes the SARIF report, the XML one when it is the newer (an AGP without SARIF): rule id, severity (the result's `level`, else the rule's `defaultConfiguration.level`; lint's Fatal / Error → error, Warning → warning, Information → information), message, 1-based range (SARIF's `endColumn` is one past the end; the XML report has only the start, its length comes from the `~~~` under `errorLine2`), the rule's short and full description, category and help URL, and the `fixes` with their replacements. Locations are relative to `originalUriBaseIds` (`%SRCROOT%`); findings in files that do not exist are dropped (a library's `lint.jar`, whose `USER_HOME` base pointed at the project folder in AGP 9.5).

**When it is read.** On `GradleBuildView::buildFinished` (any Gradle build QODE started), the reports of every Android module for the chosen variant whose time changed since they were last read. The module QODE ran lint for is read even when its report did not change, provided the build's events show `lintReport<Variant>` ran or was up to date: a second run with nothing changed leaves the report untouched, and a build that failed before lint (a compile error) must not bring back the old one. Reports already there when the project opens are not read (findings of an earlier session, maybe of other code).

**Where findings show.**

- Tasks > Problems (source object `AndroidLintState`, the chat's `get_problems` names it `android lint` with the id as `code`): grouped by file; the tooltip has the id, the check's name and category, its explanation and URL; Fix with QODE works on them like on compiler errors. Lint's informational findings are listed as warnings (Problems knows two kinds).
- The editor (`androidLintDiagnostics`, merged in `applyDiagnostics`, source "Android lint", code = id). Each finding of an open document is held by two `QTextCursor`s, set once per document while its text is still what lint saw (not modified, not changed on disk since the report). They move with edits around them, so the squiggles stay on their text while fixes are applied above them; a finding whose own text changes is dropped. The Problems rows follow the cursors when a finding is fixed or suppressed.

**Alt+Enter** (`androidLintActions`, part of `localCodeActions`, for the findings on the caret's line):

- **Lint's own fix** ("Lint: Change to 1.19.1 (GradleDependency)", "Delete label"): the SARIF replacements, applied through their cursors from the end backwards as one undo step. Fixes that also change another file are not offered.
- **Suppress** (`AndroidLint::suppression`, small edits so the other findings' cursors survive): Kotlin / Java `@SuppressLint("Id")` above the nearest declaration at or above the line (function, class, property or local variable; merged into an `@SuppressLint(…)` already there) plus the `android.annotation.SuppressLint` import after the last import; XML `tools:ignore="Id"` on the element around the finding (merged into an existing one; on its own line when the attributes are one per line) plus `xmlns:tools` next to `xmlns:android` on the root element; Gradle scripts `//noinspection Id` and the version catalog `#noinspection Id` on the line above (merged). Tried: after suppressing every finding of the test project with these, lint reported none of them. No suppression is offered in `.properties` files (whether lint reads a comment there could not be told: the wrapper properties are no input of the lint task, so it stayed up to date).
- A fixed or suppressed finding leaves the editor and Problems until lint runs again.

**Baseline.** Project > Create Android Lint Baseline… explains, then adds `lint { baseline = file("lint-baseline.xml") }` (Groovy: `baseline file(…)`) to the app module's `android { }` block (inside an existing `lint { }`), unless a baseline is already set, and runs `:app:updateLintBaseline<Variant> :app:lint<Variant>` in the terminal: lint records today's findings in `app/lint-baseline.xml` and reports only new ones; the list then holds lint's own note "N errors and M warnings were filtered out because they are listed in the baseline file".

**What was tried** (Linux, Xephyr, a copy of the user's Android Studio project with an unused string, a hardcoded text, a missing activity class and a SimpleDateFormat added): the bar button, 22 findings in Problems with an up-to-date second run, the squiggle on the exact range, Alt+Enter → @SuppressLint (annotation and import in one step; the next lint run no longer reported it), lint's version fixes and a `#noinspection` in the catalog one after the other with the other squiggles following, the baseline.

**Not done:** running lint before Run (lint takes seconds to minutes, would run on every live-reload save, and fails the build on any error); a Problems header button (the bar, the Project menu and the palette have it); fixes that span several files; partial results while lint runs.

## Resources and manifest

`android/AndroidResources` (Qt Core) indexes `<module>/src/<set>/res` of every module of the build: values items (`string`, `plurals`, `color`, `dimen`, `style`, `bool`, `integer`, `fraction`, `array` from string- / integer-array, `attr`, `id`, `drawable`, `<item type="…">`, `declare-styleable` as `R.styleable.X` and `X_attr` plus the attrs it defines), one resource per file in the file folders (drawable, mipmap, layout, font, raw, xml, menu, anim, animator, color, navigation, transition, interpolator; `name.9.png` is `name`), and the `@+id/` ids written in their XML. It is cached per project: the folders are listed again at most every 1.5 s (the completion asks on every key) and a file is parsed again only when its time or size changed. Not read: `sourceSets { res.srcDirs }`, libraries' resources (AndroidX, Material), the platform's (`android.R`, `@android:`).

Wired by `window/MainWindowAndroidRes.cpp` (`wireAndroidResources`, after the other local providers: `CodeEditor::addLocalCompletions` chains it to the Kotlin `@file:` provider):

- **Completion:** `R.` → the types, `R.string.` → names (Kotlin / Java, not `android.R`); in resource XML and the manifest `@` → `string/` … (choosing one opens the names: the editor reopens the list after a local item ending in `/`), `@string/`, `@+id/`, `?attr/`; a dotted style name is completed after its last dot (`@style/Theme.` + the rest). One item per name: the default folder's value as detail, every folder's value in the details panel. kotlin-lsp also lists R fields from its last import: the editor drops a server item whose label a local item has.
- **Go to Definition / Ctrl+click** (`androidResourceDefinition`, asked before the server in `goToDefinition`): `R.string.x`, `@string/x`, `?attr/x` open the declaration (on its `name="…"`); several folders → a menu with each value. A Kotlin reference QODE does not find (a library's) goes on to the server. In the manifest, `android:name` / `targetActivity` / `parentActivityName` open the class (resolved against the module's namespace, looked up in `src/<set>/java|kotlin/<package>/`, else any file of the package declaring it). Resource XML has no language server: its editors count as served for Ctrl+click while the file is in an Android module.
- **Colour swatches** (`androidColors`, before the server in `requestColors`): `#RGB` / `#ARGB` / `#RRGGBB` / `#AARRGGBB` in resource XML (Android puts alpha first), `Color(0xFFRRGGBB)` and `Color.Red` … in Kotlin. Six-digit `Color(0x…)` shows transparent: Compose reads it as ARGB with alpha 0, as the device does. The picker writes the colour back in the original notation (`colorText`: case kept, `Color.Red` becomes `Color(0xFFFF0000)`).
- **Vector drawables:** Toggle Preview (Ctrl+Shift+V) on a `<vector>` file in `drawable*/` / `mipmap*/` draws it in the media panel through `vectorToSvg`: paths, groups (pivot, rotation, scale, translation), clip paths, fill / stroke colours and alphas, fill type, caps and joins, linear and radial gradients (`aapt:attr`; sweep falls back to its first colour), the vector's tint and alpha. `@color/` references resolve through the index; a theme attribute (`?attr/colorControlNormal`) is drawn mid grey. Adaptive icons (`<adaptive-icon>`) and animated vectors are not drawn.

**Manifest completion** (`android/AndroidManifestSchema`): `whereIn` scans the file up to the caret (comments, `<?…?>`, open / closed elements, the tag and attribute being written) and says whether an element, an `android:` attribute or a value is due. Elements come from QODE's own table of which element holds which. Attributes, their docs and enum / flag values come from the compileSdk platform's `data/res/values/attrs_manifest.xml` (one `declare-styleable AndroidManifest<Element>` per element; `@hide` / `@SystemApi` ones left out), values from `data/api-versions.xml` (`Manifest$permission` fields with their API level; removed ones dropped; voicemail and launcher-shortcut permissions under their real names) and `data/{features,categories,activity_actions,broadcast_actions,service_actions}.txt`. Without that platform the newest one that has the files is used; without any, only elements are offered. Attributes insert `android:x="…"` with the caret between the quotes.

**File icons:** in an Android project (`FileIcons::setAndroid`, set by `updateAndroidBar`) `AndroidManifest.xml` and the `<module>/src/<set>/res` folders show the Android robot in `Theme::brandAndroid`.

Tried in the app (Xephyr) on Android Studio's Empty Activity project: attribute, enum value and `@string/` completion in the manifest, Ctrl+click on `@style/…`, swatches in colors.xml and a drawable, the launcher foreground preview, the icons. The parsers were checked against that project and the SDK 36 platform (67 activity attributes, 335 permissions). `R.` completion and Ctrl+click in Kotlin were not tried live (they use the same provider and contexts).

## Compose helpers

**▶ Run Preview | Debug** over each `@Preview` function (`android/ComposePreview::find`, a code lens from `localCodeLenses` in `.kt` files of an Android module, not under `src/test*` / `src/androidTest*`; no server needed). Found: `@Preview` and the multipreview annotations (`@PreviewLightDark`, `@PreviewScreenSizes`, `@PreviewFontScale`, any `@Preview…` / `…Preview`), annotation classes of the same file annotated with one of them, several annotations on one function (one lens), functions in classes (`<pkg>.<Outer>$<Inner>`) and with a `@PreviewParameter(Provider::class)` (the provider resolved through the imports, `as` aliases, a qualified name or the file's package). Strings and comments are blanked first (`JvmTools::codeOnly`, now public).

A click (`MainWindow::runComposePreview`, `window/MainWindowCompose.cpp`) runs the same build and install as Run (`AndroidRunner`, live reload when it is on: each saved change relaunches the same preview), and the deploy task starts ui-tooling's `PreviewActivity` instead of the launcher activity: `am start -S -n <appId>/androidx.compose.ui.tooling.PreviewActivity --es composable '<class>.<function>' [--es parameterProviderClassName '<provider>']` (quoted for the device shell: a nested class's `$`). Debug goes through `beginAndroidDebug` (split out of `debugAndroid`) with the same extras. The preview runs in the file's module when it is an app, else in the app chosen in the bar (`withAndroidTarget` takes an optional module).

PreviewActivity comes with `androidx.compose.ui:ui-tooling`, which Android Studio's template and QODE's add as `debugImplementation`. `ComposePreview::tooling` reads the app module's build file (string coordinates or a `libs.<alias>` whose catalog entry is that library, comment lines skipped) and `Tooling::inBuildType` says whether the variant's build type has it (`implementation`, `<buildType>Implementation`, a flavor's `freeDebugImplementation`). Missing → a question, then `addTooling` writes `debugImplementation(libs.…)` after the ui-tooling-preview line: through the catalog when the build uses one (an existing entry, or a new one copied from the ui-tooling-preview entry, so a BOM-managed or `version.ref` entry stays so), else coordinates with the preview's version or none under a Compose BOM; no BOM and no version → QODE says what to add. Only in a release build type → the status bar asks for a debug variant.

Not possible: drawing previews in the editor. Android Studio renders them with layoutlib (a desktop build of the Android framework plus its own class loading of the module's compiled code), which is not published for use outside it.

**New Kotlin Class/File** in an Android module with Compose (`m->compose`) adds three kinds (`JvmNewFile::Kind::Composable / ComposeScreen / ComposeActivity`, `kinds(kotlin, compose)`):
- *Composable function*: `@Composable fun X(modifier: Modifier = Modifier)` and a private `XPreview` wrapped in the module's theme.
- *Composable screen + ViewModel*: "Profile" (or "ProfileScreen") makes `ProfileScreen.kt` (screen collecting `uiState`, a stateless `ProfileContent`, its preview) and `ProfileViewModel.kt` (`ProfileUiState` + a `StateFlow`). The screen gets `viewModel: ProfileViewModel = viewModel()` only when the build declares lifecycle-viewmodel-compose (activity-compose does not bring it), else a required parameter.
- *Activity*: "Settings" makes `SettingsActivity` (ComponentActivity, `enableEdgeToEdge`, `setContent` with the theme and a Scaffold); after it is written `offerManifestActivity` asks to add `<activity android:name=".SettingsActivity" android:exported="false" />` before `</application>` (name relative to the namespace, indented like the other activities; skipped when declared already).

The theme is the first `@Composable fun <X>Theme(` in a `*Theme*.kt` below `src/main` (imported when its package differs); Material 3 unless the build mentions Material without material3. The dialog lists the files a kind creates ("Creates: ProfileScreen.kt, ProfileViewModel.kt").

Tried on the Pixel 9 emulator (API 37) with Android Studio's Empty Activity project: the add-ui-tooling question and the catalog line it wrote, Run Preview of a plain preview and of one with a parameter provider (PreviewActivity's Next button cycles the values), live reload relaunching the preview after a change, the three kinds (they compile with `compileDebugKotlin`) and the manifest entry. Debug on a preview was not tried (the same path as Debug with other extras).

## QODE chat and Claude Code

The chat's tool group `android` (declared only where the Android bar shows, so other projects pay nothing for it) and the same five tools on QODE's MCP server for Claude Code: `android_status`, `android_run` (run / stop / restart, a device or emulator, a variant; waits and answers with the build errors or the app's first log lines and whether it crashed), `android_check` (the build check now, or lint), `logcat` (the panel's query syntax) and `android_screenshot` (scaled to 1000 pixels; `show: true` also opens it in the media panel for the user). Details in [agent.md](agent.md). Claude Code also gets a paragraph in the server's instructions and the `qode:android` skill ([claude-code.md](claude-code.md)). `get_problems` already carried the build check's, Run's and lint's problems (Phase 7 / 8), so there is no separate lint-results tool.

## SDK dialog and status bar

**Project > Android SDK…** (`android/AndroidSdkDialog`, not modal):

- the SDK and where it came from
- *This project needs*: each package of `AndroidProject::sdkPackages()` (compileSdk platforms, plus build-tools and NDK when the build pins them) and `platform-tools` (adb), each with ✓ / ✗ and the modules that use it
- the installed packages, grouped

The buttons:

- **Install Missing**, **Install** (the packages typed into the field; double-clicking a package fills it in) and **Accept Licences…** run `sdkmanager` visibly in the QODE terminal (`runInTerminal`), so its licence questions are answered there by the user. Each package is shell-quoted, because `platforms;android-37.0` contains a `;`.
- **Use Another SDK…** picks a folder that looks like an SDK, then asks what for:
  - **This Project** / **All Projects**: QODE's setting (`SettingsManager::setAndroidSdk`), nothing written into the project; handed to Gradle as `ANDROID_HOME`. *This Project* is not offered when `local.properties` names an SDK (Gradle reads that first; the question says so).
  - **local.properties**: writes `sdk.dir` (escaped like Android Studio) to the project's `local.properties`, replacing an existing `sdk.dir` line and leaving the other lines as they are.

  Then the Java / Kotlin servers restart, because their Gradle import reads it.
- **Forget Choice** (shown while QODE has a choice) clears the project's choice, else the global one.
- **Download Command-line Tools…** (shown while there is no `sdkmanager`) sets up an SDK, below.

The list is read again whenever the dialog becomes active (back from the terminal) and on Refresh.

**Setting up an SDK** (`android/AndroidSdkInstaller`, like `jvm/JdkInstaller`): into the SDK that lacks `sdkmanager`, else `AndroidSdkInstaller::defaultRoot()` (`Platform::androidSdkDefaultDir()`: `~/Android/Sdk`, `%LOCALAPPDATA%\Android\Sdk`; portable QODE: `<data>/android-sdk`), or a folder the user picks.

1. Read Google's manifest `https://dl.google.com/android/repository/repository2-3.xml` (`QXmlStreamReader`): the `remotePackage path="cmdline-tools;latest"` archive whose `host-os` is `linux` / `windows` (an archive with this CPU's `host-arch` wins over one without), its `<checksum type="sha1">`, size and file name (checked against `^[\w.-]+\.zip$`). It also notes the newest stable `platforms;android-N` and `build-tools;N` (plain versions only: no `-rc`, `-ext`, codenames) for the first sdkmanager run.
2. Download into `<sdk>/.qode-download/` (disk space checked first: 3× the archive), SHA-1 checked.
3. Unpack with `filesystem/ZipExtract` on a worker thread (`QThread::create`; cancel through an atomic flag, the destructor waits). GNU tar reads no zips and `unzip` is not always installed, so QODE unpacks with zlib itself, applying the Unix mode bits from the archive (`bin/sdkmanager` must stay executable) and refusing absolute names, `..` and symlinks.
4. Move the archive's `cmdline-tools/` to `<sdk>/cmdline-tools/latest` (an existing `latest` without sdkmanager stops it: the user moves it away, QODE deletes nothing).
5. Record what QODE created in `<data>/downloaded-android-sdk.txt`: the SDK folder when QODE made it, else only `cmdline-tools/latest`. `app/QodeFiles` lists them (`android-sdk-N`, unticked in the uninstaller: projects and Android Studio may use the SDK).

Then: an SDK in a folder QODE would not find by itself becomes the global QODE choice; `sdkChanged` exports it as `ANDROID_HOME`; the dialog offers one sdkmanager run in the terminal for `platform-tools`, the platforms the project needs (else the newest stable one) and the newest build tools (unless the build pins a version), where the user reads and accepts the licences. A failed or cancelled run removes `.qode-download` and the SDK folder if QODE made it and it is still empty. Closing the dialog during a download asks first.

Verified: `ZipExtract` unpacks a zip of the real `cmdline-tools/latest` identical to the original (`diff -r`) with the exec bits kept; the manifest parser finds 328 packages, the Linux / Windows archives with their SHA-1, `platforms;android-37.2` and `build-tools;37.0.0` (November 2026). The download itself was not run from the development shell (no Qt request got through there, the JDK download's included).

**Status bar** (next to Kotlin / Java / Gradle, Android builds only; `window/MainWindowAndroid.cpp`, called from `updateJvmStatus`):

- **AGP x** (the robot in `Theme::brandAndroid`) opens the declaration. It shows ⚠ when:
  - the wrapper's Gradle is older than `Agp::minGradle`. A click then offers **Update Wrapper**, which rewrites `distributionUrl` through `JvmTools::setWrapperVersion`.
  - a module's compileSdk or targetSdk needs a newer AGP
  - the project JDK is older than `Agp::minJava`. The Java button warns about this too.

  AGP runs inside Gradle's JVM, so `JdkScanner::needsOf` takes it into account as well (`Needs::agp` / `agpJava`): `forGradle(…, minJava)` only picks a JDK of at least `Agp::minJava` for the Kotlin / Java servers' Gradle import, the download offer (`offerJdkFix`) names a release that satisfies both Gradle and AGP, and **Project > Project JDK…** warns when the selected JDK is too old for the AGP (✓ when it is fine).
- The AGP ⚠ also covers `AndroidProject::composeProblems`: Compose turned on without the Compose compiler plugin under Kotlin 2.
- **API x** shows the main module's compileSdk (the first application module), lists every module's compileSdk / minSdk / targetSdk with locations, the SDK, and what it lacks. It shows ⚠ when there is no SDK or a needed package is missing, and a click opens the SDK dialog.

They refresh when a build file, version catalog, `gradle.properties`, `local.properties`, `AndroidManifest.xml` or the wrapper properties are saved, when the SDK dialog closes, and when `AndroidProject::isFresh` says the build changed outside QODE. Tooltips end with "Android is a trademark of Google LLC.".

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
- **Command-line Tools download:** the manifest's `windows` archive on Windows, `linux` on Linux; `ZipExtract` is the same code on both (the mode bits only matter on Unix). The default folder comes from `Platform::androidSdkDefaultDir()`. `exportRoot` uses `qputenv` with the local 8-bit encoding: an SDK path with characters outside the Windows ANSI code page would not reach child processes intact.
- **Tools:** `AndroidSdk::tool` finds `adb.exe`, `emulator.exe`, `sdkmanager.bat` and `avdmanager.bat` with no `#ifdef`. The sdkmanager line is written for sh and translated for the Windows shell by `runInTerminal`.
- **Run configurations:** `gradlew.bat` comes from `Platform::wrapperCommand`, `adb.exe` from `AndroidSdk::tool`; the `install && adb shell am start` line is written for sh and translated for cmd / PowerShell by `runInTerminal`.
- **Devices, run and debug:** adb and the Run / live reload Gradle are started directly (`Platform::setCommand`: `gradlew.bat` through cmd on Windows; `ProcessTree::stop` answers its "Terminate batch job"); the deploy task calls adb with Java's `ProcessBuilder`. The test lines in the terminal (`ANDROID_SERIAL=… gradlew …`) are sh, translated by `runInTerminal` (`$env:ANDROID_SERIAL` in PowerShell, `set` in cmd). The run, live reload, logcat and debug flow was tried on Linux only (Ubuntu, emulator 37.2, Pixel 9 AVD with Android 16). USB devices on Linux may show `no permissions` (udev rules / `plugdev`): the device menu shows adb's message (a fuller hint is Phase 12). Logcat's `getprop ro.build.version.sdk; date …` is one argument to adb, run by the device's shell (no cmd or PowerShell in between, so the `;` and `%` stay as they are).
- **Emulators:** started with `QProcess::startDetached` on both; whether `emulator.exe` then opens a console window of its own on Windows was not checked. `Platform::processAlive` is `kill(pid, 0)` on Unix and `OpenProcess` + `GetExitCodeProcess` on Windows; on Windows the launcher may start qemu as a child instead of exec'ing it, which would end the watch early with "the emulator ended" while it keeps starting (not tried).
- **Lint:** the `gradlew … lint<Variant>` line is translated for the Windows shell by `runInTerminal`; SARIF URIs go through `Platform::uriToPath` (`file:///C:/…`); suppressions keep the file's line endings only where they insert after a line (a `\r\n` file gets `\n` inside the inserted text: not tried).
- **Build check:** `gradlew.bat` through `Platform::setCommand`, stopped with `ProcessTree::stop` / `kill`; the resource blame paths are read with `/` separators from AGP's JSON (on Windows AGP writes them with `\\`: not tried). The Kotlin server index folder is `%LOCALAPPDATA%\JetBrains\IntelliJServer` by assumption, not checked.
- **Compose helpers:** the preview names go to the device shell in single quotes through the deploy task's `ProcessBuilder` (no cmd in between); Gradle receives them as `-P` values, which on Windows pass through `gradlew.bat` (a function name in backticks with spaces would need quoting there: not tried).
- **Resources and manifest:** paths are compared with '/' separators (`res` folder test, `src/<set>/res` icon); the SDK platform's data files are the same on both OSes. Not tried on Windows.
- **Chat tools:** the screenshot reads adb's PNG from stdout (`exec-out` is binary-safe on both); the tools reuse Run, the check and lint, so what differs per OS there differs here too. Tried on Linux only.
- **Not yet tried on Windows:** the Android bar, devices, `track-devices`, emulators and the device actions, live reload, the Logcat panel, Run / Debug / Stop / Restart on a device, Android test lenses, the Android run configurations, SDK discovery, the inventory, the SDK dialog (sdkmanager through cmd / PowerShell), the Command-line Tools download, the `ANDROID_HOME` export and the template build.
