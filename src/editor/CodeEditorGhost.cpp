// Suggested next lines (ghost text): the editor side. CodeEditor asks for a suggestion after a typing pause and shows
// the answer grey after the caret; editor/GhostText sends the request. Nothing here talks to the network.
#include "CodeEditor.h"

#include "Language.h"
#include "SyntaxHighlighter.h"
#include "settings/SettingsManager.h"
#include "settings/Theme.h"

#include <QKeyEvent>
#include <QPainter>
#include <QTextBlock>
#include <QTextLayout>
#include <QTimer>

namespace {
constexpr int kGhostDelay = 350; // ms of quiet after typing before a suggestion is asked for

// The highlighter's role of the character at `pos` (-1 for plain code).
int roleAt(const QTextDocument *doc, int pos)
{
    const QTextBlock block = doc->findBlock(pos);
    if (!block.isValid() || !block.layout())
        return -1;
    const int i = pos - block.position();
    for (const QTextLayout::FormatRange &r : block.layout()->formats())
        if (i >= r.start && i < r.start + r.length) {
            const QVariant role = r.format.property(kTokenRoleProperty);
            if (role.isValid())
                return role.toInt();
        }
    return -1;
}
} // namespace

void CodeEditor::setupGhost()
{
    m_ghostTimer = new QTimer(this);
    m_ghostTimer->setSingleShot(true);
    m_ghostTimer->setInterval(kGhostDelay);
    connect(m_ghostTimer, &QTimer::timeout, this, &CodeEditor::requestGhost);
    connect(this, &QPlainTextEdit::cursorPositionChanged, this, [this] {
        if (m_ghostOwnEdit)
            return;
        if ((hasGhostText() || m_ghostPending) && textCursor().position() != m_ghostPos)
            clearGhostText();
        m_ghostTimer->stop(); // ghostTyped() starts it again after a key that edited
    });
}

void CodeEditor::ghostChange(int, int, int)
{
    if (!m_ghostOwnEdit)
        clearGhostText();
}

// After a key: one that edited, or typed over a closing bracket or quote (which only moves the caret), starts the wait.
void CodeEditor::ghostTyped(QKeyEvent *event, bool edited)
{
    const bool typed = !event->text().isEmpty() && event->text().at(0).isPrint();
    if ((edited || typed) && m_ghostEnabled && !m_ghostOwnEdit)
        m_ghostTimer->start();
}

void CodeEditor::requestGhost()
{
    if (!m_ghostEnabled || isReadOnly() || !m_extraCursors.isEmpty() || !m_snippetStops.isEmpty() || completionVisible()
        || hasPredictions())
        return;
    const QTextCursor c = textCursor();
    if (c.hasSelection())
        return;
    // At the end of the line: only closing brackets, quotes and separators may follow the caret.
    const QString rest = c.block().text().mid(c.positionInBlock());
    for (const QChar ch : rest)
        if (!ch.isSpace() && !QStringLiteral(")]}>\"'`;,").contains(ch))
            return;
    // Not inside a string or a comment (the character before the caret tells; an opening quote does not count).
    if (c.positionInBlock() > 0) {
        const int role = roleAt(document(), c.position() - 1);
        const QChar before = document()->characterAt(c.position() - 1);
        if (role == int(TokenRole::Comment) || (role == int(TokenRole::String) && !QStringLiteral("\"'`").contains(before)))
            return;
    }
    ++m_ghostRequest;
    m_ghostPos = c.position();
    m_ghostPending = true;
    emit ghostTextWanted(m_ghostRequest, m_ghostPos);
}

void CodeEditor::setGhostText(int request, const QString &text)
{
    if (request != m_ghostRequest || !m_ghostPending || textCursor().position() != m_ghostPos || textCursor().hasSelection())
        return;
    if (text == m_ghost)
        return;
    m_ghost = text;
    viewport()->update();
}

void CodeEditor::clearGhostText()
{
    const bool had = hasGhostText() || m_ghostPending;
    ++m_ghostRequest; // a late answer to the old request is ignored
    m_ghost.clear();
    m_ghostPending = false;
    if (m_ghostTimer)
        m_ghostTimer->stop();
    if (had) {
        emit ghostTextCancelled();
        viewport()->update();
    }
}

// The suggestion's first line ends with what follows the caret (the ")" of a call): it replaces that text rather than
// going in front of it.
bool CodeEditor::ghostReplacesRest() const
{
    const QTextCursor c = textCursor();
    const QString rest = c.block().text().mid(c.positionInBlock()).trimmed();
    if (rest.isEmpty())
        return false;
    QString first = m_ghost.section(QLatin1Char('\n'), 0, 0);
    while (!first.isEmpty() && first.back().isSpace())
        first.chop(1);
    return first.endsWith(rest);
}

