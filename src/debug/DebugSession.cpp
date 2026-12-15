#include "debug/DebugSession.h"

#include "debug/DapClient.h"
#include "debug/DebugWorker.h"

#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>

#include <QTcpServer>
#include <QThread>
#include <QTimer>

#include <memory>

namespace {
DebugVariable dapVariable(const QJsonObject &v)
{
    DebugVariable out;
    out.name = v.value("name").toString();
    out.type = v.value("type").toString();
    out.value = v.value("value").toString();
    out.objectId = quint64(v.value("variablesReference").toDouble());
    return out;
}
} // namespace

DebugSession::DebugSession(QObject *parent)
    : QObject(parent)
{
    qRegisterMetaType<DebugSourceBreakpoints>();
    qRegisterMetaType<QList<DebugSourceBreakpoints>>();
    qRegisterMetaType<DebugVariable>();
    qRegisterMetaType<QList<DebugVariable>>();
    qRegisterMetaType<DebugStop>();
}

DebugSession::~DebugSession()
{
    if (m_worker) {
        DebugWorker *w = m_worker;
        QMetaObject::invokeMethod(w, [w] { w->stop(false); }, Qt::BlockingQueuedConnection);
    }
    cleanup();
    if (m_dap) {
        m_dap->disconnect(this);
        m_dap->kill();
    }
}

int DebugSession::freePort()
{
    QTcpServer probe;
    if (!probe.listen(QHostAddress::LocalHost, 0))
        return 5005;
    return probe.serverPort();
}

QString DebugSession::agentOption(int port)
{
    return QStringLiteral("-agentlib:jdwp=transport=dt_socket,server=y,suspend=y,address=127.0.0.1:%1").arg(port);
}

void DebugSession::start(int port, const QList<DebugSourceBreakpoints> &breakpoints, bool breakOnUncaught, int waitMs)
{
    if (m_worker) {
        DebugWorker *w = m_worker;
        QMetaObject::invokeMethod(w, [w] { w->stop(true); }, Qt::BlockingQueuedConnection);
        cleanup();
    }
    if (m_dap) { // a debug adapter's session (perhaps still ending): dropped without its last signals
        m_dap->disconnect(this);
        m_dap->kill();
        m_dap->deleteLater();
        m_dap = nullptr;
    }
    m_stop = {};
    m_thread = new QThread(this);
    auto *worker = new DebugWorker;
    worker->moveToThread(m_thread);
    m_worker = worker;
    connect(m_thread, &QThread::finished, worker, &QObject::deleteLater);
    // A stopped session's last signals may still be queued: only the current one counts.
    const int gen = ++m_generation;
    connect(worker, &DebugWorker::attached, this, [this, gen](const QString &vm) {
        if (gen != m_generation)
            return;
        setState(State::Running);
        emit attached(vm);
    });
    connect(worker, &DebugWorker::stopped, this, [this, gen](const DebugStop &s) {
        if (gen != m_generation)
            return;
        m_stop = s;
        setState(State::Suspended);
        emit stopped(s);
    });
    connect(worker, &DebugWorker::resumed, this, [this, gen] {
        if (gen == m_generation)
            setState(State::Running);
    });
    connect(worker, &DebugWorker::variables, this, [this, gen](int token, const QList<DebugVariable> &vars) {
        if (gen == m_generation)
            emit variables(token, vars);
    });
    connect(worker, &DebugWorker::evaluated, this, [this, gen](int token, const DebugVariable &v, const QString &error) {
        if (gen == m_generation)
            emit evaluated(token, v, error);
    });
    connect(worker, &DebugWorker::breakpointStatus, this, [this, gen](const QString &path, int line, bool ok) {
        if (ok && gen == m_generation)
            emit breakpointVerified(path, line);
    });
    connect(worker, &DebugWorker::logpoint, this, [this, gen](const QString &path, int line, const QString &text) {
        if (gen != m_generation)
            return;
        emit logpoint(path, line, text);
        emit output(QStringLiteral("logpoint"), QStringLiteral("%1:%2  %3\n").arg(QFileInfo(path).fileName()).arg(line).arg(text));
    });
    connect(worker, &DebugWorker::message, this, [this, gen](const QString &text) {
        if (gen == m_generation)
            emit message(text);
    });
    connect(worker, &DebugWorker::finished, this, [this, gen](const QString &reason) {
        if (gen != m_generation)
            return;
        cleanup();
        m_stop = {};
        setState(State::Idle);
        emit finished(reason);
    });
    m_thread->start();
    setState(State::Connecting);
    const QList<DebugExceptionBreakpoint> exceptions = m_exceptions;
    QMetaObject::invokeMethod(worker, [worker, exceptions] { worker->setExceptionBreakpoints(exceptions); });
    QMetaObject::invokeMethod(worker, [worker, port, waitMs, breakpoints, breakOnUncaught] { worker->start(port, waitMs, breakpoints, breakOnUncaught); });
}

