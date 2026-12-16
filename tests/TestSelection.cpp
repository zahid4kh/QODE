#include "Suites.h"
#include "TestSupport.h"

#include "agent/AgentPanel.h"
#include "ai/AiInput.h"
#include "editor/CodeEditor.h"
#include "editor/Document.h"
#include "editor/EditorManager.h"
#include "window/MainWindow.h"

#include <QImage>
#include <QTest>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextLayout>

using namespace TestSupport;

// The editor's selection (CodeEditorSelection.cpp): rounded shapes painted under the text, so syntax colours stay
// visible inside; the main selection eases into place, a cleared one fades out (not when an edit replaced it); the
// extra carets' selections are painted too.

namespace {

const QString kCode = QStringLiteral("def area(width, height):\n    total = width * height\n    return total\n\nprint(area(2, 3))\n");

struct Opened {
    MainWindow *window = nullptr;
    Document *doc = nullptr;
    CodeEditor *ed = nullptr;
    ~Opened() { closeWindow(window); }
};

std::unique_ptr<Opened> openCode()
{
    auto x = std::make_unique<Opened>();
    const QString root = makeProject({{QStringLiteral("main.py"), kCode}}, false);
    x->window = openWindow(root);
    EditorManager *em = editors(x->window);
    em->openFile(root + QStringLiteral("/main.py"));
    x->doc = em->documentForPath(root + QStringLiteral("/main.py"));
    x->ed = x->doc ? em->editorFor(x->doc) : nullptr;
    if (x->ed) {
        x->ed->setFocus();
        settle(300); // highlighting and layout
    }
    return x;
}

void select(CodeEditor *ed, int from, int to)
{
    QTextCursor c(ed->document());
    c.setPosition(from);
    c.setPosition(to, QTextCursor::KeepAnchor);
    ed->setTextCursor(c);
}

// The span [from, to) should cover on one visual line, in layout x (as the editor computes it).
QPair<qreal, qreal> expectedSpan(CodeEditor *ed, int block, int from, int to)
{
    const QTextBlock b = ed->document()->findBlockByNumber(block);
    const QTextLine line = b.layout()->lineAt(0);
    return {line.cursorToX(from - b.position()), line.cursorToX(to - b.position())};
}

QImage shot(CodeEditor *ed)
{
    ed->viewport()->repaint();
    return ed->viewport()->grab().toImage();
}

int distance(const QColor &a, const QColor &b)
{
    return qAbs(a.red() - b.red()) + qAbs(a.green() - b.green()) + qAbs(a.blue() - b.blue());
}

// The viewport rectangle of [pos, pos + 1) on its line.
QRect charRect(CodeEditor *ed, int pos)
{
    QTextCursor c(ed->document());
    c.setPosition(pos);
    const QRect a = ed->cursorRect(c);
    c.setPosition(pos + 1);
    const QRect b = ed->cursorRect(c);
    return QRect(QPoint(a.left(), a.top()), QPoint(b.left() - 1, a.bottom()));
}

} // namespace

void TestSelection::growsFromTheAnchorAndSettles()
{
    auto x = openCode();
    QVERIFY(x->ed);
    const QTextBlock line1 = x->doc->textDocument()->findBlockByNumber(1);
    const int from = line1.position() + 4;              // "total"
    const int to = line1.position() + 9;
    select(x->ed, from, to);
    QVERIFY(QodeTest::selectionMoving(x->ed));
    const QPair<qreal, qreal> goal = expectedSpan(x->ed, 1, from, to);
    // Partway: narrower than the goal, starting at the anchor.
    QTest::qWait(30);
    const auto early = QodeTest::selectionSpans(x->ed);
    const qint64 key = QodeTest::selectionKey(1, 0);
    QVERIFY(early.contains(key));
    QVERIFY2(early.value(key).second - early.value(key).first < goal.second - goal.first - 1,
             qPrintable(QStringLiteral("%1..%2 vs %3..%4").arg(early.value(key).first).arg(early.value(key).second).arg(goal.first).arg(goal.second)));
    QVERIFY(qAbs(early.value(key).first - goal.first) < 0.5); // grew out of the anchor on the left
    // Settled: exactly the goal, and the timer stops.
    QVERIFY(waitFor([&] { return !QodeTest::selectionMoving(x->ed); }, 2000));
    const auto done = QodeTest::selectionSpans(x->ed);
    QCOMPARE(done.size(), 1);
    QVERIFY(qAbs(done.value(key).first - goal.first) < 0.01 && qAbs(done.value(key).second - goal.second) < 0.01);
}

