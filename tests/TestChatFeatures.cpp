#include "Suites.h"
#include "FakeClaude.h"
#include "TestSupport.h"

#include "agent/AgentPanel.h"
#include "settings/SettingsManager.h"
#include "window/MainWindow.h"

#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>
#include <QTest>
#include <QTimer>

using namespace TestSupport;
using agent::AgentPanel;

// The chat's other features and how they meet: git tools without approval and masked diffs, run_command grants for
// the chat, @mentions, the turn digest, AGENTS.md / CLAUDE.md and the user's rules in the system prompt, explore
// helpers (read only, several side by side), Apply Plan with plan_progress, another chat shown while a run goes on, and
// run_tests with pytest.

namespace {

struct Chat {
    MainWindow *window = nullptr;
    AgentPanel *panel = nullptr;
    QString root;
    QString path(const QString &rel) const { return root + QLatin1Char('/') + rel; }
    ~Chat() { closeWindow(window); }
};

std::unique_ptr<Chat> openChat(const QMap<QString, QString> &files)
{
    auto c = std::make_unique<Chat>();
    c->root = makeProject(files, true);
    c->window = openWindow(c->root);
    c->panel = QodeTest::chat(c->window);
    FakeClaude::instance().reset();
    return c;
}

QString toolResultOf(int request)
{
    const auto &reqs = FakeClaude::instance().requests();
    return request < reqs.size() ? FakeClaude::lastUserText(reqs.at(request)) : QString();
}

QString systemOf(const QJsonObject &request)
{
    return QString::fromUtf8(QJsonDocument(QJsonObject{{"s", request.value(QStringLiteral("system"))}}).toJson());
}

bool isExplore(const QJsonObject &r)
{
    return r.value(QStringLiteral("model")).toString() == QLatin1String("claude-haiku-5-5");
}

} // namespace

void TestChatFeatures::gitToolsDoNotAskAndMaskSecrets()
{
    auto c = openChat({{QStringLiteral("config.py"), QStringLiteral("DEBUG = False\n")}});
    writeFile(c->path(QStringLiteral("config.py")), QStringLiteral("DEBUG = True\nAPI_KEY = \"sk-ant-api03-abcdefghijklmnopqrstuvwxyz0123456789\"\n"));
    FakeClaude::instance().enqueue(FakeClaude::tools({{QStringLiteral("git_status"), QJsonObject()}, {QStringLiteral("git_diff"), QJsonObject{{"path", "config.py"}}}, {QStringLiteral("git_log"), QJsonObject()}}));
    FakeClaude::instance().enqueue(FakeClaude::text(QStringLiteral("seen")));
    int asked = 0;
    QPointer<QTimer> t = QodeTest::answerApprovalWhenAsked(c->panel, false, &asked);
    QodeTest::send(c->panel, QStringLiteral("what changed"));
    QVERIFY(QodeTest::waitIdle(c->panel));
    delete t.data();
    QCOMPARE(asked, 0);
    const QString result = toolResultOf(1);
    QVERIFY2(result.contains(QStringLiteral("config.py")) && result.contains(QStringLiteral("DEBUG = True")),
             qPrintable(QString::fromUtf8(QJsonDocument(FakeClaude::instance().requests().at(1).value(QStringLiteral("messages")).toArray().last().toObject()).toJson()).left(3000)));
    QVERIFY2(!result.contains(QStringLiteral("abcdefghijklmnopqrstuvwxyz0123456789")), qPrintable(result.left(1500)));
}

void TestChatFeatures::commandGrantCoversThePrefix()
{
    auto c = openChat({{QStringLiteral("a.txt"), QStringLiteral("x\n")}});
    FakeClaude::instance().enqueue(FakeClaude::tool(QStringLiteral("run_command"), QJsonObject{{"command", "ls -a"}}));
    FakeClaude::instance().enqueue(FakeClaude::tool(QStringLiteral("run_command"), QJsonObject{{"command", "ls -l"}}));
    FakeClaude::instance().enqueue(FakeClaude::tool(QStringLiteral("run_command"), QJsonObject{{"command", "ls && touch made.txt"}}));
    FakeClaude::instance().enqueue(FakeClaude::text(QStringLiteral("done")));
    int granted = 0, denied = 0;
    QodeTest::grantForChatWhenAsked(c->panel, &granted);
    QodeTest::send(c->panel, QStringLiteral("list"));
    // `ls -a` asked once and granted as "ls"; `ls -l` runs; `ls && touch` asks again for touch.
    QVERIFY(waitFor([&] { return granted == 1; }, 10000));
    QodeTest::answerApprovalWhenAsked(c->panel, false, &denied);
    QVERIFY(QodeTest::waitIdle(c->panel));
    QCOMPARE(denied, 1);
    QVERIFY(QodeTest::chatGrants(c->panel).contains(QStringLiteral("ls")));
    QVERIFY(!QFileInfo::exists(c->path(QStringLiteral("made.txt"))));
    QVERIFY2(toolResultOf(2).contains(QStringLiteral("exit")) || toolResultOf(2).contains(QStringLiteral("a.txt")), qPrintable(toolResultOf(2).left(500)));
    // A new chat starts without the grant.
    QodeTest::newChat(c->panel);
    QVERIFY(QodeTest::chatGrants(c->panel).isEmpty());
}

