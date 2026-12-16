#include "Suites.h"
#include "FakeClaude.h"
#include "TestSupport.h"

#include "agent/AgentPanel.h"
#include "editor/CodeEditor.h"
#include "editor/Document.h"
#include "editor/EditorManager.h"
#include "history/LocalHistory.h"
#include "window/MainWindow.h"

#include <QElapsedTimer>
#include <QJsonArray>
#include <QTest>
#include <QTextBlock>
#include <QTextDocument>

using namespace TestSupport;
using agent::AgentPanel;

// How the chat's edits land and how they are taken back, and how those features meet: files open in a tab or not,
// QODE's undo / redo, Reject on a change card, editing an earlier message, Restore, move_path's reference updates,
// Plan / Ask modes, approvals, the queue, the typing guard and the local history.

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

QJsonObject replace(const QString &path, const QString &from, const QString &to)
{
    return QJsonObject{{"path", path}, {"old_text", from}, {"new_text", to}};
}

// The result the chat sent back for the tool call of the last round.
QString lastToolResult()
{
    const auto &reqs = FakeClaude::instance().requests();
    if (reqs.isEmpty())
        return QString();
    return FakeClaude::lastUserText(reqs.last());
}

} // namespace

void TestChatEdits::closedFileIsSavedWithoutATab()
{
    auto c = openChat({{QStringLiteral("a.txt"), QStringLiteral("one\ntwo\nthree\n")}});
    FakeClaude::instance().enqueue(FakeClaude::tool(QStringLiteral("replace_text"), replace(QStringLiteral("a.txt"), QStringLiteral("two"), QStringLiteral("TWO"))));
    FakeClaude::instance().enqueue(FakeClaude::text(QStringLiteral("Done.")));
    QodeTest::send(c->panel, QStringLiteral("capitalise two"));
    QVERIFY(QodeTest::waitIdle(c->panel));
    QCOMPARE(readFile(c->path(QStringLiteral("a.txt"))), QStringLiteral("one\nTWO\nthree\n"));
    QVERIFY2(!editors(c->window)->documentForPath(c->path(QStringLiteral("a.txt"))), "the edited file was opened as a tab");
    QCOMPARE(QodeTest::journalPaths(c->panel), QStringList{QStringLiteral("a.txt")});
    // Local history: the version before and the QODE edit.
    const auto versions = LocalHistory::versions(c->path(QStringLiteral("a.txt")));
    QVERIFY(versions.size() >= 2);
    QCOMPARE(versions.first().kind, LocalHistory::Kind::QodeEdit);
    QCOMPARE(QString::fromUtf8(LocalHistory::content(versions.at(1))), QStringLiteral("one\ntwo\nthree\n"));
}

void TestChatEdits::createdFileIsNotOpened()
{
    auto c = openChat({{QStringLiteral("a.txt"), QStringLiteral("x\n")}});
    FakeClaude::instance().enqueue(FakeClaude::tool(QStringLiteral("create_file"),
                                                    QJsonObject{{"path", "src/new.txt"}, {"content", "fresh\n"}}));
    FakeClaude::instance().enqueue(FakeClaude::text(QStringLiteral("Created.")));
    QodeTest::send(c->panel, QStringLiteral("make a file"));
    QVERIFY(QodeTest::waitIdle(c->panel));
    QCOMPARE(readFile(c->path(QStringLiteral("src/new.txt"))), QStringLiteral("fresh\n"));
    QVERIFY(!editors(c->window)->documentForPath(c->path(QStringLiteral("src/new.txt"))));
    QVERIFY(editors(c->window)->documents().isEmpty());
}

void TestChatEdits::closedFileKeepsLineEndingsAndEncoding()
{
    auto c = openChat({{QStringLiteral("a.txt"), QStringLiteral("x")}});
    // CRLF, UTF-8 with a BOM, a non-breaking space
    QFile f(c->path(QStringLiteral("crlf.txt")));
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write("\xEF\xBB\xBF" "first\r\nsecond\xC2\xA0word\r\nthird\r\n");
    f.close();
    FakeClaude::instance().enqueue(FakeClaude::tool(QStringLiteral("replace_text"), replace(QStringLiteral("crlf.txt"), QStringLiteral("third"), QStringLiteral("THIRD"))));
    FakeClaude::instance().enqueue(FakeClaude::text(QStringLiteral("ok")));
    QodeTest::send(c->panel, QStringLiteral("edit"));
    QVERIFY(QodeTest::waitIdle(c->panel));
    QFile g(c->path(QStringLiteral("crlf.txt")));
    QVERIFY(g.open(QIODevice::ReadOnly));
    QCOMPARE(g.readAll(), QByteArray("\xEF\xBB\xBF" "first\r\nsecond\xC2\xA0word\r\nTHIRD\r\n"));
}

