// SmoothTextEdit's painting: a port of QPlainTextEdit::paintEvent that leaves the selection out of the text pass. The
// selections are painted first, under the text, so the text's own colours stay visible inside them. The main selection
// is one shape with every corner rounded, inner corners too, and each visual line's span eases toward its target: a new
// selection grows out of its anchor, lines added to it grow from the side it came from, and a cleared selection fades
// out instead of vanishing. Ranges a subclass adds (a code editor's extra carets) get the same shape without easing.

#include "editor/SmoothTextEdit.h"

#include <QAbstractTextDocumentLayout>
#include <QPaintEvent>
#include <QPainter>
#include <QPainterPath>
#include <QTextBlock>
#include <QTextLayout>
#include <QTimer>

#include <algorithm>
#include <cmath>

namespace {

constexpr qreal kSettleMs = 38.0; // time constant of the selection easing
constexpr qreal kFadeMs = 140.0;  // how long a cleared selection takes to fade out
constexpr qreal kSettled = 0.3;   // px

struct Row {
    qreal top, bottom, x1, x2;
};

qreal cross(const QPointF &a, const QPointF &b)
{
    return a.x() * b.y() - a.y() * b.x();
}

qreal length(const QPointF &v)
{
    return std::hypot(v.x(), v.y());
}

// Drops repeated points and points in the middle of a straight edge.
QVector<QPointF> cleanPolygon(QVector<QPointF> pts)
{
    bool changed = true;
    while (changed && pts.size() >= 3) {
        changed = false;
        const int n = int(pts.size());
        for (int i = 0; i < n; ++i) {
            const QPointF &a = pts[(i + n - 1) % n];
            const QPointF &p = pts[i];
            const QPointF &b = pts[(i + 1) % n];
            if (length(p - a) < 0.01 || std::abs(cross(p - a, b - p)) < 0.01) {
                pts.remove(i);
                changed = true;
                break;
            }
        }
    }
    return pts;
}

// The polygon with every corner, inner ones too, replaced by a quarter circle.
QPainterPath roundedPolygon(const QVector<QPointF> &pts, qreal radius)
{
    QPainterPath path;
    const int n = int(pts.size());
    if (n < 3)
        return path;
    constexpr qreal kappa = 0.5523; // cubic approximation of a circle
    for (int i = 0; i < n; ++i) {
        const QPointF &prev = pts[(i + n - 1) % n];
        const QPointF &p = pts[i];
        const QPointF &next = pts[(i + 1) % n];
        const qreal la = length(prev - p);
        const qreal lb = length(next - p);
        const qreal d = std::min({radius, la / 2, lb / 2});
        const QPointF a = p + (prev - p) / la * d;
        const QPointF b = p + (next - p) / lb * d;
        if (i == 0)
            path.moveTo(a);
        else
            path.lineTo(a);
        path.cubicTo(a + (p - a) * kappa, b + (p - b) * kappa, b);
    }
    path.closeSubpath();
    return path;
}

// The outline of rows stacked on one another: down the right edges, back up the left ones.
QVector<QPointF> outline(const QVector<Row> &rows, int first, int last)
{
    QVector<QPointF> pts;
    for (int i = first; i <= last; ++i)
        pts << QPointF(rows[i].x2, rows[i].top) << QPointF(rows[i].x2, rows[i].bottom);
    for (int i = last; i >= first; --i)
        pts << QPointF(rows[i].x1, rows[i].bottom) << QPointF(rows[i].x1, rows[i].top);
    return cleanPolygon(pts);
}

// The part of [start, end) on one visual line. A selection that runs on past the end of a block also covers its line
// break, shown as newlineWidth of extra space.
bool spanFor(const QTextBlock &block, const QTextLine &line, bool lastLine, int start, int end, qreal newlineWidth, qreal *x1, qreal *x2)
{
    if (end <= start)
        return false;
    const int bp = block.position();
    const int a = bp + line.textStart();
    const int b = lastLine ? bp + block.length() - 1 : a + line.textLength();
    const int from = qMax(start, a);
    const int to = qMin(end, b);
    const bool pastEnd = lastLine && end > b && start <= b;
    if (to < from || (to == from && !pastEnd))
        return false;
    qreal left = line.cursorToX(from - bp);
    qreal right = line.cursorToX(to - bp);
    if (right < left)
        std::swap(left, right);
    if (pastEnd)
        right += newlineWidth;
    *x1 = left;
    *x2 = right;
    return true;
}

} // namespace

