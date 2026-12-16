#include "McpHttp.h"

#include "app/NetworkManager.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>
#include <memory>

namespace mcp {

namespace {
// One manager for every MCP connection, so that the DELETE that ends a session can outlive the transport that sent it.
NetworkManager *nam()
{
    static NetworkManager *m = new NetworkManager(QCoreApplication::instance());
    return m;
}

bool isEventStream(QNetworkReply *reply)
{
    return reply->header(QNetworkRequest::ContentTypeHeader).toString().startsWith(QLatin1String("text/event-stream"), Qt::CaseInsensitive);
}

constexpr int kStreamRetries = 5;
} // namespace

QList<SseReader::Event> SseReader::feed(const QByteArray &bytes)
{
    m_buffer += bytes;
    QList<Event> out;
    // CRLF and CR end lines too; a CR at the end may be the first half of a CRLF still to come.
    m_buffer.replace("\r\n", "\n");
    const bool heldCr = m_buffer.endsWith('\r');
    if (heldCr)
        m_buffer.chop(1);
    m_buffer.replace('\r', '\n');
    qsizetype nl;
    while ((nl = m_buffer.indexOf('\n')) >= 0) {
        const QByteArray line = m_buffer.left(nl);
        m_buffer.remove(0, nl + 1);
        if (line.isEmpty()) {
            if (m_hasData)
                out << Event{m_event, m_data};
            m_event.clear();
            m_data.clear();
            m_hasData = false;
            continue;
        }
        if (line.startsWith(':'))
            continue; // a comment (keep-alive)
        const qsizetype colon = line.indexOf(':');
        const QByteArray field = colon < 0 ? line : line.left(colon);
        QByteArray value = colon < 0 ? QByteArray() : line.mid(colon + 1);
        if (value.startsWith(' '))
            value.remove(0, 1);
        if (field == "event") {
            m_event = value;
        } else if (field == "data") {
            if (m_hasData)
                m_data += '\n';
            m_data += value;
            m_hasData = true;
        }
    }
    if (heldCr)
        m_buffer += '\r';
    return out;
}

HttpTransport::HttpTransport(const QUrl &url, const QList<QPair<QByteArray, QByteArray>> &headers, Mode mode, QObject *parent)
    : QObject(parent)
    , m_url(url)
    , m_headers(headers)
    , m_mode(mode)
{
    if (m_mode == Mode::Legacy)
        QTimer::singleShot(0, this, &HttpTransport::openLegacy);
}

HttpTransport::~HttpTransport()
{
    close();
}

void HttpTransport::log(const QString &line)
{
    emit logLine(line);
}

QNetworkRequest HttpTransport::request(const QUrl &url, const QByteArray &accept) const
{
    QNetworkRequest r(url);
    r.setRawHeader("Accept", accept);
    r.setRawHeader("User-Agent", "QODE/" + QCoreApplication::applicationVersion().toLatin1());
    for (const auto &h : m_headers)
        r.setRawHeader(h.first, h.second);
    if (m_mode != Mode::Legacy) {
        if (!m_session.isEmpty())
            r.setRawHeader("Mcp-Session-Id", m_session);
        if (!m_protocol.isEmpty())
            r.setRawHeader("MCP-Protocol-Version", m_protocol);
    }
    return r;
}

void HttpTransport::send(const QJsonObject &message)
{
    if (m_closed)
        return;
    if (m_holding || (m_mode == Mode::Legacy && m_postUrl.isEmpty())) {
        m_queued << message; // posted once the stream names the endpoint / initialized was taken
        return;
    }
    if (message.value(QStringLiteral("method")).toString() == QLatin1String("notifications/initialized"))
        m_holding = true;
    post(message);
}

void HttpTransport::release()
{
    if (!m_holding)
        return;
    m_holding = false;
    const QList<QJsonObject> queued = std::exchange(m_queued, {});
    for (const QJsonObject &m : queued)
        send(m);
    if (m_streamWanted) {
        m_streamWanted = false;
        openNotifications();
    }
}

void HttpTransport::post(const QJsonObject &message)
{
    const bool legacyPost = m_mode == Mode::Legacy;
    QNetworkRequest r = request(legacyPost ? m_postUrl : m_url,
                                legacyPost ? QByteArray("application/json") : QByteArray("application/json, text/event-stream"));
    r.setHeader(QNetworkRequest::ContentTypeHeader, QByteArray("application/json"));
    QNetworkReply *reply = nam()->post(r, QJsonDocument(message).toJson(QJsonDocument::Compact));
    m_replies << reply;
    const QString method = message.value(QStringLiteral("method")).toString();
    const bool isRequest = !method.isEmpty() && message.contains(QStringLiteral("id"));
    const int id = message.value(QStringLiteral("id")).toInt();
    if (isRequest)
        m_byId.insert(id, reply);
    const bool isInit = method == QLatin1String("initialize");
    auto sse = std::make_shared<SseReader>();
    // The session id comes with the initialize answer's headers, which arrive before its body: an event-stream answer
    // is handled (and the next message sent) before the request finishes.
    auto takeSession = [this, reply, isInit, legacyPost] {
        if (!isInit || legacyPost)
            return;
        const QByteArray sid = reply->rawHeader("Mcp-Session-Id");
        if (!sid.isEmpty() && sid != m_session) {
            m_session = sid;
            log(QStringLiteral("session started"));
        }
    };
    connect(reply, &QNetworkReply::metaDataChanged, this, takeSession);
    connect(reply, &QNetworkReply::readyRead, this, [this, reply, sse, takeSession] {
        takeSession();
        if (isEventStream(reply))
            readBody(reply, sse.get());
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, sse, message, method, isRequest, isInit, id, legacyPost, takeSession] {
        m_replies.removeAll(reply);
        if (isRequest && m_byId.value(id) == reply)
            m_byId.remove(id);
        reply->deleteLater();
        if (m_closed || reply->property("qodeCancelled").toBool())
            return;
        if (method == QLatin1String("notifications/initialized"))
            QTimer::singleShot(0, this, &HttpTransport::release); // after this answer is handled, whatever it was
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QString what = method.isEmpty() ? QStringLiteral("answer") : method;
        takeSession();
        if (reply->error() == QNetworkReply::NoError && status >= 200 && status < 300) {
            if (!legacyPost) {
                m_initialized = true;
                if (m_mode == Mode::Auto)
                    m_mode = Mode::Streamable;
            }
            const QString type = reply->header(QNetworkRequest::ContentTypeHeader).toString().section(QLatin1Char(';'), 0, 0);
            log(QStringLiteral("POST %1 → %2%3").arg(what).arg(status).arg(type.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(type)));
            if (isEventStream(reply)) {
                readBody(reply, sse.get());
                if (!m_closed)
                    for (const SseReader::Event &e : sse->feed("\n\n")) // a last event without its blank line
                        emitPayload(e.data);
            } else if (!legacyPost) { // the older transport answers over its stream; a POST's body is only "Accepted"
                const QByteArray body = reply->readAll().trimmed();
                if (body.startsWith('{') || body.startsWith('['))
                    emitPayload(body);
            }
            return;
        }
        if (isInit && m_mode == Mode::Auto && !m_initialized && (status == 400 || status == 404 || status == 405)) {
            log(QStringLiteral("POST initialize → %1: trying the older HTTP + SSE transport").arg(status));
            m_mode = Mode::Legacy;
            m_queued.prepend(message);
            openLegacy();
            return;
        }
        if (status == 404 && !legacyPost && !m_session.isEmpty() && !isInit) {
            log(QStringLiteral("POST %1 → 404: the server ended the session").arg(what));
            m_session.clear();
            emit sessionExpired();
            return;
        }
        const QString err = httpError(reply);
        log(QStringLiteral("POST %1 → %2").arg(what, err));
        if (isRequest)
            answerError(message, err);
    });
}

void HttpTransport::readBody(QNetworkReply *reply, SseReader *sse)
{
    QPointer<HttpTransport> self(this);
    for (const SseReader::Event &e : sse->feed(reply->readAll())) {
        if (!self || m_closed)
            return;
        if (e.event.isEmpty() || e.event == "message")
            emitPayload(e.data);
    }
}

void HttpTransport::emitPayload(const QByteArray &json)
{
    const QJsonDocument doc = QJsonDocument::fromJson(json);
    QPointer<HttpTransport> self(this);
    if (doc.isObject()) {
        emit message(doc.object());
    } else if (doc.isArray()) {
        for (const QJsonValue &v : doc.array()) {
            if (!self || m_closed)
                return;
            if (v.isObject())
                emit message(v.toObject());
        }
    }
}

void HttpTransport::answerError(const QJsonObject &message, const QString &error)
{
    emit this->message(QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                                   {QStringLiteral("id"), message.value(QStringLiteral("id"))},
                                   {QStringLiteral("error"), QJsonObject{{QStringLiteral("code"), -32000}, {QStringLiteral("message"), error}}}});
}

