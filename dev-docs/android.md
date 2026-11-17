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

## Linux and Windows

- **SDK folders:** Android Studio installs the SDK to `~/Android/Sdk` on Linux and `%LOCALAPPDATA%\Android\Sdk` on Windows. Its settings live under `~/.config/Google` (`$XDG_CONFIG_HOME`) on Linux and `%APPDATA%\Google` on Windows.
- **Not yet tried on Windows:** SDK discovery.
