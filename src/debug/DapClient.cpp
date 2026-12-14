#include "debug/DapClient.h"

#include "platform/Platform.h"
#include "platform/ProcessTree.h"

#include <QJsonDocument>
#include <QProcess>
#include <QTcpSocket>

#include <utility>

namespace {
constexpr int kStderrLines = 200;
}

DapClient::DapClient(QObject *parent)
    : QObject(parent)
{
}

DapClient::~DapClient()
{
    if (m_proc) {
        m_proc->disconnect(this);
        if (m_proc->state() != QProcess::NotRunning) {
            ProcessTree::kill(m_proc->processId());
            m_proc->waitForFinished(1000);
        }
    }
}

bool DapClient::start(const QString &program, const QStringList &arguments, const QString &workDir, const QProcessEnvironment &env)
{
    m_proc = new QProcess(this);
    m_proc->setProcessEnvironment(env);
    if (!workDir.isEmpty())
        m_proc->setWorkingDirectory(workDir);
    Platform::setCommand(m_proc, program, arguments);
    ProcessTree::track(m_proc); // the adapter and the program it starts go when QODE goes
    connect(m_proc, &QProcess::readyReadStandardOutput, this, &DapClient::onReadyRead);
    connect(m_proc, &QProcess::readyReadStandardError, this, [this] {
        const QStringList lines = Platform::decodeOutput(m_proc->readAllStandardError()).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
        m_stderr << lines;
        if (m_stderr.size() > kStderrLines)
            m_stderr = m_stderr.mid(m_stderr.size() - kStderrLines);
    });
    connect(m_proc, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
        if (m_done)
            return;
        m_done = true;
        QString error;
        if (status == QProcess::CrashExit)
            error = tr("the debug adapter crashed");
        else if (code != 0)
            error = tr("the debug adapter exited with code %1").arg(code);
        if (!error.isEmpty() && !m_stderr.isEmpty())
            error += QStringLiteral(": ") + m_stderr.last();
        failAll(tr("the debug adapter stopped"));
        emit finished(error);
    });
    connect(m_proc, &QProcess::errorOccurred, this, [this](QProcess::ProcessError e) {
        if (e != QProcess::FailedToStart || m_done)
            return;
        m_done = true;
        failAll(tr("the debug adapter did not start"));
        emit finished(tr("could not start %1").arg(m_proc->program()));
    });
    m_proc->start();
    return m_proc->waitForStarted(5000);
}

bool DapClient::connectTo(const QString &host, int port, int timeoutMs)
{
    m_socket = new QTcpSocket(this);
    connect(m_socket, &QTcpSocket::readyRead, this, &DapClient::onReadyRead);
    connect(m_socket, &QTcpSocket::disconnected, this, [this] {
        if (m_done)
            return;
        m_done = true;
        failAll(tr("the debug adapter closed the connection"));
        emit finished(QString());
    });
    m_socket->connectToHost(host, quint16(port));
    if (m_socket->waitForConnected(timeoutMs))
        return true;
    const QString why = m_socket->errorString();
    m_socket->abort();
    if (!m_done) {
        m_done = true;
        failAll(tr("the debug adapter did not answer"));
        emit finished(tr("could not connect to %1:%2: %3").arg(host).arg(port).arg(why));
    }
    return false;
}

void DapClient::kill()
{
    if (m_proc && m_proc->state() != QProcess::NotRunning)
        ProcessTree::kill(m_proc->processId());
    if (m_socket && m_socket->state() != QAbstractSocket::UnconnectedState)
        m_socket->abort(); // no disconnected() after abort: finish here
    if (m_socket && !m_done) {
        m_done = true;
        failAll(tr("the debug adapter stopped"));
        emit finished(QString());
    }
}

bool DapClient::isRunning() const
{
    if (m_socket)
        return m_socket->state() == QAbstractSocket::ConnectedState && !m_done;
    return m_proc && m_proc->state() == QProcess::Running && !m_done;
}

void DapClient::write(const QByteArray &body)
{
    QIODevice *io = m_socket ? static_cast<QIODevice *>(m_socket) : static_cast<QIODevice *>(m_proc);
    io->write("Content-Length: " + QByteArray::number(body.size()) + "\r\n\r\n");
    io->write(body);
}

int DapClient::request(const QString &command, const QJsonObject &arguments, Callback callback)
{
    const int seq = ++m_seq;
    if (!isRunning()) {
        if (callback)
            callback(false, {}, tr("the debug adapter is not running"));
        return seq;
    }
    QJsonObject msg{{"seq", seq}, {"type", "request"}, {"command", command}};
    if (!arguments.isEmpty())
        msg.insert("arguments", arguments);
    if (callback)
        m_pending.insert(seq, std::move(callback));
    write(QJsonDocument(msg).toJson(QJsonDocument::Compact));
    return seq;
}

void DapClient::respond(int requestSeq, const QString &command, bool success, const QJsonObject &body, const QString &message)
{
    if (!isRunning())
        return;
    QJsonObject msg{{"seq", ++m_seq}, {"type", "response"}, {"request_seq", requestSeq}, {"command", command}, {"success", success}};
    if (!body.isEmpty())
        msg.insert("body", body);
    if (!message.isEmpty())
        msg.insert("message", message);
    write(QJsonDocument(msg).toJson(QJsonDocument::Compact));
}

void DapClient::onReadyRead()
{
    m_buffer += m_socket ? m_socket->readAll() : m_proc->readAllStandardOutput();
    for (;;) {
        const int headerEnd = m_buffer.indexOf("\r\n\r\n");
        if (headerEnd < 0)
            return;
        int length = -1;
        const QList<QByteArray> headers = m_buffer.left(headerEnd).split('\n');
        for (const QByteArray &h : headers) {
            const QByteArray line = h.trimmed();
            if (line.toLower().startsWith("content-length:"))
                length = line.mid(15).trimmed().toInt();
        }
        if (length < 0) { // not a header: an adapter that printed something else on stdout; skip to the next header
            const int next = m_buffer.indexOf("Content-Length", 1);
            m_buffer = next < 0 ? QByteArray() : m_buffer.mid(next);
            continue;
        }
        if (m_buffer.size() < headerEnd + 4 + length)
            return;
        const QByteArray body = m_buffer.mid(headerEnd + 4, length);
        m_buffer.remove(0, headerEnd + 4 + length);
        const QJsonDocument doc = QJsonDocument::fromJson(body);
        if (doc.isObject())
            handle(doc.object());
    }
}

void DapClient::handle(const QJsonObject &msg)
{
    const QString type = msg.value("type").toString();
    if (type == QLatin1String("response")) {
        const Callback cb = m_pending.take(msg.value("request_seq").toInt());
        if (cb)
            cb(msg.value("success").toBool(), msg.value("body").toObject(), msg.value("message").toString());
    } else if (type == QLatin1String("event")) {
        emit adapterEvent(msg.value("event").toString(), msg.value("body").toObject());
    } else if (type == QLatin1String("request")) {
        emit reverseRequest(msg.value("seq").toInt(), msg.value("command").toString(), msg.value("arguments").toObject());
    }
}

void DapClient::failAll(const QString &why)
{
    const auto pending = std::exchange(m_pending, {});
    for (const Callback &cb : pending)
        cb(false, {}, why);
}
