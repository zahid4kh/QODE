#include "window/WaveTabBar.h"

#include "settings/SettingsManager.h"
#include "settings/Theme.h"

#include <QCursor>
#include <QEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QStyle>

WaveTabBar::WaveTabBar(QWidget *parent)
    : QTabBar(parent)
{
    setDrawBase(false);
}

bool WaveTabBar::event(QEvent *e)
{
    // Qt repaints only the tabs whose hover state changed; the dividers beside them change too.
    if (e->type() == QEvent::HoverMove || e->type() == QEvent::HoverLeave || e->type() == QEvent::HoverEnter) {
        const int hovered = tabAt(mapFromGlobal(QCursor::pos()));
        if (hovered != m_hovered || e->type() != QEvent::HoverMove) {
            m_hovered = hovered;
            update();
        }
    }
    return QTabBar::event(e);
}

void WaveTabBar::paintEvent(QPaintEvent *e)
{
    paintTabShapes();
    QTabBar::paintEvent(e); // labels, icons; the style sheet leaves the tab backgrounds transparent
}

void WaveTabBar::mouseMoveEvent(QMouseEvent *e)
{
    if (e->buttons() & Qt::LeftButton)
        update(); // the selected shape follows a dragged tab
    QTabBar::mouseMoveEvent(e);
}

// Qt draws a tab being dragged as a pixmap in a plain QWidget child (QMovableTabWidget, no Q_OBJECT) laid over
// the bar; its pixmap is transparent apart from the label, so the shape is painted under it.
QWidget *WaveTabBar::movingTab() const
{
    for (QObject *o : children()) {
        auto *w = qobject_cast<QWidget *>(o);
        if (w && w->isVisible() && w->metaObject() == &QWidget::staticMetaObject)
            return w;
    }
    return nullptr;
}

void WaveTabBar::paintTabShapes()
{
    const Theme t = Theme::byName(SettingsManager::instance().theme());
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const int current = currentIndex();
    const QWidget *moving = movingTab();
    const int hovered = moving || !underMouse() ? -1 : tabAt(mapFromGlobal(QCursor::pos()));

    // Short dividers between unselected tabs, left out beside the selected and the hovered one.
    QColor divider = t.textMuted;
    divider.setAlpha(t.dark ? 70 : 90);
    p.setPen(QPen(divider, 1));
    for (int i = 0; i + 1 < count(); ++i) {
        if (i == current || i + 1 == current || i == hovered || i + 1 == hovered)
            continue;
        const QRect r = tabRect(i);
        const qreal x = r.right() + 0.5;
        const qreal h = r.height() * 0.4;
        const qreal mid = r.top() + r.height() / 2.0;
        p.drawLine(QPointF(x, mid - h / 2), QPointF(x, mid + h / 2));
    }
    p.setPen(Qt::NoPen);

    if (hovered >= 0 && hovered != current) {
        const QRectF r = QRectF(tabRect(hovered)).adjusted(4, 5, -4, -5);
        p.setBrush(t.currentLine);
        p.drawRoundedRect(r, 8, 8);
    }

    if (current < 0)
        return;
    QRectF r = tabRect(current);
    if (moving) {
        const int overlap = style()->pixelMetric(QStyle::PM_TabBarTabOverlap, nullptr, this);
        r = QRectF(moving->geometry()).adjusted(overlap, 0, -overlap, 0);
    }
    p.setBrush(t.editorBg);
    p.drawPath(tabShape(r, height()));
}

// The selected tab: rounded top corners level with the hover pill, and bottom corners that curve outwards into
// the page below. No flare where the tab meets the bar's left edge.
QPainterPath WaveTabBar::tabShape(const QRectF &tab, qreal barHeight)
{
    const qreal r = 8; // top corners
    const qreal f = 6; // bottom flares
    const qreal top = tab.top() + 5;
    const qreal bottom = barHeight;
    const qreal left = tab.left();
    const qreal right = tab.right();
    QPainterPath path;
    if (left - f >= 0) {
        path.moveTo(left - f, bottom);
        path.arcTo(QRectF(left - 2 * f, bottom - 2 * f, 2 * f, 2 * f), 270, 90);
    } else {
        path.moveTo(left, bottom);
    }
    path.lineTo(left, top + r);
    path.arcTo(QRectF(left, top, 2 * r, 2 * r), 180, -90);
    path.lineTo(right - r, top);
    path.arcTo(QRectF(right - 2 * r, top, 2 * r, 2 * r), 90, -90);
    path.lineTo(right, bottom - f);
    path.arcTo(QRectF(right, bottom - 2 * f, 2 * f, 2 * f), 180, 90);
    path.closeSubpath();
    return path;
}
