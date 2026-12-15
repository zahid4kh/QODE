// DebugSession's Debug Adapter Protocol half: a program started by gdb (-i dap), lldb-dap or debugpy behind the same
// calls and signals as the JDWP half. See dev-docs/debug.md.
#include "debug/DebugSession.h"

#include "debug/DapClient.h"
#include "debug/DebugWorker.h"

#include <QFileInfo>
#include <QJsonArray>
#include <QTimer>

#include <utility>

void DebugSession::startDap(const DapLaunch &launch, const QList<DebugSourceBreakpoints> &breakpoints, bool breakOnUncaught)
{
    if (m_dap) { // still ending: drop it without its last signals
        m_dap->disconnect(this);
        m_dap->kill();
        m_dap->deleteLater();
        m_dap = nullptr;
    }
    if (m_worker) { // a JVM session
        DebugWorker *w = m_worker;
        QMetaObject::invokeMethod(w, [w] { w->stop(true); }, Qt::BlockingQueuedConnection);
        cleanup();
    }
    m_stop = {};
    m_dapCaps = {};
    m_dapAdapter = launch.adapterId;
    m_dapBreakpoints = breakpoints;
    m_dapSent.clear();
    m_dapUncaught = breakOnUncaught;
    m_dapConfigured = false;
    m_dapEnding = false;
    m_dapExit.clear();
    m_dapThreads.clear();
    m_dapPanic = launch.panicFunctions;
    m_dapLaunch = launch.adapterId == QLatin1String("gdb") ? launch.launch : QJsonObject();
    m_dapAttach = launch.attach;
    m_dapStderr.clear();
    m_dapStarted = false;
    ++m_generation; // a JDWP session's queued signals no longer count

    auto *client = new DapClient(this);
    m_dap = client;
    connect(client, &DapClient::adapterEvent, this, [this, client](const QString &name, const QJsonObject &body) {
        if (client == m_dap)
            dapEvent(name, body);
    });
    connect(client, &DapClient::reverseRequest, this, [client](int seq, const QString &command, const QJsonObject &) {
        client->respond(seq, command, false, {}, QStringLiteral("not supported by QODE"));
    });
    connect(client, &DapClient::finished, this, [this, client](const QString &error) {
        if (client != m_dap)
            return;
        QString reason = m_dapExit;
        if (reason.isEmpty())
            reason = error.isEmpty() ? tr("the program ended") : error;
        dapEnd(reason);
    });
    setState(State::Connecting);
    if (launch.connectPort > 0) {
        if (!client->connectTo(QStringLiteral("127.0.0.1"), launch.connectPort))
            return; // finished → dapEnd
    } else if (!client->start(launch.adapter, launch.adapterArgs, launch.workDir)) {
        dapEnd(tr("could not start %1").arg(QFileInfo(launch.adapter).fileName()));
        return;
    }
    const QJsonObject init{{"clientID", "qode"}, {"clientName", "QODE"}, {"adapterID", launch.adapterId},
                           {"pathFormat", "path"}, {"linesStartAt1", true}, {"columnsStartAt1", true},
                           {"supportsVariableType", true}, {"supportsRunInTerminalRequest", false}, {"locale", "en"}};
    client->request(QStringLiteral("initialize"), init, [this, client, launch](bool ok, const QJsonObject &caps, const QString &msg) {
        if (client != m_dap)
            return;
        if (!ok) {
            dapEnd(tr("the debug adapter refused to start: %1").arg(msg));
            client->kill();
            return;
        }
        m_dapCaps = caps;
        // Some adapters answer launch only after configurationDone (debugpy): the breakpoints go when "initialized" comes.
        // gdb sends "initialized" right after initialize, and gdb 14 / 15 run the program as soon as launch arrives:
        // there launch waits for the breakpoints (dapLaunch from the initialized event).
        if (m_dapLaunch.isEmpty())
            dapLaunch(launch.launch);
    });
}

