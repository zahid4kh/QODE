#include "Suites.h"
#include "FakeClaude.h"
#include "TestSupport.h"

#include "agent/AgentPanel.h"
#include "editor/CodeEditor.h"
#include "editor/Document.h"
#include "editor/EditorManager.h"
#include "editor/GhostText.h"
#include "lsp/LspTypes.h"
#include "settings/SettingsManager.h"
#include "window/MainWindow.h"

#include <QJsonArray>
#include <QTest>
#include <QTextBlock>
#include <QTextDocument>

using namespace TestSupport;

// Suggested next lines in a real window, answered by FakeClaude as Claude Haiku: the request, Tab / Ctrl+Right / Esc,
// typing through it, and how it meets the completion popup, extra carets, the chat editing the same file, undo, secret
// files and late answers.

namespace {

struct Ghost {
    MainWindow *window = nullptr;
    QString root;
    Document *doc = nullptr;
    CodeEditor *ed = nullptr;
    ~Ghost() { closeWindow(window); }
};

std::unique_ptr<Ghost> openGhost(const QString &file, const QString &content)
{
    SettingsManager::instance().setGhostText(true);
    SettingsManager::instance().setInlineModel(QStringLiteral("claude-sonnet-5-5"));
    auto g = std::make_unique<Ghost>();
    g->root = makeProject({{file, content}}, true);
    g->window = openWindow(g->root);
    FakeClaude::instance().reset();
    EditorManager *em = editors(g->window);
    em->openFile(g->root + QLatin1Char('/') + file);
    g->doc = em->documentForPath(g->root + QLatin1Char('/') + file);
    g->ed = g->doc ? em->editorFor(g->doc) : nullptr;
    if (g->ed) {
        g->ed->setFocus();
        settle(100);
    }
    return g;
}

void caretAt(CodeEditor *ed, int line, int column = -1)
{
    QTextCursor c(ed->document()->findBlockByNumber(line));
    if (column < 0)
        c.movePosition(QTextCursor::EndOfBlock);
    else
        c.setPosition(c.block().position() + column);
    ed->setTextCursor(c);
}

int ghostRequests()
{
    int n = 0;
    for (const QJsonObject &r : FakeClaude::instance().requests())
        n += r.value(QStringLiteral("model")).toString() == QLatin1String("claude-haiku-5-5");
    return n;
}

// Type, then wait for the suggestion to show.
bool typeAndWait(Ghost *g, const QString &typed, const QString &answer, int delayMs = 0)
{
    FakeClaude::Reply r = FakeClaude::text(answer);
    r.delayMs = delayMs;
    FakeClaude::instance().enqueue(r);
    QTest::keyClicks(g->ed, typed);
    return waitFor([g] { return g->ed->hasGhostText(); }, 5000);
}

} // namespace

void TestGhostText::cleanupTestCase()
{
    SettingsManager::instance().setGhostText(false);
}

void TestGhostText::requestShape()
{
    auto g = openGhost(QStringLiteral("calc.py"), QStringLiteral("def add(a, b):\n    \n"));
    QVERIFY(g->ed);
    caretAt(g->ed, 1);
    QVERIFY(typeAndWait(g.get(), QStringLiteral("return"), QStringLiteral(" a + b")));
    const QJsonObject req = FakeClaude::instance().requests().last();
    QCOMPARE(req.value(QStringLiteral("model")).toString(), QStringLiteral("claude-haiku-5-5"));
    QCOMPARE(req.value(QStringLiteral("max_tokens")).toInt(), 160);
    QCOMPARE(req.value(QStringLiteral("thinking")).toObject().value(QStringLiteral("type")).toString(), QStringLiteral("disabled"));
    QVERIFY(!req.value(QStringLiteral("thinking")).toObject().contains(QStringLiteral("budget_tokens")));
    QVERIFY(req.value(QStringLiteral("stream")).toBool());
    const QString prompt = FakeClaude::lastUserText(req);
    QVERIFY2(prompt.contains(QStringLiteral("calc.py")) && prompt.contains(QStringLiteral("<CURSOR>")), qPrintable(prompt));
    QVERIFY2(!prompt.contains(g->root), "the absolute path should not be sent");
    // The status bar's count
    auto *ghost = g->window->findChild<GhostText *>();
    QVERIFY(ghost);
    QCOMPARE(ghost->status().lastHour, 1);
    QCOMPARE(ghost->status().model, QStringLiteral("claude-haiku-5-5"));
}