void TestChatEdits::openFileGetsAnUndoableEdit()
{
    auto c = openChat({{QStringLiteral("a.txt"), QStringLiteral("alpha\nbeta\n")}});
    EditorManager *em = editors(c->window);
    QVERIFY(em->openFile(c->path(QStringLiteral("a.txt"))));
    Document *doc = em->documentForPath(c->path(QStringLiteral("a.txt")));
    QVERIFY(doc);
    FakeClaude::instance().enqueue(FakeClaude::tool(QStringLiteral("replace_text"), replace(QStringLiteral("a.txt"), QStringLiteral("beta"), QStringLiteral("BETA"))));
    FakeClaude::instance().enqueue(FakeClaude::text(QStringLiteral("ok")));
    QodeTest::send(c->panel, QStringLiteral("edit"));
    QVERIFY(QodeTest::waitIdle(c->panel));
    QCOMPARE(doc->textDocument()->toPlainText(), QStringLiteral("alpha\nBETA\n"));
    QVERIFY2(doc->isModified(), "an open file's edit should stay unsaved in its tab");
    QCOMPARE(readFile(c->path(QStringLiteral("a.txt"))), QStringLiteral("alpha\nbeta\n"));
    doc->textDocument()->undo();
    QCOMPARE(doc->textDocument()->toPlainText(), QStringLiteral("alpha\nbeta\n"));
}

void TestChatEdits::undoAndRedoOnDisk()
{
    auto c = openChat({{QStringLiteral("a.txt"), QStringLiteral("1\n")}, {QStringLiteral("b.txt"), QStringLiteral("2\n")}});
    FakeClaude::instance().enqueue(FakeClaude::tools({{QStringLiteral("replace_text"), replace(QStringLiteral("a.txt"), QStringLiteral("1"), QStringLiteral("one"))},
                                                      {QStringLiteral("create_file"), QJsonObject{{"path", "c.txt"}, {"content", "3\n"}}}}));
    FakeClaude::instance().enqueue(FakeClaude::text(QStringLiteral("ok")));
    QodeTest::send(c->panel, QStringLiteral("edit"));
    QVERIFY(QodeTest::waitIdle(c->panel));
    QCOMPARE(readFile(c->path(QStringLiteral("a.txt"))), QStringLiteral("one\n"));
    QVERIFY(QFileInfo::exists(c->path(QStringLiteral("c.txt"))));

    QodeTest::undo(c->panel);
    settle(100);
    QCOMPARE(readFile(c->path(QStringLiteral("a.txt"))), QStringLiteral("1\n"));
    QVERIFY2(!QFileInfo::exists(c->path(QStringLiteral("c.txt"))), "undo should remove the created file");
    QodeTest::redo(c->panel);
    settle(100);
    QCOMPARE(readFile(c->path(QStringLiteral("a.txt"))), QStringLiteral("one\n"));
    QCOMPARE(readFile(c->path(QStringLiteral("c.txt"))), QStringLiteral("3\n"));
}

void TestChatEdits::undoLeavesFilesChangedSince()
{
    auto c = openChat({{QStringLiteral("a.txt"), QStringLiteral("1\n")}});
    FakeClaude::instance().enqueue(FakeClaude::tool(QStringLiteral("replace_text"), replace(QStringLiteral("a.txt"), QStringLiteral("1"), QStringLiteral("one"))));
    FakeClaude::instance().enqueue(FakeClaude::text(QStringLiteral("ok")));
    QodeTest::send(c->panel, QStringLiteral("edit"));
    QVERIFY(QodeTest::waitIdle(c->panel));
    writeFile(c->path(QStringLiteral("a.txt")), QStringLiteral("mine\n")); // the user changed it afterwards
    answerNextDialog(QStringLiteral("Keep my changes"));
    QodeTest::undo(c->panel);
    settle(300);
    QCOMPARE(readFile(c->path(QStringLiteral("a.txt"))), QStringLiteral("mine\n"));
}

