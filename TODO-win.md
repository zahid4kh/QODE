# TODO-win.md

Windows checks for everything on `qode-dev-ff` since 2.3.0 (80 commits), before merging into `main` and tagging 2.4.0. Each item was written and tried on Linux only. Try features in a scratch project (e.g. a copy of `D:\deskit`), not in a project you care about. Fix what breaks on this branch, note it in the matching `dev-docs/` file's "Linux and Windows" section, and tick it here.

## 1. Build

- [ ] `scripts\win\compile.bat` builds clean (no new warnings, MSVC); `build-win\qode.exe` starts with a double-click.
- [ ] `scripts\win\compile.bat noweb` builds clean.
- [ ] Help > About says 2.4.0; Help > What's New in QODE shows the 2.4.0 notes.
- [ ] `scripts\win\build-installer.ps1` (both flavours): setup installs, starts, uninstalls; the uninstaller's list of QODE's files (`qode.exe --qode-files list`) is right.
- [ ] Tests (`tests/`, `scripts/test.sh`) don't run on Windows yet: `tests.pro` links `build/.obj/*.o` (MSVC: `release/*.obj`) and the runner is bash. Optional: a `tests.pro` scope for MSVC objects and a `scripts\win\test.bat`.

## 2. Look and editor

- [ ] Themes: Dark (walnut brown) and Monochrome Light (warm paper chat) look right; switching themes repaints everything.
- [ ] Editor tabs: wave-shaped selected tab, icon / name / close X on one line, hover pill, dragging a tab, at 100 % and 150 % display scaling. Same in the Gradle and Maven panels' tab rows.
- [ ] Rounded, eased selection in the editor and in the chat input (mouse, Shift+arrows, Ctrl+A, multiple cursors, overwrite-mode caret).
- [ ] Welcome page: Resume card (branch, uncommitted count, last file), action cards, recent projects with kind badges, "Your machine" strip finds the JDK, Android SDK, device, Python (`py`, not the Store stub), Node, git, Claude Code (`claude.cmd`), Rust; its chips open the right dialogs / pages.
- [ ] Suggest Next Lines as You Type (View > Code Insight, off by default): grey line after a pause, Tab accepts, a completion list clears it.
- [ ] Inline edit (Ctrl+K): request works; closing the tab or the window with the box open does not crash.
- [ ] Kotlin Go to Definition on a JDK class (`File`, `String`): opens the class from `lib\src.zip` (`jrt:///C:/…` path).

## 3. Kotlin server indexes

