#pragma once

#include <QElapsedTimer>
#include <QHash>
#include <QList>
#include <QPair>
#include <QPlainTextEdit>

#include <functional>

class QPainter;
class QTextBlock;
class QTextLine;
class QTimer;
class QodeTest; // tests/: reads the selection's painting state

// A QPlainTextEdit whose selection is painted under the text as one shape with rounded corners (inner ones too), easing
// into place as it changes and fading out when cleared; the text keeps its own colours inside it. The code editor and
// the chat input use it. paintEvent is a port of QPlainTextEdit::paintEvent (placeholder, block backgrounds, extra
// selections, the caret, the overwrite-mode block caret) that leaves the selection out of the text pass.
class SmoothTextEdit : public QPlainTextEdit
{
    Q_OBJECT
    friend class ::QodeTest;

public:
    explicit SmoothTextEdit(QWidget *parent = nullptr);

protected:
    void paintEvent(QPaintEvent *event) override;
    // Painted before the selections, under the text (the code editor's current line).
    virtual void paintUnderSelection(QPainter &) {}
    // More selected ranges [start, end) painted with the same shape, not eased (the code editor's extra carets).
    virtual QList<QPair<int, int>> extraSelectionRanges() const { return {}; }

    void forEachVisibleLine(const std::function<void(const QTextBlock &, const QTextLine &, int lineIndex, const QPointF &blockOffset)> &fn) const;

private:
    // The selected part of one visual line, in layout x coordinates.
    struct SelSpan {
        qreal x1, x2;
    };
    using SelSpans = QHash<qint64, SelSpan>; // by lineKey()
    static qint64 lineKey(int blockNumber, int line) { return (qint64(blockNumber) << 20) | line; }

    qreal newlineWidth() const;
    void onSelectionChanged();
    bool stepSelection(qreal k); // true while some line is still moving
    void tickSelection();
    SelSpans extraSpans() const;
    void paintSelectionShape(QPainter &painter, const SelSpans &spans, const QColor &color) const;

    SelSpans m_selSpans;
    SelSpans m_fadeSpans; // a cleared selection, fading out
    qreal m_fadeAlpha = 0;
    int m_selStart = 0, m_selEnd = 0;
    int m_prevStart = 0, m_prevEnd = 0; // the selection before the last change; new lines grow from it
    int m_selRevision = 0;
    QTimer *m_selTimer = nullptr;
    QElapsedTimer m_selClock;
};