void TestGhostText::tabAcceptsAsOneUndoStep()
{
    auto g = openGhost(QStringLiteral("calc.py"), QStringLiteral("def add(a, b):\n    \n"));
    caretAt(g->ed, 1);
    QVERIFY(typeAndWait(g.get(), QStringLiteral("return"), QStringLiteral(" a + b\n\n\ndef sub(a, b):\n    return a - b")));
    QTest::keyClick(g->ed, Qt::Key_Tab);
    QVERIFY(!g->ed->hasGhostText());
    const QString after = g->doc->textDocument()->toPlainText();
    QVERIFY2(after.contains(QStringLiteral("return a + b\n\n\ndef sub(a, b):\n    return a - b")), qPrintable(after));
    g->doc->textDocument()->undo();
    QCOMPARE(g->doc->textDocument()->toPlainText(), QStringLiteral("def add(a, b):\n    return\n"));
}

void TestGhostText::ctrlRightTakesAWord()
{
    auto g = openGhost(QStringLiteral("calc.py"), QStringLiteral("def add(a, b):\n    \n"));
    caretAt(g->ed, 1);
    QVERIFY(typeAndWait(g.get(), QStringLiteral("return"), QStringLiteral(" total_sum + b")));
    QTest::keyClick(g->ed, Qt::Key_Right, Qt::ControlModifier);
    QVERIFY2(g->ed->textCursor().block().text().startsWith(QStringLiteral("    return total_sum")), qPrintable(g->ed->textCursor().block().text()));
    QVERIFY(!g->ed->textCursor().block().text().contains(QStringLiteral("+")));
}

void TestGhostText::escapeAndCaretMovesDrop()
{
    auto g = openGhost(QStringLiteral("calc.py"), QStringLiteral("def add(a, b):\n    \n"));
    caretAt(g->ed, 1);
    QVERIFY(typeAndWait(g.get(), QStringLiteral("return"), QStringLiteral(" a + b")));
    QTest::keyClick(g->ed, Qt::Key_Escape);
    QVERIFY(!g->ed->hasGhostText());
    QCOMPARE(g->doc->textDocument()->findBlockByNumber(1).text(), QStringLiteral("    return"));
    QVERIFY(typeAndWait(g.get(), QStringLiteral(" "), QStringLiteral("a + b")));
    QTest::keyClick(g->ed, Qt::Key_Up);
    QVERIFY(!g->ed->hasGhostText());
}

void TestGhostText::typingThroughKeepsTheRest()
{
    auto g = openGhost(QStringLiteral("calc.py"), QStringLiteral("def add(a, b):\n    \n"));
    caretAt(g->ed, 1);
    QVERIFY(typeAndWait(g.get(), QStringLiteral("return"), QStringLiteral(" a + b")));
    const int before = ghostRequests();
    QTest::keyClicks(g->ed, QStringLiteral(" a"));
    QVERIFY(g->ed->hasGhostText());
    QTest::keyClick(g->ed, Qt::Key_Tab);
    QCOMPARE(g->doc->textDocument()->findBlockByNumber(1).text(), QStringLiteral("    return a + b"));
    QCOMPARE(ghostRequests(), before); // no new request while typing through it
}

void TestGhostText::noRequestInACommentOrString()
{
    auto g = openGhost(QStringLiteral("calc.py"), QStringLiteral("x = 1\n\n"));
    caretAt(g->ed, 1);
    QTest::keyClicks(g->ed, QStringLiteral("# a comment"));
    settle(800);
    QTest::keyClick(g->ed, Qt::Key_Return);
    QTest::keyClicks(g->ed, QStringLiteral("s = \"in a str"));
    settle(800);
    QCOMPARE(ghostRequests(), 0);
}

void TestGhostText::noRequestMidLine()
{
    auto g = openGhost(QStringLiteral("calc.py"), QStringLiteral("value = compute(1, 2)\n"));
    caretAt(g->ed, 0, 8);
    QTest::keyClicks(g->ed, QStringLiteral("x"));
    settle(800);
    QCOMPARE(ghostRequests(), 0);
}

void TestGhostText::closingBracketIsReplaced()
{
    auto g = openGhost(QStringLiteral("calc.py"), QStringLiteral("print()\n"));
    caretAt(g->ed, 0, 6); // between the brackets
    QVERIFY(typeAndWait(g.get(), QStringLiteral("x"), QStringLiteral(", y)")));
    QTest::keyClick(g->ed, Qt::Key_Tab);
    QCOMPARE(g->doc->textDocument()->firstBlock().text(), QStringLiteral("print(x, y)"));
}

void TestGhostText::lateAnswerIsIgnored()
{
    auto g = openGhost(QStringLiteral("calc.py"), QStringLiteral("def add(a, b):\n    \n"));
    caretAt(g->ed, 1);
    FakeClaude::Reply slow = FakeClaude::text(QStringLiteral(" a + b"));
    slow.delayMs = 1200;
    FakeClaude::instance().enqueue(slow);
    QTest::keyClicks(g->ed, QStringLiteral("return"));
    QVERIFY(waitFor([] { return ghostRequests() == 1; }, 3000));
    caretAt(g->ed, 0); // move away before the answer comes
    settle(1800);
    QVERIFY(!g->ed->hasGhostText());
}

