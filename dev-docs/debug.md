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
  debugpy answers `launch` only after `configurationDone`. A failed `launch` ends the session with the adapter's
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
  `exited` event's code ("the program exited with code 0") when there was one.
- **Breakpoints** are sent per file by path (`setBreakpoints`); a file that no longer has any is sent once more with
  none. `breakpointVerified` reports the line the adapter answered with.

## Adapters (`debug/DebugAdapters`)

- **Native**: GDB 14 or newer (`gdb --quiet -i dap`; the version is the last number on `gdb --version`'s first line,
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

## Tested

With a throwaway harness (a console program linking the debug sources, not part of the build) on Ubuntu 24.04:

- GDB 15.1 on a C program with an off-by-one loop: the breakpoint was verified, the stop showed `sum` / `main` with
  their files and lines, the locals (`a`, `n`, `i`, `total`, Registers folded), `a[1] + n` evaluated to 6, two steps,
  the breakpoint removed while paused, the program's output as `stdout` events, "the program exited with code 0".
- debugpy 1.8.22 in a venv on the same loop in Python: the same, plus the uncaught `IndexError` stopping the program with
  "IndexError: list index out of range" (exception filter + `exceptionInfo`), then Stop.

Not tried: lldb-dap (not installed here), attach requests, several threads, `runInTerminal`.

## Linux and Windows

The client and the session are platform-neutral (`Platform::setCommand`, `ProcessTree`). On Windows the native adapter
is lldb-dap from LLVM or GDB from MSYS2 (found through `languageServerDirs`); programs built with MSVC need Microsoft's
debugger, which is not open source, so only MinGW / clang builds can be debugged. None of this was tried on Windows.