QString HttpTransport::httpError(QNetworkReply *reply) const
{
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (status == 0)
        return tr("could not reach %1: %2").arg(reply->url().host(), reply->errorString());
    if (status == 401) {
        const QByteArray auth = reply->rawHeader("WWW-Authenticate");
        if (auth.contains("resource_metadata") || auth.toLower().startsWith("bearer"))
            return tr("the server asks to sign in (HTTP 401). QODE does not do OAuth sign-in yet: if the service gives out "
                      "access tokens or API keys, add the header Authorization: Bearer <token>");
        return tr("the server asks for credentials (HTTP 401): add an Authorization header");
    }
    if (status == 403)
        return tr("the server refused the credentials (HTTP 403)");
    // A JSON-RPC error in the body says more than the status.
    const QByteArray body = reply->readAll().trimmed();
    const QJsonObject o = QJsonDocument::fromJson(body).object();
    QString detail = o.value(QStringLiteral("error")).toObject().value(QStringLiteral("message")).toString();
    if (detail.isEmpty() && o.value(QStringLiteral("error")).isString())
        detail = o.value(QStringLiteral("error")).toString();
    if (detail.isEmpty() && !body.startsWith('<'))
        detail = QString::fromUtf8(body.left(200)).simplified();
    if (detail.isEmpty())
        detail = reply->attribute(QNetworkRequest::HttpReasonPhraseAttribute).toString();
    return detail.isEmpty() ? tr("HTTP %1").arg(status) : tr("HTTP %1: %2").arg(status).arg(detail);
}

