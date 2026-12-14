# Python

## python

language server and packages.

**Server**: spec ids `python` (basedpyright: `basedpyright-langserver --stdio`, `wantsConfiguration`) and `ruff` (companion, `ruff server`, `languageIds` py→python), both `Installer::Pip` with `managedId` "python", i.e. one private venv `~/.local/share/QODE-AGENTIC/lsp/python` made by `lsp/PipInstaller` (uv when `LspServers::uvExecutable()` finds it — `uv venv` + `uv pip install` — else `python3 -m venv` + `pip install`; a failed uv run is retried once with pip; a venv it created itself is deleted again on failure/cancel; Debian's missing `python3-venv`, offline and externally-managed errors get friendly messages) with `dialogs/PipInstallDialog` (copy of the npm dialog) and `LspRemoveDialog::buildPip` (`rm -rf` of that folder). basedpyright needs no Node (it ships `nodejs-wheel-binaries`, ~300 MB total). `configurationFor` (LspManager.cpp) answers its `workspace/configuration` requests (sections `python` and `basedpyright`): `pythonPath` = the project venv's interpreter (`PythonEnv::venvPython(root, activeVenv(root))`), nothing is written into the project, `typeCheckingMode: standard` (basedpyright's own default is the noisy "recommended"), `disableOrganizeImports` (Ruff does that). basedpyright pushes diagnostics, ruff uses pull diagnostics (generic path). `LspManager::formatting` asks every ready server of a file (main first, then companions) so Ruff formats Python through LSP, and `Formatter` has a `ruff format` tool (before black) that also finds the managed copy.

**Environment**: `project/PythonEnv` (`findVenvs`, `activeVenv` = the project's chosen `SettingsManager::pythonVenv` else `findVenv`, `venvPython`, `venvVersion` from pyvenv.cfg); terminal activation, the language server and the package dialog all use `activeVenv`.

**Packages**: `python/PythonTools` (Qt Core only: the uv/pip command lines for create/install/uninstall/list, `splitRequirements` validates the install field, `packageForModule` maps `yaml`→`pyyaml` etc.) and `python/PackageManager` (runs them against the environment's own `bin/python`, so no shell activation is needed and system Python is never touched; one change at a time, listing on a separate process: `list` then `list --outdated`; uv when installed, else pip). `dialogs/PackagesDialog` (modeless, styled from `Theme`) lists packages with filter / "updates available", installs typed names or a requirements.txt / pyproject.toml (`-e`), upgrades and uninstalls selections, shows the live log, picks between several venvs and, in a project without one, offers to create `.venv`. `MainWindow::m_pythonPkgAct` (package icon) sits next to Run / Run Configuration in the main toolbar and is visible only while `PythonEnv::activeVenv` is non-empty (`updatePythonUi`, re-evaluated on project open/close and every 3 s by `m_venvTimer` so a venv made in the terminal shows up); View > Tool Panels > Python Packages… is always available. After packages or the environment change `restartPythonServer` restarts basedpyright so imports resolve. Alt+Enter on an unresolved import (`reportMissingImports` / `reportMissingModuleSource`, `unresolvedPythonImports`) adds "Install “pkg” in the virtual environment…" which opens the dialog and runs `PackagesDialog::installNow`. A venv created from the dialog offers to activate it in the terminal.

**Run**: `project/PythonProject::detect` (the last detector in `MainWindow::detectedRunCommand`, see [app.md](app.md)) recognises a root with pyproject.toml / setup.py / setup.cfg / requirements.txt or `.py` files and proposes, best first: `-m pkg` for each top-level package with a `__main__.py`, `main.py` / `app.py` / `run.py` / `cli.py` / `__main__.py`, `manage.py runserver`, the `[project.scripts]` of pyproject.toml that the venv has installed, then the tests (`-m pytest` when the venv has pytest, `-m unittest`). The commands start with the active venv's interpreter by path (`.venv/bin/python`), else `Platform::pythonCommand`, so they do not depend on the terminal having activated the venv. The per-file `.py` preset (`RunConfigDialog::presets`) stays `python3 {file}`, which runs in the venv when the terminal activated it.

**New project**: the Python Application template (`resources/templates/python-app`, [app.md](app.md)) checks the system Python (`PythonProject::systemPython`: path and version, asked once per process) and whether it can make a venv (`systemCanMakeVenv`: `import venv, ensurepip`), and creates `.venv` with `PackageManager::createVenv` before the project opens. A venv made by uv has no pip; the README says to use `uv pip` there.

**Debug**: Debug (Shift+F9) on a `.py` file or in a Python project runs it under debugpy in the active venv, with the
JVM debugger's panel, gutter and chat tools; a missing debugpy is offered for install through the Packages dialog. See
[debug.md](debug.md).

**Web server** (`python/PythonWebApp`, `PythonServer`, `PythonBar`, `window/MainWindowPythonServer.cpp`):
`PythonWebApp::detect(root)` finds a Django app (manage.py mentioning django → `manage.py runserver [port] [--noreload]`),
a Flask app (`x = Flask(` in app.py, main.py, … or a top-level package → `-m flask --app mod:var run --debug`, or
`--no-reload --no-debugger` under the debugger) or a FastAPI app (`x = FastAPI(` → `-m uvicorn mod:var [--reload]`),
run with the active venv's interpreter. `problem` is set when the venv lacks django-admin, flask or uvicorn and shows in
the bar. `PythonServer` is a `DevServer` (PYTHONUNBUFFERED=1, TERM=dumb, no PORT from the environment; "already in use"
and "No module named" become the failure); its address comes from the server's own "Running on" / "Uvicorn running on" /
"Starting development server at" line. `PythonBar` (toolbar, visible only for such an app; re-detects when the root's
files change) has start / stop, restart, Debug, the live preview (globe, target id `python`) and the log. The chat sees
it as server `python` (group `servers`; `preview` and `http` are offered too).

**Debugging the server**: Debug on the bar, Debug on a file of the app (not a script with its own `__main__` guard), or
the chat's `debug_start` with program "server": the server is stopped, started again as
`python -m debugpy --listen 127.0.0.1:<port> <args without reload>` (one process: a reloader would start a second one
the debugger does not see), and once it printed its address the session connects to that port over TCP (debugpy
`--listen` runs its own adapter there; a second stdio adapter told to "connect" to it never answers) and sends
`attach`. Ending the session detaches (`terminateDebuggee` false) and the window stops the server; stopping the server
ends the session. A restart of a debug run debugs again.

## Linux and Windows

- **venvs:** `bin/python` on Linux, `Scripts\python.exe` on Windows. Use `Platform::venvBinDir` / `venvProgram`.
- **Interpreter:** `Platform::pythonInterpreter` gives `python3` on Linux. On Windows it asks `py -3` first and never uses the `WindowsApps\python.exe` Store stub, which opens the Store instead of running.
- **pip:** always `python -m pip`. Read output with `Platform::decodeOutput`.
- **Web server:** detection and the command lines are the same; the server runs through `Platform::setShellCommand`. Not tried on Windows.
- **Run commands and the template:** the venv interpreter is `.venv/Scripts/python.exe` on Windows (`venvPython`, `PythonProject`); cmd gets it with backslashes through `ShellSyntax`. The template and the run detection were tried on Linux only.
