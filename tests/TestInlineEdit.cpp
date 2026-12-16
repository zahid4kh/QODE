#include "Suites.h"
#include "FakeClaude.h"
#include "TestSupport.h"

#include "editor/CodeEditor.h"
#include "editor/Document.h"
#include "editor/EditorManager.h"
#include "settings/SettingsManager.h"
#include "window/MainWindow.h"

#include <QAction>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTest>
#include <QTextBlock>
#include <QTextDocument>

using namespace TestSupport;

// The inline edit box (Ctrl+K) in a window, answered by FakeClaude: the request carries related code from other files,
// Accept is one undo step, Reject leaves the text as it was, a secret file is never sent, and suggested next lines stay
// out of its way.

namespace {

struct Inline {
    MainWindow *window = nullptr;
    QString root;
    Document *doc = nullptr;
    CodeEditor *ed = nullptr;
    ~Inline() { closeWindow(window); }
};

std::unique_ptr<Inline> openFile(const QMap<QString, QString> &files, const QString &file)
{
    SettingsManager::instance().setInlineModel(QStringLiteral("claude-sonnet-5-5"));
    auto x = std::make_unique<Inline>();
    x->root = makeProject(files, true);
    x->window = openWindow(x->root);
    FakeClaude::instance().reset();
    EditorManager *em = editors(x->window);
    em->openFile(x->root + QLatin1Char('/') + file);
    x->doc = em->documentForPath(x->root + QLatin1Char('/') + file);
    x->ed = x->doc ? em->editorFor(x->doc) : nullptr;
    if (x->ed)
        x->ed->setFocus();
    return x;
}

QWidget *openBox(Inline *x, int line)
{
    QTextCursor c(x->doc->textDocument()->findBlockByNumber(line));
    x->ed->setTextCursor(c);
    for (QAction *a : x->window->findChildren<QAction *>())
        if (a->text().startsWith(QStringLiteral("Inline Edit"))) {
            a->trigger();
            break;
        }
    QWidget *box = nullptr;
    waitFor([&] {
        box = x->ed->findChild<QWidget *>(QStringLiteral("inlineEdit"));
        return box && box->isVisible();
    }, 3000);
    return box;
}

void ask(QWidget *box, const QString &instruction)
{
    auto *input = box->findChild<QPlainTextEdit *>(QStringLiteral("inlineInput"));
    input->setFocus();
    input->setPlainText(instruction);
    QTest::keyClick(input, Qt::Key_Return);
}

} // namespace

void TestInlineEdit::requestCarriesRelatedCode()
{
    auto x = openFile({{QStringLiteral("billing/tax.py"), QStringLiteral("def compute_tax(amount, rate=0.2):\n    return amount * rate\n")},
                       {QStringLiteral("main.py"), QStringLiteral("price = 100\ntotal = price\nprint(total)\n")}},
                      QStringLiteral("main.py"));
    QVERIFY(x->ed);
    QWidget *box = openBox(x.get(), 1);
    QVERIFY(box);
    FakeClaude::instance().enqueue(FakeClaude::text(QStringLiteral("total = price + compute_tax(price)")));
    ask(box, QStringLiteral("add the tax from compute_tax"));
    QVERIFY(waitFor([] { return FakeClaude::instance().requests().size() == 1; }, 5000));
    const QString prompt = FakeClaude::lastUserText(FakeClaude::instance().requests().first());
    QVERIFY2(prompt.contains(QStringLiteral("<related>")) && prompt.contains(QStringLiteral("billing/tax.py")) && prompt.contains(QStringLiteral("def compute_tax")),
             qPrintable(prompt.left(3000)));
    QVERIFY2(prompt.contains(QStringLiteral("total = price")), qPrintable(prompt.left(3000)));
    // Proposed in the text; Accept keeps it as one undo step.
    QVERIFY(waitFor([&] { return x->doc->textDocument()->toPlainText().contains(QStringLiteral("compute_tax(price)")); }, 5000));
    auto *accept = box->findChild<QPushButton *>(QStringLiteral("inlineAccept"));
    QVERIFY(waitFor([&] { return accept && accept->isVisible() && accept->isEnabled(); }, 5000));
    accept->click();
    settle(100);
    QCOMPARE(x->doc->textDocument()->toPlainText(), QStringLiteral("price = 100\ntotal = price + compute_tax(price)\nprint(total)\n"));
    x->doc->textDocument()->undo();
    QCOMPARE(x->doc->textDocument()->toPlainText(), QStringLiteral("price = 100\ntotal = price\nprint(total)\n"));
}