void HttpTransport::openLegacy()
{
    if (m_closed || m_stream)
        return;
    QNetworkReply *reply = nam()->get(request(m_url, "text/event-stream"));
    m_stream = reply;
    m_replies << reply;
    log(QStringLiteral("GET (event stream, HTTP + SSE)"));
    auto sse = std::make_shared<SseReader>();
    connect(reply, &QNetworkReply::readyRead, this, [this, reply, sse] {
        QPointer<HttpTransport> self(this);
        for (const SseReader::Event &e : sse->feed(reply->readAll())) {
            if (!self || m_closed)
                return;
            if (e.event == "endpoint") {
                m_postUrl = m_url.resolved(QUrl(QString::fromUtf8(e.data.trimmed())));
                log(QStringLiteral("endpoint %1").arg(m_postUrl.path()));
                const QList<QJsonObject> queued = std::exchange(m_queued, {});
                for (const QJsonObject &m : queued)
                    send(m);
            } else if (e.event.isEmpty() || e.event == "message") {
                emitPayload(e.data);
            }
        }
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        m_replies.removeAll(reply);
        reply->deleteLater();
        if (m_closed || reply->property("qodeCancelled").toBool())
            return;
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (reply->error() == QNetworkReply::NoError && status >= 200 && status < 300) {
            log(QStringLiteral("GET event stream ended"));
            emit failed(tr("The server closed its event stream."));
            return;
        }
        const QString err = httpError(reply);
        log(QStringLiteral("GET → %1").arg(err));
        emit failed(m_postUrl.isEmpty() && status >= 400 && status < 500 && status != 401 && status != 403
                        ? tr("The server answered neither as Streamable HTTP nor as HTTP + SSE (%1). Check the URL: it is often the "
                             "one that ends in /mcp or /sse.")
                              .arg(err)
                        : err);
    });
}

void HttpTransport::openNotifications()
{
    if (m_closed || m_mode == Mode::Legacy || m_stream)
        return;
    if (m_holding) {
        m_streamWanted = true;
        return;
    }
    QNetworkReply *reply = nam()->get(request(m_url, "text/event-stream"));
    m_stream = reply;
    m_replies << reply;
    auto sse = std::make_shared<SseReader>();
    connect(reply, &QNetworkReply::readyRead, this, [this, reply, sse] {
        m_streamRetries = 0;
        readBody(reply, sse.get());
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        m_replies.removeAll(reply);
        reply->deleteLater();
        if (m_closed || reply->property("qodeCancelled").toBool())
            return;
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status == 405 || (status >= 200 && status < 300 && !isEventStream(reply))) {
            log(QStringLiteral("GET → %1: the server sends nothing unasked").arg(status));
            return;
        }
        if (status == 404 && !m_session.isEmpty()) {
            log(QStringLiteral("GET → 404: the server ended the session"));
            m_session.clear();
            emit sessionExpired();
            return;
        }
        if (status >= 400 && status < 500) {
            log(QStringLiteral("GET → %1").arg(httpError(reply)));
            return;
        }
        // A stream that ended or broke is opened again a little later (servers close idle streams).
        if (++m_streamRetries > kStreamRetries) {
            log(QStringLiteral("GET event stream: gave up after %1 tries").arg(kStreamRetries));
            return;
        }
        QTimer::singleShot(5000, this, &HttpTransport::openNotifications);
    });
}

void HttpTransport::cancel(int requestId)
{
    if (QNetworkReply *reply = m_byId.take(requestId)) {
        reply->setProperty("qodeCancelled", true);
        reply->abort();
    }
}

void HttpTransport::close()
{
    if (m_closed)
        return;
    m_closed = true;
    const QList<QPointer<QNetworkReply>> replies = std::exchange(m_replies, {});
    m_byId.clear();
    for (const QPointer<QNetworkReply> &r : replies)
        if (r) {
            r->setProperty("qodeCancelled", true);
            r->abort();
        }
    if (m_mode != Mode::Legacy && !m_session.isEmpty()) {
        QNetworkReply *del = nam()->sendCustomRequest(request(m_url, "application/json"), "DELETE");
        QObject::connect(del, &QNetworkReply::finished, del, &QObject::deleteLater);
        QTimer::singleShot(5000, del, &QNetworkReply::abort); // QODE may be quitting: never wait long
    }
}

} // namespace mcp