void TestChatEdits::undoRevertsAnOpenTab()
{
    auto c = openChat({{QStringLiteral("a.txt"), QStringLiteral("alpha\n")}});
    EditorManager *em = editors(c->window);
    QVERIFY(em->openFile(c->path(QStringLiteral("a.txt"))));
    Document *doc = em->documentForPath(c->path(QStringLiteral("a.txt")));
    FakeClaude::instance().enqueue(FakeClaude::tool(QStringLiteral("replace_text"), replace(QStringLiteral("a.txt"), QStringLiteral("alpha"), QStringLiteral("ALPHA"))));
    FakeClaude::instance().enqueue(FakeClaude::text(QStringLiteral("ok")));
    QodeTest::send(c->panel, QStringLiteral("edit"));
    QVERIFY(QodeTest::waitIdle(c->panel));
    QCOMPARE(doc->textDocument()->toPlainText(), QStringLiteral("ALPHA\n"));
    QodeTest::undo(c->panel);
    settle(200);
    QCOMPARE(doc->textDocument()->toPlainText(), QStringLiteral("alpha\n"));
}

void TestChatEdits::rejectOneFileOfATurn()
{
    auto c = openChat({{QStringLiteral("a.txt"), QStringLiteral("1\n")}, {QStringLiteral("b.txt"), QStringLiteral("2\n")}});
    FakeClaude::instance().enqueue(FakeClaude::tools({{QStringLiteral("replace_text"), replace(QStringLiteral("a.txt"), QStringLiteral("1"), QStringLiteral("one"))},
                                                      {QStringLiteral("replace_text"), replace(QStringLiteral("b.txt"), QStringLiteral("2"), QStringLiteral("two"))}}));
    FakeClaude::instance().enqueue(FakeClaude::text(QStringLiteral("ok")));
    QodeTest::send(c->panel, QStringLiteral("edit both"));
    QVERIFY(QodeTest::waitIdle(c->panel));
    const int turn = QodeTest::lastTurn(c->panel);
    QodeTest::rejectFile(c->panel, turn, QStringLiteral("a.txt"));
    settle(100);
    QCOMPARE(readFile(c->path(QStringLiteral("a.txt"))), QStringLiteral("1\n"));
    QCOMPARE(readFile(c->path(QStringLiteral("b.txt"))), QStringLiteral("two\n"));
    QCOMPARE(QodeTest::rejectedNote(c->panel), QStringList{QStringLiteral("a.txt")});
    // The next message tells the model.
    FakeClaude::instance().enqueue(FakeClaude::text(QStringLiteral("noted")));
    QodeTest::send(c->panel, QStringLiteral("next"));
    QVERIFY(QodeTest::waitIdle(c->panel));
    QVERIFY2(FakeClaude::lastUserText(FakeClaude::instance().requests().last()).contains(QStringLiteral("a.txt")),
             qPrintable(FakeClaude::lastUserText(FakeClaude::instance().requests().last())));
    QVERIFY(QodeTest::rejectedNote(c->panel).isEmpty());
}