void DebugSession::dapLaunch(const QJsonObject &args)
{
    DapClient *client = m_dap;
    const bool attach = m_dapAttach;
    client->request(attach ? QStringLiteral("attach") : QStringLiteral("launch"), args, [this, client, attach](bool ok, const QJsonObject &, const QString &msg) {
        if (client != m_dap || ok)
            return;
        const QString why = msg.isEmpty() ? tr("the debug adapter gave no reason") : msg;
        dapEnd(attach ? tr("the debugger could not attach: %1").arg(why) : tr("the program could not be started: %1").arg(why));
        client->kill();
    });
}

void DebugSession::dapEvent(const QString &name, const QJsonObject &body)
{
    DapClient *client = m_dap;
    if (name == QLatin1String("initialized")) {
        dapSendBreakpoints();
        QJsonArray filters;
        if (m_dapUncaught)
            for (const QJsonValue &f : m_dapCaps.value("exceptionBreakpointFilters").toArray()) {
                const QString id = f.toObject().value("filter").toString();
                if (id.contains(QLatin1String("uncaught"), Qt::CaseInsensitive))
                    filters.append(id);
            }
        if (!m_dapCaps.value("exceptionBreakpointFilters").toArray().isEmpty())
            client->request(QStringLiteral("setExceptionBreakpoints"), QJsonObject{{"filters", filters}});
        // Rust has no exception filter: a panic stops at the function every panic goes through.
        if (m_dapUncaught && !m_dapPanic.isEmpty() && m_dapCaps.value("supportsFunctionBreakpoints").toBool()) {
            QJsonArray functions;
            for (const QString &f : std::as_const(m_dapPanic))
                functions.append(QJsonObject{{"name", f}});
            client->request(QStringLiteral("setFunctionBreakpoints"), QJsonObject{{"breakpoints", functions}});
        }
        if (!m_dapLaunch.isEmpty())
            dapLaunch(std::exchange(m_dapLaunch, QJsonObject()));
        client->request(QStringLiteral("configurationDone"), {}, [this, client](bool, const QJsonObject &, const QString &) {
            if (client != m_dap)
                return;
            m_dapConfigured = true;
            if (m_state == State::Connecting) {
                setState(State::Running);
                emit attached(m_dapAdapter);
            }
        });
    } else if (name == QLatin1String("stopped")) {
        dapStopped(quint64(body.value("threadId").toDouble()), body.value("reason").toString(),
                   body.value("text").toString().isEmpty() ? body.value("description").toString() : body.value("text").toString());
    } else if (name == QLatin1String("continued")) {
        if (m_state == State::Suspended)
            setState(State::Running);
    } else if (name == QLatin1String("process")) {
        m_dapStarted = true;
    } else if (name == QLatin1String("output")) {
        QString category = body.value("category").toString(QStringLiteral("console"));
        if (!m_dapStarted && category == QLatin1String("stdout"))
            category = QStringLiteral("console"); // gdb's own messages before the program runs ("Reading symbols …")
        if (category == QLatin1String("stderr") || category == QLatin1String("stdout")) { // gdb sends both as stdout
            m_dapStderr += body.value("output").toString();
            if (m_dapStderr.size() > 8000)
                m_dapStderr.remove(0, m_dapStderr.size() - 4000);
        }
        if (category != QLatin1String("telemetry"))
            emit output(category, body.value("output").toString());
    } else if (name == QLatin1String("exited")) {
        if (!m_dapEnding) // a stop already said why
            m_dapExit = tr("the program exited with code %1").arg(body.value("exitCode").toInt());
    } else if (name == QLatin1String("terminated")) {
        if (!m_dapEnding) {
            m_dapEnding = true;
            client->request(QStringLiteral("disconnect"), QJsonObject{{"terminateDebuggee", true}});
            QTimer::singleShot(3000, client, [client] { client->kill(); }); // an adapter that stays after its program
        }
    } else if (name == QLatin1String("thread")) {
        const quint64 id = quint64(body.value("threadId").toDouble());
        if (body.value("reason").toString() == QLatin1String("exited")) {
            for (int i = 0; i < m_dapThreads.size(); ++i)
                if (m_dapThreads.at(i).first == id)
                    m_dapThreads.removeAt(i--);
        } else {
            bool known = false;
            for (const auto &t : std::as_const(m_dapThreads))
                known = known || t.first == id;
            if (!known)
                m_dapThreads.append({id, tr("Thread %1").arg(id)});
        }
    }
}

