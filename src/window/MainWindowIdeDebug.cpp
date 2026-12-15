// MainWindow's side of the chat's debugger tools (group "debug"; JDWP for the JVM, a debug adapter for native code):
// breakpoints, starting a debug run the way Debug (Shift+F9) does, the stop's frames and variables, stepping and
// evaluating, all through the same DebugSession as the debug panel. Calls return at once; AgentTools waits for a stop by polling debug_state.
#include "MainWindow.h"
#include "platform/Platform.h"

#include "debug/DebugAdapters.h"
#include "debug/DebugSession.h"
#include "editor/Document.h"
#include "jvm/JvmTools.h"
#include "editor/EditorManager.h"
#include "editor/CodeEditor.h"
#include "project/ProjectManager.h"
#include "python/PythonBar.h"
#include "settings/SettingsManager.h"

#include <QElapsedTimer>
#include <QEventLoop>
#include <QFileInfo>
#include <QJsonArray>
#include <QProcess>
#include <QTimer>

namespace {
QJsonObject error(const QString &message)
{
    return QJsonObject{{"error", message}};
}

QString stateName(DebugSession::State s)
{
    switch (s) {
    case DebugSession::State::Connecting: return QStringLiteral("starting");
    case DebugSession::State::Running: return QStringLiteral("running");
    case DebugSession::State::Suspended: return QStringLiteral("paused");
    default: return QStringLiteral("not running");
    }
}

bool debuggable(const QString &path)
{
    const QString language = DebugAdapters::languageOf(path);
    return !language.isEmpty(); // jvm, native, python
}

QJsonObject variableJson(const DebugVariable &v)
{
    QJsonObject o{{"name", v.name}, {"type", v.type}, {"value", v.value.left(300)}};
    if (v.objectId > 0)
        o.insert("object_id", QString::number(v.objectId)); // expandable: fields / elements
    return o;
}
} // namespace

QString MainWindow::ideRelative(const QString &path) const
{
    const QString root = m_projects->hasProject() ? m_projects->root() : QString();
    return !root.isEmpty() && Platform::isUnder(path, root) ? path.mid(root.size() + 1) : path;
}

void MainWindow::setBreakpointLines(const QString &path, const QList<int> &zeroBased)
{
    if (zeroBased.isEmpty())
        m_breakpoints.remove(path);
    else
        m_breakpoints.insert(path, zeroBased);
    if (Document *d = m_editors->documentForPath(path))
        if (CodeEditor *ed = m_editors->editorFor(d))
            ed->setBreakpoints(zeroBased);
    breakpointsEdited(nullptr, nullptr); // saved, the panel's list, a running session
}

