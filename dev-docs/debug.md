# Debug adapters (DAP)

The JVM debugger (JDWP, `debug/DebugWorker`) is described in [jvm.md](jvm.md). This file covers the second backend of
the same `DebugSession`: programs started under a **Debug Adapter Protocol** adapter, for native code (C, C++, Rust) and
Python. Both backends sit behind the same calls and signals, so `DebugPanel`, the gutter breakpoints and the chat's
debug tools work with either.

## Pieces

- **`debug/DapClient`**: the protocol over the adapter's stdin / stdout. `Content-Length` framing as in LSP, but not
  JSON-RPC: requests carry `seq` / `command`, responses `request_seq` / `success` / `message`, events `event`. Callbacks
  per request; `adapterEvent` for events (not `event`: that would hide `QObject::event`), `reverseRequest` for requests
  from the adapter (answered "not supported" for now: QODE does not offer `runInTerminal`, so the program's output
  arrives as `output` events). The adapter is started with `Platform::setCommand` and `ProcessTree::track`, so it and
  the program it starts go when QODE goes; `kill()` ends the tree. Its stderr is kept (`stderrLines`, last 200).
  Something on stdout that is not a header is skipped up to the next `Content-Length`.
- **`DebugSession::startDap(DapLaunch, breakpoints, breakOnUncaught)`** (`debug/DebugSessionDap.cpp`): `initialize`
  (lines and columns 1-based, `pathFormat: path`), then `launch` with the adapter's arguments. The breakpoints, the
  exception filter and `configurationDone` go when the `initialized` event arrives, not after the launch response:
  debugpy answers `launch` only after `configurationDone`. **gdb** is the other way round: it sends `initialized`
  right after `initialize`, and gdb 14 / 15 run the program as soon as `launch` arrives (gdb 16 waits for
  `configurationDone`), so requests sent after `launch` raced the running program (`setFunctionBreakpoints` failed
  with "notStopped", line breakpoints only worked because they won the race). For gdb, `launch` is held back
  (`m_dapLaunch`) and sent from the `initialized` handler after the breakpoint requests and before
  `configurationDone`, which suits both gdb versions. A failed `launch` ends the session with the adapter's
  message. Every callback checks that its client is still `m_dap`, so a replaced session's late answers are dropped (the
  JDWP half uses `m_generation` for the same).
- **Mapping to the JDWP-shaped types** (`DebugTypes.h`): a DAP frame → `DebugFrame` (`frameId` = the frame id,
  `method` = its name, `sourceName` / `path` from its source; `className` / `pkgPath` empty, so the panel shows the bare
  name and does not run the JVM source resolver on it; a path that does not exist is cleared). A variable →
  `DebugVariable` with `objectId` = `variablesReference` (expandable when > 0). Stops: `threads`, then `exceptionInfo`
  for an exception stop when the adapter supports it ("IndexError: list index out of range"), then `stackTrace` (64
  frames), then `stopped()`.
- **Variables of a frame**: `scopes`, then the cheap scopes (arguments, locals; at most 3) are fetched and joined in
  order, and the others become entries that open on demand. gdb marks neither its Registers scope nor globals as
  `expensive`, so a scope is also folded by its `presentationHint: registers` or its name (Register… / Global…);
  otherwise every register (zmm0–31 …) was listed under the locals.
- **Evaluate** uses `context: "watch"`: with `"repl"` gdb (and lldb-dap) take the text as a debugger command ("a[1] + n"
  → "Ambiguous command").
- **Steps**: `next` / `stepIn` / `stepOut` with `granularity: line`, `continue`, `pause` (the first known thread). The
  state goes to Running on the request and to Suspended on the next stop; `continued` events also count.
- **Stop**: `disconnect {terminateDebuggee}`, the process killed 1 s after the answer or after 4 s without one. A
  `terminated` event also disconnects. The session ends (`finished`) when the adapter process ends; the reason is the
  `exited` event's code ("the program exited with code 0") when there was one, or "Stopped." (or the caller's reason)
  after a stop: the exit code of the program the stop killed is not reported.
- **Output**: `output` events become `output(category, text)` (telemetry dropped). gdb sends its own messages
  ("Reading symbols …", "Breakpoint 1 at …") as `stdout` too; everything before the adapter's `process` event is
  turned into `console`, which the panel shows muted. gdb also puts the program's stderr into `stdout` events (one
  terminal).