// A stop: the threads, then the stopped thread's frames (and the exception's text), then stopped().
void DebugSession::dapStopped(quint64 thread, const QString &reason, const QString &text)
{
    DapClient *client = m_dap;
    client->request(QStringLiteral("threads"), {}, [this, client, thread, reason, text](bool ok, const QJsonObject &body, const QString &) {
        if (client != m_dap)
            return;
        if (ok) {
            m_dapThreads.clear();
            for (const QJsonValue &t : body.value("threads").toArray())
                m_dapThreads.append({quint64(t.toObject().value("id").toDouble()), t.toObject().value("name").toString()});
        }
        const quint64 at = thread ? thread : (m_dapThreads.isEmpty() ? 0 : m_dapThreads.first().first);
        if (reason == QLatin1String("exception") && m_dapCaps.value("supportsExceptionInfoRequest").toBool()) {
            client->request(QStringLiteral("exceptionInfo"), QJsonObject{{"threadId", qint64(at)}},
                            [this, client, at, reason, text](bool ok, const QJsonObject &info, const QString &) {
                                if (client != m_dap)
                                    return;
                                QString what = text;
                                if (ok) {
                                    const QString id = info.value("exceptionId").toString();
                                    const QString desc = info.value("description").toString();
                                    what = desc.isEmpty() ? id : id.isEmpty() || desc.startsWith(id) ? desc : id + QStringLiteral(": ") + desc;
                                }
                                dapFetchStack(at, reason, what);
                            });
            return;
        }
        dapFetchStack(at, reason, reason == QLatin1String("exception") ? text : QString());
    });
}

void DebugSession::dapFetchStack(quint64 thread, const QString &reason, const QString &exception)
{
    DapClient *client = m_dap;
    const QJsonObject args{{"threadId", qint64(thread)}, {"startFrame", 0}, {"levels", 64}};
    client->request(QStringLiteral("stackTrace"), args, [this, client, thread, reason, exception](bool ok, const QJsonObject &body, const QString &) {
        if (client != m_dap)
            return;
        DebugStop s;
        s.thread = thread;
        s.reason = reason.isEmpty() ? QStringLiteral("pause") : reason;
        if (s.reason == QLatin1String("function breakpoint") || s.reason == QLatin1String("data breakpoint"))
            s.reason = QStringLiteral("breakpoint");
        s.exception = exception;
        s.threads = m_dapThreads;
        for (const auto &t : std::as_const(m_dapThreads))
            if (t.first == thread)
                s.threadName = t.second;
        if (ok)
            for (const QJsonValue &v : body.value("stackFrames").toArray()) {
                const QJsonObject f = v.toObject();
                DebugFrame fr;
                fr.frameId = quint64(f.value("id").toDouble());
                fr.method = f.value("name").toString();
                const QJsonObject src = f.value("source").toObject();
                fr.sourceName = src.value("name").toString();
                fr.path = src.value("path").toString();
                if (fr.sourceName.isEmpty() && !fr.path.isEmpty()) // debugpy gives the path only
                    fr.sourceName = QFileInfo(fr.path).fileName();
                if (!fr.path.isEmpty() && !QFileInfo::exists(fr.path))
                    fr.path.clear();
                fr.line = f.value("line").toInt();
                s.frames << fr;
            }
        // A stop in a panic function (gdb calls it "breakpoint", lldb-dap "function breakpoint"): a Rust panic, shown as an
        // uncaught exception with the message the panic hook printed just before.
        if (!m_dapPanic.isEmpty() && !s.frames.isEmpty() && s.frames.first().method.endsWith(QLatin1String("rust_panic"))) {
            s.reason = QStringLiteral("exception");
            s.exception = panicMessage();
        }
        m_stop = s;
        setState(State::Suspended);
        emit stopped(s);
    });
}