void TestChatFeatures::mentionsAreExpandedWhenSent()
{
    auto c = openChat({{QStringLiteral("a.txt"), QStringLiteral("one\n")}});
    writeFile(c->path(QStringLiteral("a.txt")), QStringLiteral("one\ntwo\n"));
    writeFile(c->path(QStringLiteral("new.txt")), QStringLiteral("n\n"));
    FakeClaude::instance().enqueue(FakeClaude::text(QStringLiteral("ok")));
    QodeTest::send(c->panel, QStringLiteral("look at @git and @problems please"));
    QVERIFY(QodeTest::waitIdle(c->panel));
    const QString sent = FakeClaude::lastUserText(FakeClaude::instance().requests().first());
    QVERIFY2(sent.contains(QStringLiteral("a.txt")) && sent.contains(QStringLiteral("new.txt")), qPrintable(sent.left(2000)));
    QVERIFY2(sent.contains(QStringLiteral("problems"), Qt::CaseInsensitive), qPrintable(sent.left(2000)));
    // Frozen into the message: the next request replays the same text even though git changed since.
    writeFile(c->path(QStringLiteral("later.txt")), QStringLiteral("l\n"));
    FakeClaude::instance().enqueue(FakeClaude::text(QStringLiteral("ok")));
    QodeTest::send(c->panel, QStringLiteral("and now?"));
    QVERIFY(QodeTest::waitIdle(c->panel));
    const QJsonArray messages = FakeClaude::instance().requests().last().value(QStringLiteral("messages")).toArray();
    const QString first = QString::fromUtf8(QJsonDocument(messages.first().toObject()).toJson());
    QVERIFY(first.contains(QStringLiteral("new.txt")));
    QVERIFY(!first.contains(QStringLiteral("later.txt")));
}

void TestChatFeatures::digestIsReplayedNextTurn()
{
    auto c = openChat({{QStringLiteral("notes.txt"), QStringLiteral("alpha\nbeta\n")}});
    FakeClaude::instance().enqueue(FakeClaude::tool(QStringLiteral("read_file"), QJsonObject{{"path", "notes.txt"}}));
    FakeClaude::instance().enqueue(FakeClaude::tool(QStringLiteral("replace_text"),
                                                    QJsonObject{{"path", "notes.txt"}, {"old_text", "beta"}, {"new_text", "gamma"}}));
    FakeClaude::instance().enqueue(FakeClaude::text(QStringLiteral("Changed beta to gamma.")));
    QodeTest::send(c->panel, QStringLiteral("change it"));
    QVERIFY(QodeTest::waitIdle(c->panel));
    FakeClaude::instance().enqueue(FakeClaude::text(QStringLiteral("ok")));
    QodeTest::send(c->panel, QStringLiteral("next"));
    QVERIFY(QodeTest::waitIdle(c->panel));
    const QJsonObject last = FakeClaude::instance().requests().last();
    const QString history = QString::fromUtf8(QJsonDocument(last.value(QStringLiteral("messages")).toArray()).toJson());
    QVERIFY2(history.contains(QStringLiteral("notes.txt")), qPrintable(history.left(3000)));
    // Between turns each one is its request, its answer and its digest; the next turn's request starts with exactly the
    // messages of this one (the cached prefix stays the same).
    const QJsonArray turn2 = last.value(QStringLiteral("messages")).toArray();
    QCOMPARE(turn2.size(), 3);
    FakeClaude::instance().enqueue(FakeClaude::text(QStringLiteral("ok")));
    QodeTest::send(c->panel, QStringLiteral("third"));
    QVERIFY(QodeTest::waitIdle(c->panel));
    const QJsonArray turn3 = FakeClaude::instance().requests().last().value(QStringLiteral("messages")).toArray();
    QCOMPARE(turn3.size(), 5);
    for (int i = 0; i < 3; ++i)
        QVERIFY2(turn3.at(i) == turn2.at(i) || (i == 2 && turn3.at(i).toObject().value(QStringLiteral("role")) == turn2.at(i).toObject().value(QStringLiteral("role"))),
                 qPrintable(QStringLiteral("message %1 changed between turns").arg(i)));
}

