#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QVector>

#include <functional>

class QTcpServer;
class QTcpSocket;

// A scripted stand-in for the Anthropic Messages API on 127.0.0.1, so the chat, the inline edit, ghost text, Translate
// Missing and meaning-search reranking can be tested without a key or a network. ANTHROPIC_BASE_URL points
// ClaudeClient::makeRequest at it (TestSupport sets it for the whole run).
//
// Each POST /v1/messages takes the next reply from the queue (or asks `handler` when the queue is empty) and answers
// as an event stream when the request asked for `stream: true`, else as one JSON message. Every request body is kept.
class FakeClaude : public QObject
{
    Q_OBJECT
public:
    struct Reply {
        QJsonArray content;          // Messages API content blocks: text / tool_use
        QString stopReason;          // empty: tool_use when there is a tool_use block, else end_turn
        int status = 200;            // anything else answers {"type":"error",...} with this status
        int delayMs = 0;             // before the answer starts
        int firstTextDelayMs = 0;    // streamed: between message_start and the first block
    };

    static FakeClaude &instance();
    QString baseUrl() const;

    void reset();                    // empties the queue, the handler and the recorded requests
    void enqueue(const Reply &reply);
    void setHandler(std::function<Reply(const QJsonObject &request)> handler) { m_handler = std::move(handler); }
    // Asked before the queue: true = answer with *reply (e.g. every request for one model, whatever is queued).
    void setInterceptor(std::function<bool(const QJsonObject &request, Reply *reply)> f) { m_interceptor = std::move(f); }

    const QVector<QJsonObject> &requests() const { return m_requests; }
    int pending() const { return int(m_queue.size()); }

    // Reply helpers
    static Reply text(const QString &text);
    static Reply tool(const QString &name, const QJsonObject &input, const QString &lead = QString());
    static Reply tools(const QVector<QPair<QString, QJsonObject>> &calls);
    static Reply error(int status, const QString &message);

    // The text of the last user message of a request (its text blocks and tool results' text joined).
    static QString lastUserText(const QJsonObject &request);
    // The tool_result blocks of the request's last user message.
    static QJsonArray lastToolResults(const QJsonObject &request);

signals:
    void requestReceived(const QJsonObject &request);

private:
    FakeClaude();
    void onConnection();
    void serve(QTcpSocket *socket, const QByteArray &body);

    QTcpServer *m_server;
    QVector<Reply> m_queue;
    QVector<QJsonObject> m_requests;
    std::function<Reply(const QJsonObject &)> m_handler;
    std::function<bool(const QJsonObject &, Reply *)> m_interceptor;
    int m_toolIds = 0;
};