QJsonObject MainWindow::ideBreakpoints(const QJsonObject &args)
{
    const QString action = args.value("action").toString(), path = args.value("path").toString();
    const QString exceptionClass = args.value("class").toString().trimmed();
    const int line = args.value("line").toInt();
    if (action == QLatin1String("exception") || (action == QLatin1String("remove") && !exceptionClass.isEmpty())) {
        if (exceptionClass.isEmpty())
            return error(QStringLiteral("pass class (e.g. java.lang.IllegalStateException)"));
        const QString cls = exceptionClass.contains(QLatin1Char('.')) ? exceptionClass : QStringLiteral("java.lang.") + exceptionClass;
        QList<DebugExceptionBreakpoint> list = m_exceptionBreakpoints;
        list.erase(std::remove_if(list.begin(), list.end(), [&](const DebugExceptionBreakpoint &e) { return e.className == cls; }), list.end());
        if (action == QLatin1String("exception")) {
            DebugExceptionBreakpoint e;
            e.className = cls;
            e.caught = args.value("caught").toBool(true);
            e.uncaught = args.value("uncaught").toBool(true);
            if (!e.caught && !e.uncaught)
                return error(QStringLiteral("caught and uncaught are both false"));
            list << e;
        }
        setExceptionBreakpoints(list);
    } else if (action == QLatin1String("add") || action == QLatin1String("remove")) {
        if (!debuggable(path))
            return error(QStringLiteral("breakpoints work in Java, Kotlin, C, C++, Rust and Python files"));
        if (line < 1)
            return error(QStringLiteral("pass line (1-based)"));
        QList<int> lines = m_breakpoints.value(path);
        if (action == QLatin1String("add")) {
            QVariantMap options;
            if (args.contains("condition"))
                options.insert(QStringLiteral("condition"), args.value("condition").toString());
            if (args.contains("hit_count"))
                options.insert(QStringLiteral("hitCount"), args.value("hit_count").toInt());
            if (args.contains("log"))
                options.insert(QStringLiteral("log"), args.value("log").toString());
            setBreakpointOptions(path, line - 1, options); // replaces the line's options (none: a plain breakpoint)
        } else {
            lines.removeAll(line - 1);
            m_breakpointOptions[path].remove(line - 1);
            setBreakpointLines(path, lines);
        }
    } else if (action == QLatin1String("clear")) {
        const QStringList paths = path.isEmpty() ? m_breakpoints.keys() : QStringList{path};
        for (const QString &p : paths) {
            m_breakpointOptions.remove(p);
            setBreakpointLines(p, {});
        }
        if (path.isEmpty())
            setExceptionBreakpoints({});
    }
    QJsonArray list;
    int count = 0;
    for (auto it = m_breakpoints.constBegin(); it != m_breakpoints.constEnd(); ++it) {
        QJsonArray lines;
        QJsonObject special; // "12": {condition, hit_count, log}
        const QHash<int, QVariantMap> opts = m_breakpointOptions.value(it.key());
        for (int l : it.value()) {
            lines.append(l + 1);
            const QVariantMap o = opts.value(l);
            if (o.isEmpty())
                continue;
            QJsonObject j;
            if (o.contains(QStringLiteral("condition")))
                j.insert("condition", o.value(QStringLiteral("condition")).toString());
            if (o.contains(QStringLiteral("hitCount")))
                j.insert("hit_count", o.value(QStringLiteral("hitCount")).toInt());
            if (o.contains(QStringLiteral("log")))
                j.insert("log", o.value(QStringLiteral("log")).toString());
            special.insert(QString::number(l + 1), j);
        }
        count += lines.size();
        QJsonObject file{{"path", ideRelative(it.key())}, {"lines", lines}};
        if (!special.isEmpty())
            file.insert("options", special);
        list.append(file);
    }
    QJsonObject out{{"breakpoints", list}};
    QString summary = count == 1 ? QStringLiteral("1 breakpoint") : QStringLiteral("%1 breakpoints").arg(count);
    if (!m_exceptionBreakpoints.isEmpty()) {
        QJsonArray ex;
        for (const DebugExceptionBreakpoint &e : std::as_const(m_exceptionBreakpoints))
            ex.append(QJsonObject{{"class", e.className}, {"caught", e.caught}, {"uncaught", e.uncaught}});
        out.insert("exceptions", ex);
        summary += QStringLiteral(", %1 exception breakpoint%2").arg(ex.size()).arg(ex.size() == 1 ? QString() : QStringLiteral("s"));
    }
    out.insert("summary", summary);
    return out;
}

QJsonObject MainWindow::ideDebugStart(const QString &path, const QString &program, const QString &args)
{
    if (m_debug->isActive()) { // a new run replaces the old one, without the question Debug asks
        m_debug->stop(true, tr("replaced by a new debug run"));
        QElapsedTimer clock;
        clock.start();
        while (m_debug->isActive() && clock.elapsed() < 5000) {
            QEventLoop pause;
            QTimer::singleShot(100, &pause, &QEventLoop::quit);
            pause.exec();
        }
    }
    if (!path.isEmpty()) {
        m_editorHiddenByUser = false;
        if (!m_editors->openFile(path))
            return error(QStringLiteral("the file could not be opened"));
        setEditorColumnVisible(true);
    }
    m_debugEndReason.clear();
    const int stops = m_debugStops;
    const QString file = path.isEmpty() ? currentFilePath() : path;
    const QString language = DebugAdapters::languageOf(file);
    // Python: a .py path, a .py / "-m module" program, or a Python project with nothing else to debug.
    // "server": the project's Django / Flask / FastAPI server, run under debugpy and attached to.
    const bool pythonServer = program == QLatin1String("server") && m_pythonBar && m_pythonBar->isAvailable();
    const bool pythonProgram = pythonServer || program.endsWith(QLatin1String(".py")) || program.startsWith(QLatin1String("-m "));
    if (language == QLatin1String("python") || pythonProgram
        || (program.isEmpty() && language.isEmpty() && !nativeDebugContext(file) && pythonDebugContext(file)
            && !(m_projects->hasProject() && JvmTools::isJvmBuild(m_projects->root())))) {
        NativeDebugRequest req;
        req.interactive = false;
        req.program = pythonProgram ? program : QString();
        req.args = QProcess::splitCommand(args);
        debugPython(file, req);
        if (!req.error.isEmpty())
            return error(req.error);
        if (m_pythonAttachPending)
            return QJsonObject{{"stops", stops}, {"server", true}, {"summary", QStringLiteral("starting the %1 server under the debugger").arg(m_pythonBar->app().framework)}};
        if (!m_debug->isActive())
            return error(m_debugEndReason.isEmpty() ? QStringLiteral("the program did not start") : m_debugEndReason);
        return QJsonObject{{"stops", stops}, {"summary", QStringLiteral("starting")}};
    }
    if (!program.isEmpty() || language == QLatin1String("native") || (language != QLatin1String("jvm") && nativeDebugContext(file))) {
        NativeDebugRequest req;
        req.interactive = false;
        req.program = program;
        req.args = QProcess::splitCommand(args);
        debugNative(file, req);
        if (!req.error.isEmpty())
            return error(req.error);
        if (!m_debug->isActive() && !m_debugBuild)
            return error(m_debugEndReason.isEmpty() ? QStringLiteral("the program did not start") : m_debugEndReason);
        return QJsonObject{{"stops", stops}, {"summary", m_debugBuild ? QStringLiteral("building with cargo") : QStringLiteral("starting")}};
    }
    startDebug();
    if (!m_debug->isActive())
        return error(QStringLiteral("nothing to debug there: pass a Kotlin / Java file with a main function, a Kotlin script, a C / C++ / Rust "
                                    "file with program, a .py file, or leave path out in a Gradle / Maven / Cargo / Python project"));
    return QJsonObject{{"stops", stops}, {"summary", QStringLiteral("starting")}};
}

