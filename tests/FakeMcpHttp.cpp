#include "FakeMcpHttp.h"

#include <QHostAddress>
#include <QJsonDocument>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>

namespace {
QJsonObject tool(const QString &name, const QString &description, const QJsonObject &properties)
{
    return QJsonObject{{"name", name}, {"description", description},
                       {"inputSchema", QJsonObject{{"type", "object"}, {"properties", properties}}}};
}
} // namespace

FakeMcpHttp::FakeMcpHttp(Mode mode, QObject *parent)
    : QObject(parent)
    , m_mode(mode)
    , m_server(new QTcpServer(this))
{
    m_tools = QJsonArray{tool(QStringLiteral("echo"), QStringLiteral("Echo the text back."), QJsonObject{{"text", QJsonObject{{"type", "string"}}}}),
                         tool(QStringLiteral("slow"), QStringLiteral("Wait ms milliseconds."), QJsonObject{{"ms", QJsonObject{{"type", "integer"}}}}),
                         tool(QStringLiteral("add"), QStringLiteral("Add two numbers."),
                              QJsonObject{{"a", QJsonObject{{"type", "number"}}}, {"b", QJsonObject{{"type", "number"}}}})};
    m_server->listen(QHostAddress::LocalHost, 0);
    connect(m_server, &QTcpServer::newConnection, this, &FakeMcpHttp::onConnection);
}

QString FakeMcpHttp::url() const
{
    return QStringLiteral("http://127.0.0.1:%1/%2").arg(m_server->serverPort()).arg(m_mode == Mode::Legacy ? QStringLiteral("sse") : QStringLiteral("mcp"));
}

void FakeMcpHttp::forgetSession()
{
    m_forgotten = true;
}

void FakeMcpHttp::addTool(const QString &name)
{
    m_tools.append(tool(name, QStringLiteral("Added later."), QJsonObject()));
    if (m_stream)
        m_stream->write(sse(QJsonObject{{"jsonrpc", "2.0"}, {"method", "notifications/tools/list_changed"}}));
}

QByteArray FakeMcpHttp::sse(const QJsonObject &message, const QByteArray &event)
{
    QByteArray out;
    if (!event.isEmpty())
        out += "event: " + event + "\n";
    out += "data: " + QJsonDocument(message).toJson(QJsonDocument::Compact) + "\n\n";
    return out;
}

void FakeMcpHttp::onConnection()
{
    while (QTcpSocket *s = m_server->nextPendingConnection()) {
        auto *buffer = new QByteArray;
        connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
        connect(s, &QObject::destroyed, s, [buffer] { delete buffer; });
        connect(s, &QTcpSocket::readyRead, this, [this, s, buffer] {
            buffer->append(s->readAll());
            for (;;) {
                const int end = int(buffer->indexOf("\r\n\r\n"));
                if (end < 0)
                    return;
                const QList<QByteArray> lines = buffer->left(end).split('\n');
                Seen req;
                const QList<QByteArray> first = lines.value(0).trimmed().split(' ');
                req.method = first.value(0);
                req.path = first.value(1);
                for (int i = 1; i < lines.size(); ++i) {
                    const int colon = int(lines.at(i).indexOf(':'));
                    if (colon > 0)
                        req.headers.insert(lines.at(i).left(colon).trimmed().toLower(), lines.at(i).mid(colon + 1).trimmed());
                }
                const int length = req.headers.value("content-length").toInt();
                if (buffer->size() < end + 4 + length)
                    return;
                req.body = QJsonDocument::fromJson(buffer->mid(end + 4, length)).object();
                buffer->remove(0, end + 4 + length);
                seen.append(req);
                handle(s, req);
            }
        });
    }
}

void FakeMcpHttp::respondJson(QTcpSocket *s, int status, const QByteArray &body, const QMap<QByteArray, QByteArray> &extra)
{
    QByteArray head = "HTTP/1.1 " + QByteArray::number(status) + " X\r\nContent-Type: application/json\r\nContent-Length: "
                      + QByteArray::number(body.size()) + "\r\nConnection: close\r\n";
    for (auto it = extra.begin(); it != extra.end(); ++it)
        head += it.key() + ": " + it.value() + "\r\n";
    s->write(head + "\r\n" + body);
    s->flush();
    s->disconnectFromHost();
}