void TestChatEdits::editEarlierMessageRewinds()
{
    auto c = openChat({{QStringLiteral("a.txt"), QStringLiteral("1\n")}, {QStringLiteral("b.txt"), QStringLiteral("2\n")}});
    FakeClaude::instance().enqueue(FakeClaude::tool(QStringLiteral("replace_text"), replace(QStringLiteral("a.txt"), QStringLiteral("1"), QStringLiteral("one"))));
    FakeClaude::instance().enqueue(FakeClaude::text(QStringLiteral("first done")));
    QodeTest::send(c->panel, QStringLiteral("first"));
    QVERIFY(QodeTest::waitIdle(c->panel));
    FakeClaude::instance().enqueue(FakeClaude::tool(QStringLiteral("replace_text"), replace(QStringLiteral("b.txt"), QStringLiteral("2"), QStringLiteral("two"))));
    FakeClaude::instance().enqueue(FakeClaude::text(QStringLiteral("second done")));
    QodeTest::send(c->panel, QStringLiteral("second"));
    QVERIFY(QodeTest::waitIdle(c->panel));
    QCOMPARE(readFile(c->path(QStringLiteral("b.txt"))), QStringLiteral("two\n"));

    // Edit the first message: both turns' changes go, the chat restarts from it.
    FakeClaude::instance().enqueue(FakeClaude::text(QStringLiteral("redone")));
    const int before = FakeClaude::instance().requests().size();
    QodeTest::editMessage(c->panel, 0, QStringLiteral("first, but differently"));
    QVERIFY(QodeTest::waitIdle(c->panel));
    QCOMPARE(readFile(c->path(QStringLiteral("a.txt"))), QStringLiteral("1\n"));
    QCOMPARE(readFile(c->path(QStringLiteral("b.txt"))), QStringLiteral("2\n"));
    QCOMPARE(FakeClaude::instance().requests().size(), before + 1);
    const QJsonObject req = FakeClaude::instance().requests().last();
    const QJsonArray messages = req.value(QStringLiteral("messages")).toArray();
    QCOMPARE(messages.size(), 1); // the later turns are gone from the history
    QVERIFY(FakeClaude::lastUserText(req).contains(QStringLiteral("first, but differently")));
    QCOMPARE(QodeTest::lastReply(c->panel), QStringLiteral("redone"));
}

void TestChatEdits::editEarlierMessageKeepsUserChanges()
{
    auto c = openChat({{QStringLiteral("a.txt"), QStringLiteral("1\n")}});
    FakeClaude::instance().enqueue(FakeClaude::tool(QStringLiteral("replace_text"), replace(QStringLiteral("a.txt"), QStringLiteral("1"), QStringLiteral("one"))));
    FakeClaude::instance().enqueue(FakeClaude::text(QStringLiteral("done")));
    QodeTest::send(c->panel, QStringLiteral("first"));
    QVERIFY(QodeTest::waitIdle(c->panel));
    writeFile(c->path(QStringLiteral("a.txt")), QStringLiteral("user\n"));
    FakeClaude::instance().enqueue(FakeClaude::text(QStringLiteral("again")));
    QodeTest::editMessage(c->panel, 0, QStringLiteral("first again"));
    QVERIFY(QodeTest::waitIdle(c->panel));
    QCOMPARE(readFile(c->path(QStringLiteral("a.txt"))), QStringLiteral("user\n"));
    QVERIFY2(FakeClaude::lastUserText(FakeClaude::instance().requests().last()).contains(QStringLiteral("a.txt")),
             "the model should hear which files kept later changes");
}

void TestChatEdits::restoreKeepsTheChat()
{
    auto c = openChat({{QStringLiteral("a.txt"), QStringLiteral("1\n")}});
    FakeClaude::instance().enqueue(FakeClaude::tool(QStringLiteral("replace_text"), replace(QStringLiteral("a.txt"), QStringLiteral("1"), QStringLiteral("one"))));
    FakeClaude::instance().enqueue(FakeClaude::text(QStringLiteral("done")));
    QodeTest::send(c->panel, QStringLiteral("first"));
    QVERIFY(QodeTest::waitIdle(c->panel));
    const int messages = QodeTest::messageRoles(c->panel).size();
    QodeTest::restoreBefore(c->panel, 0);
    settle(200);
    QCOMPARE(readFile(c->path(QStringLiteral("a.txt"))), QStringLiteral("1\n"));
    QVERIFY(QodeTest::messageRoles(c->panel).size() >= messages); // nothing dropped (a note added)
    QVERIFY(!QodeTest::restoredNote(c->panel).isEmpty());
    // Redo brings it back
    QodeTest::redo(c->panel);
    settle(100);
    QCOMPARE(readFile(c->path(QStringLiteral("a.txt"))), QStringLiteral("one\n"));
    QVERIFY(QodeTest::restoredNote(c->panel).isEmpty());
}