bool CodeEditor::acceptGhostText(bool wordOnly)
{
    if (!hasGhostText())
        return false;
    QString take = m_ghost;
    if (wordOnly) { // leading blanks, then a word or one other character
        int i = 0;
        while (i < m_ghost.size() && m_ghost.at(i).isSpace() && m_ghost.at(i) != QLatin1Char('\n'))
            ++i;
        if (i < m_ghost.size() && (m_ghost.at(i).isLetterOrNumber() || m_ghost.at(i) == QLatin1Char('_'))) {
            while (i < m_ghost.size() && (m_ghost.at(i).isLetterOrNumber() || m_ghost.at(i) == QLatin1Char('_')))
                ++i;
        } else if (i < m_ghost.size()) {
            ++i;
        }
        take = m_ghost.left(qMax(1, i));
    }
    QTextCursor c = textCursor();
    m_ghostOwnEdit = true;
    c.beginEditBlock();
    if (!wordOnly && ghostReplacesRest()) {
        const int at = c.position();
        c.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
        c.removeSelectedText();
        c.setPosition(at);
    }
    c.insertText(take);
    c.endEditBlock();
    setTextCursor(c);
    m_ghostOwnEdit = false;
    m_ghost = m_ghost.mid(take.size());
    m_ghostPos = c.position();
    if (m_ghost.isEmpty())
        clearGhostText();
    ensureCursorVisible();
    viewport()->update();
    return true;
}

bool CodeEditor::ghostKey(QKeyEvent *event)
{
    const Qt::KeyboardModifiers mods = event->modifiers() & ~Qt::KeypadModifier;
    if (event->key() == Qt::Key_Tab && mods == Qt::NoModifier)
        return acceptGhostText(false);
    if (event->key() == Qt::Key_Right && mods == Qt::ControlModifier)
        return acceptGhostText(true);
    if (event->key() == Qt::Key_Escape && mods == Qt::NoModifier) {
        clearGhostText();
        return true;
    }
    // Typing what the suggestion starts with keeps the rest of it (inserted as is: no auto-pairing).
    const QString text = event->text();
    if (!text.isEmpty() && text.at(0).isPrint() && (mods & ~Qt::ShiftModifier) == Qt::NoModifier && !textCursor().hasSelection()
        && m_ghost.startsWith(text)) {
        QTextCursor c = textCursor();
        m_ghostOwnEdit = true;
        c.insertText(text);
        setTextCursor(c);
        m_ghostOwnEdit = false;
        m_ghost = m_ghost.mid(text.size());
        m_ghostPos = c.position();
        if (m_ghost.isEmpty())
            clearGhostText();
        viewport()->update();
        return true;
    }
    return false;
}

void CodeEditor::paintGhostText()
{
    if (!hasGhostText())
        return;
    const QTextCursor c = textCursor();
    if (c.position() != m_ghostPos)
        return;
    const Theme t = Theme::byName(SettingsManager::instance().theme());
    QPainter p(viewport());
    p.setFont(font());
    const QFontMetricsF fm(font());
    const QString tabSpaces(tabWidth(), QLatin1Char(' '));
    auto expand = [&tabSpaces](QString s) { return s.replace(QLatin1Char('\t'), tabSpaces); };
    const QStringList lines = m_ghost.split(QLatin1Char('\n'));
    const QRect caret = cursorRect(c);
    const qreal lineHeight = fm.lineSpacing();

    // First line: after the caret; what followed the caret on the line moves right of it.
    const QString rest = c.block().text().mid(c.positionInBlock());
    const QString first = expand(lines.first());
    const qreal x = caret.left();
    const qreal firstWidth = fm.horizontalAdvance(first);
    const bool replaces = ghostReplacesRest();
    if (!rest.isEmpty()) // what follows the caret is drawn again further right, or replaced: cover it
        p.fillRect(QRectF(x, caret.top(), firstWidth + fm.horizontalAdvance(expand(rest)) + 2, caret.height()), t.currentLine);
    const qreal baseline = caret.top() + (caret.height() - fm.height()) / 2 + fm.ascent();
    p.setPen(t.textMuted);
    p.drawText(QPointF(x, baseline), first);
    if (!rest.isEmpty() && !replaces) {
        p.setPen(t.editorFg);
        p.drawText(QPointF(x + firstWidth, baseline), expand(rest));
    }

    // Further lines: over the lines below, on the editor's background with a thin bar on the left.
    if (lines.size() > 1) {
        const qreal left = contentOffset().x() + document()->documentMargin();
        const qreal top = caret.bottom() + 1;
        const QRectF panel(0, top, viewport()->width(), lineHeight * (lines.size() - 1));
        p.fillRect(panel, t.editorBg);
        p.fillRect(QRectF(left - 4, top, 2, panel.height()), t.textMuted);
        p.setPen(t.textMuted);
        for (int i = 1; i < lines.size(); ++i)
            p.drawText(QPointF(left, top + (i - 1) * lineHeight + fm.ascent() + (lineHeight - fm.height()) / 2), expand(lines.at(i)));
    }
}