void DebugSession::cleanup()
{
    if (!m_thread)
        return;
    if (m_worker)
        m_worker->disconnect(this);
    m_thread->quit();
    m_thread->wait(3000);
    m_thread->deleteLater();
    m_thread = nullptr;
    m_worker = nullptr;
}

void DebugSession::setState(State s)
{
    if (s == m_state)
        return;
    m_state = s;
    emit stateChanged();
}

void DebugSession::setBreakpoints(const QList<DebugSourceBreakpoints> &breakpoints)
{
    if (m_dap) {
        m_dapBreakpoints = breakpoints;
        if (m_dapConfigured)
            dapSendBreakpoints();
        return;
    }
    if (DebugWorker *w = m_worker)
        QMetaObject::invokeMethod(w, [w, breakpoints] { w->setBreakpoints(breakpoints); });
}

void DebugSession::setExceptionBreakpoints(const QList<DebugExceptionBreakpoint> &breakpoints)
{
    m_exceptions = breakpoints;
    if (DebugWorker *w = m_worker)
        QMetaObject::invokeMethod(w, [w, breakpoints] { w->setExceptionBreakpoints(breakpoints); });
}

void DebugSession::resume()
{
    if (m_dap) {
        dapStep(QStringLiteral("continue"));
        return;
    }
    if (DebugWorker *w = m_worker; w && m_state == State::Suspended)
        QMetaObject::invokeMethod(w, [w] { w->resume(); });
}

void DebugSession::step(int depth)
{
    if (m_dap) {
        dapStep(depth == 1 ? QStringLiteral("next") : depth == 0 ? QStringLiteral("stepIn") : QStringLiteral("stepOut"));
        return;
    }
    if (DebugWorker *w = m_worker; w && m_state == State::Suspended)
        QMetaObject::invokeMethod(w, [w, depth] { w->step(depth); });
}

void DebugSession::pause()
{
    if (m_dap) {
        if (m_state == State::Running)
            m_dap->request(QStringLiteral("pause"), QJsonObject{{"threadId", qint64(m_dapThreads.isEmpty() ? 1 : m_dapThreads.first().first)}});
        return;
    }
    if (DebugWorker *w = m_worker; w && m_state == State::Running)
        QMetaObject::invokeMethod(w, [w] { w->pause(); });
}

void DebugSession::stop(bool terminate, const QString &reason)
{
    if (m_dap) {
        if (m_dapEnding)
            return;
        m_dapEnding = true;
        m_dapExit = !reason.isEmpty() ? reason : tr("Stopped."); // not the exit code of the program the stop kills
        DapClient *client = m_dap;
        // Attached (a server under debugpy --listen): detach; its owner stops it.
        client->request(QStringLiteral("disconnect"), QJsonObject{{"terminateDebuggee", terminate && !m_dapAttach}},
                        [client](bool, const QJsonObject &, const QString &) { QTimer::singleShot(1000, client, [client] { client->kill(); }); });
        QTimer::singleShot(4000, client, [client] { client->kill(); }); // an adapter that does not answer
        return;
    }
    if (DebugWorker *w = m_worker)
        QMetaObject::invokeMethod(w, [w, terminate, reason] { w->stop(terminate, reason); });
}

void DebugSession::selectThread(quint64 thread)
{
    if (m_dap) {
        if (m_state == State::Suspended)
            dapFetchStack(thread, m_stop.reason, m_stop.thread == thread ? m_stop.exception : QString());
        return;
    }
    if (DebugWorker *w = m_worker)
        QMetaObject::invokeMethod(w, [w, thread] { w->selectThread(thread); });
}