void TestChatEdits::moveUpdatesImportsAndUndoesAsOne()
{
    auto c = openChat({{QStringLiteral("pkg/__init__.py"), QString()},
                       {QStringLiteral("pkg/util.py"), QStringLiteral("def f():\n    return 1\n")},
                       {QStringLiteral("main.py"), QStringLiteral("from pkg.util import f\n\nprint(f())\n")}});
    FakeClaude::instance().enqueue(FakeClaude::tool(QStringLiteral("move_path"), QJsonObject{{"from", "pkg/util.py"}, {"to", "pkg/helpers.py"}}));
    FakeClaude::instance().enqueue(FakeClaude::text(QStringLiteral("moved")));
    QodeTest::send(c->panel, QStringLiteral("rename util"));
    QVERIFY(QodeTest::waitIdle(c->panel, 30000));
    QVERIFY(QFileInfo::exists(c->path(QStringLiteral("pkg/helpers.py"))));
    QVERIFY(!QFileInfo::exists(c->path(QStringLiteral("pkg/util.py"))));
    QVERIFY2(readFile(c->path(QStringLiteral("main.py"))).contains(QStringLiteral("from pkg.helpers import f")), qPrintable(readFile(c->path(QStringLiteral("main.py")))));
    QVERIFY(lastToolResult().contains(QStringLiteral("main.py")));
    QVERIFY(!editors(c->window)->documentForPath(c->path(QStringLiteral("main.py"))));

    QodeTest::undo(c->panel);
    settle(300);
    QVERIFY(QFileInfo::exists(c->path(QStringLiteral("pkg/util.py"))));
    QVERIFY(!QFileInfo::exists(c->path(QStringLiteral("pkg/helpers.py"))));
    QCOMPARE(readFile(c->path(QStringLiteral("main.py"))), QStringLiteral("from pkg.util import f\n\nprint(f())\n"));
}

void TestChatEdits::planModeRefusesEdits()
{
    auto c = openChat({{QStringLiteral("a.txt"), QStringLiteral("1\n")}});
    QodeTest::setMode(c->panel, QStringLiteral("plan"));
    FakeClaude::instance().enqueue(FakeClaude::tool(QStringLiteral("replace_text"), replace(QStringLiteral("a.txt"), QStringLiteral("1"), QStringLiteral("one"))));
    FakeClaude::instance().enqueue(FakeClaude::text(QStringLiteral("1. Change a.txt")));
    QodeTest::send(c->panel, QStringLiteral("plan it"));
    QVERIFY(QodeTest::waitIdle(c->panel));
    QCOMPARE(readFile(c->path(QStringLiteral("a.txt"))), QStringLiteral("1\n"));
    const QString result = lastToolResult();
    QVERIFY2(result.contains(QStringLiteral("plan"), Qt::CaseInsensitive) || result.contains(QStringLiteral("read-only"), Qt::CaseInsensitive)
                 || result.contains(QStringLiteral("not allowed"), Qt::CaseInsensitive),
             qPrintable(result));
    // The tools are still declared (the cached prefix stays the same) and the instruction rides in the message.
    const QJsonObject first = FakeClaude::instance().requests().first();
    bool declared = false;
    for (const QJsonValue &t : first.value(QStringLiteral("tools")).toArray())
        declared |= t.toObject().value(QStringLiteral("name")).toString() == QLatin1String("replace_text");
    QVERIFY(declared);
    QVERIFY(QodeTest::journalPaths(c->panel).isEmpty());
}

void TestChatEdits::askModeRefusesCommands()
{
    auto c = openChat({{QStringLiteral("a.txt"), QStringLiteral("1\n")}});
    QodeTest::setMode(c->panel, QStringLiteral("ask"));
    FakeClaude::instance().enqueue(FakeClaude::tool(QStringLiteral("run_command"), QJsonObject{{"command", "touch made.txt"}}));
    FakeClaude::instance().enqueue(FakeClaude::text(QStringLiteral("answer")));
    QodeTest::send(c->panel, QStringLiteral("question"));
    QVERIFY(QodeTest::waitIdle(c->panel));
    QVERIFY(!QodeTest::approvalShown(c->panel));
    QVERIFY(!QFileInfo::exists(c->path(QStringLiteral("made.txt"))));
    // Back to Act: the mode is per chat and stays until changed.
    QCOMPARE(QodeTest::mode(c->panel), QStringLiteral("ask"));
}

