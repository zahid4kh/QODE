#pragma once

#include <QByteArray>
#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QProcessEnvironment>
#include <QStringList>

#include <functional>

class QIODevice;
class QProcess;
class QTcpSocket;

// A Debug Adapter Protocol client over a child process's stdin / stdout (gdb -i dap, lldb-dap, python -m
// debugpy.adapter), or over a TCP connection to an adapter that already runs (`python -m debugpy --listen`). Messages are JSON with a `Content-Length` header, as in LSP, but not JSON-RPC: requests carry
// `seq` and `command`, responses `request_seq` and `success`, events `event`. Lives on the UI thread (all I/O is
// asynchronous).
class DapClient : public QObject
{
    Q_OBJECT
public:
    // success = false: `message` says why (the response's message, or "the debug adapter stopped").
    using Callback = std::function<void(bool success, const QJsonObject &body, const QString &message)>;

    explicit DapClient(QObject *parent = nullptr);
    ~DapClient() override;

    bool start(const QString &program, const QStringList &arguments, const QString &workDir,
               const QProcessEnvironment &env = QProcessEnvironment::systemEnvironment());
    // To an adapter listening on host:port. Returns false when it cannot connect within `timeoutMs` (`finished` follows).
    bool connectTo(const QString &host, int port, int timeoutMs = 5000);
    // Kills the adapter (and what it started) right away, or closes the connection; `finished` follows.
    void kill();
    bool isRunning() const;
    int request(const QString &command, const QJsonObject &arguments = {}, Callback callback = {});
    // The answer to a request the adapter sent (runInTerminal, startDebugging).
    void respond(int requestSeq, const QString &command, bool success, const QJsonObject &body = {}, const QString &message = QString());
    QStringList stderrLines() const { return m_stderr; } // the adapter's own log, most recent last

signals:
    void adapterEvent(const QString &name, const QJsonObject &body);
    void reverseRequest(int seq, const QString &command, const QJsonObject &arguments);
    void finished(const QString &error); // the adapter process ended ("" = cleanly)

private:
    void onReadyRead();
    void handle(const QJsonObject &msg);
    void failAll(const QString &why);
    void write(const QByteArray &body);

    QProcess *m_proc = nullptr;
    QTcpSocket *m_socket = nullptr;
    QByteArray m_buffer;
    int m_seq = 0;
    QHash<int, Callback> m_pending;
    QStringList m_stderr;
    bool m_done = false;
};
