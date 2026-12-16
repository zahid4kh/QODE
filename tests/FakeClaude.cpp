#include "FakeClaude.h"

#include <QHostAddress>
#include <QJsonDocument>
#include <QPointer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>

namespace {

QByteArray sse(const QJsonObject &event)
{
    return "event: " + event.value(QStringLiteral("type")).toString().toUtf8() + "\ndata: "
           + QJsonDocument(event).toJson(QJsonDocument::Compact) + "\n\n";
}

} // namespace

FakeClaude &FakeClaude::instance()
{
    static FakeClaude *server = new FakeClaude;
    return *server;
}

FakeClaude::FakeClaude()
    : m_server(new QTcpServer(this))
{
    if (!m_server->listen(QHostAddress::LocalHost, 0))
        qFatal("FakeClaude: cannot listen");
    connect(m_server, &QTcpServer::newConnection, this, &FakeClaude::onConnection);
}

QString FakeClaude::baseUrl() const
{
    return QStringLiteral("http://127.0.0.1:%1").arg(m_server->serverPort());
}

void FakeClaude::reset()
{
    m_queue.clear();
    m_requests.clear();
    m_handler = nullptr;
    m_interceptor = nullptr;
}

void FakeClaude::enqueue(const Reply &reply)
{
    m_queue.append(reply);
}

FakeClaude::Reply FakeClaude::text(const QString &text)
{
    Reply r;
    r.content.append(QJsonObject{{"type", "text"}, {"text", text}});
    return r;
}

FakeClaude::Reply FakeClaude::tool(const QString &name, const QJsonObject &input, const QString &lead)
{
    Reply r;
    if (!lead.isEmpty())
        r.content.append(QJsonObject{{"type", "text"}, {"text", lead}});
    r.content.append(QJsonObject{{"type", "tool_use"}, {"name", name}, {"input", input}});
    return r;
}

FakeClaude::Reply FakeClaude::tools(const QVector<QPair<QString, QJsonObject>> &calls)
{
    Reply r;
    for (const auto &c : calls)
        r.content.append(QJsonObject{{"type", "tool_use"}, {"name", c.first}, {"input", c.second}});
    return r;
}

FakeClaude::Reply FakeClaude::error(int status, const QString &message)
{
    Reply r;
    r.status = status;
    r.content.append(QJsonObject{{"type", "text"}, {"text", message}});
    return r;
}

QString FakeClaude::lastUserText(const QJsonObject &request)
{
    const QJsonArray messages = request.value(QStringLiteral("messages")).toArray();
    for (int i = messages.size() - 1; i >= 0; --i) {
        const QJsonObject m = messages.at(i).toObject();
        if (m.value(QStringLiteral("role")).toString() != QLatin1String("user"))
            continue;
        const QJsonValue c = m.value(QStringLiteral("content"));
        if (c.isString())
            return c.toString();
        QStringList parts;
        for (const QJsonValue &v : c.toArray()) {
            const QJsonObject b = v.toObject();
            if (b.value(QStringLiteral("type")).toString() == QLatin1String("text"))
                parts << b.value(QStringLiteral("text")).toString();
            else if (b.value(QStringLiteral("type")).toString() == QLatin1String("tool_result")) {
                const QJsonValue rc = b.value(QStringLiteral("content"));
                if (rc.isString())
                    parts << rc.toString();
                for (const QJsonValue &x : rc.toArray())
                    parts << x.toObject().value(QStringLiteral("text")).toString();
            }
        }
        return parts.join(QLatin1Char('\n'));
    }
    return QString();
}

QJsonArray FakeClaude::lastToolResults(const QJsonObject &request)
{
    const QJsonArray messages = request.value(QStringLiteral("messages")).toArray();
    QJsonArray out;
    if (messages.isEmpty())
        return out;
    const QJsonObject m = messages.last().toObject();
    for (const QJsonValue &v : m.value(QStringLiteral("content")).toArray())
        if (v.toObject().value(QStringLiteral("type")).toString() == QLatin1String("tool_result"))
            out.append(v);
    return out;
}

void FakeClaude::onConnection()
{
    while (QTcpSocket *socket = m_server->nextPendingConnection()) {
        auto *buffer = new QByteArray;
        connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
        connect(socket, &QObject::destroyed, socket, [buffer] { delete buffer; });
        connect(socket, &QTcpSocket::readyRead, this, [this, socket, buffer] {
            buffer->append(socket->readAll());
            for (;;) {
                const int headerEnd = int(buffer->indexOf("\r\n\r\n"));
                if (headerEnd < 0)
                    return;
                const QByteArray head = buffer->left(headerEnd).toLower();
                int length = 0;
                const int at = int(head.indexOf("content-length:"));
                if (at >= 0)
                    length = head.mid(at + 15, head.indexOf('\r', at) - at - 15).trimmed().toInt();
                if (buffer->size() < headerEnd + 4 + length)
                    return;
                const QByteArray body = buffer->mid(headerEnd + 4, length);
                buffer->remove(0, headerEnd + 4 + length);
                serve(socket, body);
            }
        });
    }
}