void TestSelection::multiLineSelectionCoversLineBreaks()
{
    auto x = openCode();
    QVERIFY(x->ed);
    QTextDocument *td = x->doc->textDocument();
    const int from = td->findBlockByNumber(0).position() + 4;
    const int to = td->findBlockByNumber(2).position() + 6;
    select(x->ed, from, to);
    QVERIFY(waitFor([&] { return !QodeTest::selectionMoving(x->ed); }, 2000));
    const auto spans = QodeTest::selectionSpans(x->ed);
    QCOMPARE(spans.size(), 3);
    // The first two lines run on past their end (the line break shows as a space's width), the last stops at `to`.
    const QTextBlock b0 = td->findBlockByNumber(0);
    QVERIFY(spans.value(QodeTest::selectionKey(0, 0)).second > b0.layout()->lineAt(0).cursorToX(b0.length() - 1) + 1);
    QVERIFY(qAbs(spans.value(QodeTest::selectionKey(2, 0)).second - expectedSpan(x->ed, 2, to, to).first) < 0.01);
}

void TestSelection::clearedSelectionFadesOut()
{
    auto x = openCode();
    QVERIFY(x->ed);
    select(x->ed, 0, 3);
    QVERIFY(waitFor([&] { return !QodeTest::selectionMoving(x->ed); }, 2000));
    QTextCursor c = x->ed->textCursor();
    c.clearSelection();
    x->ed->setTextCursor(c);
    QVERIFY(QodeTest::selectionFade(x->ed) > 0.9);
    QVERIFY(QodeTest::selectionSpans(x->ed).isEmpty());
    QVERIFY(waitFor([&] { return QodeTest::selectionFade(x->ed) <= 0 && !QodeTest::selectionMoving(x->ed); }, 2000));
}

void TestSelection::typingOverASelectionDoesNotFade()
{
    auto x = openCode();
    QVERIFY(x->ed);
    select(x->ed, 4, 8); // "area"
    QVERIFY(waitFor([&] { return !QodeTest::selectionMoving(x->ed); }, 2000));
    QTest::keyClicks(x->ed, QStringLiteral("s"));
    QVERIFY(x->doc->textDocument()->toPlainText().startsWith(QStringLiteral("def s(")));
    QCOMPARE(QodeTest::selectionFade(x->ed), qreal(0)); // the selected text is gone: nothing to fade
}

void TestSelection::selectedTextKeepsSyntaxColours()
{
    auto x = openCode();
    QVERIFY(x->ed);
    const QTextBlock b = x->doc->textDocument()->findBlockByNumber(0);
    // The highlighter's colour of "def".
    QColor keyword;
    for (const QTextLayout::FormatRange &r : b.layout()->formats())
        if (r.start == 0 && r.format.hasProperty(QTextFormat::ForegroundBrush))
            keyword = r.format.foreground().color();
    if (!keyword.isValid() || distance(keyword, x->ed->palette().color(QPalette::Text)) < 60)
        QSKIP("no distinct keyword colour in this theme");
    select(x->ed, 0, 3);
    QVERIFY(waitFor([&] { return !QodeTest::selectionMoving(x->ed); }, 2000));
    const QImage img = shot(x->ed);
    const QRect glyphs = charRect(x->ed, 0).united(charRect(x->ed, 2));
    int best = 1000;
    for (int y = glyphs.top(); y <= glyphs.bottom(); ++y)
        for (int xx = glyphs.left(); xx <= glyphs.right(); ++xx)
            if (img.valid(xx, y))
                best = qMin(best, distance(img.pixelColor(xx, y), keyword));
    QVERIFY2(best < 60, qPrintable(QStringLiteral("no pixel of the keyword colour %1 inside the selection (closest %2)").arg(keyword.name()).arg(best)));
}

void TestSelection::cornersAreRounded()
{
    auto x = openCode();
    QVERIFY(x->ed);
    QTextDocument *td = x->doc->textDocument();
    // Lines 1 and 2 whole, so the shape's top-left corner is the line's left edge.
    select(x->ed, td->findBlockByNumber(1).position() + 4, td->findBlockByNumber(2).position() + 10);
    QVERIFY(waitFor([&] { return !QodeTest::selectionMoving(x->ed); }, 2000));
    x->ed->clearFocus(); // no caret blinking into the picture; the selection only dims
    const QImage img = shot(x->ed);
    const QRect first = charRect(x->ed, td->findBlockByNumber(1).position() + 4);
    const QRect inside = charRect(x->ed, td->findBlockByNumber(1).position() + 9); // the space after "total"
    const QColor sel = img.pixelColor(inside.center().x(), inside.top() + 1);
    const QColor corner = img.pixelColor(first.left(), first.top());
    const QColor edge = img.pixelColor(first.left() + 1, first.center().y());
    // The middle of the left edge is selection colour, the very corner is not (it is rounded off).
    QVERIFY2(distance(edge, sel) < 30, qPrintable(edge.name() + QLatin1Char(' ') + sel.name()));
    QVERIFY2(distance(corner, sel) > 10, qPrintable(corner.name() + QLatin1Char(' ') + sel.name()));
}

