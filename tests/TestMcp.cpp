#include "Suites.h"
#include "FakeClaude.h"
#include "FakeMcpHttp.h"
#include "TestSupport.h"

#include "agent/AgentPanel.h"
#include "mcp/McpClient.h"
#include "mcp/McpConfig.h"
#include "mcp/McpManager.h"
#include "window/MainWindow.h"

#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QStandardPaths>
#include <QTest>

using namespace TestSupport;

// MCP servers: the HTTP transports against FakeMcpHttp (Streamable HTTP with JSON and event-stream answers, the
// session id and protocol header, a forgotten session, headers from variables, tools/list_changed, a cancelled call,
// the fallback to HTTP + SSE), real stdio servers (SolidCraft headless, blender-mcp without Blender), and an MCP tool
// called from the chat (asked first unless trusted).

namespace {

mcp::ServerConfig httpConfig(const QString &url, const QString &type = QStringLiteral("http"))
{
    mcp::ServerConfig c;
    c.name = QStringLiteral("fake");
    c.type = type;
    c.url = url;
    return c;
}

bool connectClient(mcp::Client *client, int timeoutMs = 10000)
{
    client->start();
    return waitFor([client] { return client->state() == mcp::Client::State::Connected || client->state() == mcp::Client::State::Failed; }, timeoutMs)
           && client->state() == mcp::Client::State::Connected;
}

QStringList toolNames(const QJsonArray &tools)
{
    QStringList out;
    for (const QJsonValue &t : tools)
        out << t.toObject().value(QStringLiteral("name")).toString();
    return out;
}

QString text(const QJsonObject &callResult)
{
    QStringList parts;
    for (const QJsonValue &c : callResult.value(QStringLiteral("content")).toArray())
        parts << c.toObject().value(QStringLiteral("text")).toString();
    return parts.join(QLatin1Char('\n'));
}

} // namespace