QJsonObject FakeMcpHttp::answer(const QJsonObject &message, bool *isNotification)
{
    const QString method = message.value(QStringLiteral("method")).toString();
    *isNotification = !message.contains(QStringLiteral("id"));
    if (*isNotification)
        return {};
    const QJsonValue id = message.value(QStringLiteral("id"));
    auto result = [&](const QJsonObject &r) { return QJsonObject{{"jsonrpc", "2.0"}, {"id", id}, {"result", r}}; };
    if (method == QLatin1String("initialize")) {
        ++initializes;
        return result(QJsonObject{{"protocolVersion", message.value(QStringLiteral("params")).toObject().value(QStringLiteral("protocolVersion"))},
                                  {"capabilities", QJsonObject{{"tools", QJsonObject{{"listChanged", true}}}}},
                                  {"serverInfo", QJsonObject{{"name", "fake-http"}, {"version", "1.0"}}},
                                  {"instructions", "A fake server for QODE's tests."}});
    }
    if (method == QLatin1String("tools/list"))
        return result(QJsonObject{{"tools", m_tools}});
    if (method == QLatin1String("tools/call")) {
        const QJsonObject params = message.value(QStringLiteral("params")).toObject();
        m_calls.append(params);
        const QString name = params.value(QStringLiteral("name")).toString();
        const QJsonObject args = params.value(QStringLiteral("arguments")).toObject();
        QString text;
        if (name == QLatin1String("echo"))
            text = QStringLiteral("echo: ") + args.value(QStringLiteral("text")).toString();
        else if (name == QLatin1String("add"))
            text = QString::number(args.value(QStringLiteral("a")).toDouble() + args.value(QStringLiteral("b")).toDouble());
        else if (name == QLatin1String("slow"))
            text = QStringLiteral("slept"); // handle() sends it late
        else
            return QJsonObject{{"jsonrpc", "2.0"}, {"id", id}, {"error", QJsonObject{{"code", -32602}, {"message", "unknown tool"}}}};
        return result(QJsonObject{{"content", QJsonArray{QJsonObject{{"type", "text"}, {"text", text}}}}});
    }
    if (method == QLatin1String("ping"))
        return result(QJsonObject());
    return QJsonObject{{"jsonrpc", "2.0"}, {"id", id}, {"error", QJsonObject{{"code", -32601}, {"message", "method not found"}}}};
}

void FakeMcpHttp::handle(QTcpSocket *s, const Seen &req)
{
    if (requireAuth && req.headers.value("authorization") != "Bearer secret-token") {
        respondJson(s, 401, R"({"error":"unauthorized"})", {{"WWW-Authenticate", "Bearer"}});
        return;
    }
    if (m_mode == Mode::Legacy) {
        if (req.method == "GET" && req.path.startsWith("/sse")) {
            s->write("HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nCache-Control: no-cache\r\n\r\n");
            s->write("event: endpoint\ndata: /messages?session=1\n\n");
            s->flush();
            m_stream = s;
            return;
        }
        if (req.method == "POST" && req.path.startsWith("/messages")) {
            bool note = false;
            const QJsonObject a = answer(req.body, &note);
            respondJson(s, 202, QByteArray());
            if (!note && m_stream) {
                m_stream->write(sse(a, "message"));
                m_stream->flush();
            }
            return;
        }
        respondJson(s, 405, R"({"error":"use /sse"})");
        return;
    }

    // Streamable HTTP
    if (req.method == "DELETE") {
        ++deletes;
        respondJson(s, 200, QByteArray());
        return;
    }
    if (req.method == "GET") {
        s->write("HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nCache-Control: no-cache\r\n\r\n: open\n\n");
        s->flush();
        m_stream = s;
        return;
    }
    const bool init = req.body.value(QStringLiteral("method")).toString() == QLatin1String("initialize");
    if (!init) {
        if (m_forgotten && req.headers.value("mcp-session-id") == m_session.toLatin1()) {
            respondJson(s, 404, R"({"error":"session not found"})");
            return;
        }
        if (req.headers.value("mcp-session-id") != m_session.toLatin1()) {
            respondJson(s, 400, R"({"error":"missing or wrong session id"})");
            return;
        }
    }
    QMap<QByteArray, QByteArray> extra;
    if (init) {
        m_session = QStringLiteral("session-%1").arg(++m_sessions);
        m_forgotten = false;
        extra.insert("Mcp-Session-Id", m_session.toLatin1());
    }
    bool note = false;
    const QJsonObject a = answer(req.body, &note);
    if (note) {
        respondJson(s, 202, QByteArray(), extra);
        return;
    }
    const QJsonObject params = req.body.value(QStringLiteral("params")).toObject();
    if (params.value(QStringLiteral("name")).toString() == QLatin1String("slow")) {
        const QPointer<QTcpSocket> guard(s);
        QTimer::singleShot(params.value(QStringLiteral("arguments")).toObject().value(QStringLiteral("ms")).toInt(), this, [this, guard, a] {
            if (guard && guard->state() == QAbstractSocket::ConnectedState)
                respondJson(guard, 200, QJsonDocument(a).toJson(QJsonDocument::Compact));
        });
        return;
    }
    if (sseAnswers) {
        QByteArray head = "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nCache-Control: no-cache\r\nConnection: close\r\n";
        for (auto it = extra.begin(); it != extra.end(); ++it)
            head += it.key() + ": " + it.value() + "\r\n";
        s->write(head + "\r\n" + sse(a, "message"));
        s->flush();
        s->disconnectFromHost();
        return;
    }
    respondJson(s, 200, QJsonDocument(a).toJson(QJsonDocument::Compact), extra);
}
