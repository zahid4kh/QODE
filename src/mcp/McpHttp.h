#pragma once

#include <QByteArray>
#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QPair>
#include <QPointer>
#include <QUrl>

class QNetworkReply;
class QNetworkRequest;

namespace mcp {

// Reads a text/event-stream incrementally: feed() takes what arrived and returns the events it completed.
class SseReader
{
public:
    struct Event {
        QByteArray event; // "" = "message"
        QByteArray data;
    };
    QList<Event> feed(const QByteArray &bytes);

private:
    QByteArray m_buffer, m_event, m_data;
    bool m_hasData = false;
};

// An MCP server reached over HTTP. Two transports:
//  - Streamable HTTP (protocol 2025-03-26 and later): every JSON-RPC message is a POST to the one endpoint; the answer is
//    a JSON body or an event stream that carries it. The session id from the initialize answer goes on every later
//    request, and a GET stream carries what the server sends unasked (tools/list_changed). DELETE ends the session.
//  - The older HTTP + SSE (2024-11-05): a GET stream whose first event names the URL to POST to; every answer comes over
//    that stream.
// Mode Auto tries Streamable HTTP and falls back to the older one when the first POST gets 400 / 404 / 405, as the MCP
// specification asks of clients. Header values are never logged.
class HttpTransport : public QObject
{
    Q_OBJECT
public:
    enum class Mode { Auto, Streamable, Legacy };

    HttpTransport(const QUrl &url, const QList<QPair<QByteArray, QByteArray>> &headers, Mode mode, QObject *parent = nullptr);
    ~HttpTransport() override;

    void send(const QJsonObject &message);
    void setProtocolVersion(const QString &version) { m_protocol = version.toLatin1(); }
    void openNotifications(); // Streamable HTTP: the GET stream for what the server sends unasked (optional for servers)
    void cancel(int requestId); // stops reading the answer of a request (the client announces the cancel itself)
    void close();               // aborts everything and ends the session (DELETE)
    bool legacy() const { return m_mode == Mode::Legacy; }

signals:
    void message(const QJsonObject &message);
    void failed(const QString &error);  // the connection cannot go on
    void sessionExpired();              // Streamable HTTP: 404 for the session id; initialize again
    void logLine(const QString &line);

private:
    QNetworkRequest request(const QUrl &url, const QByteArray &accept) const;
    void post(const QJsonObject &message);
    void openLegacy();
    void readBody(QNetworkReply *reply, SseReader *sse);
    void emitPayload(const QByteArray &json);
    void answerError(const QJsonObject &message, const QString &error);
    QString httpError(QNetworkReply *reply) const;
    void log(const QString &line);
    void release(); // initialized was taken: what waited goes out

    QUrl m_url, m_postUrl;
    QList<QPair<QByteArray, QByteArray>> m_headers;
    Mode m_mode;
    QByteArray m_session, m_protocol;
    bool m_initialized = false; // a POST was answered: no more fallback to the older transport
    bool m_closed = false;
    QList<QJsonObject> m_queued; // legacy: written before the endpoint was known; both: sent while m_holding
    // notifications/initialized is in flight: later messages wait for it (each message is its own request, and a server
    // may refuse a request that arrives before it, as the Python SDK does)
    bool m_holding = false;
    bool m_streamWanted = false; // openNotifications() came while holding
    QList<QPointer<QNetworkReply>> m_replies;
    QHash<int, QPointer<QNetworkReply>> m_byId;
    QPointer<QNetworkReply> m_stream; // the GET stream (both modes)
    int m_streamRetries = 0;
};

} // namespace mcp
