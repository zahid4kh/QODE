#pragma once

#include "debug/DapClient.h" // the full type behind QPointer (Qt 6.4)
#include "debug/DebugTypes.h"

#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QStringList>

class DebugWorker;
class QThread;

// A program started under a debug adapter (the Debug Adapter Protocol half of a session; debug/DebugAdapters finds one).
struct DapLaunch {
    QString adapter;         // the adapter's program: gdb, lldb-dap, the venv's python
    QStringList adapterArgs; // -i dap, -m debugpy.adapter …
    QString adapterId;       // initialize's adapterID: "gdb", "lldb-dap", "debugpy"
    QString workDir;
    QJsonObject launch;      // the launch request's arguments (program, args, cwd …; adapter specific)
    QStringList panicFunctions; // functions that count as an uncaught exception (Rust's rust_panic)
    bool attach = false;        // send `attach` (to a program already running, e.g. debugpy --listen) instead of `launch`
    int connectPort = 0;        // > 0: no adapter process; connect to the adapter listening on 127.0.0.1:connectPort
};

// One debug session at a time, with one of two backends behind the same calls and signals (the panel, the gutter and
// the chat's debug tools use either):
// - JVM (start): the JVM runs in the terminal with a JDWP agent listening on a port QODE picked (suspend=y, so nothing
//   runs before the breakpoints are in place), and the session attaches to it. The JDWP client (DebugWorker) runs on its
//   own thread.
// - Debug adapter (startDap, DebugSessionDap.cpp): native programs through gdb / lldb-dap, Python through debugpy. The
//   adapter starts the program; its output arrives as output().
class DebugSession : public QObject
{
    Q_OBJECT
public:
    enum class State { Idle, Connecting, Running, Suspended };

    explicit DebugSession(QObject *parent = nullptr);
    ~DebugSession() override;

    static int freePort();
    // The JVM option that makes a JVM wait for the debugger on `port`.
    static QString agentOption(int port);

    // Attaches to the JVM that is about to listen on `port` (it may still be building: waits up to `waitMs`).
    void start(int port, const QList<DebugSourceBreakpoints> &breakpoints, bool breakOnUncaught, int waitMs = 10 * 60 * 1000);
    // Starts `launch.adapter`, initializes it, launches the program and, once the adapter is ready, sends the breakpoints
    // (by file path) and the uncaught-exception filter when it offers one.
    void startDap(const DapLaunch &launch, const QList<DebugSourceBreakpoints> &breakpoints, bool breakOnUncaught);
    bool isDap() const { return m_dap != nullptr; }
    State state() const { return m_state; }
    bool isActive() const { return m_state != State::Idle; }
    const DebugStop &lastStop() const { return m_stop; }

    void setBreakpoints(const QList<DebugSourceBreakpoints> &breakpoints);
    // JVM only: kept for the next start too.
    void setExceptionBreakpoints(const QList<DebugExceptionBreakpoint> &breakpoints);
    void resume();
    void stepOver() { step(1); }
    void stepInto() { step(0); }
    void stepOut() { step(2); }
    void pause();
    void stop(bool terminate = true, const QString &reason = QString());
    void selectThread(quint64 thread);
    // Each returns the token its answer (variables / evaluated) carries.
    int selectFrame(quint64 thread, int frameIndex);
    int expand(quint64 objectId);
    int evaluate(quint64 thread, int frameIndex, const QString &expression);

signals:
    void stateChanged();
    void attached(const QString &vm);
    void stopped(const DebugStop &stop);
    void variables(int token, const QList<DebugVariable> &vars);
    void evaluated(int token, const DebugVariable &result, const QString &error);
    void breakpointVerified(const QString &path, int line);
    void logpoint(const QString &path, int line, const QString &text);
    void message(const QString &text);
    void output(const QString &category, const QString &text); // a debug adapter's program output (stdout, stderr, console)
    void finished(const QString &reason);

private:
    void step(int depth);
    void setState(State s);
    void cleanup();

    // Debug adapter (DebugSessionDap.cpp)
    void dapEvent(const QString &name, const QJsonObject &body);
    void dapStopped(quint64 thread, const QString &reason, const QString &text);
    void dapFetchStack(quint64 thread, const QString &reason, const QString &exception);
    void dapSendBreakpoints();
    void dapEnd(const QString &reason);
    void dapStep(const QString &command);
    QPointer<DapClient> m_dap;
    QJsonObject m_dapCaps;
    QString m_dapAdapter;
    QList<DebugSourceBreakpoints> m_dapBreakpoints;
    QSet<QString> m_dapSent;     // files whose breakpoints the adapter has (an emptied file is sent again, empty)
    bool m_dapUncaught = false;
    bool m_dapConfigured = false;
    bool m_dapEnding = false;
    QString m_dapExit;           // "exited with code 3" from the exited event
    QList<QPair<quint64, QString>> m_dapThreads;
    QStringList m_dapPanic;      // DapLaunch::panicFunctions
    QString m_dapStderr;         // the tail of the program's output (a Rust panic's message)
    bool m_dapStarted = false;   // the adapter's "process" event came: stdout is the program's
    QJsonObject m_dapLaunch;     // gdb: the launch arguments, sent once the breakpoints are (see startDap)
    bool m_dapAttach = false;    // DapLaunch::attach
    void dapLaunch(const QJsonObject &args);
    QString panicMessage() const;

    State m_state = State::Idle;
    QThread *m_thread = nullptr;
    QPointer<DebugWorker> m_worker;
    DebugStop m_stop;
    int m_token = 0;
    QList<DebugExceptionBreakpoint> m_exceptions;
    int m_generation = 0;
};