void TestInlineEdit::rejectRestores()
{
    auto x = openFile({{QStringLiteral("main.py"), QStringLiteral("a = 1\nb = 2\n")}}, QStringLiteral("main.py"));
    QWidget *box = openBox(x.get(), 0);
    QVERIFY(box);
    FakeClaude::instance().enqueue(FakeClaude::text(QStringLiteral("a = 100")));
    ask(box, QStringLiteral("make it 100"));
    QVERIFY(waitFor([&] { return x->doc->textDocument()->toPlainText().contains(QStringLiteral("a = 100")); }, 5000));
    QTest::keyClick(box->findChild<QPlainTextEdit *>(QStringLiteral("inlineInput")), Qt::Key_Escape);
    settle(200);
    QCOMPARE(x->doc->textDocument()->toPlainText(), QStringLiteral("a = 1\nb = 2\n"));
    QVERIFY(!x->doc->isModified());
}

void TestInlineEdit::secretFileIsNotSent()
{
    auto x = openFile({{QStringLiteral(".env"), QStringLiteral("API_KEY=abc123secret\n")}}, QStringLiteral(".env"));
    QWidget *box = openBox(x.get(), 0);
    if (box) {
        FakeClaude::instance().enqueue(FakeClaude::text(QStringLiteral("API_KEY=changed")));
        ask(box, QStringLiteral("rename the key"));
        settle(800);
    }
    for (const QJsonObject &r : FakeClaude::instance().requests())
        QVERIFY2(!FakeClaude::lastUserText(r).contains(QStringLiteral("abc123secret")), "a secret file's text reached the model");
}

void TestInlineEdit::closeWithProposalOpen()
{
    // The box is a child of the editor: closing the window (or the tab) while a proposal shows must not touch the
    // half-destroyed editor (it crashed), and the proposal never reaches the file.
    auto x = openFile({{QStringLiteral("main.py"), QStringLiteral("a = 1\n")}}, QStringLiteral("main.py"));
    QWidget *box = openBox(x.get(), 0);
    QVERIFY(box);
    FakeClaude::instance().enqueue(FakeClaude::text(QStringLiteral("a = 2")));
    ask(box, QStringLiteral("make it 2"));
    QVERIFY(waitFor([&] { return x->doc->textDocument()->toPlainText().contains(QStringLiteral("a = 2")); }, 5000));
    closeWindow(x->window);
    x->window = nullptr;
    QCOMPARE(readFile(x->root + QStringLiteral("/main.py")), QStringLiteral("a = 1\n"));
}

void TestInlineEdit::ghostStaysOutOfTheWay()
{
    SettingsManager::instance().setGhostText(true);
    auto x = openFile({{QStringLiteral("main.py"), QStringLiteral("def f():\n    \n")}}, QStringLiteral("main.py"));
    QTextCursor c(x->doc->textDocument()->findBlockByNumber(1));
    c.movePosition(QTextCursor::EndOfBlock);
    x->ed->setTextCursor(c);
    FakeClaude::instance().enqueue(FakeClaude::text(QStringLiteral(" 42")));
    QTest::keyClicks(x->ed, QStringLiteral("return"));
    QVERIFY(waitFor([&] { return x->ed->hasGhostText(); }, 5000));
    QWidget *box = openBox(x.get(), 1);
    QVERIFY(box);
    QVERIFY2(!x->ed->hasGhostText(), "the suggestion should go when the inline box opens");
    const int before = FakeClaude::instance().requests().size();
    auto *input = box->findChild<QPlainTextEdit *>(QStringLiteral("inlineInput"));
    input->setFocus();
    QTest::keyClicks(input, QStringLiteral("return the answer"));
    settle(900);
    QCOMPARE(FakeClaude::instance().requests().size(), before); // typing in the box asks for nothing
    SettingsManager::instance().setGhostText(false);
}