QJsonObject MainWindow::ideDebugState(int frame, quint64 expand, bool brief)
{
    const DebugSession::State state = m_debug->state();
    if (state == DebugSession::State::Idle && m_debugBuild)
        return QJsonObject{{"state", "building"}, {"stops", m_debugStops}, {"summary", QStringLiteral("building with cargo")}};
    if (state == DebugSession::State::Idle && m_pythonAttachPending)
        return QJsonObject{{"state", "starting"}, {"stops", m_debugStops}, {"summary", QStringLiteral("the server is starting under the debugger")}};
    QJsonObject out{{"state", stateName(state)}, {"stops", m_debugStops}};
    // What logpoints printed and the last evaluations (with the stop they were made at).
    if (!brief && !m_debugLog.isEmpty())
        out.insert("log", QJsonArray::fromStringList(m_debugLog.mid(qMax(0, int(m_debugLog.size()) - 40))));
    if (!brief && !m_debugEvals.isEmpty())
        out.insert("recent_evaluations", m_debugEvals);
    // A program a debug adapter started prints here, not in the terminal.
    if (!brief && m_debugLanguage != QLatin1String("jvm") && !m_debugOutput.isEmpty())
        out.insert("output", m_debugOutput.right(3000));
    if (state == DebugSession::State::Idle) {
        if (!m_debugEndReason.isEmpty())
            out.insert("ended", m_debugEndReason);
        out.insert("summary", m_debugEndReason.isEmpty() ? QStringLiteral("not running") : QStringLiteral("ended: %1").arg(m_debugEndReason));
        return out;
    }
    if (state != DebugSession::State::Suspended || brief) {
        out.insert("summary", stateName(state));
        return out;
    }
    const DebugStop &stop = m_debug->lastStop();
    out.insert("reason", stop.reason);
    out.insert("thread", stop.threadName);
    if (!stop.exception.isEmpty())
        out.insert("exception", stop.exception);
    QJsonArray frames;
    for (int i = 0; i < stop.frames.size() && i < 15; ++i) {
        const DebugFrame &f = stop.frames.at(i);
        const QString file = !f.path.isEmpty() ? f.path : m_debugLanguage == QLatin1String("jvm") ? resolveSource(f.pkgPath, f.sourceName) : QString();
        QJsonObject o{{"index", i}, {"method", f.className.isEmpty() ? f.method : QStringLiteral("%1.%2").arg(f.className.section(QLatin1Char('.'), -1), f.method)}};
        o.insert("at", file.isEmpty() ? QStringLiteral("%1:%2 (not a project file)").arg(f.sourceName.isEmpty() ? f.className : f.sourceName).arg(f.line)
                                      : QStringLiteral("%1:%2").arg(ideRelative(file)).arg(f.line));
        frames.append(o);
    }
    if (stop.frames.size() > 15)
        out.insert("more_frames", int(stop.frames.size()) - 15);
    out.insert("frames", frames);
    if (frame < 0) { // not given: the first frame in a project file (a Rust panic stops in std, a JVM exception may be thrown in a library)
        frame = 0;
        for (int i = 0; i < stop.frames.size(); ++i) {
            const DebugFrame &f = stop.frames.at(i);
            const QString file = !f.path.isEmpty() ? f.path : m_debugLanguage == QLatin1String("jvm") ? resolveSource(f.pkgPath, f.sourceName) : QString();
            if (!file.isEmpty()) {
                frame = i;
                break;
            }
        }
    }
    if (frame >= stop.frames.size())
        frame = 0;

    // The variables of the frame (or the fields of one object), as the debug panel gets them.
    const int token = expand > 0 ? m_debug->expand(expand) : m_debug->selectFrame(stop.thread, frame);
    QList<DebugVariable> vars;
    bool got = false;
    QEventLoop loop;
    const auto conn = connect(m_debug, &DebugSession::variables, &loop, [&](int t, const QList<DebugVariable> &v) {
        if (t != token)
            return;
        vars = v;
        got = true;
        loop.quit();
    });
    QTimer::singleShot(5000, &loop, &QEventLoop::quit);
    loop.exec();
    disconnect(conn);
    QJsonArray list;
    for (int i = 0; i < vars.size() && i < 60; ++i)
        list.append(variableJson(vars.at(i)));
    out.insert(expand > 0 ? "fields" : "variables", list);
    if (!got)
        out.insert("note", QStringLiteral("the variables did not arrive within 5 s"));
    if (expand == 0)
        out.insert("frame", frame);
    if (!stop.frames.isEmpty()) {
        const DebugFrame &f = stop.frames.at(frame);
        const QString file = !f.path.isEmpty() ? f.path : m_debugLanguage == QLatin1String("jvm") ? resolveSource(f.pkgPath, f.sourceName) : QString();
        out.insert("summary", QStringLiteral("paused (%1) at %2:%3").arg(stop.reason, file.isEmpty() ? f.sourceName : QFileInfo(file).fileName()).arg(f.line));
    }
    return out;
}