void TestSelection::extraCaretsSelectionsArePainted()
{
    auto x = openCode();
    QVERIFY(x->ed);
    // Select "width", then Add Next Occurrence: the first one becomes an extra caret's selection.
    const int w = kCode.indexOf(QStringLiteral("width"));
    select(x->ed, w, w + 5);
    x->ed->addNextOccurrence();
    QVERIFY(waitFor([&] { return x->ed->cursorCount() == 2; }, 2000));
    QVERIFY(waitFor([&] { return !QodeTest::selectionMoving(x->ed); }, 2000));
    x->ed->clearFocus();
    const QImage img = shot(x->ed);
    const QColor bg = x->ed->palette().color(QPalette::Base);
    // Both occurrences have selection colour in the gap of the letters' tops (line 0 is the extra caret's one).
    for (int pos : {w, int(kCode.indexOf(QStringLiteral("width"), w + 1))}) {
        const QRect r = charRect(x->ed, pos);
        const QColor px = img.pixelColor(r.left() + 1, r.top() + 1);
        QVERIFY2(distance(px, bg) > 12, qPrintable(QStringLiteral("no selection at %1: %2 on %3").arg(pos).arg(px.name(), bg.name())));
    }
}

namespace {

AiInput *chatInput(MainWindow *window)
{
    AiInput *input = QodeTest::chat(window)->findChild<AiInput *>();
    if (input) {
        input->activateWindow();
        input->setFocus();
    }
    return input;
}

} // namespace

void TestSelection::chatInputSelectionEases()
{
    const QString root = makeProject({{QStringLiteral("README.md"), QStringLiteral("hi\n")}}, true);
    MainWindow *window = openWindow(root);
    AiInput *input = chatInput(window);
    QVERIFY(input);
    input->setPlainText(QStringLiteral("fix the login bug please"));
    QTextCursor c(input->document());
    c.setPosition(8);
    c.setPosition(13, QTextCursor::KeepAnchor); // "login"
    input->setTextCursor(c);
    QVERIFY(QodeTest::selectionMoving(input));
    QVERIFY(waitFor([&] { return !QodeTest::selectionMoving(input); }, 2000));
    const auto spans = QodeTest::selectionSpans(input);
    QCOMPARE(spans.size(), 1);
    const QTextLine line = input->document()->firstBlock().layout()->lineAt(0);
    const auto s = spans.value(QodeTest::selectionKey(0, 0));
    QVERIFY(qAbs(s.first - line.cursorToX(8)) < 0.01 && qAbs(s.second - line.cursorToX(13)) < 0.01);
    // Cleared: it fades.
    c.clearSelection();
    input->setTextCursor(c);
    QVERIFY(QodeTest::selectionFade(input) > 0.9);
    QVERIFY(waitFor([&] { return QodeTest::selectionFade(input) <= 0; }, 2000));
    input->clear();
    closeWindow(window);
}

void TestSelection::chatInputWrappedLinesEachGetASpan()
{
    const QString root = makeProject({{QStringLiteral("README.md"), QStringLiteral("hi\n")}}, true);
    MainWindow *window = openWindow(root);
    AiInput *input = chatInput(window);
    QVERIFY(input);
    input->setPlainText(QStringLiteral("word ").repeated(80).trimmed()); // wraps over several visual lines
    settle(100);
    const int lines = input->document()->firstBlock().layout()->lineCount();
    QVERIFY2(lines >= 3, qPrintable(QString::number(lines)));
    input->selectAll();
    QVERIFY(waitFor([&] { return !QodeTest::selectionMoving(input); }, 2000));
    // Every visible visual line of the block has its span (the input shows at most 8 lines).
    QVERIFY(QodeTest::selectionSpans(input).size() >= qMin(lines, 3));
    input->clear();
    closeWindow(window);
}

void TestSelection::chatInputPlaceholderStillShows()
{
    const QString root = makeProject({{QStringLiteral("README.md"), QStringLiteral("hi\n")}}, true);
    MainWindow *window = openWindow(root);
    AiInput *input = chatInput(window);
    QVERIFY(input);
    input->clear();
    QVERIFY(!input->placeholderText().isEmpty());
    input->viewport()->repaint();
    const QImage img = input->viewport()->grab().toImage();
    const QColor base = img.pixelColor(img.width() - 2, img.height() - 2);
    int differing = 0;
    for (int y = 0; y < img.height(); ++y)
        for (int xx = 0; xx < img.width() / 2; ++xx)
            if (distance(img.pixelColor(xx, y), base) > 40)
                ++differing;
    QVERIFY2(differing > 30, qPrintable(QStringLiteral("no placeholder text drawn (%1 pixels)").arg(differing)));
    closeWindow(window);
}