void TestChatFeatures::projectInstructionsInThePrompt()
{
    auto c = openChat({{QStringLiteral("CLAUDE.md"), QStringLiteral("Always answer in haiku form. MARKER-CLAUDE\n")}});
    writeFile(QodeTest::rulesFile(c->panel), QStringLiteral("Never touch the build folder. MARKER-RULES\n"));
    FakeClaude::instance().enqueue(FakeClaude::text(QStringLiteral("ok")));
    QodeTest::send(c->panel, QStringLiteral("hi"));
    QVERIFY(QodeTest::waitIdle(c->panel));
    QString system = systemOf(FakeClaude::instance().requests().last());
    QVERIFY2(system.contains(QStringLiteral("MARKER-CLAUDE")), "CLAUDE.md is read when there is no AGENTS.md");
    QVERIFY2(system.contains(QStringLiteral("MARKER-RULES")), "the user's rules for the project");

    writeFile(c->path(QStringLiteral("AGENTS.md")), QStringLiteral("Use tabs. MARKER-AGENTS\n"));
    QodeTest::newChat(c->panel);
    FakeClaude::instance().enqueue(FakeClaude::text(QStringLiteral("ok")));
    QodeTest::send(c->panel, QStringLiteral("hi"));
    QVERIFY(QodeTest::waitIdle(c->panel));
    system = systemOf(FakeClaude::instance().requests().last());
    QVERIFY(system.contains(QStringLiteral("MARKER-AGENTS")));
    QVERIFY2(!system.contains(QStringLiteral("MARKER-CLAUDE")), "AGENTS.md wins over CLAUDE.md");
}

void TestChatFeatures::exploreHelperIsReadOnly()
{
    auto c = openChat({{QStringLiteral("src/app.py"), QStringLiteral("def main():\n    print('hi')\n")}});
    int helperRequests = 0;
    FakeClaude::instance().setInterceptor([&](const QJsonObject &r, FakeClaude::Reply *reply) {
        if (!isExplore(r))
            return false;
        ++helperRequests;
        if (helperRequests == 1) // it tries to change something
            *reply = FakeClaude::tool(QStringLiteral("replace_text"), QJsonObject{{"path", "src/app.py"}, {"old_text", "hi"}, {"new_text", "bye"}});
        else
            *reply = FakeClaude::text(QStringLiteral("main() is in src/app.py:1 and prints hi."));
        return true;
    });
    FakeClaude::instance().enqueue(FakeClaude::tool(QStringLiteral("explore"), QJsonObject{{"question", "Where is main?"}}));
    FakeClaude::instance().enqueue(FakeClaude::text(QStringLiteral("It is in app.py.")));
    QodeTest::send(c->panel, QStringLiteral("find main"));
    QVERIFY(QodeTest::waitIdle(c->panel, 30000));
    QCOMPARE(helperRequests, 2);
    QCOMPARE(readFile(c->path(QStringLiteral("src/app.py"))), QStringLiteral("def main():\n    print('hi')\n"));
    // The helper heard its edit was refused, the parent got the answer.
    QString helperResult;
    QString parentResult;
    for (const QJsonObject &r : FakeClaude::instance().requests()) {
        if (isExplore(r))
            helperResult = FakeClaude::lastUserText(r);
        else if (FakeClaude::lastUserText(r).contains(QStringLiteral("src/app.py:1")))
            parentResult = FakeClaude::lastUserText(r);
    }
    QVERIFY2(!helperResult.isEmpty() && !helperResult.contains(QStringLiteral("\"ok\":true")), qPrintable(helperResult.left(500)));
    QVERIFY2(parentResult.contains(QStringLiteral("prints hi")), qPrintable(parentResult.left(800)));
    // The helper starts from a fresh history: its first request has one message.
    for (const QJsonObject &r : FakeClaude::instance().requests())
        if (isExplore(r)) {
            QCOMPARE(r.value(QStringLiteral("messages")).toArray().size(), 1);
            break;
        }
}