SmoothTextEdit::SmoothTextEdit(QWidget *parent)
    : QPlainTextEdit(parent)
{
    m_selTimer = new QTimer(this);
    m_selTimer->setInterval(8);
    connect(m_selTimer, &QTimer::timeout, this, &SmoothTextEdit::tickSelection);
    connect(this, &QPlainTextEdit::selectionChanged, this, &SmoothTextEdit::onSelectionChanged);
}

void SmoothTextEdit::forEachVisibleLine(const std::function<void(const QTextBlock &, const QTextLine &, int, const QPointF &)> &fn) const
{
    const int height = viewport()->height();
    QPointF offset = contentOffset();
    for (QTextBlock block = firstVisibleBlock(); block.isValid() && offset.y() <= height; block = block.next()) {
        if (!block.isVisible())
            continue;
        const QTextLayout *layout = block.layout();
        const QPointF origin = offset + layout->position();
        for (int i = 0; i < layout->lineCount(); ++i) {
            const QTextLine line = layout->lineAt(i);
            const qreal top = origin.y() + line.y();
            if (top + line.height() >= 0 && top <= height)
                fn(block, line, i, origin);
        }
        offset.ry() += blockBoundingRect(block).height();
    }
}

qreal SmoothTextEdit::newlineWidth() const
{
    return QFontMetricsF(font()).horizontalAdvance(QLatin1Char(' '));
}

// --- easing ----------------------------------------------------------------------------------------------------------

void SmoothTextEdit::onSelectionChanged()
{
    const QTextCursor c = textCursor();
    const int start = c.selectionStart();
    const int end = c.selectionEnd();
    if (start == m_selStart && end == m_selEnd)
        return;
    const bool had = m_selEnd > m_selStart;
    const bool has = end > start;

    if (had && !has) {
        // Fade the old selection out, unless typing (or an edit of any kind) replaced the selected text.
        if (document()->revision() == m_selRevision) {
            m_fadeSpans = m_selSpans;
            m_fadeAlpha = 1;
        }
        m_selSpans.clear();
    }
    if (!had && has) {
        // A new selection grows out of its anchor.
        m_prevStart = m_prevEnd = c.anchor();
        m_selSpans.clear();
    } else {
        m_prevStart = m_selStart;
        m_prevEnd = m_selEnd;
    }
    m_selStart = start;
    m_selEnd = end;
    m_selRevision = document()->revision();
    if (!m_selTimer->isActive()) {
        m_selClock.start();
        m_selTimer->start();
    }
    viewport()->update();
}

bool SmoothTextEdit::stepSelection(qreal k)
{
    const qreal nl = newlineWidth();
    SelSpans next;
    bool moving = false;
    forEachVisibleLine([&](const QTextBlock &block, const QTextLine &line, int index, const QPointF &) {
        const qint64 key = lineKey(block.blockNumber(), index);
        const bool last = index == block.layout()->lineCount() - 1;
        SelSpan target{0, 0};
        const bool selected = spanFor(block, line, last, m_selStart, m_selEnd, nl, &target.x1, &target.x2);

        SelSpan cur{0, 0};
        const auto it = m_selSpans.constFind(key);
        if (it != m_selSpans.cend()) {
            cur = *it;
        } else if (!selected) {
            return;
        } else if (!spanFor(block, line, last, m_prevStart, m_prevEnd, nl, &cur.x1, &cur.x2)) {
            // Newly selected: grow from the side the selection came from.
            const int bp = block.position();
            const int a = bp + line.textStart();
            const int b = last ? bp + block.length() - 1 : a + line.textLength();
            qreal x = target.x2;
            if (m_prevStart >= a && m_prevStart <= b)
                x = qBound(target.x1, line.cursorToX(m_prevStart - bp), target.x2);
            else if (a >= m_prevEnd)
                x = target.x1;
            cur = {x, x};
        }

        SelSpan goal = target;
        if (!selected) {
            // No longer selected: shrink toward the side the selection went.
            const int a = block.position() + line.textStart();
            const qreal x = a >= m_selEnd ? cur.x1 : cur.x2;
            goal = {x, x};
        }
        SelSpan now{cur.x1 + (goal.x1 - cur.x1) * k, cur.x2 + (goal.x2 - cur.x2) * k};
        if (std::abs(goal.x1 - now.x1) < kSettled && std::abs(goal.x2 - now.x2) < kSettled)
            now = goal;
        else
            moving = true;
        if (selected || now.x2 - now.x1 >= kSettled)
            next.insert(key, now);
    });
    m_selSpans = next;
    return moving;
}

