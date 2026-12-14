#pragma once

#include "debug/DebugSession.h"

#include <QString>
#include <QStringList>

// The debug adapters QODE can start for DebugSession::startDap: what is installed, how to start it for a program, and
// how to get one that is missing. Adapters are found on PATH (plus Platform::languageServerDirs: LLVM and MSYS2 on
// Windows); their versions are read once per QODE run.
namespace DebugAdapters {

struct Found {
    QString id;       // "gdb", "lldb-dap", "debugpy"
    QString name;     // "GDB 15.1", "lldb-dap", "debugpy 1.8"
    QString program;  // the adapter's program ("" = none found)
    QStringList args; // "-i", "dap" / "-m", "debugpy.adapter"
    QString problem;  // why none was found ("GDB 12.1 is too old: debugging needs GDB 14 or newer")
    QString install;  // how to get one (a command to run, or where to get it)
    bool ok() const { return !program.isEmpty(); }
};

// Native programs (C, C++, Rust …): gdb 14 or newer (it speaks DAP itself), else lldb-dap (lldb-vscode before LLVM 18).
Found native();
// Python: `interpreter -m debugpy.adapter` when debugpy imports in that interpreter (the project's venv).
Found python(const QString &interpreter);

// A ready-to-start session: the adapter plus the launch arguments it understands for `program`.
DapLaunch nativeLaunch(const Found &adapter, const QString &program, const QStringList &args, const QString &workDir);
// `script` is a .py file, or a module when `module` is set (`python -m module`).
DapLaunch pythonLaunch(const Found &adapter, const QString &interpreter, const QString &script, bool module, const QStringList &args,
                       const QString &workDir);

// A program already running under `python -m debugpy --listen 127.0.0.1:<port>` (a web server): the adapter attaches.
DapLaunch pythonAttach(const Found &adapter, int port, const QString &workDir);

// Which debugger a source file's breakpoints are for: "jvm" (.kt / .java / .kts), "native" (C, C++, Rust), "python"
// (.py), "" for others.
QString languageOf(const QString &path);
// A project built to a native program: Cargo.toml, CMakeLists.txt, a Makefile, meson.build or a qmake .pro at the root.
bool isNativeProject(const QString &root);
// Executables that may be the program to debug, newest first: in the project's build folders (build*, cmake-build-*,
// out, bin, target/debug) and next to `sourceFile`. ELF files on Unix (no shared libraries), .exe on Windows.
QStringList programCandidates(const QString &root, const QString &sourceFile);

} // namespace DebugAdapters