- [ ] Help > QODE's Files lists the indexes under `%LOCALAPPDATA%\JetBrains\IntelliJServer\workspaces` without counting nested items twice.
- [ ] Delete Index… asks first, deletes a selected index, refuses for the open project's index.
- [ ] ~20 s after start the background cleanup removes indexes whose project folder is gone and says so in the status bar; delete `%LOCALAPPDATA%\QODE-AGENTIC\lsp\kotlin-pruned` to run it again. (The move into QODE's cache is Unix-only; on Windows indexes stay in the JetBrains folder.)

## 4. QODE chat

- [ ] Act / Plan / Ask modes; Apply Plan with the step checklist (plan_progress).
- [ ] Explore helper (several explore calls side by side).
- [ ] Edit an earlier message; restore the project to before a message.
- [ ] Approval cards (Enter / Esc, Deny with a note); command permissions as prefixes (per chat / project / all), Command Permissions… dialog; a `.bat` / `.cmd` command line and a PowerShell-style path in a grant.
- [ ] Queued messages while a run goes; Send now.
- [ ] Image attachments (paste, drop, picture button).
- [ ] Context ring and click-to-compact.
- [ ] Mentions: @problems, @git, @terminal, @selection, @preview, @logcat.
- [ ] run_tests: Gradle (`gradlew.bat`), Maven (`mvnw.cmd`), pytest in the venv (`Scripts\`), cargo, vitest / jest (`npx.cmd`); failures with `C:\…:line` land in Problems.
- [ ] move_path updates imports / packages; one Undo reverts it (a folder move while files are watched: `WatchGuard`).
- [ ] Reject / Restore per file on change cards; Review Changes.
- [ ] Edited files no longer open as tabs; files keep their encoding and CRLF line endings after a chat edit.
- [ ] Meaning search (semantic_search with related words); Pause Embedding / Embed Only folders.
- [ ] A run ending in the background: desktop notice and the "QODE finished" chip.
- [ ] /init with an existing AGENTS.md; /rules.

## 5. Fix with QODE

- [ ] On the debugger's uncaught exception (JVM).
- [ ] On a failed `.http` request.
- [ ] On a failed build in the Gradle panel.
- [ ] Resolve with QODE on merge conflicts.
- [ ] On an Android crash in Logcat: includes the log before the crash and the screen after it.

## 6. MCP servers

- [ ] Stdio server still works (a `.cmd` server such as `npx`).
- [ ] HTTP server (Streamable HTTP and SSE): connect, list tools, call a tool, headers from mcp.json, reconnect after the server restarts.

## 7. Debugger

- [ ] JVM: breakpoint conditions, hit counts, logpoints, exception breakpoints.
- [ ] Native: C / C++ with gdb from MSYS2 or lldb-dap from LLVM (`Platform::languageServerDirs`); Rust with Cargo's MSVC toolchain (PDB debug info: lldb-dap needed, gdb can't read it); a panic shown as an exception; Debug Program dialog with an `.exe`.
- [ ] Python with debugpy in the venv (`venv\Scripts\python.exe`); the install offer when debugpy is missing.

## 8. Python and web

- [ ] Python server bar for Django / Flask / FastAPI: start / stop / restart (no stray `python.exe` left after stop), log, preview with auto-reload, attach debugger.
- [ ] Web App (Next.js) template: New Project, install in the terminal, dev server, preview.
- [ ] Preview route list (file-based routers; folders with Windows paths).
- [ ] Error overlay notice and Fix with QODE: `path:line` from a `C:\…` URL.
- [ ] Failed / slow requests in the console strip; preview_network, preview_snapshot, preview_check_routes.
- [ ] Missing env variables (`.env` files, `qEnvironmentVariableIsSet` case-insensitive).
- [ ] The chat's dev_server_after_edit check after an edit.

## 9. Android

- [ ] Emulator manager: New Emulator… (`avdmanager.bat`, JAVA_HOME), Manage Emulators… list from `%USERPROFILE%\.android\avd`, Start, Wipe Data, Delete.
- [ ] Launch Activity or Deep Link…: activity with extras; a deep link with `&` / `?` / spaces reaches the device intact (quoting for the device's sh, through `adb.exe`).
- [ ] android_run crash details: stack trace, resumed activity (`dumpsys … | grep` runs on the device), screenshot.
- [ ] Show changes since the last good run (local history snapshots per Run build, case of paths stable).
- [ ] Compose Preview gallery: This file / Whole module, Dark / 150 % variants, cache reused after a restart.
- [ ] Strings table: Translate Missing, needs-review marks.
- [ ] Gradle Build Doctor (Project > Gradle Build Doctor…, ⚡ in the Gradle panel): reads `%USERPROFILE%\.gradle`, the init script's history file is written (forward slashes), tasks never up to date across builds.

## 10. Claude Code view

- [ ] History lists VS Code / terminal / worktree conversations of the project (`cwd` with backslashes).
- [ ] Context meter; QODE's skills and system prompt load.

## Afterwards

- [ ] If fixes went in, add them to the 2.4.0 entry in `packaging/changelog` and to `whats-new/2.4.0.md`.
- [ ] Merge `qode-dev-ff` into `main`, tag `2.4.0`, push both, build the Windows installers and the .debs.