void TestChatEdits::commandAsksAndDenyIsTold()
{
    auto c = openChat({{QStringLiteral("a.txt"), QStringLiteral("1\n")}});
    FakeClaude::instance().enqueue(FakeClaude::tool(QStringLiteral("run_command"), QJsonObject{{"command", "touch made.txt"}}));
    FakeClaude::instance().enqueue(FakeClaude::text(QStringLiteral("ok")));
    int asked = 0;
    QodeTest::answerApprovalWhenAsked(c->panel, false, &asked);
    QodeTest::send(c->panel, QStringLiteral("run it"));
    QVERIFY(QodeTest::waitIdle(c->panel));
    QCOMPARE(asked, 1);
    QVERIFY(!QFileInfo::exists(c->path(QStringLiteral("made.txt"))));
    QVERIFY2(lastToolResult().contains(QStringLiteral("denied"), Qt::CaseInsensitive) || lastToolResult().contains(QStringLiteral("declined"), Qt::CaseInsensitive),
             qPrintable(lastToolResult()));
}

void TestChatEdits::commandAllowedOnceRuns()
{
    auto c = openChat({{QStringLiteral("a.txt"), QStringLiteral("1\n")}});
    FakeClaude::instance().enqueue(FakeClaude::tool(QStringLiteral("run_command"), QJsonObject{{"command", "touch made.txt"}}));
    FakeClaude::instance().enqueue(FakeClaude::tool(QStringLiteral("run_command"), QJsonObject{{"command", "touch again.txt"}}));
    FakeClaude::instance().enqueue(FakeClaude::text(QStringLiteral("ok")));
    int allowed = 0, denied = 0;
    QodeTest::answerApprovalWhenAsked(c->panel, true, &allowed);
    QodeTest::send(c->panel, QStringLiteral("run it"));
    // Allowed once: the second call asks again.
    QVERIFY(waitFor([&] { return allowed == 1; }, 10000));
    QodeTest::answerApprovalWhenAsked(c->panel, false, &denied);
    QVERIFY(QodeTest::waitIdle(c->panel));
    QCOMPARE(denied, 1);
    QVERIFY(QFileInfo::exists(c->path(QStringLiteral("made.txt"))));
    QVERIFY(!QFileInfo::exists(c->path(QStringLiteral("again.txt"))));
}

void TestChatEdits::stopDuringApprovalDenies()
{
    auto c = openChat({{QStringLiteral("a.txt"), QStringLiteral("1\n")}});
    FakeClaude::instance().enqueue(FakeClaude::tool(QStringLiteral("run_command"), QJsonObject{{"command", "touch made.txt"}}));
    FakeClaude::instance().enqueue(FakeClaude::text(QStringLiteral("ok")));
    QodeTest::stopWhenAsked(c->panel);
    QodeTest::send(c->panel, QStringLiteral("run it"));
    QVERIFY(QodeTest::waitIdle(c->panel));
    QVERIFY(!QodeTest::approvalShown(c->panel));
    QVERIFY(!QFileInfo::exists(c->path(QStringLiteral("made.txt"))));
}

void TestChatEdits::queuedMessageWaitsForTheRun()
{
    auto c = openChat({{QStringLiteral("a.txt"), QStringLiteral("1\n")}});
    FakeClaude::Reply slow = FakeClaude::text(QStringLiteral("first answer"));
    slow.delayMs = 800;
    FakeClaude::instance().enqueue(slow);
    FakeClaude::instance().enqueue(FakeClaude::text(QStringLiteral("second answer")));
    QodeTest::send(c->panel, QStringLiteral("first"));
    QVERIFY(QodeTest::busy(c->panel));
    QodeTest::send(c->panel, QStringLiteral("second"));
    QCOMPARE(QodeTest::queued(c->panel), 1);
    QVERIFY(waitFor([&] { return FakeClaude::instance().requests().size() == 1; }, 5000));
    settle(200);
    QCOMPARE(FakeClaude::instance().requests().size(), 1); // the second waits for the first
    QVERIFY(waitFor([&] { return FakeClaude::instance().requests().size() == 2; }, 10000));
    QVERIFY(QodeTest::waitIdle(c->panel));
    QCOMPARE(QodeTest::queued(c->panel), 0);
    QCOMPARE(QodeTest::lastReply(c->panel), QStringLiteral("second answer"));
    // The second request carries the first exchange.
    const QJsonArray messages = FakeClaude::instance().requests().last().value(QStringLiteral("messages")).toArray();
    QCOMPARE(messages.size(), 3);
}