int DebugSession::selectFrame(quint64 thread, int frameIndex)
{
    const int token = ++m_token;
    if (m_dap) {
        // The frame's scopes: the cheap ones (arguments, locals) opened in order, the expensive ones (registers,
        // globals) as entries that open on demand.
        if (thread != m_stop.thread || frameIndex < 0 || frameIndex >= m_stop.frames.size())
            return token;
        DapClient *client = m_dap;
        client->request(QStringLiteral("scopes"), QJsonObject{{"frameId", qint64(m_stop.frames.at(frameIndex).frameId)}},
                        [this, client, token](bool ok, const QJsonObject &body, const QString &) {
                            if (client != m_dap)
                                return;
                            struct Gather {
                                QList<QList<DebugVariable>> parts;
                                QList<DebugVariable> more;
                                int waiting = 0;
                            };
                            auto g = std::make_shared<Gather>();
                            QList<quint64> open;
                            for (const QJsonValue &v : ok ? body.value("scopes").toArray() : QJsonArray()) {
                                const QJsonObject sc = v.toObject();
                                DebugVariable entry;
                                entry.name = sc.value("name").toString();
                                entry.objectId = quint64(sc.value("variablesReference").toDouble());
                                if (!entry.objectId)
                                    continue;
                                const QString hint = sc.value("presentationHint").toString();
                                const bool folded = sc.value("expensive").toBool() || hint == QLatin1String("registers")
                                                    || entry.name.contains(QLatin1String("register"), Qt::CaseInsensitive)
                                                    || entry.name.startsWith(QLatin1String("Global"), Qt::CaseInsensitive); // gdb marks neither as expensive
                                if (folded || open.size() >= 3)
                                    g->more << entry;
                                else
                                    open << entry.objectId;
                            }
                            if (open.isEmpty()) {
                                emit variables(token, g->more);
                                return;
                            }
                            g->parts.resize(open.size());
                            g->waiting = int(open.size());
                            for (int i = 0; i < open.size(); ++i)
                                client->request(QStringLiteral("variables"), QJsonObject{{"variablesReference", qint64(open.at(i))}},
                                                [this, client, token, g, i](bool ok, const QJsonObject &body, const QString &) {
                                                    if (client != m_dap)
                                                        return;
                                                    if (ok)
                                                        for (const QJsonValue &v : body.value("variables").toArray())
                                                            g->parts[i] << dapVariable(v.toObject());
                                                    if (--g->waiting > 0)
                                                        return;
                                                    QList<DebugVariable> all;
                                                    for (const auto &p : std::as_const(g->parts))
                                                        all << p;
                                                    emit variables(token, all + g->more);
                                                });
                        });
        return token;
    }
    if (DebugWorker *w = m_worker)
        QMetaObject::invokeMethod(w, [w, token, thread, frameIndex] { w->selectFrame(token, thread, frameIndex); });
    return token;
}

int DebugSession::expand(quint64 objectId)
{
    const int token = ++m_token;
    if (m_dap) {
        DapClient *client = m_dap;
        client->request(QStringLiteral("variables"), QJsonObject{{"variablesReference", qint64(objectId)}},
                        [this, client, token](bool ok, const QJsonObject &body, const QString &) {
                            if (client != m_dap)
                                return;
                            QList<DebugVariable> vars;
                            if (ok)
                                for (const QJsonValue &v : body.value("variables").toArray())
                                    vars << dapVariable(v.toObject());
                            emit variables(token, vars);
                        });
        return token;
    }
    if (DebugWorker *w = m_worker)
        QMetaObject::invokeMethod(w, [w, token, objectId] { w->expand(token, objectId); });
    return token;
}

int DebugSession::evaluate(quint64 thread, int frameIndex, const QString &expression)
{
    const int token = ++m_token;
    if (m_dap) {
        QJsonObject args{{"expression", expression}, {"context", "watch"}}; // "repl" is a gdb / lldb command line
        if (thread == m_stop.thread && frameIndex >= 0 && frameIndex < m_stop.frames.size())
            args.insert("frameId", qint64(m_stop.frames.at(frameIndex).frameId));
        DapClient *client = m_dap;
        client->request(QStringLiteral("evaluate"), args, [this, client, token, expression](bool ok, const QJsonObject &body, const QString &msg) {
            if (client != m_dap)
                return;
            DebugVariable v;
            v.name = expression;
            if (!ok) {
                emit evaluated(token, v, msg.isEmpty() ? tr("could not evaluate it") : msg);
                return;
            }
            v.value = body.value("result").toString();
            v.type = body.value("type").toString();
            v.objectId = quint64(body.value("variablesReference").toDouble());
            emit evaluated(token, v, QString());
        });
        return token;
    }
    if (DebugWorker *w = m_worker)
        QMetaObject::invokeMethod(w, [w, token, thread, frameIndex, expression] { w->evaluate(token, thread, frameIndex, expression); });
    return token;
}