void DebugSession::dapSendBreakpoints()
{
    DapClient *client = m_dap;
    if (!client)
        return;
    QSet<QString> now;
    for (const DebugSourceBreakpoints &b : std::as_const(m_dapBreakpoints)) {
        if (b.lines.isEmpty())
            continue;
        now.insert(b.path);
        QJsonArray bps;
        for (int line : b.lines) {
            QJsonObject bp{{"line", line}};
            // The adapter tests conditions, counts hits and prints logpoints itself (when it says it can).
            const DebugBreakpointOptions o = b.options.value(line);
            if (!o.condition.trimmed().isEmpty() && m_dapCaps.value("supportsConditionalBreakpoints").toBool())
                bp.insert("condition", o.condition.trimmed());
            if (o.hitCount > 0 && m_dapCaps.value("supportsHitConditionalBreakpoints").toBool())
                bp.insert("hitCondition", QString::number(o.hitCount));
            if (!o.logMessage.trimmed().isEmpty() && m_dapCaps.value("supportsLogPoints").toBool())
                bp.insert("logMessage", o.logMessage);
            bps.append(bp);
        }
        const QString path = b.path;
        const QList<int> lines = b.lines;
        client->request(QStringLiteral("setBreakpoints"),
                        QJsonObject{{"source", QJsonObject{{"path", path}, {"name", QFileInfo(path).fileName()}}}, {"breakpoints", bps}},
                        [this, client, path, lines](bool ok, const QJsonObject &body, const QString &msg) {
                            if (client != m_dap)
                                return;
                            if (!ok) {
                                emit message(tr("Breakpoints in %1 were not set: %2").arg(QFileInfo(path).fileName(), msg));
                                return;
                            }
                            const QJsonArray got = body.value("breakpoints").toArray();
                            for (int i = 0; i < got.size(); ++i) {
                                const QJsonObject b = got.at(i).toObject();
                                if (b.value("verified").toBool())
                                    emit breakpointVerified(path, b.value("line").toInt(i < lines.size() ? lines.at(i) : 0));
                            }
                        });
    }
    for (const QString &gone : std::as_const(m_dapSent))
        if (!now.contains(gone))
            client->request(QStringLiteral("setBreakpoints"),
                            QJsonObject{{"source", QJsonObject{{"path", gone}, {"name", QFileInfo(gone).fileName()}}}, {"breakpoints", QJsonArray()}});
    m_dapSent = now;
}

void DebugSession::dapStep(const QString &command)
{
    if (!m_dap || m_state != State::Suspended)
        return;
    QJsonObject args{{"threadId", qint64(m_stop.thread)}};
    if (command != QLatin1String("continue"))
        args.insert("granularity", "line");
    m_dap->request(command, args);
    setState(State::Running);
}

void DebugSession::dapEnd(const QString &reason)
{
    if (!m_dap)
        return;
    DapClient *client = m_dap;
    m_dap = nullptr;
    client->disconnect(this);
    client->kill();
    client->deleteLater();
    m_stop = {};
    m_dapConfigured = false;
    setState(State::Idle);
    emit finished(reason);
}

// "panicked at src/main.rs:6:5: attempt to divide by zero" from the panic hook's lines on stderr.
QString DebugSession::panicMessage() const
{
    const int at = m_dapStderr.lastIndexOf(QLatin1String("panicked at"));
    if (at < 0)
        return tr("panic");
    QStringList lines = m_dapStderr.mid(at).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    while (!lines.isEmpty() && lines.last().startsWith(QLatin1String("note:")))
        lines.removeLast();
    return lines.join(QLatin1Char(' ')).simplified().left(400);
}