- **Rust panics** (`DapLaunch::panicFunctions`): Rust has no exception filter, so with "Stop on uncaught exceptions" on,
  a Rust program gets function breakpoints on `rust_panic` and `__rustc::rust_panic` (the symbol's name in recent
  Rust, ~1.90 on; the older one stays pending, harmless). A stop whose top frame is `…rust_panic` becomes an
  `exception` stop (gdb calls it "breakpoint", lldb-dap "function breakpoint"), its text the panic hook's lines from
  the program's output ("panicked at src/main.rs:6:5: attempt to divide by zero"), read once the stack is in since
  the output may arrive after the stop.
- **Breakpoints** are sent per file by path (`setBreakpoints`); a file that no longer has any is sent once more with
  none. `breakpointVerified` reports the line the adapter answered with.

## Adapters (`debug/DebugAdapters`)

- **Native**: GDB 14 or newer (`gdb --quiet -iex "set debuginfod enabled off" -i dap <program>`: no debuginfod, so a
  debug run never downloads and gdb does not ask; the program on the command line so its symbols are loaded before
  the breakpoints come and they are verified at once instead of pending. The version is the last number on `gdb --version`'s first line,
  read once per QODE run), else lldb-dap (also `lldb-dap-NN`, `lldb-vscode[-NN]`, `/usr/lib/llvm-NN/bin`, newest first).
  Both are looked for on PATH and in `Platform::languageServerDirs` (LLVM and MSYS2 on Windows). `nativeLaunch`: gdb gets
  `program`, `args`, `cwd`, `stopAtBeginningOfMainSubprogram: false`; lldb-dap the same with `stopOnEntry: false`.
- **Python**: `interpreter -m debugpy.adapter` when `import debugpy` works in that interpreter (a found one is cached per
  interpreter and its modification time; a missing one is looked for again each time, so an install is picked up).
  `pythonLaunch`: `program` or `module`, `python: [interpreter]`, `justMyCode`, `console: internalConsole`,
  `redirectOutput`. The uncaught-exception filter is the adapter's filter whose id contains "uncaught".