void SmoothTextEdit::tickSelection()
{
    const qreal dt = qMax<qint64>(1, m_selClock.restart());
    const bool moving = stepSelection(1.0 - std::exp(-dt / kSettleMs));
    if (m_fadeAlpha > 0) {
        m_fadeAlpha = qMax<qreal>(0, m_fadeAlpha - dt / kFadeMs);
        if (m_fadeAlpha <= 0)
            m_fadeSpans.clear();
    }
    if (!moving && m_fadeAlpha <= 0) {
        m_selTimer->stop();
        m_prevStart = m_selStart;
        m_prevEnd = m_selEnd;
    }
    viewport()->update();
}

// --- painting --------------------------------------------------------------------------------------------------------

SmoothTextEdit::SelSpans SmoothTextEdit::extraSpans() const
{
    SelSpans spans;
    const QList<QPair<int, int>> ranges = extraSelectionRanges();
    if (ranges.isEmpty())
        return spans;
    const qreal nl = newlineWidth();
    forEachVisibleLine([&](const QTextBlock &block, const QTextLine &line, int index, const QPointF &) {
        const bool last = index == block.layout()->lineCount() - 1;
        for (const QPair<int, int> &r : ranges) {
            SelSpan s{0, 0};
            if (spanFor(block, line, last, r.first, r.second, nl, &s.x1, &s.x2)) {
                // Two ranges on one line (rare) merge into their hull.
                const qint64 key = lineKey(block.blockNumber(), index);
                const auto it = spans.constFind(key);
                if (it != spans.cend())
                    s = {qMin(s.x1, it->x1), qMax(s.x2, it->x2)};
                spans.insert(key, s);
            }
        }
    });
    return spans;
}

void SmoothTextEdit::paintSelectionShape(QPainter &painter, const SelSpans &spans, const QColor &color) const
{
    if (spans.isEmpty())
        return;
    QVector<Row> rows;
    qreal lineHeight = 0;
    forEachVisibleLine([&](const QTextBlock &block, const QTextLine &line, int index, const QPointF &origin) {
        const auto it = spans.constFind(lineKey(block.blockNumber(), index));
        if (it == spans.cend() || it->x2 - it->x1 < 0.25)
            return;
        const qreal top = origin.y() + line.y();
        rows.append({top, top + line.height(), origin.x() + it->x1, origin.x() + it->x2});
        lineHeight = line.height();
    });
    if (rows.isEmpty())
        return;

    // Rows that touch make one shape; a row that does not overlap the next starts another.
    const qreal radius = qMin<qreal>(4.5, lineHeight / 3);
    QPainterPath shape;
    int first = 0;
    for (int i = 1; i <= rows.size(); ++i) {
        const bool joined = i < rows.size() && std::abs(rows[i].top - rows[i - 1].bottom) < 0.5
                            && qMin(rows[i].x2, rows[i - 1].x2) - qMax(rows[i].x1, rows[i - 1].x1) > 0.5;
        if (joined)
            continue;
        shape.addPath(roundedPolygon(outline(rows, first, i - 1), radius));
        first = i;
    }
    shape.setFillRule(Qt::WindingFill);
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(color);
    painter.drawPath(shape);
    painter.restore();
}

