#include "Suites.h"
#include "FakeClaude.h"
#include "TestSupport.h"

#include "agent/AgentPanel.h"
#include "window/MainWindow.h"

#include <QTest>

using namespace TestSupport;

// The harness itself: a QODE window opens a throwaway project, and the chat talks to FakeClaude.
void TestSmoke::windowOpensProject()
{
    const QString root = makeProject({{QStringLiteral("README.md"), QStringLiteral("# hello\n")}});
    MainWindow *w = openWindow(root);
    QVERIFY(w->isVisible());
    QVERIFY(QodeTest::chat(w));
    closeWindow(w);
}

void TestSmoke::chatAnswersThroughFakeServer()
{
    const QString root = makeProject({{QStringLiteral("README.md"), QStringLiteral("# hello\n")}}, true);
    MainWindow *w = openWindow(root);
    auto *chat = QodeTest::chat(w);
    FakeClaude::instance().reset();
    FakeClaude::instance().enqueue(FakeClaude::text(QStringLiteral("Hello from the fake server.")));
    QodeTest::send(chat, QStringLiteral("say hello"));
    QVERIFY(QodeTest::waitIdle(chat));
    QVERIFY2(FakeClaude::instance().requests().size() == 1, qPrintable(QodeTest::describe(chat)));
    const QJsonObject req = FakeClaude::instance().requests().first();
    QCOMPARE(req.value(QStringLiteral("model")).toString(), QStringLiteral("claude-sonnet-5-5"));
    QVERIFY(FakeClaude::lastUserText(req).contains(QStringLiteral("say hello")));
    QCOMPARE(QodeTest::lastReply(chat), QStringLiteral("Hello from the fake server."));
    closeWindow(w);
}
