---
name: android
description: Build, check, run and look at an Android app with QODE's tools (compile check, run on a device or emulator, screenshot, logcat, resources and translations). Use after changing an Android app's code or resources, or when it crashes or shows the wrong thing.
---

# Android app in QODE

QODE builds the app with Gradle and puts it on a device with adb. Use its tools, not `gradlew` / `adb` in {{Bash}}: a second Gradle build waits for QODE's, and QODE's Logcat panel, Problems and live reload only follow its own runs.

1. **Compile.** After editing, `{{tool:android_check}}`: it compiles Kotlin, Java, Compose, resources and the manifest as the build does (seconds when Gradle is warm) and lists the errors. Fix them and check again. The Kotlin language server does not know new resources or R and misreads some Compose code: where it disagrees with `android_check`, `android_check` is right.
2. **Run.** `{{tool:android_run}}` builds, installs and starts the app on the device in use and waits. It answers with the build errors, or with the app's warnings and errors from its first seconds and whether it crashed. The user approves each run.
   - `{{tool:android_status}}` lists the devices and the emulators that can start. Pass `device` (a serial or an emulator name) to use another one; a stopped emulator is started (it takes a minute or two).
   - With live reload on (the status says so), every saved change rebuilds and restarts the app by itself: after more edits, `android_check` reports that build's result, so you need no second run.
   - `action: "restart"` starts the installed app again without a build; `action: "stop"` stops it.
3. **Look.** `{{tool:android_run}}` with `screenshot: true` answers with the resumed activity and a picture of the screen after the start; `{{tool:android_screenshot}}` shows you the screen at any time. A screen deeper in the app: `{{tool:android_launch}}` starts an activity (`activity: ".DetailActivity"`) or opens a deep link (`uri`), with `extras` as `name=value`; `{{tool:android_status}}` lists the exported activities and the app's deep links. A composable with `@Preview` functions can be checked without a device: `{{tool:compose_previews}}` with `file` builds the module and returns small pictures of its previews (and each one's error). Check that the change shows as intended before you answer. The user does not see your screenshots: when they ask to see the screen, pass `show: true` and it opens in QODE.
4. **Crashes and logs.** A crash right after `{{tool:android_run}}` comes back in its answer: the stack trace (`crash`), the resumed activity and a picture of the screen. `{{tool:logcat}}` returns the app's newest log entries (the app's only, level I and up by default). Queries: `is:crash`, `level:E`, `tag:MyTag`, `message:"text"`, `-tag:Noise`, plain words. A crash's stack trace names the file and line: read that code, fix it, check, run again.
5. **Lint** when asked for a review or before a release: `android_check` with `lint: true` (slow); its findings also go to `{{tool:get_problems}}`.
6. **Resources.** `{{tool:android_resources}}`: `list` (optionally `type` / `query`) and `get` show the strings, colours, drawables … with their values and the folders that vary them; `missing_translations` lists, per language folder, the strings it lacks. To add or change a string, colour, dimen, bool or integer use `set` (`folder: "de"` for a translation): it escapes text (apostrophes, quotes, `@`, new lines), finds the right file and keeps the rest of the file as it is. `remove` deletes one (from one folder or all). New code then refers to `R.string.name` / `@string/name`.

Tell the user what changed on the device, not the tool calls you made.