QJsonObject MainWindow::ideDebugControl(const QString &what)
{
    const DebugSession::State state = m_debug->state();
    if (what == QLatin1String("stop")) {
        if (state != DebugSession::State::Idle)
            m_debug->stop(true, tr("stopped from the chat"));
        return QJsonObject{{"stops", m_debugStops}, {"summary", QStringLiteral("stopping")}};
    }
    if (what == QLatin1String("pause")) {
        if (state != DebugSession::State::Running)
            return error(QStringLiteral("the program is %1, not running").arg(stateName(state)));
        m_debug->pause();
        return QJsonObject{{"stops", m_debugStops}};
    }
    if (state != DebugSession::State::Suspended)
        return error(QStringLiteral("the program is %1; stepping needs it paused at a breakpoint").arg(stateName(state)));
    const int stops = m_debugStops;
    if (what == QLatin1String("over"))
        m_debug->stepOver();
    else if (what == QLatin1String("into"))
        m_debug->stepInto();
    else if (what == QLatin1String("out"))
        m_debug->stepOut();
    else if (what == QLatin1String("continue"))
        m_debug->resume();
    else
        return error(QStringLiteral("unknown action '%1'").arg(what));
    return QJsonObject{{"stops", stops}};
}

QJsonObject MainWindow::ideDebugEvaluate(const QString &expression, int frame)
{
    if (m_debug->state() != DebugSession::State::Suspended)
        return error(QStringLiteral("the program is %1; evaluating needs it paused").arg(stateName(m_debug->state())));
    const DebugStop &stop = m_debug->lastStop();
    if (frame < 0 || frame >= stop.frames.size())
        frame = 0;
    const int token = m_debug->evaluate(stop.thread, frame, expression);
    DebugVariable result;
    QString failure;
    bool got = false;
    QEventLoop loop;
    const auto conn = connect(m_debug, &DebugSession::evaluated, &loop, [&](int t, const DebugVariable &v, const QString &err) {
        if (t != token)
            return;
        result = v;
        failure = err;
        got = true;
        loop.quit();
    });
    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    loop.exec();
    disconnect(conn);
    if (!got)
        return error(QStringLiteral("no answer within 10 s"));
    if (!failure.isEmpty())
        return error(failure);
    QJsonObject o = variableJson(result);
    // Kept for debug_state: the last few, with where they were taken.
    const DebugFrame f = frame < stop.frames.size() ? stop.frames.at(frame) : DebugFrame();
    m_debugEvals.append(QJsonObject{{"expression", expression.left(200)}, {"value", result.value.left(200)}, {"stop", m_debugStops},
                                    {"at", QStringLiteral("%1:%2").arg(f.sourceName.isEmpty() ? f.method : f.sourceName).arg(f.line)}});
    while (m_debugEvals.size() > 5)
        m_debugEvals.removeFirst();
    o.insert("summary", QStringLiteral("%1 = %2").arg(expression.left(40), result.value.left(60)));
    return o;
}
