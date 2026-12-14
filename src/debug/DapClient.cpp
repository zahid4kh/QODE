#include "debug/DapClient.h"

#include "platform/Platform.h"
#include "platform/ProcessTree.h"

#include <QJsonDocument>
#include <QProcess>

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

void DapClient::kill()
{
    if (m_proc && m_proc->state() != QProcess::NotRunning)
        ProcessTree::kill(m_proc->processId());
}

bool DapClient::isRunning() const
{
    return m_proc && m_proc->state() == QProcess::Running && !m_done;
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
    const QByteArray body = QJsonDocument(msg).toJson(QJsonDocument::Compact);
    m_proc->write("Content-Length: " + QByteArray::number(body.size()) + "\r\n\r\n");
    m_proc->write(body);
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
    const QByteArray bytes = QJsonDocument(msg).toJson(QJsonDocument::Compact);
    m_proc->write("Content-Length: " + QByteArray::number(bytes.size()) + "\r\n\r\n");
    m_proc->write(bytes);
}

void DapClient::onReadyRead()
{
    m_buffer += m_proc->readAllStandardOutput();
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