void TestMcp::streamableJson()
{
    FakeMcpHttp server(FakeMcpHttp::Mode::Streamable);
    mcp::Client client(httpConfig(server.url()), makeProject({}));
    QVERIFY2(connectClient(&client), qPrintable(client.error() + QStringLiteral("\n") + client.log()));
    QCOMPARE(toolNames(client.tools()), (QStringList{QStringLiteral("echo"), QStringLiteral("slow"), QStringLiteral("add")}));
    QCOMPARE(client.instructions(), QStringLiteral("A fake server for QODE's tests."));
    QString error;
    const QJsonObject r = client.callTool(QStringLiteral("echo"), QJsonObject{{"text", "hi"}}, 5000, [] { return false; }, &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(text(r), QStringLiteral("echo: hi"));
    // After initialize, every request carries the session id and the protocol version.
    int checked = 0;
    for (const auto &seen : server.seen) {
        if (seen.method != "POST" || seen.body.value(QStringLiteral("method")).toString() == QLatin1String("initialize"))
            continue;
        QCOMPARE(seen.headers.value("mcp-session-id"), server.sessionId().toLatin1());
        QVERIFY(!seen.headers.value("mcp-protocol-version").isEmpty());
        QVERIFY(seen.headers.value("accept").contains("text/event-stream"));
        ++checked;
    }
    QVERIFY(checked >= 3); // initialized, tools/list, tools/call
    client.stop();
    QVERIFY(waitFor([&] { return server.deletes == 1; }, 3000));
    QVERIFY2(!client.log().contains(QStringLiteral("Bearer")), "headers must not be logged");
}

void TestMcp::streamableEventStream()
{
    FakeMcpHttp server(FakeMcpHttp::Mode::Streamable);
    server.sseAnswers = true;
    mcp::Client client(httpConfig(server.url()), makeProject({}));
    QVERIFY2(connectClient(&client), qPrintable(client.error()));
    QString error;
    const QJsonObject r = client.callTool(QStringLiteral("add"), QJsonObject{{"a", 2}, {"b", 40}}, 5000, [] { return false; }, &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(text(r), QStringLiteral("42"));
}

void TestMcp::forgottenSessionReconnects()
{
    FakeMcpHttp server(FakeMcpHttp::Mode::Streamable);
    mcp::Client client(httpConfig(server.url()), makeProject({}));
    QVERIFY(connectClient(&client));
    server.forgetSession();
    QString error;
    client.callTool(QStringLiteral("echo"), QJsonObject{{"text", "a"}}, 5000, [] { return false; }, &error);
    QVERIFY(waitFor([&] { return server.initializes == 2 && client.state() == mcp::Client::State::Connected; }, 5000));
    error.clear();
    const QJsonObject r = client.callTool(QStringLiteral("echo"), QJsonObject{{"text", "b"}}, 5000, [] { return false; }, &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(text(r), QStringLiteral("echo: b"));
}

void TestMcp::headersFromVariables()
{
    FakeMcpHttp server(FakeMcpHttp::Mode::Streamable);
    server.requireAuth = true;
    mcp::ServerConfig c = httpConfig(server.url());
    c.headers.insert(QStringLiteral("Authorization"), QStringLiteral("Bearer ${QODE_TEST_MCP_TOKEN}"));
    // Unset: the header is left out, and the 401 says what is missing.
    qunsetenv("QODE_TEST_MCP_TOKEN");
    {
        mcp::Client client(c, makeProject({}));
        QVERIFY(!connectClient(&client));
        QVERIFY2(client.error().contains(QStringLiteral("401")) || client.error().contains(QStringLiteral("QODE_TEST_MCP_TOKEN"))
                     || client.error().contains(QStringLiteral("auth"), Qt::CaseInsensitive),
                 qPrintable(client.error()));
        QVERIFY(!server.seen.isEmpty());
        QVERIFY(!server.seen.last().headers.contains("authorization"));
    }
    qputenv("QODE_TEST_MCP_TOKEN", "secret-token");
    mcp::Client client(c, makeProject({}));
    QVERIFY2(connectClient(&client), qPrintable(client.error()));
    QVERIFY(!client.log().contains(QStringLiteral("secret-token")));
    qunsetenv("QODE_TEST_MCP_TOKEN");
}

void TestMcp::toolListChanges()
{
    FakeMcpHttp server(FakeMcpHttp::Mode::Streamable);
    mcp::Client client(httpConfig(server.url()), makeProject({}));
    QVERIFY(connectClient(&client));
    QVERIFY(waitFor([&] {
        for (const auto &s : server.seen)
            if (s.method == "GET")
                return true;
        return false;
    }, 3000));
    server.addTool(QStringLiteral("later"));
    QVERIFY2(waitFor([&] { return toolNames(client.tools()).contains(QStringLiteral("later")); }, 5000), qPrintable(toolNames(client.tools()).join(QLatin1Char(','))));
}

void TestMcp::cancelledCallReturns()
{
    FakeMcpHttp server(FakeMcpHttp::Mode::Streamable);
    mcp::Client client(httpConfig(server.url()), makeProject({}));
    QVERIFY(connectClient(&client));
    QElapsedTimer t;
    t.start();
    QString error;
    client.callTool(QStringLiteral("slow"), QJsonObject{{"ms", 4000}}, 20000, [&] { return t.elapsed() > 300; }, &error);
    QVERIFY2(t.elapsed() < 2500, qPrintable(QString::number(t.elapsed())));
    QVERIFY(!error.isEmpty());
    QVERIFY(waitFor([&] {
        for (const auto &s : server.seen)
            if (s.body.value(QStringLiteral("method")).toString() == QLatin1String("notifications/cancelled"))
                return true;
        return false;
    }, 6000));
}

void TestMcp::legacyFallback()
{
    FakeMcpHttp server(FakeMcpHttp::Mode::Legacy);
    for (const QString &type : {QStringLiteral("http"), QStringLiteral("sse")}) {
        mcp::Client client(httpConfig(server.url(), type), makeProject({}));
        QVERIFY2(connectClient(&client), qPrintable(type + QStringLiteral(": ") + client.error() + QStringLiteral("\n") + client.log()));
        QString error;
        const QJsonObject r = client.callTool(QStringLiteral("echo"), QJsonObject{{"text", type}}, 5000, [] { return false; }, &error);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QCOMPARE(text(r), QStringLiteral("echo: ") + type);
        client.stop();
    }
}

void TestMcp::realSolidCraftHeadless()
{
    const QString cli = realHome() + QStringLiteral("/.local/bin/solidcraft-cli");
    if (!QFileInfo::exists(cli))
        QSKIP("solidcraft-cli is not installed");
    mcp::ServerConfig c;
    c.name = QStringLiteral("solidcraft");
    c.command = cli;
    c.args = {QStringLiteral("mcp")};
    c.env.insert(QStringLiteral("HOME"), realHome());
    mcp::Client client(c, makeProject({}));
    QVERIFY2(connectClient(&client, 60000), qPrintable(client.error() + QStringLiteral("\n") + client.log().right(2000)));
    const QStringList names = toolNames(client.tools());
    QVERIFY2(names.contains(QStringLiteral("find_commands")) && names.contains(QStringLiteral("measure")), qPrintable(names.join(QLatin1Char(','))));
    QString error;
    const QJsonObject r = client.callTool(QStringLiteral("find_commands"), QJsonObject{{"query", "box"}}, 60000, [] { return false; }, &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QVERIFY2(text(r).contains(QStringLiteral("box"), Qt::CaseInsensitive), qPrintable(text(r).left(500)));
    client.stop();
    QVERIFY(waitFor([&] { return client.state() == mcp::Client::State::Stopped; }, 10000));
}

void TestMcp::realBlenderWithoutBlender()
{
    const QString uvx = realHome() + QStringLiteral("/.local/bin/uvx");
    if (!QFileInfo::exists(uvx))
        QSKIP("uvx is not installed");
    mcp::ServerConfig c;
    c.name = QStringLiteral("blender");
    c.command = uvx;
    c.args = {QStringLiteral("blender-mcp")};
    c.env.insert(QStringLiteral("HOME"), realHome());
    mcp::Client client(c, makeProject({}));
    if (!connectClient(&client, 90000))
        QSKIP(qPrintable(QStringLiteral("blender-mcp did not start (offline?): ") + client.error()));
    const QStringList names = toolNames(client.tools());
    QVERIFY2(names.contains(QStringLiteral("get_scene_info")), qPrintable(names.join(QLatin1Char(','))));
    // Blender is not running: the call must come back with an error, not hang.
    QElapsedTimer t;
    t.start();
    QString error;
    const QJsonObject r = client.callTool(QStringLiteral("get_scene_info"), QJsonObject(), 30000, [] { return false; }, &error);
    QVERIFY(t.elapsed() < 31000);
    QVERIFY2(!error.isEmpty() || r.value(QStringLiteral("isError")).toBool() || text(r).contains(QStringLiteral("rror")),
             qPrintable(text(r).left(300)));
    client.stop();
}

void TestMcp::chatCallsAnMcpTool()
{
    FakeMcpHttp server(FakeMcpHttp::Mode::Streamable);
    const QString root = makeProject({{QStringLiteral("a.txt"), QStringLiteral("x\n")}}, true);
    MainWindow *w = openWindow(root);
    auto *chat = QodeTest::chat(w);
    mcp::Manager *manager = QodeTest::mcp(chat);
    QString error;
    QVERIFY(manager->apply({httpConfig(server.url())}, &error));
    QVERIFY2(waitFor([&] { return manager->connectedCount() == 1; }, 10000), qPrintable(QJsonDocument(manager->status()).toJson()));

    // Untrusted: asked first.
    FakeClaude::instance().reset();
    FakeClaude::instance().enqueue(FakeClaude::tool(QStringLiteral("mcp__fake__echo"), QJsonObject{{"text", "from the chat"}}));
    FakeClaude::instance().enqueue(FakeClaude::text(QStringLiteral("done")));
    int asked = 0;
    QodeTest::answerApprovalWhenAsked(chat, true, &asked);
    QodeTest::send(chat, QStringLiteral("use the server"));
    QVERIFY(QodeTest::waitIdle(chat));
    QCOMPARE(asked, 1);
    QCOMPARE(server.calls().size(), 1);
    QVERIFY2(FakeClaude::lastUserText(FakeClaude::instance().requests().last()).contains(QStringLiteral("echo: from the chat")),
             qPrintable(FakeClaude::lastUserText(FakeClaude::instance().requests().last())));
    // The tool was declared to the model, and the server named in the system prompt.
    const QJsonObject first = FakeClaude::instance().requests().first();
    QVERIFY(toolNames(first.value(QStringLiteral("tools")).toArray()).contains(QStringLiteral("mcp__fake__echo")));
    const QByteArray system = QJsonDocument(QJsonObject{{"s", first.value(QStringLiteral("system"))}}).toJson();
    QVERIFY(system.contains("mcp__<server>__<tool>") && system.contains("fake"));

    // Trusted: runs without asking.
    mcp::ServerConfig trusted = httpConfig(server.url());
    trusted.trusted = true;
    QVERIFY(manager->apply({trusted}, &error));
    QVERIFY(waitFor([&] { return manager->connectedCount() == 1; }, 10000));
    FakeClaude::instance().enqueue(FakeClaude::tool(QStringLiteral("mcp__fake__add"), QJsonObject{{"a", 1}, {"b", 2}}));
    FakeClaude::instance().enqueue(FakeClaude::text(QStringLiteral("3")));
    QodeTest::send(chat, QStringLiteral("add"));
    QVERIFY(QodeTest::waitIdle(chat));
    QVERIFY(!QodeTest::approvalShown(chat));
    QCOMPARE(server.calls().size(), 2);
    QVERIFY(manager->apply({}, &error));
    closeWindow(w);
}