void FakeClaude::serve(QTcpSocket *socket, const QByteArray &body)
{
    const QJsonObject request = QJsonDocument::fromJson(body).object();
    m_requests.append(request);
    emit requestReceived(request);

    Reply reply;
    if (m_interceptor && m_interceptor(request, &reply)) {
    } else if (!m_queue.isEmpty())
        reply = m_queue.takeFirst();
    else if (m_handler)
        reply = m_handler(request);
    else
        reply = text(QStringLiteral("(no scripted reply)"));

    QPointer<QTcpSocket> guard(socket);
    const bool stream = request.value(QStringLiteral("stream")).toBool();
    const QString model = request.value(QStringLiteral("model")).toString();

    // Give every tool_use block an id.
    QJsonArray content;
    bool hasTool = false;
    for (const QJsonValue &v : reply.content) {
        QJsonObject b = v.toObject();
        if (b.value(QStringLiteral("type")).toString() == QLatin1String("tool_use")) {
            hasTool = true;
            if (!b.contains(QStringLiteral("id")))
                b.insert(QStringLiteral("id"), QStringLiteral("toolu_fake_%1").arg(++m_toolIds));
        }
        content.append(b);
    }
    const QString stopReason = !reply.stopReason.isEmpty() ? reply.stopReason
                                                           : (hasTool ? QStringLiteral("tool_use") : QStringLiteral("end_turn"));

    auto send = [guard, reply, stream, model, content, stopReason] {
        if (!guard)
            return;
        QTcpSocket *s = guard.data();
        if (reply.status != 200) {
            const QString message = content.isEmpty() ? QStringLiteral("error") : content.first().toObject().value(QStringLiteral("text")).toString();
            const QByteArray json = QJsonDocument(QJsonObject{{"type", "error"},
                                                              {"error", QJsonObject{{"type", "api_error"}, {"message", message}}}})
                                        .toJson(QJsonDocument::Compact);
            s->write("HTTP/1.1 " + QByteArray::number(reply.status) + " Error\r\nContent-Type: application/json\r\nContent-Length: "
                     + QByteArray::number(json.size()) + "\r\nConnection: close\r\n\r\n" + json);
            s->disconnectFromHost();
            return;
        }
        const QJsonObject usage{{"input_tokens", 100}, {"output_tokens", 20}, {"cache_read_input_tokens", 0}, {"cache_creation_input_tokens", 0}};
        if (!stream) {
            const QByteArray json = QJsonDocument(QJsonObject{{"id", "msg_fake"}, {"type", "message"}, {"role", "assistant"},
                                                              {"model", model}, {"content", content}, {"stop_reason", stopReason},
                                                              {"usage", usage}})
                                        .toJson(QJsonDocument::Compact);
            s->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " + QByteArray::number(json.size())
                     + "\r\nConnection: close\r\n\r\n" + json);
            s->disconnectFromHost();
            return;
        }
        s->write("HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nCache-Control: no-cache\r\nConnection: close\r\n\r\n");
        s->write(sse(QJsonObject{{"type", "message_start"},
                                 {"message", QJsonObject{{"id", "msg_fake"}, {"type", "message"}, {"role", "assistant"},
                                                         {"model", model}, {"content", QJsonArray()}, {"usage", usage}}}}));
        s->flush();
        auto rest = [guard, content, stopReason] {
            if (!guard)
                return;
            QTcpSocket *s = guard.data();
            for (int i = 0; i < content.size(); ++i) {
                const QJsonObject b = content.at(i).toObject();
                const QString kind = b.value(QStringLiteral("type")).toString();
                if (kind == QLatin1String("tool_use")) {
                    s->write(sse(QJsonObject{{"type", "content_block_start"}, {"index", i},
                                             {"content_block", QJsonObject{{"type", "tool_use"}, {"id", b.value(QStringLiteral("id"))},
                                                                           {"name", b.value(QStringLiteral("name"))}, {"input", QJsonObject()}}}}));
                    const QString json = QString::fromUtf8(QJsonDocument(b.value(QStringLiteral("input")).toObject()).toJson(QJsonDocument::Compact));
                    s->write(sse(QJsonObject{{"type", "content_block_delta"}, {"index", i},
                                             {"delta", QJsonObject{{"type", "input_json_delta"}, {"partial_json", json}}}}));
                } else {
                    s->write(sse(QJsonObject{{"type", "content_block_start"}, {"index", i},
                                             {"content_block", QJsonObject{{"type", "text"}, {"text", ""}}}}));
                    s->write(sse(QJsonObject{{"type", "content_block_delta"}, {"index", i},
                                             {"delta", QJsonObject{{"type", "text_delta"}, {"text", b.value(QStringLiteral("text"))}}}}));
                }
                s->write(sse(QJsonObject{{"type", "content_block_stop"}, {"index", i}}));
            }
            s->write(sse(QJsonObject{{"type", "message_delta"}, {"delta", QJsonObject{{"stop_reason", stopReason}}},
                                     {"usage", QJsonObject{{"output_tokens", 20}}}}));
            s->write(sse(QJsonObject{{"type", "message_stop"}}));
            s->flush();
            s->disconnectFromHost();
        };
        if (reply.firstTextDelayMs > 0)
            QTimer::singleShot(reply.firstTextDelayMs, s, rest);
        else
            rest();
    };
    if (reply.delayMs > 0)
        QTimer::singleShot(reply.delayMs, socket, send);
    else
        send();
}