void TestChatFeatures::exploresRunSideBySide()
{
    auto c = openChat({{QStringLiteral("a.py"), QStringLiteral("x = 1\n")}, {QStringLiteral("b.py"), QStringLiteral("y = 2\n")}});
    FakeClaude::instance().setInterceptor([&](const QJsonObject &r, FakeClaude::Reply *reply) {
        if (!isExplore(r))
            return false;
        *reply = FakeClaude::text(FakeClaude::lastUserText(r).contains(QStringLiteral("x")) ? QStringLiteral("x is 1") : QStringLiteral("y is 2"));
        reply->delayMs = 1200;
        return true;
    });
    FakeClaude::instance().enqueue(FakeClaude::tools({{QStringLiteral("explore"), QJsonObject{{"question", "What is x?"}}},
                                                      {QStringLiteral("explore"), QJsonObject{{"question", "What is y?"}}}}));
    FakeClaude::instance().enqueue(FakeClaude::text(QStringLiteral("done")));
    QElapsedTimer t;
    t.start();
    QodeTest::send(c->panel, QStringLiteral("both"));
    QVERIFY(QodeTest::waitIdle(c->panel, 30000));
    QVERIFY2(t.elapsed() < 2300, qPrintable(QStringLiteral("two 1.2 s helpers took %1 ms").arg(t.elapsed())));
    const QString results = FakeClaude::lastUserText(FakeClaude::instance().requests().last());
    QVERIFY2(results.contains(QStringLiteral("x is 1")) && results.contains(QStringLiteral("y is 2")), qPrintable(results.left(1000)));
}

void TestChatFeatures::applyPlanTicksSteps()
{
    auto c = openChat({{QStringLiteral("a.txt"), QStringLiteral("1\n")}});
    QodeTest::setMode(c->panel, QStringLiteral("plan"));
    FakeClaude::instance().enqueue(FakeClaude::text(QStringLiteral("Plan:\n1. Change 1 to one in a.txt\n2. Add a line two\n")));
    QodeTest::send(c->panel, QStringLiteral("plan it"));
    QVERIFY(QodeTest::waitIdle(c->panel));
    FakeClaude::instance().enqueue(FakeClaude::tools({{QStringLiteral("replace_text"), QJsonObject{{"path", "a.txt"}, {"old_text", "1"}, {"new_text", "one"}}},
                                                      {QStringLiteral("plan_progress"), QJsonObject{{"steps", QJsonArray{1}}}}}));
    FakeClaude::instance().enqueue(FakeClaude::tools({{QStringLiteral("insert_lines"), QJsonObject{{"path", "a.txt"}, {"before_line", 2}, {"text", "two\n"}}},
                                                      {QStringLiteral("plan_progress"), QJsonObject{{"steps", QJsonArray{2}}}}}));
    FakeClaude::instance().enqueue(FakeClaude::text(QStringLiteral("Both steps done.")));
    QodeTest::applyLastPlan(c->panel);
    QVERIFY(QodeTest::waitIdle(c->panel));
    QCOMPARE(QodeTest::mode(c->panel), QString()); // Apply switches to Act
    QCOMPARE(readFile(c->path(QStringLiteral("a.txt"))), QStringLiteral("one\ntwo\n"));
    const QString request = FakeClaude::lastUserText(FakeClaude::instance().requests().at(1));
    QVERIFY2(request.contains(QStringLiteral("1. Change 1 to one")) && request.contains(QStringLiteral("plan_progress")), qPrintable(request.left(1500)));
    QCOMPARE(QodeTest::liveOrLastPlan(c->panel), (QVector<bool>{true, true}));
}

