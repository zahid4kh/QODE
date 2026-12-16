#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QMap>
#include <QObject>
#include <QPointer>
#include <QVector>

class QTcpServer;
class QTcpSocket;

// A small MCP server over HTTP on 127.0.0.1 for the MCP client's tests. Modes:
//  - Streamable: POST /mcp, answers as JSON (`sseAnswers` false) or as an event stream, a session id from initialize,
//    GET /mcp for the notification stream, DELETE ends the session.
//  - Legacy (HTTP + SSE): POST /mcp gets 405; GET /sse is the stream whose first event names /messages, where the
//    messages are posted (202) and every answer comes over the stream.
// Tools: echo {text} -> "echo: text", slow {ms} -> waits, add {a, b}. Every request's method, path and headers are kept.
class FakeMcpHttp : public QObject
{
    Q_OBJECT
public:
    enum class Mode { Streamable, Legacy };
    struct Seen {
        QByteArray method, path;
        QMap<QByteArray, QByteArray> headers; // lower-case names
        QJsonObject body;
    };

    explicit FakeMcpHttp(Mode mode, QObject *parent = nullptr);
    QString url() const; // what the client is configured with

    bool sseAnswers = false;      // Streamable: answer POSTs as an event stream
    bool requireAuth = false;     // 401 without "Authorization: Bearer secret-token"
    QVector<Seen> seen;
    int deletes = 0;
    int initializes = 0;

    void forgetSession();         // the next request with the old session id gets 404
    void addTool(const QString &name); // and announce tools/list_changed on the notification stream
    QString sessionId() const { return m_session; }
    const QVector<QJsonObject> &calls() const { return m_calls; } // tools/call params

private:
    void onConnection();
    void handle(QTcpSocket *s, const Seen &req);
    QJsonObject answer(const QJsonObject &message, bool *isNotification);
    void respondJson(QTcpSocket *s, int status, const QByteArray &body, const QMap<QByteArray, QByteArray> &extra = {});
    static QByteArray sse(const QJsonObject &message, const QByteArray &event = QByteArray());

    Mode m_mode;
    QTcpServer *m_server;
    QString m_session;
    bool m_forgotten = false;
    int m_sessions = 0;
    QJsonArray m_tools;
    QVector<QJsonObject> m_calls;
    QPointer<QTcpSocket> m_stream; // the open GET stream (notifications, or the legacy stream)
};