void TestGhostText::completionPopupWinsTab()
{
    auto g = openGhost(QStringLiteral("calc.py"), QStringLiteral("def add(a, b):\n    \nresult_value = 1\n"));
    caretAt(g->ed, 1);
    QVERIFY(typeAndWait(g.get(), QStringLiteral("res"), QStringLiteral("ult_value + a")));
    QVERIFY2(g->ed->hasFocus(), "the editor should have the keyboard focus");
    // Ctrl+Space over the suggestion: the popup (the document's words) takes Tab, the suggestion goes.
    QTest::keyClick(g->ed, Qt::Key_Space, Qt::ControlModifier);
    QVERIFY(waitFor([&] { return g->ed->completionVisible(); }, 2000));
    QVERIFY(!g->ed->hasGhostText());
    QTest::keyClick(g->ed, Qt::Key_Tab);
    QCOMPARE(g->doc->textDocument()->findBlockByNumber(1).text(), QStringLiteral("    result_value"));
    // and a suggestion is asked for again after the pause
    QVERIFY(typeAndWait(g.get(), QStringLiteral(" "), QStringLiteral("+ a")));
}

void TestGhostText::extraCaretDropsIt()
{
    auto g = openGhost(QStringLiteral("calc.py"), QStringLiteral("a = 1\nb = 2\n"));
    caretAt(g->ed, 0);
    QVERIFY(typeAndWait(g.get(), QStringLiteral(" "), QStringLiteral("+ 1")));
    g->ed->addCursorVertically(true);
    settle(50);
    QVERIFY2(!g->ed->hasGhostText(), "a suggestion should not stay when a second caret is added");
    QTest::keyClick(g->ed, Qt::Key_Tab);
    QVERIFY(!g->doc->textDocument()->toPlainText().contains(QStringLiteral("+ 1")));
}

void TestGhostText::chatEditDropsIt()
{
    auto g = openGhost(QStringLiteral("calc.py"), QStringLiteral("def add(a, b):\n    \n\nz = 0\n"));
    caretAt(g->ed, 1);
    QVERIFY(typeAndWait(g.get(), QStringLiteral("return"), QStringLiteral(" a + b")));
    auto *chat = QodeTest::chat(g->window);
    FakeClaude::instance().enqueue(FakeClaude::tool(QStringLiteral("replace_text"),
                                                    QJsonObject{{"path", "calc.py"}, {"old_text", "z = 0"}, {"new_text", "z = 1"}}));
    FakeClaude::instance().enqueue(FakeClaude::text(QStringLiteral("ok")));
    QodeTest::send(chat, QStringLiteral("edit"));
    QVERIFY(QodeTest::waitIdle(chat, 20000));
    QVERIFY(g->doc->textDocument()->toPlainText().contains(QStringLiteral("z = 1")));
    QVERIFY(!g->ed->hasGhostText());
    QTest::keyClick(g->ed, Qt::Key_Tab);
    QVERIFY(!g->doc->textDocument()->toPlainText().contains(QStringLiteral("a + b")));
}

void TestGhostText::undoDropsIt()
{
    auto g = openGhost(QStringLiteral("calc.py"), QStringLiteral("def add(a, b):\n    \n"));
    caretAt(g->ed, 1);
    QVERIFY(typeAndWait(g.get(), QStringLiteral("return"), QStringLiteral(" a + b")));
    QTest::keyClick(g->ed, Qt::Key_Z, Qt::ControlModifier);
    QVERIFY(!g->ed->hasGhostText());
}

void TestGhostText::secretFileSendsNothing()
{
    auto g = openGhost(QStringLiteral(".env"), QStringLiteral("API_KEY=abc\n"));
    caretAt(g->ed, 0);
    QTest::keyClicks(g->ed, QStringLiteral("d"));
    settle(900);
    QCOMPARE(ghostRequests(), 0);
}

void TestGhostText::offSendsNothing()
{
    auto g = openGhost(QStringLiteral("calc.py"), QStringLiteral("def add(a, b):\n    \n"));
    SettingsManager::instance().setGhostText(false);
    settle(100);
    caretAt(g->ed, 1);
    QTest::keyClicks(g->ed, QStringLiteral("return"));
    settle(900);
    QCOMPARE(ghostRequests(), 0);
    SettingsManager::instance().setGhostText(true);
}

void TestGhostText::rejectedKeyIsReported()
{
    auto g = openGhost(QStringLiteral("calc.py"), QStringLiteral("def add(a, b):\n    \n"));
    caretAt(g->ed, 1);
    FakeClaude::instance().enqueue(FakeClaude::error(401, QStringLiteral("invalid x-api-key")));
    QTest::keyClicks(g->ed, QStringLiteral("return"));
    auto *ghost = g->window->findChild<GhostText *>();
    QVERIFY(waitFor([ghost] { return !ghost->status().error.isEmpty(); }, 5000));
    QVERIFY(!g->ed->hasGhostText());
}