void SmoothTextEdit::paintEvent(QPaintEvent *event)
{
    QPainter painter(viewport());
    QRect er = event->rect();
    const QTextCursor cursor = textCursor();

    // Under the text: what the subclass paints there (a code editor's current line), then the selections.
    paintUnderSelection(painter);
    if (!m_selTimer->isActive())
        stepSelection(1.0); // settled: follow scrolling, edits and relayout directly
    QColor selection = palette().color(QPalette::Highlight);
    if (!hasFocus())
        selection.setAlphaF(selection.alphaF() * 0.65);
    if (m_fadeAlpha > 0) {
        QColor fade = selection;
        fade.setAlphaF(selection.alphaF() * m_fadeAlpha);
        paintSelectionShape(painter, m_fadeSpans, fade);
    }
    paintSelectionShape(painter, extraSpans(), selection);
    paintSelectionShape(painter, m_selSpans, selection);

    // The text, as QPlainTextEdit::paintEvent draws it.
    QPointF offset(contentOffset());
    const QRect viewportRect = viewport()->rect();
    const bool editable = !isReadOnly();
    const qreal maximumWidth = document()->documentLayout()->documentSize().width();
    painter.setBrushOrigin(offset);
    // Keep the right margin clear of full-width highlights.
    const int maxX = int(offset.x() + qMax(qreal(viewportRect.width()), maximumWidth) - document()->documentMargin() + cursorWidth());
    er.setRight(qMin(er.right(), maxX));
    painter.setClipRect(er);

    QAbstractTextDocumentLayout::PaintContext context = getPaintContext();
    // The selection was painted above; leave it out of the text pass (it would repaint the text in one colour).
    if (cursor.hasSelection() && !context.selections.isEmpty() && context.selections.constLast().cursor == cursor)
        context.selections.removeLast();
    painter.setPen(context.palette.text().color());

    for (QTextBlock block = firstVisibleBlock(); block.isValid(); block = block.next()) {
        const QRectF r = blockBoundingRect(block).translated(offset);
        if (!block.isVisible()) {
            offset.ry() += r.height();
            continue;
        }
        QTextLayout *layout = block.layout();
        if (r.bottom() >= er.top() && r.top() <= er.bottom()) {
            const QBrush background = block.blockFormat().background();
            if (background != Qt::NoBrush) {
                QRectF contents = r;
                contents.setWidth(qMax(r.width(), maximumWidth));
                painter.fillRect(contents, background);
            }

            QList<QTextLayout::FormatRange> selections;
            const int blpos = block.position();
            const int bllen = block.length();
            for (const QAbstractTextDocumentLayout::Selection &range : std::as_const(context.selections)) {
                const int selStart = range.cursor.selectionStart() - blpos;
                const int selEnd = range.cursor.selectionEnd() - blpos;
                if (selStart < bllen && selEnd > 0 && selEnd > selStart) {
                    QTextLayout::FormatRange o;
                    o.start = selStart;
                    o.length = selEnd - selStart;
                    o.format = range.format;
                    selections.append(o);
                } else if (!range.cursor.hasSelection() && range.format.hasProperty(QTextFormat::FullWidthSelection)
                           && block.contains(range.cursor.position())) {
                    const QTextLine l = layout->lineForTextPosition(range.cursor.position() - blpos);
                    QTextLayout::FormatRange o;
                    o.start = l.textStart();
                    o.length = l.textLength();
                    if (o.start + o.length == bllen - 1)
                        ++o.length; // include the line break
                    o.format = range.format;
                    selections.append(o);
                }
            }

            const bool drawCursor = (editable || (textInteractionFlags() & Qt::TextSelectableByKeyboard))
                                    && context.cursorPosition >= blpos && context.cursorPosition < blpos + bllen;
            // Overwrite mode: the caret is a block over the next character (not at the end of the line).
            bool drawCursorAsBlock = drawCursor && overwriteMode() && context.cursorPosition != blpos + bllen - 1;
            if (drawCursorAsBlock) {
                QTextLayout::FormatRange o;
                o.start = context.cursorPosition - blpos;
                o.length = 1;
                o.format.setForeground(palette().base());
                o.format.setBackground(palette().text());
                selections.append(o);
            }
            if (!placeholderText().isEmpty() && document()->isEmpty() && layout->preeditAreaText().isEmpty()) {
                painter.save();
                painter.setPen(palette().placeholderText().color());
                const int margin = int(document()->documentMargin());
                painter.drawText(QRectF(viewportRect).adjusted(margin, margin, 0, 0), Qt::AlignTop | Qt::TextWordWrap, placeholderText());
                painter.restore();
            }
            layout->draw(&painter, offset, selections, er);
            if ((drawCursor && !drawCursorAsBlock) || (editable && context.cursorPosition < -1 && !layout->preeditAreaText().isEmpty())) {
                int cpos = context.cursorPosition;
                if (cpos < -1)
                    cpos = layout->preeditAreaPosition() - (cpos + 2);
                else
                    cpos -= blpos;
                layout->drawCursor(&painter, offset, cpos, cursorWidth());
            }
        }
        offset.ry() += r.height();
        if (offset.y() > viewportRect.height())
            break;
    }
}