void TestChatEdits::queueHeldAfterAnError()
{
    auto c = openChat({{QStringLiteral("a.txt"), QStringLiteral("1\n")}});
    FakeClaude::Reply bad = FakeClaude::error(400, QStringLiteral("invalid request"));
    bad.delayMs = 500;
    FakeClaude::instance().enqueue(bad);
    QodeTest::send(c->panel, QStringLiteral("first"));
    QodeTest::send(c->panel, QStringLiteral("second"));
    QCOMPARE(QodeTest::queued(c->panel), 1);
    QVERIFY(QodeTest::waitIdle(c->panel));
    settle(500);
    QCOMPARE(FakeClaude::instance().requests().size(), 1); // the queue waits after an error
    QCOMPARE(QodeTest::queued(c->panel), 1);
}

void TestChatEdits::editWaitsWhileTheUserTypes()
{
    auto c = openChat({{QStringLiteral("a.txt"), QStringLiteral("alpha\nbeta\n")}});
    EditorManager *em = editors(c->window);
    QVERIFY(em->openFile(c->path(QStringLiteral("a.txt"))));
    Document *doc = em->documentForPath(c->path(QStringLiteral("a.txt")));
    CodeEditor *ed = em->editorFor(doc);
    QVERIFY(ed);
    FakeClaude::Reply r = FakeClaude::tool(QStringLiteral("replace_text"), replace(QStringLiteral("a.txt"), QStringLiteral("beta"), QStringLiteral("BETA")));
    r.delayMs = 300;
    FakeClaude::instance().enqueue(r);
    FakeClaude::instance().enqueue(FakeClaude::text(QStringLiteral("ok")));
    QodeTest::send(c->panel, QStringLiteral("edit"));
    // Type at the end of the first line for ~1.5 s.
    ed->setFocus();
    QTextCursor cur(doc->textDocument()->firstBlock());
    cur.movePosition(QTextCursor::EndOfBlock);
    ed->setTextCursor(cur);
    QElapsedTimer typing;
    typing.start();
    qint64 lastKey = 0;
    qint64 editedAt = -1;
    QObject::connect(doc->textDocument(), &QTextDocument::contentsChanged, ed, [&] {
        if (editedAt < 0 && doc->textDocument()->toPlainText().contains(QStringLiteral("BETA")))
            editedAt = typing.elapsed();
    });
    while (typing.elapsed() < 1500) {
        QTest::keyClick(ed, Qt::Key_X);
        lastKey = typing.elapsed();
        QTest::qWait(120);
    }
    QVERIFY(QodeTest::waitIdle(c->panel, 20000));
    QVERIFY(doc->textDocument()->toPlainText().contains(QStringLiteral("BETA")));
    QVERIFY2(editedAt >= lastKey, qPrintable(QStringLiteral("edited at %1 ms, last key at %2 ms").arg(editedAt).arg(lastKey)));
    QVERIFY(doc->textDocument()->firstBlock().text().startsWith(QStringLiteral("alphaxxx")));
}

void TestChatEdits::chatEditOfAnOpenTabKeepsTheCursor()
{
    auto c = openChat({{QStringLiteral("a.txt"), QStringLiteral("l1\nl2\nl3\nl4\n")}});
    EditorManager *em = editors(c->window);
    QVERIFY(em->openFile(c->path(QStringLiteral("a.txt"))));
    Document *doc = em->documentForPath(c->path(QStringLiteral("a.txt")));
    CodeEditor *ed = em->editorFor(doc);
    QTextCursor cur(doc->textDocument()->findBlockByNumber(3));
    ed->setTextCursor(cur);
    FakeClaude::instance().enqueue(FakeClaude::tool(QStringLiteral("replace_text"), replace(QStringLiteral("a.txt"), QStringLiteral("l1"), QStringLiteral("line one"))));
    FakeClaude::instance().enqueue(FakeClaude::text(QStringLiteral("ok")));
    QodeTest::send(c->panel, QStringLiteral("edit"));
    QVERIFY(QodeTest::waitIdle(c->panel));
    QCOMPARE(ed->textCursor().blockNumber(), 3);
}