- `Found::problem` says why none was found ("GDB 12.1 is too old …", "debugpy is not installed in …") and
  `Found::install` how to get one (the distro's gdb / lldb, LLVM or MSYS2 on Windows, `<venv python> -m pip install
  debugpy`). Installing is left to the user or to a later consent dialog; nothing is installed by itself.

- **Helpers**: `languageOf(path)` ("jvm" / "native" / "python" / ""): whose breakpoints a file's are;
  `isNativeProject(root)`: Cargo.toml, CMakeLists.txt, a Makefile, meson.build or a qmake .pro at the root;
  `programCandidates(root, file)`: executables newest first in build*, cmake-build-*, out, bin, target/debug (3 levels,
  CMakeFiles / deps / incremental / nested build folders skipped) and next to the file; ELF files on Unix (shared
  libraries left out), .exe on Windows.

## Native debugging in the window (`window/MainWindowDebugNative.cpp`)

- **Where Debug goes native**: a C / C++ / Rust file is current (checked before the JVM cases), or, after them, the
  project is native (`isNativeProject`) and has no JVM build (`nativeDebugContext`). Debug (Shift+F9) shows there, and
  Run > Debug Program… (always asks) too.
- **Gutter breakpoints** are enabled in C, C++ and Rust files (`wireJvm`). `m_breakpoints` keeps all files;
  `breakpointSpecs` hands a session only the files of its language (`m_debugLanguage`, set by every start), so a gdb
  session never gets .kt files and a JVM session never gets .c files.
- **Which program** (`debugNative`): a missing adapter shows `Found::problem` and the install hint (the chat gets the
  same as its error). Then the `program` given (the chat), else the one remembered for the project
  (`SettingsManager::debugProgram`: program, args, working folder, relative to the project when inside it), else in a
  Cargo project `cargo build --message-format=json-render-diagnostics` (with the run configuration's `--bin`) in a
  QProcess and the `compiler-artifact` executable of the bin target (the package's name preferred), else the Debug
  Program dialog: an editable list of `programCandidates`, Browse…, arguments (split with `QProcess::splitCommand`),
  working folder (default: the project), a hint to build with `-g`, the debugger found. In a Cargo project an empty
  Program means "build with cargo". The choice is remembered.
- **Stale program**: before starting, a C / C++ / Rust file of the project (the current one, those with breakpoints,
  open ones) changed after the program was built asks "Build it first?" with Debug Anyway. Nothing is built for C /
  C++: QODE does not know the build command; Cargo builds are always fresh.
- **Panel**: `setTarget` (the program's name), "Building with cargo…" while it builds (`setStatus`), the build's errors
  in a message box (details: the last 30 lines of cargo's stderr) and as the session's end reason. "Stop on uncaught
  exceptions" is hidden for C / C++ (gdb has nothing to stop on) and shown for Rust (panics). The **OUTPUT** box under
  the breakpoints shows what the adapter's program prints (stderr in red, debugger messages muted; 2000 lines); it is
  emptied and hidden when a session starts and appears with the first output. A JVM program prints in the terminal as
  before. On an exception stop the first frame in a project file is selected (a Rust panic stops inside std).
- The program's stdin is not connected: a program that reads input waits forever (debug_state then says "running").

## Python debugging in the window (`window/MainWindowDebugPython.cpp`)

- **Where Debug goes to debugpy**: a `.py` file is current (checked right after C / C++ / Rust files), or after the JVM
  and native cases the project looks like Python (`pythonDebugContext`: pyproject.toml, setup.py, requirements.txt or
  `.py` files at the top; cheaper than `PythonProject::detect`, since it runs on every action update). Gutter
  breakpoints work in `.py` files.
- **Interpreter** (`debugPythonInterpreter`): the active venv's python (`PythonEnv::activeVenv`), else the system one.
  **What runs**: the given program (`app.py`, or `-m module`), else the current `.py` file, else the project's run
  configuration (`PythonProject::runCommand`, `<python> -m pkg args` or `<python> script.py args`). Working folder: the
  project. `justMyCode` is on, the uncaught-exception filter follows the panel's check box, output arrives through
  `redirectOutput` into the OUTPUT box.
- **No debugpy**: with a venv, a question offers Install debugpy, which opens Python Packages and runs
  `installNow({"debugpy"})` (Debug again afterwards: `DebugAdapters::python` looks again since a missing debugpy is not
  cached); without a venv, a note says to make one in Python Packages and opens it. Nothing is installed into the
  system Python. The chat gets the problem and the pip command as its error.
- debugpy gives a frame's source as a path only: the name is taken from it.
- **A Django / Flask / FastAPI server** (see [python.md](python.md)): `debugPythonServer` restarts it under
  `debugpy --listen` and `attachPythonServer` attaches once it is up (`DebugAdapters::pythonAttach`: `connectPort`, so
  `DapClient::connectTo` talks TCP to debugpy's own adapter instead of starting one; `DapLaunch::attach` sends
  `attach`). `m_pythonAttachPending` covers the wait (debug_state says "starting"). A stop brings the Debug panel
  forward even when another right-hand panel came up meanwhile (the HTTP Client whose request reached the breakpoint).
- **Chat**: `debug_start` with program "server" waits only until the server runs (not for a stop) and answers with its
  url; `http_request` returns "paused at a breakpoint" when the debugged server stops during the request instead of
  waiting for a response that comes only after a continue.

## Chat tools (group `debug`)

The group was called `jvm_debug`; saved chats with that name are read as `debug` (`AgentSession`), so their tool
declarations stay the same set (the descriptions changed with this version, one cache miss). It is offered when the
project has Java / Kotlin, C / C++ / Rust or Python files, a JVM build or a native project. `debug_breakpoints` takes C / C++ /
Rust and Python files. `debug_start` debugs Python for a `.py` path, a `program` ending in `.py` or starting with
`-m `, or a Python project with nothing else to debug. `debug_start` takes `program` and `args` for native code; without `program` it uses the remembered one or
Cargo, and without either it fails with the candidates found ("pass program … Found: build/app"), since the chat never
opens the dialog (`NativeDebugRequest::interactive` false). While cargo builds, `debug_state` answers `building`, which
the start's wait treats as not settled. `debug_state` has an `output` field (the last 3000 characters) for adapter
programs, and without `frame` shows the first frame in a project file (a panic or a JVM exception thrown in a
library). Claude Code gets the same tools (QodeMcp's instructions and the `qode:debug` skill say C / C++ / Rust).

Breakpoint options (condition, hit count, log message; see [jvm.md](jvm.md#debugger)) reach an adapter in
`setBreakpoints` as `condition`, `hitCondition` (the count as a plain number) and `logMessage`, each only when the
adapter's capabilities have `supportsConditionalBreakpoints` / `supportsHitConditionalBreakpoints` /
`supportsLogPoints`. The adapter evaluates them (the condition in the program's language) and prints logpoints as
`output` events, which land in the panel's output box and `debug_state`'s `output`. How a plain number in
`hitCondition` is read is the adapter's choice (debugpy: that hit; gdb: an ignore count). Not tried against
an adapter yet; exception breakpoints by class are JVM only.

## Tested

With a throwaway harness (a console program linking the debug sources, not part of the build) on Ubuntu 24.04:

- GDB 15.1 on a C program with an off-by-one loop: the breakpoint was verified, the stop showed `sum` / `main` with
  their files and lines, the locals (`a`, `n`, `i`, `total`, Registers folded), `a[1] + n` evaluated to 6, two steps,
  the breakpoint removed while paused, the program's output as `stdout` events, "the program exited with code 0".
- debugpy 1.8.22 in a venv on the same loop in Python: the same, plus the uncaught `IndexError` stopping the program with
  "IndexError: list index out of range" (exception filter + `exceptionInfo`), then Stop.

In QODE (Xephyr, Ubuntu 24.04, GDB 15.1, Rust 1.99):

- A Make project with the C off-by-one: Debug found `build/app` in the dialog, stopped at main.c:7 with `a n i total`
  and Registers folded, the breakpoint removed and F9 ran it to the end with "start / sum = -11974" in OUTPUT; a
  second Debug went straight to the remembered program, and after touching main.c asked to build first.
- A Cargo project: Debug built with cargo (no dialog), stopped at main.rs:6, `values` (a Vec) expanded to its three
  elements, `total / 2` evaluated. A division by zero stopped as "Uncaught exception: panicked at src/main.rs:6:5:
  attempt to divide by zero" with Fix with QODE. With an isolated HOME cargo failed (no rustup toolchain) and the
  message box showed rustup's error.
- The chat (Gemini 3.5 Flash-Lite): "main.c prints a wrong sum, use the debugger (program: build/app)" set a
  breakpoint, started with `program`, read `sum = -12038` from `output` and named the `i <= n` loop; in the Rust
  project "the program crashes, find why with the debugger" read the debug skill, started the Cargo project, stopped
  at the panic and explained the division by zero. Both cleared their breakpoints and stopped.

- Python (a venv without debugpy): Debug offered Install debugpy, Python Packages installed 1.8.22, the next Debug
  stopped at app.py:4 with `i t values`, and with the breakpoint removed the uncaught `IndexError` stopped with
  `i = 3` and Fix with QODE. From the chat ("app.py crashes, find why with the debugger") the model read the debug
  skill, continued through the breakpoint to the exception and explained the `range(len(values) + 1)`.

- A Flask app (Flask 3, debugpy 1.8.22): Debug on the bar restarted it under debugpy, a request (curl) stopped at
  the route's breakpoint on its request thread, Continue answered it, Stop stopped the server ("Flask stopped"). The
  chat ("debug the Flask server, send the request in api.http, tell me s and i") started it with program "server",
  `http_request` came back paused, then debug_state / steps gave `s = 0, i = 1`; server_start from the chat and the
  preview showed the page, and an edit reloaded it. A FastAPI app without uvicorn showed "uvicorn is not installed".
  Django was not tried.

Not tried: lldb-dap (not installed here), attach to anything but debugpy, several threads, `runInTerminal`, CMake / qmake build
folders in the dialog (only the Make project's build/), a program that reads stdin.

## Linux and Windows

The client and the session are platform-neutral (`Platform::setCommand`, `ProcessTree`). On Windows the native adapter
is lldb-dap from LLVM or GDB from MSYS2 (found through `languageServerDirs`); programs built with MSVC need Microsoft's
debugger, which is not open source, so only MinGW / clang builds can be debugged. `programCandidates` looks for .exe
files there (`Platform::exeSuffix`). Cargo on Windows builds with the MSVC toolchain by default, whose PDB debug
information gdb cannot read: a Rust program there needs the GNU toolchain (or lldb-dap). None of this was tried on
Windows.