void TestChatFeatures::otherChatShownWhileRunning()
{
    auto c = openChat({{QStringLiteral("a.txt"), QStringLiteral("1\n")}});
    FakeClaude::instance().enqueue(FakeClaude::text(QStringLiteral("first chat answer")));
    QodeTest::send(c->panel, QStringLiteral("chat A"));
    QVERIFY(QodeTest::waitIdle(c->panel));
    const QString a = QodeTest::sessionId(c->panel);
    QodeTest::newChat(c->panel);
    const QString b = QodeTest::sessionId(c->panel);
    QVERIFY(a != b);
    FakeClaude::Reply slow = FakeClaude::tool(QStringLiteral("replace_text"), QJsonObject{{"path", "a.txt"}, {"old_text", "1"}, {"new_text", "one"}});
    slow.delayMs = 1000;
    FakeClaude::instance().enqueue(slow);
    FakeClaude::instance().enqueue(FakeClaude::text(QStringLiteral("second chat answer")));
    QodeTest::send(c->panel, QStringLiteral("chat B"));
    QVERIFY(QodeTest::busy(c->panel));
    QodeTest::loadChat(c->panel, a);
    QVERIFY(QodeTest::viewing(c->panel));
    QCOMPARE(QodeTest::sessionId(c->panel), a);
    QVERIFY(!QodeTest::ready(c->panel)); // read only while shown
    QVERIFY(QodeTest::waitIdle(c->panel));
    QCOMPARE(readFile(c->path(QStringLiteral("a.txt"))), QStringLiteral("one\n")); // the run went on
    QVERIFY(QodeTest::finishedElsewhere(c->panel) || !QodeTest::viewing(c->panel));
    QodeTest::openFinishedChat(c->panel);
    settle(100);
    QCOMPARE(QodeTest::sessionId(c->panel), b);
    QCOMPARE(QodeTest::lastReply(c->panel), QStringLiteral("second chat answer"));
    QVERIFY(QodeTest::ready(c->panel));
}

void TestChatFeatures::approvalWhileAnotherChatIsShown()
{
    auto c = openChat({{QStringLiteral("a.txt"), QStringLiteral("1\n")}});
    FakeClaude::instance().enqueue(FakeClaude::text(QStringLiteral("a")));
    QodeTest::send(c->panel, QStringLiteral("chat A"));
    QVERIFY(QodeTest::waitIdle(c->panel));
    const QString a = QodeTest::sessionId(c->panel);
    QodeTest::newChat(c->panel);
    FakeClaude::Reply slow = FakeClaude::tool(QStringLiteral("run_command"), QJsonObject{{"command", "touch made.txt"}});
    slow.delayMs = 600;
    FakeClaude::instance().enqueue(slow);
    FakeClaude::instance().enqueue(FakeClaude::text(QStringLiteral("b")));
    QodeTest::send(c->panel, QStringLiteral("chat B"));
    QodeTest::loadChat(c->panel, a); // the card comes while A is shown
    int asked = 0;
    QodeTest::answerApprovalWhenAsked(c->panel, true, &asked);
    QVERIFY(QodeTest::waitIdle(c->panel));
    QCOMPARE(asked, 1);
    QVERIFY(QFileInfo::exists(c->path(QStringLiteral("made.txt"))));
}

void TestChatFeatures::runTestsWithPytest()
{
    auto c = openChat({{QStringLiteral("calc.py"), QStringLiteral("def add(a, b):\n    return a - b\n")},
                       {QStringLiteral("test_calc.py"), QStringLiteral("from calc import add\n\n\ndef test_add():\n    assert add(2, 3) == 5\n\n\ndef test_ok():\n    assert True\n")}});
    FakeClaude::instance().enqueue(FakeClaude::tool(QStringLiteral("run_tests"), QJsonObject()));
    FakeClaude::instance().enqueue(FakeClaude::text(QStringLiteral("one fails")));
    int asked = 0;
    QodeTest::answerApprovalWhenAsked(c->panel, true, &asked);
    QodeTest::send(c->panel, QStringLiteral("run the tests"));
    QVERIFY(QodeTest::waitIdle(c->panel, 120000));
    const QString r = toolResultOf(1);
    QVERIFY2(r.contains(QStringLiteral("test_add")) && r.contains(QStringLiteral("test_calc.py:5")), qPrintable(r.left(2000)));
    QVERIFY2(r.contains(QStringLiteral("1")) && (r.contains(QStringLiteral("passed")) || r.contains(QStringLiteral("failed"))), qPrintable(r.left(2000)));
    // The failure is in Problems: @problems sees it.
    FakeClaude::instance().enqueue(FakeClaude::text(QStringLiteral("ok")));
    QodeTest::send(c->panel, QStringLiteral("@problems"));
    QVERIFY(QodeTest::waitIdle(c->panel));
    QVERIFY2(FakeClaude::lastUserText(FakeClaude::instance().requests().last()).contains(QStringLiteral("test_calc.py")),
             qPrintable(FakeClaude::lastUserText(FakeClaude::instance().requests().last()).left(1500)));
}
